#include "sync/enemies/EnemyPublisher.h"
#include "actor/ActorFurniture.h"
#include "actor/EnemyRules.h"
#include "actor/HitCapture.h"
#include "actor/SharedActorList.h"
#include "protocol/SharedActorState.h"
#include "runtime/PluginTime.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <unordered_set>
#include <utility>
#include <vector>

namespace EnemyPublisher
{
    namespace
    {
        constexpr std::size_t kMaximumQueuedFights = 64;

        // Any thread.
        std::atomic_bool s_watchingFights{ false };
        std::mutex s_fightLock;
        std::vector<RE::FormID> s_fightsQueued;

        void QueueFight(const RE::TESObjectREFR* a_target, const RE::TESObjectREFR* a_cause)
        {
            if (!a_target || !s_watchingFights.load(std::memory_order_acquire) || a_target->IsPlayerRef()
                || !a_target->Is(RE::FormType::ActorCharacter) || !EnemyRules::IsPlayerSide(a_cause))
            {
                return;
            }
            const auto id = a_target->GetFormID();
            const std::scoped_lock lock{ s_fightLock };
            if (s_fightsQueued.size() < kMaximumQueuedFights && !std::ranges::contains(s_fightsQueued, id))
            {
                s_fightsQueued.push_back(id);
            }
        }

        // An actor the party fights is shared even when it is not hostile, such as one fleeing on an
        // ignore-combat package, so members' copies of it die with it. May fire off the main-loop
        // thread; the next scan adds it.
        class FightEventSink final : public RE::BSTEventSink<RE::TESHitEvent>,
                                     public RE::BSTEventSink<RE::TESDeathEvent>
        {
        public:
            static FightEventSink* GetSingleton()
            {
                static FightEventSink singleton;
                return std::addressof(singleton);
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
            {
                if (a_event)
                {
                    QueueFight(a_event->target.get(), a_event->cause.get());
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*) override
            {
                if (a_event)
                {
                    QueueFight(a_event->actorDying.get(), a_event->actorKiller.get());
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        // Why an actor is shared, or null when it is not. Dormant ambushers only while they wait in
        // furniture, such as a draugr in its coffin or a spider in its ceiling hole.
        const char* GetShareReason(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            if (!EnemyRules::MayShare(a_actor, a_player))
            {
                return nullptr;
            }
            if (EnemyRules::IsEnemy(a_actor, a_player))
            {
                return "hostile";
            }
            if (SharedActorList::Contains(a_actor))
            {
                return "listed";
            }
            return EnemyRules::IsDormantEnemy(a_actor, a_player) && ActorFurniture::IsInLocalFurniture(a_actor)
                ? "dormant"
                : nullptr;
        }

        class EnemyRoster final : public SharedActorPublisher::Roster
        {
        public:
            EnemyRoster()
                : Roster(Multiplayer::RosterKind::kEnemies, Multiplayer::kMaximumSharedActors)
            {
            }

        protected:
            // Also dead or no longer hostile, unless it joins the player's side, such as an enemy's
            // summon the player took over.
            bool Keeps(RE::Actor& a_actor) override
            {
                return !EnemyRules::IsPlayerSide(&a_actor);
            }

            void Collect(RE::PlayerCharacter& a_player) override
            {
                {
                    const std::scoped_lock lock{ s_fightLock };
                    _fought.insert(s_fightsQueued.begin(), s_fightsQueued.end());
                    s_fightsQueued.clear();
                }
                if (auto* lists = RE::ProcessLists::GetSingleton())
                {
                    for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles })
                    {
                        for (const auto& handle : *handles)
                        {
                            const auto actor = handle.get();
                            if (!actor || actor->IsDead() || _fought.contains(actor->GetFormID())
                                || !IsNew(*actor, a_player))
                            {
                                continue;
                            }
                            if (const auto* reason = GetShareReason(*actor, a_player))
                            {
                                Consider(*actor, reason);
                            }
                        }
                    }
                }
                // A corpse may have left the process lists.
                for (const auto id : _fought)
                {
                    auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                    if (actor && IsNew(*actor, a_player) && EnemyRules::MayShare(*actor, a_player))
                    {
                        Consider(*actor, "fought");
                    }
                }
            }

            void OnStarted() override { s_watchingFights.store(true, std::memory_order_release); }

            void OnReset() override
            {
                _fought.clear();
                s_watchingFights.store(false, std::memory_order_release);
                const std::scoped_lock lock{ s_fightLock };
                s_fightsQueued.clear();
            }

            // Their hits on the stand-ins of party members and their companions are captured.
            void OnRosterChanged() override
            {
                std::vector<HitCapture::Attacker> attackers;
                attackers.reserve(GetTracked().size());
                for (const auto& tracked : GetTracked())
                {
                    attackers.push_back({ .actorHandle = tracked.handle.native_handle(),
                        .enemy = tracked.info.id,
                        .level = tracked.info.level });
                }
                HitCapture::SetAttackers(Multiplayer::RosterKind::kEnemies, std::move(attackers));
            }

        private:
            // Actors the player's side hit or killed in this epoch, shared hostile or not, alive or dead.
            std::unordered_set<RE::FormID> _fought;
        };

        // Game thread.
        EnemyRoster& GetRoster()
        {
            static EnemyRoster roster;
            return roster;
        }
    }

    void RegisterEventSinks()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }
        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Unable to register the shared enemy fight event sinks");
            return;
        }
        eventSources->AddEventSink<RE::TESHitEvent>(FightEventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESDeathEvent>(FightEventSink::GetSingleton());
        registered = true;
    }

    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes)
    {
        GetRoster().QueueNetworkChanges(a_changes);
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PLUGIN_TIME_STAGE("Enemies");
        GetRoster().Sync(a_player, a_inWorld, a_delta);
    }

    void SyncPaused()
    {
        GetRoster().SyncPaused();
    }

    bool IsSharing()
    {
        return GetRoster().IsSharing();
    }

    std::optional<SharedActorPublisher::SharedActor> FindEnemy(Multiplayer::SharedActorID a_id)
    {
        return GetRoster().Find(a_id);
    }
}
