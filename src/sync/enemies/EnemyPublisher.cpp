#include "sync/enemies/EnemyPublisher.h"
#include "actor/ActorFlight.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorHealth.h"
#include "actor/DragonCorpse.h"
#include "actor/EnemyGraphCapture.h"
#include "actor/EnemyRules.h"
#include "actor/HitCapture.h"
#include "actor/SharedActorList.h"
#include "forms/FormLookup.h"
#include "protocol/EnemyState.h"
#include "protocol/Quantization.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/combat/CombatSync.h"
#include "sync/effects/EffectSync.h"
#include "sync/equipment/EquipmentSync.h"
#include "sync/voice/VoiceSync.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace EnemyPublisher
{
    namespace
    {
        using Multiplayer::EnemyID;
        namespace EnemyFlags = Multiplayer::EnemyFlags;

        constexpr float kScanIntervalSeconds = 0.5F;
        // The checkpoint's rate; the server takes 25 batches a second.
        constexpr float kStatesIntervalSeconds = 0.05F;
        // An enemy that neither fights, moves, nor changes goes at this interval.
        constexpr float kIdleIntervalSeconds = 0.2F;
        // As the player's own effects are polled.
        constexpr float kEffectsIntervalSeconds = 0.1F;
        // Effect changes keep well under the server's 20 EnemyInfo and EnemyRemove messages a
        // second, which drops the rest, so equipment changes and new enemies still fit.
        constexpr float kEffectsSendsPerSecond = 8.0F;
        constexpr float kEffectsSendBurst = 16.0F;
        constexpr float kMovedUnits = 1.0F;
        // While the game is paused, the flag is repeated this often.
        constexpr auto kPausedInterval = std::chrono::milliseconds{ 500 };
        constexpr std::size_t kMaximumQueuedEquipEvents = 64;
        constexpr std::size_t kMaximumQueuedFights = 64;
        static_assert(ActorHealth::kFullPerMille == Multiplayer::kMaximumEnemyHealth);

        struct Tracked
        {
            RE::ActorHandle handle;
            Multiplayer::EnemyInfo info;
            std::optional<Multiplayer::EnemyState> sent;
            float sinceSent{ 0.0F };
            bool equipmentChanged{ false };
            // The furniture it is getting out of, empty once it is out.
            Multiplayer::FormReference leavingFurniture;
            bool leavingHeldLogged{ false };
        };

        struct Candidate
        {
            RE::ActorHandle handle;
            float distanceSquared{ 0.0F };
        };

        // Game thread.
        std::uint64_t s_connectionGeneration = 0;
        Multiplayer::EnemyEpoch s_epoch = 0;
        std::vector<Tracked> s_tracked;
        std::unordered_set<EnemyID> s_trackedIDs;
        // Actors never shared: no referenceable base or race, or an info the wire refuses.
        std::unordered_set<RE::FormID> s_rejected;
        // Actors the player's side hit or killed in this epoch, shared hostile or not, alive or dead.
        std::unordered_set<RE::FormID> s_fought;
        std::vector<Candidate> s_candidates;
        float s_scanElapsed = kScanIntervalSeconds;
        float s_statesElapsed = 0.0F;
        float s_effectsElapsed = 0.0F;
        float s_effectsSends = kEffectsSendBurst;
        // Where the next effects poll starts in s_tracked: at the enemy the budget ran out before.
        std::size_t s_effectsNext = 0;
        bool s_sharing = false;
        bool s_paused = false;
        std::chrono::steady_clock::time_point s_pausedSentAt{};
        std::size_t s_overLimit = 0;
        std::size_t s_droppedEvents = 0;
        Multiplayer::EnemyStates s_states;
        Multiplayer::EnemyActions s_actions;
        // Drained from the capture and not sent yet: past an enemy's events per message, in order.
        std::vector<EnemyGraphCapture::Captured> s_events;

        // Any thread.
        std::atomic_bool s_watchingEquipment{ false };
        std::mutex s_equipLock;
        std::vector<RE::FormID> s_equipChanged;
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

        class EquipEventSink final : public RE::BSTEventSink<RE::TESEquipEvent>
        {
        public:
            static EquipEventSink* GetSingleton()
            {
                static EquipEventSink singleton;
                return std::addressof(singleton);
            }

            // May fire off the main-loop thread and before the change is complete; the next scan
            // captures the items.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
            {
                if (a_event && a_event->actor && s_watchingEquipment.load(std::memory_order_acquire))
                {
                    const auto id = a_event->actor->GetFormID();
                    const std::scoped_lock lock{ s_equipLock };
                    if (s_equipChanged.size() < kMaximumQueuedEquipEvents && !std::ranges::contains(s_equipChanged, id))
                    {
                        s_equipChanged.push_back(id);
                    }
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        std::uint32_t GetSampleTime()
        {
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch());
            return static_cast<std::uint32_t>(now.count() % Network::kSampleTimeModulus);
        }

        // Their graph events are captured, and their hits on party members' stand-ins.
        void UpdateWatched()
        {
            std::vector<EnemyGraphCapture::Watched> watched;
            std::vector<HitCapture::Attacker> attackers;
            watched.reserve(s_tracked.size());
            attackers.reserve(s_tracked.size());
            for (const auto& tracked : s_tracked)
            {
                if (const auto actor = tracked.handle.get())
                {
                    watched.push_back({ .holder = EnemyGraphCapture::GetHolder(*actor), .id = tracked.info.id });
                    attackers.push_back({ .actorHandle = tracked.handle.native_handle(),
                        .enemy = tracked.info.id,
                        .level = tracked.info.level });
                }
            }
            EnemyGraphCapture::SetWatched(std::move(watched));
            HitCapture::SetAttackers(std::move(attackers));
        }

        // The server forgets the roster with the epoch, so removals go only while it lasts.
        void Reset(std::string_view a_reason, bool a_publishRemovals)
        {
            if (s_sharing)
            {
                logs::debug(
                    "Stopped sharing enemies: epoch={} tracked={} reason={}", s_epoch, s_tracked.size(), a_reason);
            }
            if (a_publishRemovals && s_epoch != 0)
            {
                for (const auto& tracked : s_tracked)
                {
                    Network::PublishEnemyRemove({ .epoch = s_epoch, .id = tracked.info.id });
                }
            }
            s_tracked.clear();
            s_trackedIDs.clear();
            s_rejected.clear();
            s_fought.clear();
            s_events.clear();
            EnemyGraphCapture::SetWatched({});
            HitCapture::SetAttackers({});
            s_scanElapsed = kScanIntervalSeconds;
            s_statesElapsed = 0.0F;
            s_effectsElapsed = 0.0F;
            s_effectsSends = kEffectsSendBurst;
            s_effectsNext = 0;
            s_sharing = false;
            s_paused = false;
            s_overLimit = 0;
            s_watchingEquipment.store(false, std::memory_order_release);
            s_watchingFights.store(false, std::memory_order_release);
            {
                const std::scoped_lock lock{ s_equipLock };
                s_equipChanged.clear();
            }
            const std::scoped_lock lock{ s_fightLock };
            s_fightsQueued.clear();
        }

        // In the leader's interior cell, or anywhere in its worldspace's loaded exterior.
        bool IsInLeaderSpace(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            const auto* cell = a_player.GetParentCell();
            if (!cell)
            {
                return false;
            }
            if (cell->IsInteriorCell())
            {
                return a_actor.GetParentCell() == cell;
            }
            const auto* actorCell = a_actor.GetParentCell();
            const auto* worldspace = a_player.GetWorldspace();
            return worldspace && actorCell && !actorCell->IsInteriorCell() && a_actor.GetWorldspace() == worldspace;
        }

        bool IsPresent(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            return !a_actor.IsDisabled() && !a_actor.IsDeleted() && a_actor.Is3DLoaded()
                && IsInLeaderSpace(a_actor, a_player);
        }

        RE::SIT_SLEEP_STATE GetSitSleepState(const RE::Actor& a_actor)
        {
            const auto* actorState = a_actor.AsActorState();
            return actorState ? actorState->GetSitSleepState() : RE::SIT_SLEEP_STATE::kNormal;
        }

        // As a player's Context.furniture: set from the activation, and none once the actor stands up
        // or wakes, so members start their stand-ins' exits with its own. A reference created at run
        // time has no form reference and is none.
        Multiplayer::FormReference ReadFurniture(RE::Actor& a_actor)
        {
            const auto sitSleepState = GetSitSleepState(a_actor);
            if (a_actor.IsDead() || sitSleepState == RE::SIT_SLEEP_STATE::kWantToStand
                || sitSleepState == RE::SIT_SLEEP_STATE::kWantToWake)
            {
                return {};
            }
            const auto furniture = a_actor.GetOccupiedFurniture().get();
            return FormLookup::MakeFormReference(furniture.get()).value_or(Multiplayer::FormReference{});
        }

        // Members seat the stand-in of an actor in furniture only from the start, so one that is
        // already getting up, or sits in furniture without a form reference, is shared once out of it.
        bool MayShareFurniture(RE::Actor& a_actor)
        {
            return a_actor.IsDead() || !ActorFurniture::OccupiesLocalFurniture(a_actor)
                || !ReadFurniture(a_actor).IsEmpty();
        }

        // Dormant ambushers only while they wait in furniture, such as a draugr in its coffin or a
        // spider in its ceiling hole.
        bool IsShared(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            if (!EnemyRules::MayShare(a_actor, a_player))
            {
                return false;
            }
            return EnemyRules::IsEnemy(a_actor, a_player) || SharedActorList::Contains(a_actor)
                || (EnemyRules::IsDormantEnemy(a_actor, a_player) && ActorFurniture::OccupiesLocalFurniture(a_actor));
        }

        void UpdateFurniture(Tracked& a_tracked, RE::Actor& a_actor)
        {
            auto furniture = ReadFurniture(a_actor);
            auto& leaving = a_tracked.leavingFurniture;
            if (!leaving.IsEmpty())
            {
                if (!ActorFurniture::OccupiesLocalFurniture(a_actor))
                {
                    leaving = {};
                }
                // Arvel, cut out of his web, left WantToStand again within 50 ms while the web still
                // held him for the rest of his exit. Shared again, the furniture would make members drop
                // the exit event.
                else if (furniture == leaving)
                {
                    if (!std::exchange(a_tracked.leavingHeldLogged, true))
                    {
                        logs::debug("Shared enemy furniture stays cleared during its exit: enemy={:08X} "
                                    "sitSleepState={}",
                            a_tracked.info.id, std::to_underlying(GetSitSleepState(a_actor)));
                    }
                    return;
                }
            }
            if (furniture == a_tracked.info.furniture)
            {
                return;
            }
            if (furniture.IsEmpty())
            {
                leaving = std::move(a_tracked.info.furniture);
                a_tracked.leavingHeldLogged = false;
            }
            a_tracked.info.furniture = std::move(furniture);
            Network::PublishEnemyInfo(a_tracked.info);
            logs::debug("Shared enemy furniture changed: enemy={:08X} furniture={}|{:06X} sitSleepState={}",
                a_tracked.info.id, a_tracked.info.furniture.plugin, a_tracked.info.furniture.localFormID,
                std::to_underlying(GetSitSleepState(a_actor)));
        }

        // A leveled actor's own base is created at run time; the leveled list's pick is not.
        std::optional<Multiplayer::FormReference> GetBaseReference(RE::Actor& a_actor)
        {
            if (auto base = FormLookup::MakeFormReference(a_actor.GetActorBase()))
            {
                return base;
            }
            return FormLookup::MakeFormReference(a_actor.GetTemplateBase());
        }

        Multiplayer::PlayerEquipment CaptureEquipment(RE::Actor& a_actor, std::uint64_t a_revision)
        {
            std::uint32_t skipped = 0;
            auto equipment = EquipmentSync::CaptureActorEquipment(a_actor, skipped);
            equipment.revision = a_revision;
            if (skipped != 0)
            {
                logs::debug("Shared enemy equipment skipped {} items: enemy={:08X}", skipped, a_actor.GetFormID());
            }
            return equipment;
        }

        std::optional<Multiplayer::EnemyInfo> MakeInfo(RE::Actor& a_actor)
        {
            const auto id = a_actor.GetFormID();
            auto* race = a_actor.GetRace();
            const auto base = GetBaseReference(a_actor);
            const auto raceReference = FormLookup::MakeFormReference(race);
            if (!base || !raceReference)
            {
                s_rejected.insert(id);
                logs::debug("Enemy not shared, no referenceable base or race: enemy={:08X} race={:08X}", id,
                    race ? race->GetFormID() : 0);
                return std::nullopt;
            }

            const auto* npc = a_actor.GetActorBase();
            Multiplayer::EnemyInfo info{ .epoch = s_epoch,
                .id = id,
                .reference = FormLookup::MakeFormReference(&a_actor).value_or(Multiplayer::FormReference{}),
                .base = *base,
                .race = *raceReference,
                .female = npc && npc->IsFemale(),
                .level = a_actor.GetLevel(),
                .scale = std::clamp(static_cast<float>(a_actor.GetReferenceRuntimeData().refScale) / 100.0F,
                    Multiplayer::kMinimumEnemyScale, Multiplayer::kMaximumEnemyScale),
                .equipment = CaptureEquipment(a_actor, 1),
                .furniture = ReadFurniture(a_actor),
                .flies = ActorFlight::IsFlyingRace(a_actor) };
            info.dragonScript = info.flies && DragonCorpse::HasDeathScript(a_actor);
            if (!Multiplayer::IsValidEnemyInfo(info))
            {
                s_rejected.insert(id);
                logs::debug(
                    "Enemy not shared, invalid info: enemy={:08X} base={}|{:06X}", id, base->plugin, base->localFormID);
                return std::nullopt;
            }
            return info;
        }

        // Skyrim binds a new reference's scripts after it is created, so a dragon shared at once may
        // not have its script yet.
        void UpdateDragonScript(Tracked& a_tracked, const RE::Actor& a_actor)
        {
            if (!a_tracked.info.flies || a_tracked.info.dragonScript || !DragonCorpse::HasDeathScript(a_actor))
            {
                return;
            }
            a_tracked.info.dragonScript = true;
            Network::PublishEnemyInfo(a_tracked.info);
            logs::debug("Shared dragon has its script: enemy={:08X}", a_tracked.info.id);
        }

        void ApplyEquipmentChanges()
        {
            std::vector<RE::FormID> changed;
            {
                const std::scoped_lock lock{ s_equipLock };
                if (s_equipChanged.empty())
                {
                    return;
                }
                changed.swap(s_equipChanged);
            }
            for (const auto id : changed)
            {
                const auto tracked
                    = std::ranges::find(s_tracked, id, [](const Tracked& a_tracked) { return a_tracked.info.id; });
                if (tracked != s_tracked.end())
                {
                    tracked->equipmentChanged = true;
                }
            }
        }

        void RecaptureEquipment(Tracked& a_tracked, RE::Actor& a_actor)
        {
            a_tracked.equipmentChanged = false;
            auto& sent = a_tracked.info.equipment;
            auto equipment = CaptureEquipment(a_actor, sent.revision + 1);
            if (equipment.HasSameItems(sent))
            {
                return;
            }
            sent = std::move(equipment);
            Network::PublishEnemyInfo(a_tracked.info);
            logs::debug("Shared enemy equipment changed: enemy={:08X} revision={}", a_tracked.info.id, sent.revision);
        }

        // A change goes as a new EnemyInfo, which a member entering the scope also receives. One
        // past the budget stays unsent, and the next poll starts at it.
        void UpdateEffects(float a_elapsed)
        {
            PROFILE_FUNCTION();
            s_effectsSends = (std::min)(s_effectsSends + a_elapsed * kEffectsSendsPerSecond, kEffectsSendBurst);
            const auto count = s_tracked.size();
            const auto start = s_effectsNext;
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto index = (start + i) % count;
                if (s_effectsSends < 1.0F)
                {
                    s_effectsNext = index;
                    return;
                }
                auto& tracked = s_tracked[index];
                const auto actor = tracked.handle.get();
                if (!actor)
                {
                    continue;
                }
                std::uint32_t skipped = 0;
                auto effects = EffectSync::CaptureEffects(*actor, skipped);
                if (effects == tracked.info.effects)
                {
                    continue;
                }
                s_effectsSends -= 1.0F;
                tracked.info.effects = std::move(effects);
                Network::PublishEnemyInfo(tracked.info);
                logs::debug("Shared enemy effects changed: enemy={:08X} effects={} skipped={}", tracked.info.id,
                    tracked.info.effects.size(), skipped);
            }
        }

        // Keeps every tracked enemy while it stays loaded in the leader's space, dead, no longer
        // hostile, or back in furniture, and adds the nearest new ones up to the limit.
        void Scan(RE::PlayerCharacter& a_player)
        {
            PROFILE_FUNCTION();
            std::size_t removed = 0;
            std::erase_if(s_tracked, [&](Tracked& a_tracked) {
                const auto actor = a_tracked.handle.get();
                if (actor && IsPresent(*actor, a_player))
                {
                    if (a_tracked.equipmentChanged)
                    {
                        RecaptureEquipment(a_tracked, *actor);
                    }
                    UpdateDragonScript(a_tracked, *actor);
                    return false;
                }
                Network::PublishEnemyRemove({ .epoch = s_epoch, .id = a_tracked.info.id });
                s_trackedIDs.erase(a_tracked.info.id);
                logs::debug(
                    "Stopped sharing enemy: enemy={:08X} loaded={}", a_tracked.info.id, static_cast<bool>(actor));
                ++removed;
                return true;
            });

            {
                const std::scoped_lock lock{ s_fightLock };
                s_fought.insert(s_fightsQueued.begin(), s_fightsQueued.end());
                s_fightsQueued.clear();
            }
            s_candidates.clear();
            const auto origin = a_player.GetPosition();
            const auto isNew = [&a_player](RE::Actor& a_actor) {
                const auto id = a_actor.GetFormID();
                return !s_trackedIDs.contains(id) && !s_rejected.contains(id) && IsPresent(a_actor, a_player);
            };
            if (auto* lists = RE::ProcessLists::GetSingleton())
            {
                for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles })
                {
                    for (const auto& handle : *handles)
                    {
                        const auto actor = handle.get();
                        if (!actor || actor->IsDead() || s_fought.contains(actor->GetFormID()) || !isNew(*actor)
                            || !IsShared(*actor, a_player) || !MayShareFurniture(*actor))
                        {
                            continue;
                        }
                        s_candidates.push_back(
                            { .handle = handle, .distanceSquared = actor->GetPosition().GetSquaredDistance(origin) });
                    }
                }
            }
            // A corpse may have left the process lists.
            for (const auto id : s_fought)
            {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                if (actor && isNew(*actor) && EnemyRules::MayShare(*actor, a_player) && MayShareFurniture(*actor))
                {
                    s_candidates.push_back({ .handle = actor->GetHandle(),
                        .distanceSquared = actor->GetPosition().GetSquaredDistance(origin) });
                }
            }
            std::ranges::sort(s_candidates, {}, &Candidate::distanceSquared);

            std::size_t added = 0;
            std::size_t overLimit = 0;
            for (const auto& candidate : s_candidates)
            {
                const auto actor = candidate.handle.get();
                if (!actor)
                {
                    continue;
                }
                if (s_tracked.size() >= Multiplayer::kMaximumEnemies)
                {
                    ++overLimit;
                    continue;
                }
                auto info = MakeInfo(*actor);
                if (!info)
                {
                    continue;
                }
                std::uint32_t skippedEffects = 0;
                info->effects = EffectSync::CaptureEffects(*actor, skippedEffects);
                Network::PublishEnemyInfo(*info);
                logs::debug(
                    "Sharing enemy: enemy={:08X} reference={}|{:06X} base={}|{:06X} race={}|{:06X} level={} "
                    "furniture={}|{:06X} distance={:.0f} fought={} dead={}",
                    info->id, info->reference.plugin, info->reference.localFormID, info->base.plugin,
                    info->base.localFormID, info->race.plugin, info->race.localFormID, info->level,
                    info->furniture.plugin, info->furniture.localFormID, std::sqrt(candidate.distanceSquared),
                    s_fought.contains(info->id), actor->IsDead());
                s_trackedIDs.insert(info->id);
                s_tracked.push_back(Tracked{ .handle = candidate.handle, .info = std::move(*info) });
                ++added;
            }

            if (added != 0 || removed != 0 || overLimit != s_overLimit)
            {
                UpdateWatched();
                logs::debug("Shared enemies changed: epoch={} tracked={} added={} removed={} overLimit={} rejected={}",
                    s_epoch, s_tracked.size(), added, removed, overLimit, s_rejected.size());
            }
            s_overLimit = overLimit;
        }

        std::uint32_t SampleCastFlags(RE::Actor& a_actor)
        {
            const auto* actorState = a_actor.AsActorState();
            if (!actorState || !actorState->IsWeaponDrawn())
            {
                return 0;
            }
            const auto left = CombatSync::ReadHandCast(a_actor, true);
            const auto right = CombatSync::ReadHandCast(a_actor, false);
            std::uint32_t flags = 0;
            if (left.casting)
            {
                flags |= EnemyFlags::kCastingLeft;
                // A dual cast runs on the left caster (Actor::TryDualCast, ID 38762).
                flags |= (left.released ? EnemyFlags::kCastReleasedLeft : 0)
                    | (a_actor.IsDualCasting() ? EnemyFlags::kDualCasting : 0);
            }
            if (right.casting)
            {
                flags |= EnemyFlags::kCastingRight | (right.released ? EnemyFlags::kCastReleasedRight : 0);
            }
            return flags;
        }

        // A shout that cannot be referenced is not sent.
        std::uint32_t SampleShout(RE::Actor& a_actor, Multiplayer::FormReference& a_shout)
        {
            const auto voice = VoiceSync::ReadVoice(a_actor);
            const auto* high = voice.shouting ? a_actor.GetHighProcess() : nullptr;
            auto reference = high ? FormLookup::MakeFormReference(high->currentShout) : std::nullopt;
            if (!reference)
            {
                return 0;
            }
            a_shout = std::move(*reference);
            return EnemyFlags::kShouting | (voice.released ? EnemyFlags::kShoutReleased : 0)
                | (voice.released && voice.failed ? EnemyFlags::kShoutFailed : 0)
                | EnemyFlags::MakeShoutWords(voice.words);
        }

        Multiplayer::EnemyState SampleState(const Tracked& a_tracked, RE::Actor& a_actor)
        {
            const auto position = a_actor.GetPosition();
            std::uint32_t flags = 0;
            if (a_actor.IsDead())
            {
                flags |= EnemyFlags::kDead;
            }
            if (a_actor.AsActorState()->IsWeaponDrawn())
            {
                flags |= EnemyFlags::kWeaponDrawn;
            }
            if (a_actor.IsInCombat())
            {
                flags |= EnemyFlags::kInCombat;
            }
            if (a_actor.IsSneaking())
            {
                flags |= EnemyFlags::kSneaking;
            }
            if (!a_actor.IsDead() && ActorFurniture::OccupiesLocalFurniture(a_actor))
            {
                flags |= EnemyFlags::kInFurniture;
            }
            if (a_actor.IsGhost())
            {
                flags |= EnemyFlags::kGhost;
            }
            flags |= SampleCastFlags(a_actor);
            Multiplayer::FormReference shout;
            flags |= SampleShout(a_actor, shout);
            float pitch = 0.0F;
            if (a_tracked.info.flies)
            {
                if (!a_actor.IsDead())
                {
                    const auto flyState = ActorFlight::ReadFlyState(a_actor);
                    flags |= EnemyFlags::MakeFlight(flyState, ActorFlight::ReadWingState(a_actor, flyState));
                }
                pitch = a_actor.GetAngleX();
            }
            return Multiplayer::EnemyState{ .id = a_tracked.info.id,
                .x = position.x,
                .y = position.y,
                .z = position.z,
                .heading = a_actor.GetAngleZ(),
                .health = ActorHealth::ReadPerMille(a_actor),
                .flags = flags,
                .shout = std::move(shout),
                .pitch = pitch };
        }

        // Fighting and moving enemies go in every batch; the rest at the idle interval, unless their
        // health, flags, or shout changed.
        bool IsDue(const Tracked& a_tracked, const Multiplayer::EnemyState& a_state)
        {
            const auto& sent = a_tracked.sent;
            if (!sent || a_tracked.sinceSent >= kIdleIntervalSeconds || sent->health != a_state.health
                || sent->flags != a_state.flags || sent->shout != a_state.shout)
            {
                return true;
            }
            if ((a_state.flags & EnemyFlags::kDead) != 0)
            {
                return false;
            }
            const bool moved = std::abs(a_state.x - sent->x) >= kMovedUnits
                || std::abs(a_state.y - sent->y) >= kMovedUnits || std::abs(a_state.z - sent->z) >= kMovedUnits
                || Network::QuantizeHeading(a_state.heading) != Network::QuantizeHeading(sent->heading)
                || Network::Detail::QuantizePitch(a_state.pitch) != Network::Detail::QuantizePitch(sent->pitch);
            return moved || (a_state.flags & EnemyFlags::kInCombat) != 0;
        }

        void LogCastChange(const Tracked& a_tracked, const Multiplayer::EnemyState& a_state, RE::Actor& a_actor)
        {
            constexpr auto kCastFlags = EnemyFlags::kCastingLeft | EnemyFlags::kCastingRight
                | EnemyFlags::kCastReleasedLeft | EnemyFlags::kCastReleasedRight | EnemyFlags::kDualCasting;
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & kCastFlags : 0;
            if ((a_state.flags & kCastFlags) == previous)
            {
                return;
            }
            const auto formID = [&a_actor](bool a_leftHand) {
                const auto* object = a_actor.GetEquippedObject(a_leftHand);
                return object ? object->GetFormID() : 0;
            };
            logs::debug("Shared enemy cast changed: enemy={:08X} flags={:#x} previous={:#x} right={:08X} left={:08X}",
                a_tracked.info.id, a_state.flags & kCastFlags, previous, formID(false), formID(true));
        }

        void LogShoutChange(const Tracked& a_tracked, const Multiplayer::EnemyState& a_state)
        {
            constexpr auto kShoutFlags = EnemyFlags::kShouting | EnemyFlags::kShoutReleased
                | EnemyFlags::kShoutTwoWords | EnemyFlags::kShoutThreeWords | EnemyFlags::kShoutFailed;
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & kShoutFlags : 0;
            if ((a_state.flags & kShoutFlags) == previous)
            {
                return;
            }
            logs::debug("Shared enemy shout changed: enemy={:08X} flags={:#x} previous={:#x} shout={}|{:06X}",
                a_tracked.info.id, a_state.flags & kShoutFlags, previous, a_state.shout.plugin,
                a_state.shout.localFormID);
        }

        void LogFlightChange(const Tracked& a_tracked, const Multiplayer::EnemyState& a_state)
        {
            const auto previous = EnemyFlags::GetFlyState(a_tracked.sent ? a_tracked.sent->flags : 0);
            const auto current = EnemyFlags::GetFlyState(a_state.flags);
            if (current != previous)
            {
                logs::debug("Shared enemy flight changed: enemy={:08X} flyState={} previous={} z={:.0f} furniture={}",
                    a_tracked.info.id, Multiplayer::GetFlyStateName(current), Multiplayer::GetFlyStateName(previous),
                    a_state.z, !a_tracked.info.furniture.IsEmpty());
            }
        }

        void LogGhostChange(const Tracked& a_tracked, const Multiplayer::EnemyState& a_state)
        {
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & EnemyFlags::kGhost : 0;
            if ((a_state.flags & EnemyFlags::kGhost) != previous)
            {
                logs::debug("Shared enemy ghost changed: enemy={:08X} ghost={}", a_tracked.info.id, previous == 0);
            }
        }

        void BeginStates(bool a_paused)
        {
            s_states.epoch = s_epoch;
            s_states.sampleTime = GetSampleTime();
            s_states.paused = a_paused;
            s_states.enemies.clear();
        }

        // a_all sends every enemy, as after a pause.
        void PublishStates(float a_elapsed, bool a_all)
        {
            PROFILE_FUNCTION();
            BeginStates(false);
            for (auto& tracked : s_tracked)
            {
                tracked.sinceSent += a_elapsed;
                const auto actor = tracked.handle.get();
                if (!actor)
                {
                    continue;
                }
                // Before the states, so a member has the furniture of the exit the batch's events start.
                UpdateFurniture(tracked, *actor);
                const auto state = SampleState(tracked, *actor);
                if (!a_all && !IsDue(tracked, state))
                {
                    continue;
                }
                LogCastChange(tracked, state, *actor);
                LogShoutChange(tracked, state);
                LogGhostChange(tracked, state);
                LogFlightChange(tracked, state);
                tracked.sent = state;
                tracked.sinceSent = 0.0F;
                s_states.enemies.push_back(state);
            }
            if (!s_states.enemies.empty())
            {
                Network::PublishEnemyStates(s_states);
            }
        }

        // After PublishStates, whose sample time they carry. Past an enemy's limit per message, the
        // rest wait for the next one, in order.
        void PublishActions()
        {
            if (const auto dropped = EnemyGraphCapture::Drain(s_events); dropped != 0)
            {
                s_droppedEvents += dropped;
                logs::debug("Shared enemy graph events dropped, the capture queue was full: dropped={} total={}",
                    dropped, s_droppedEvents);
            }
            if (s_events.empty())
            {
                return;
            }
            s_actions.epoch = s_epoch;
            s_actions.sampleTime = s_states.sampleTime;
            s_actions.enemies.clear();
            std::size_t kept = 0;
            for (auto& captured : s_events)
            {
                // An enemy removed since its event was captured is no longer in the server's roster.
                const std::string_view name{ captured.event.c_str() ? captured.event.c_str() : "" };
                if (!s_trackedIDs.contains(captured.id) || !Multiplayer::IsValidEnemyGraphEvent(name))
                {
                    continue;
                }
                auto group = std::ranges::find(s_actions.enemies, captured.id, &Multiplayer::EnemyGraphEvents::id);
                if (group == s_actions.enemies.end())
                {
                    s_actions.enemies.push_back(Multiplayer::EnemyGraphEvents{ .id = captured.id });
                    group = std::prev(s_actions.enemies.end());
                }
                if (group->events.size() >= Multiplayer::kMaximumEnemyGraphEvents)
                {
                    s_events[kept++] = std::move(captured);
                    continue;
                }
                group->events.emplace_back(name);
                if (ASCIICase::Equals(name, "roarStart"))
                {
                    logs::debug("Shared enemy roars: enemy={:08X}", captured.id);
                }
            }
            s_events.resize(kept);
            if (!s_actions.enemies.empty())
            {
                Network::PublishEnemyActions(s_actions);
            }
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
            logs::critical("Unable to register the shared enemy equip event sink");
            return;
        }
        eventSources->AddEventSink<RE::TESEquipEvent>(EquipEventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESHitEvent>(FightEventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESDeathEvent>(FightEventSink::GetSingleton());
        registered = true;
    }

    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes)
    {
        if (!a_changes.connected || a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            if (s_epoch != 0)
            {
                Reset("connection", false);
                s_epoch = 0;
            }
        }
        for (const auto& event : a_changes.enemyEvents)
        {
            const auto* audience = std::get_if<Multiplayer::EnemyAudience>(&event);
            if (!audience || audience->epoch == s_epoch)
            {
                continue;
            }
            // Each epoch starts from an empty roster on the server.
            Reset("audience changed", false);
            s_epoch = audience->epoch;
            logs::debug("Enemy audience: epoch={}", s_epoch);
        }
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Enemies");
        if (!GameThread::Require("EnemyPublisher::Sync"))
        {
            return;
        }
        if (!a_player || s_epoch == 0 || !Network::IsConnected())
        {
            if (s_sharing)
            {
                Reset(a_player ? "no audience" : "no player", true);
            }
            return;
        }
        // Loading screens and menus that keep the game running hold the stream; the roster stands.
        if (!a_inWorld)
        {
            return;
        }
        if (!s_sharing)
        {
            s_sharing = true;
            s_watchingEquipment.store(true, std::memory_order_release);
            s_watchingFights.store(true, std::memory_order_release);
            logs::debug("Sharing enemies: epoch={}", s_epoch);
        }

        const float delta = FrameTime::Clamp(a_delta);
        // The first batch after a pause carries every enemy with the flag cleared.
        const bool resumed = std::exchange(s_paused, false);
        if (resumed)
        {
            logs::debug("Shared enemies resumed: epoch={}", s_epoch);
        }
        ApplyEquipmentChanges();
        s_scanElapsed += delta;
        if (s_scanElapsed >= kScanIntervalSeconds)
        {
            s_scanElapsed = 0.0F;
            Scan(*a_player);
        }
        s_effectsElapsed += delta;
        if (s_effectsElapsed >= kEffectsIntervalSeconds)
        {
            UpdateEffects(std::exchange(s_effectsElapsed, 0.0F));
        }
        s_statesElapsed += delta;
        if (resumed || s_statesElapsed >= kStatesIntervalSeconds)
        {
            const float elapsed = s_statesElapsed;
            // Whole missed intervals are dropped, not sent as a burst.
            s_statesElapsed = std::fmod(s_statesElapsed, kStatesIntervalSeconds);
            PublishStates(elapsed - s_statesElapsed, resumed);
            PublishActions();
        }
    }

    void SyncPaused()
    {
        if (!s_sharing || s_epoch == 0 || !Network::IsConnected() || !GameThread::Require("EnemyPublisher::SyncPaused"))
        {
            return;
        }
        // The main menu and loading screens stop the game too, and the server ends the audience there.
        auto* ui = RE::UI::GetSingleton();
        if (!ui || !ui->GameIsPaused() || ui->IsMenuOpen(RE::MainMenu::MENU_NAME)
            || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME))
        {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (s_paused && now - s_pausedSentAt < kPausedInterval)
        {
            return;
        }
        if (!s_paused)
        {
            logs::debug("Shared enemies paused: epoch={} tracked={}", s_epoch, s_tracked.size());
        }
        s_paused = true;
        s_pausedSentAt = now;
        // The last sent states, so the latest-wins relay never trades a queued batch for an empty one.
        BeginStates(true);
        for (const auto& tracked : s_tracked)
        {
            if (tracked.sent)
            {
                s_states.enemies.push_back(*tracked.sent);
            }
        }
        Network::PublishEnemyStates(s_states);
    }

    bool IsSharing()
    {
        return s_sharing && !s_tracked.empty();
    }

    std::optional<Enemy> FindEnemy(Multiplayer::EnemyID a_id)
    {
        if (!s_trackedIDs.contains(a_id))
        {
            return std::nullopt;
        }
        const auto tracked
            = std::ranges::find(s_tracked, a_id, [](const Tracked& a_tracked) { return a_tracked.info.id; });
        auto actor = tracked != s_tracked.end() ? tracked->handle.get() : RE::NiPointer<RE::Actor>{};
        if (!actor)
        {
            return std::nullopt;
        }
        return Enemy{ .actor = std::move(actor), .level = tracked->info.level };
    }
}
