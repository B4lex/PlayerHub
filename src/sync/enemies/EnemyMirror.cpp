#include "sync/enemies/EnemyMirror.h"
#include "actor/ActorDeath.h"
#include "actor/ActorRegistry.h"
#include "actor/EnemyHUD.h"
#include "actor/EnemyRules.h"
#include "actor/HeldActors.h"
#include "actor/LocalPlacement.h"
#include "config/PluginConfig.h"
#include "forms/FormLookup.h"
#include "protocol/EnemyState.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/enemies/EnemyCopy.h"
#include "sync/party/PartySync.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace EnemyMirror
{
    namespace
    {
        using Multiplayer::EnemyID;

        constexpr float kHoldScanIntervalSeconds = 0.5F;
        constexpr float kSummaryIntervalSeconds = 5.0F;
        // A held copy follows its enemy in steps, so its quest markers point near the enemy and it
        // is released where the enemy was.
        constexpr float kFollowIntervalSeconds = 0.25F;
        constexpr float kFollowDistance = 128.0F;

        // The member's own copy of a leader's enemy, which dies with it under [Gameplay] CountPartyKills.
        enum class LocalDeath : std::uint8_t
        {
            kWaiting,
            kKilled,
            // Without a copy that may die: none, already dead, or essential or protected.
            kKept
        };

        struct Enemy
        {
            Multiplayer::EnemyInfo info;
            EnemyCopy::State copy;
            LocalDeath localDeath{ LocalDeath::kWaiting };
            // The leader's enemy is dead and its copy was tried; hold scans retry a copy not loaded.
            bool deathSeen{ false };
            // The member's own reference of the enemy while the hold has it; set by hold scans.
            RE::ActorHandle heldCopy;
        };

        std::uint64_t s_connectionGeneration = 0;
        Multiplayer::EnemyScope s_scope;
        std::unordered_map<EnemyID, Enemy> s_enemies;
        // Copies of enemies that died while their copy was not loaded and that left the roster; they
        // die once loaded, while the member still holds.
        std::vector<Multiplayer::FormReference> s_pendingKills;
        float s_holdScanElapsed = kHoldScanIntervalSeconds;
        float s_followElapsed = 0.0F;
        std::atomic<bool> s_holdScanRequested{ false };
        bool s_excludedFromSaves = false;
        bool s_paused = false;
        // The sample time of the leader's newest EnemyStates batch, which the replay measures its
        // events' age by.
        std::optional<std::uint32_t> s_leaderTime;
        float s_summaryElapsed = 0.0F;
        std::uint32_t s_batches = 0;
        std::uint32_t s_states = 0;
        std::uint32_t s_unknownStates = 0;
        std::uint32_t s_events = 0;
        std::uint32_t s_added = 0;
        std::uint32_t s_removed = 0;
        std::uint32_t s_followed = 0;

        void ResetCounters()
        {
            s_summaryElapsed = 0.0F;
            s_batches = 0;
            s_states = 0;
            s_unknownStates = 0;
            s_events = 0;
            s_added = 0;
            s_removed = 0;
            s_followed = 0;
        }

        void RemoveCopies()
        {
            for (auto& [id, enemy] : s_enemies)
            {
                EnemyCopy::Remove(enemy.copy);
            }
            EnemyHUD::SetFighting({});
        }

        bool IsInAttachedCell(const RE::Actor& a_actor)
        {
            const auto* cell = a_actor.GetParentCell();
            return cell && cell->IsAttached();
        }

        bool IsDeadForLeader(const EnemyCopy::State& a_copy)
        {
            return a_copy.sampleTime && (a_copy.to.flags & Multiplayer::EnemyFlags::kDead) != 0;
        }

        void KeepPendingKill(const Enemy& a_enemy)
        {
            if (a_enemy.deathSeen && a_enemy.localDeath == LocalDeath::kWaiting
                && !std::ranges::contains(s_pendingKills, a_enemy.info.reference))
            {
                s_pendingKills.push_back(a_enemy.info.reference);
            }
        }

        // Where the enemy shows: its ready stand-in, which a_standIn keeps alive while the place
        // names it, or else the leader's latest position.
        LocalPlacement::Place FindEnemyPlace(const EnemyCopy::State& a_copy, RE::NiPointer<RE::Actor>& a_standIn)
        {
            LocalPlacement::Place place;
            if (a_copy.actor && a_copy.actor->ready)
            {
                a_standIn = a_copy.actor->handle.get();
                place.placeOf = a_standIn.get();
            }
            // An enemy shared already dead, such as one killed at once, never had a stand-in: its
            // copy goes where the leader's game has the body, which the scope keeps in this space.
            if (!place.placeOf && a_copy.sampleTime)
            {
                place.position = a_copy.to.position;
                place.heading = a_copy.to.heading;
            }
            return place;
        }

        enum class KillResult : std::uint8_t
        {
            kKilled,
            kKept,
            kNotLoaded
        };

        // The member's own reference of a leader's enemy that died is killed by the local player, so
        // its quests and locations count the kill; moved first to where the enemy's stand-in shows,
        // which is removed, or else to the enemy's latest position, so the member's corpse with its
        // own inventory lies where the enemy fell.
        KillResult KillLocalCopy(const Multiplayer::FormReference& a_reference, EnemyCopy::State* a_copy,
            RE::PlayerCharacter& a_player, EnemyID a_id)
        {
            auto* actor = FormLookup::ResolveForm<RE::Actor>(a_reference);
            if (actor && (actor->IsDeleted() || ActorRegistry::IsRegistered(actor) || actor->IsDead()))
            {
                return KillResult::kKept;
            }
            if (!actor || actor->IsDisabled() || !actor->Is3DLoaded() || !IsInAttachedCell(*actor))
            {
                return KillResult::kNotLoaded;
            }
            // Its quests in the member's world may still need it.
            if (actor->IsEssential() || actor->IsProtected())
            {
                logs::debug(
                    "Kept essential local copy of a dead leader enemy: enemy={:08X} actor={:08X} "
                    "essential={} protected={}",
                    a_id, actor->GetFormID(), actor->IsEssential(), actor->IsProtected());
                return KillResult::kKept;
            }
            RE::NiPointer<RE::Actor> standIn;
            const auto place = a_copy ? FindEnemyPlace(*a_copy, standIn) : LocalPlacement::Place{};
            HeldActors::Release(*actor, "leader enemy died");
            bool moved = false;
            const bool killed = ActorDeath::KillLocal(*actor, place, &a_player, moved);
            if (a_copy)
            {
                EnemyCopy::Remove(*a_copy);
            }
            // Apart from its reference when the corpse lies elsewhere than it was moved.
            const auto* root = actor->Get3D();
            const float rootOffset = root ? root->world.translate.GetDistance(actor->GetPosition()) : -1.0F;
            logs::debug(
                "Killed local copy of a leader enemy: enemy={:08X} actor={:08X} standIn={} moved={} "
                "killed={} rootOffset={:.0f}",
                a_id, actor->GetFormID(), standIn != nullptr, moved, killed, rootOffset);
            return KillResult::kKilled;
        }

        // At the first pass that finds the leader's enemy dead, and again on each hold scan while its
        // copy is not loaded.
        void TakeDeath(EnemyID a_id, Enemy& a_enemy, RE::PlayerCharacter& a_player, bool a_counts, bool a_retry)
        {
            if (!IsDeadForLeader(a_enemy.copy))
            {
                a_enemy.deathSeen = false;
                return;
            }
            const bool first = !a_enemy.deathSeen;
            if (!first && !a_retry)
            {
                return;
            }
            a_enemy.deathSeen = true;
            if (a_enemy.localDeath != LocalDeath::kWaiting)
            {
                return;
            }
            if (a_enemy.info.reference.IsEmpty())
            {
                a_enemy.localDeath = LocalDeath::kKept;
                return;
            }
            if (!a_counts)
            {
                return;
            }
            switch (KillLocalCopy(a_enemy.info.reference, &a_enemy.copy, a_player, a_id))
            {
                case KillResult::kKilled:
                    a_enemy.localDeath = LocalDeath::kKilled;
                    break;
                case KillResult::kKept:
                    a_enemy.localDeath = LocalDeath::kKept;
                    break;
                case KillResult::kNotLoaded:
                    if (first)
                    {
                        logs::debug("Local copy of a dead leader enemy is not loaded: enemy={:08X} reference={}|{:06X}",
                            a_id, a_enemy.info.reference.plugin, a_enemy.info.reference.localFormID);
                    }
                    break;
            }
        }

        bool CountsPartyKills()
        {
            return Config::Get()->gameplay.countPartyKills;
        }

        // The leader's world decides who fights: a stand-in counts as fighting the local player
        // while its enemy is in combat there, with the leader or any member.
        void PublishFighting()
        {
            static std::vector<RE::ActorHandle> fighting;
            fighting.clear();
            for (const auto& [id, enemy] : s_enemies)
            {
                const auto& actor = enemy.copy.actor;
                const auto flags = enemy.copy.to.flags;
                if (actor && actor->ready && !actor->dead && (flags & Multiplayer::EnemyFlags::kInCombat) != 0
                    && (flags & Multiplayer::EnemyFlags::kDead) == 0)
                {
                    fighting.push_back(actor->handle);
                }
            }
            EnemyHUD::SetFighting(fighting);
        }

        void SetScope(const Multiplayer::EnemyScope& a_scope, const char* a_reason)
        {
            if (a_scope.leader == s_scope.leader && a_scope.epoch == s_scope.epoch)
            {
                return;
            }
            logs::debug("Enemy scope: leader={} epoch={} previousEpoch={} roster={} reason={}", a_scope.leader,
                a_scope.epoch, s_scope.epoch, s_enemies.size(), a_reason);
            RemoveCopies();
            for (const auto& [id, enemy] : s_enemies)
            {
                KeepPendingKill(enemy);
            }
            s_enemies.clear();
            s_scope = a_scope;
            s_paused = false;
            s_leaderTime.reset();
            ResetCounters();
        }

        void Accept(Multiplayer::EnemyInfo&& a_info)
        {
            const auto [entry, added] = s_enemies.try_emplace(a_info.id);
            auto& enemy = entry->second;
            const auto& equipment = a_info.equipment;
            if (added)
            {
                ++s_added;
                logs::debug(
                    "Leader enemy received: enemy={:08X} reference={}|{:06X} base={}|{:06X} race={}|{:06X} "
                    "female={} level={} scale={:.2f} armor={} right={}|{:06X} left={}|{:06X}",
                    a_info.id, a_info.reference.plugin, a_info.reference.localFormID, a_info.base.plugin,
                    a_info.base.localFormID, a_info.race.plugin, a_info.race.localFormID, a_info.female, a_info.level,
                    a_info.scale, equipment.armor.size(), equipment.rightHand ? equipment.rightHand->form.plugin : "",
                    equipment.rightHand ? equipment.rightHand->form.localFormID : 0,
                    equipment.leftHand ? equipment.leftHand->form.plugin : "",
                    equipment.leftHand ? equipment.leftHand->form.localFormID : 0);
            }
            else
            {
                logs::debug("Leader enemy info changed: enemy={:08X} equipmentRevision={} effects={}", a_info.id,
                    equipment.revision, a_info.effects.size());
            }
            enemy.info = std::move(a_info);
            EnemyCopy::AcceptInfo(enemy.copy, enemy.info);
        }

        void Accept(Multiplayer::EnemyRemove&& a_remove)
        {
            const auto enemy = s_enemies.find(a_remove.id);
            if (enemy == s_enemies.end())
            {
                return;
            }
            EnemyCopy::Remove(enemy->second.copy);
            KeepPendingKill(enemy->second);
            s_enemies.erase(enemy);
            ++s_removed;
            logs::debug("Leader enemy removed: enemy={:08X}", a_remove.id);
        }

        void Accept(Multiplayer::EnemyStates&& a_states)
        {
            ++s_batches;
            s_leaderTime = a_states.sampleTime;
            if (a_states.paused != s_paused)
            {
                logs::debug("Leader enemies paused: paused={} epoch={}", a_states.paused, s_scope.epoch);
                s_paused = a_states.paused;
            }
            for (const auto& state : a_states.enemies)
            {
                const auto enemy = s_enemies.find(state.id);
                if (enemy == s_enemies.end())
                {
                    ++s_unknownStates;
                    continue;
                }
                ++s_states;
                EnemyCopy::AcceptState(enemy->second.copy, state, a_states.sampleTime);
            }
        }

        void Accept(Multiplayer::EnemyActions&& a_actions)
        {
            // The server relays a batch's actions after its states, which the stand-ins have taken,
            // so the newest batch's time is the events'.
            for (auto& graphEvents : a_actions.enemies)
            {
                s_events += static_cast<std::uint32_t>(graphEvents.events.size());
                const auto enemy = s_enemies.find(graphEvents.id);
                if (enemy != s_enemies.end() && !s_paused && s_leaderTime)
                {
                    EnemyCopy::AcceptEvents(enemy->second.copy, std::move(graphEvents.events), *s_leaderTime);
                }
            }
        }

        void Accept(Multiplayer::EnemyEvent&& a_event)
        {
            std::visit(
                [](auto&& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Multiplayer::EnemyScope>)
                    {
                        SetScope(a_value, "server");
                    }
                    else if constexpr (!std::is_same_v<T, Multiplayer::EnemyAudience>)
                    {
                        if (s_scope.epoch != 0 && a_value.epoch == s_scope.epoch)
                        {
                            Accept(std::move(a_value));
                        }
                    }
                },
                std::move(a_event));
        }

        // The held actors' frozen AI is part of what Skyrim keeps for a cell it unloads, so they
        // are released before a loading screen and held again after it.
        void ReleaseForLoad(std::string_view a_reason)
        {
            HeldActors::ReleaseAll(a_reason);
            RemoveCopies();
            s_holdScanElapsed = kHoldScanIntervalSeconds;
        }

        class MenuEventSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            static MenuEventSink* GetSingleton()
            {
                static MenuEventSink singleton;
                return std::addressof(singleton);
            }

            // Off the main-loop thread, SyncPaused releases them on the next paused pass.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                if (a_event && a_event->opening
                    && std::string_view{ a_event->menuName.c_str() } == RE::LoadingMenu::MENU_NAME
                    && GameThread::IsAuthoritative())
                {
                    ReleaseForLoad("loading screen");
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        class CombatEventSink final : public RE::BSTEventSink<RE::TESCombatEvent>
        {
        public:
            static CombatEventSink* GetSingleton()
            {
                static CombatEventSink singleton;
                return std::addressof(singleton);
            }

            // May fire off the main-loop thread: only requests the next pass's scan.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>*) override
            {
                if (a_event && a_event->newState.get() == RE::ACTOR_COMBAT_STATE::kCombat && a_event->targetActor
                    && a_event->targetActor->IsPlayerRef())
                {
                    s_holdScanRequested.store(true, std::memory_order_relaxed);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        // A member, not the leader, of a party that shares enemies: the leader's own enemies are the
        // shared ones.
        bool IsHoldingMember()
        {
            const auto& party = PartySync::GetParty();
            return party.id != 0 && party.sharedEnemies && party.leader != ChatRoster::GetLocalSession();
        }

        bool ShouldHold(RE::Actor& a_actor, RE::PlayerCharacter& a_player, const char*& a_reason)
        {
            if (a_actor.IsDisabled() || a_actor.IsDeleted() || a_actor.IsDead()
                || ActorRegistry::IsRegistered(&a_actor))
            {
                return false;
            }
            // The member's own summons stay: they are not followers.
            if (a_actor.IsPlayerTeammate() && !a_actor.IsCommandedActor())
            {
                a_reason = "follower";
                return true;
            }
            if (EnemyRules::IsEnemy(a_actor, a_player))
            {
                a_reason = "hostile";
                return true;
            }
            return false;
        }

        // The member's own hostile actors and followers wherever it is, and the references the
        // leader's roster names, alive or dead.
        void HoldLocalActors(RE::PlayerCharacter& a_player)
        {
            PROFILE_FUNCTION();
            const auto before = HeldActors::Count();
            HeldActors::Refresh();
            if (CountsPartyKills())
            {
                std::erase_if(s_pendingKills, [&a_player](const Multiplayer::FormReference& a_reference) {
                    return KillLocalCopy(a_reference, nullptr, a_player, 0) != KillResult::kNotLoaded;
                });
                for (auto& [id, enemy] : s_enemies)
                {
                    TakeDeath(id, enemy, a_player, true, true);
                }
            }
            if (auto* lists = RE::ProcessLists::GetSingleton())
            {
                for (const auto* handles : { &lists->highActorHandles, &lists->middleHighActorHandles })
                {
                    for (const auto& handle : *handles)
                    {
                        const auto actor = handle.get();
                        const char* reason = nullptr;
                        if (actor && !HeldActors::IsHeldHandle(handle) && ShouldHold(*actor, a_player, reason))
                        {
                            HeldActors::Hold(*actor, reason);
                        }
                    }
                }
            }
            for (auto& [id, enemy] : s_enemies)
            {
                enemy.heldCopy = {};
                if (enemy.info.reference.IsEmpty() || enemy.localDeath == LocalDeath::kKilled)
                {
                    continue;
                }
                auto* actor = FormLookup::ResolveForm<RE::Actor>(enemy.info.reference);
                if (!actor || ActorRegistry::IsRegistered(actor))
                {
                    continue;
                }
                const auto handle = actor->GetHandle();
                if (!HeldActors::IsHeldHandle(handle) && actor->Is3DLoaded())
                {
                    HeldActors::Hold(*actor, "leader roster");
                }
                if (HeldActors::IsHeldHandle(handle))
                {
                    enemy.heldCopy = handle;
                }
            }
            if (HeldActors::Count() != before)
            {
                logs::debug("Held local actors changed: held={} previous={}", HeldActors::Count(), before);
            }
        }

        // Living held copies, a step behind their enemies; a dead one keeps where it died.
        void FollowEnemies()
        {
            PROFILE_FUNCTION();
            for (auto& [id, enemy] : s_enemies)
            {
                if (!enemy.heldCopy)
                {
                    continue;
                }
                const auto actor = enemy.heldCopy.get();
                if (!actor || !HeldActors::IsHeld(actor.get()) || actor->IsDead())
                {
                    continue;
                }
                RE::NiPointer<RE::Actor> standIn;
                const auto place = FindEnemyPlace(enemy.copy, standIn);
                const auto target = place.placeOf ? std::optional{ place.placeOf->GetPosition() } : place.position;
                if (!target || actor->GetPosition().GetSquaredDistance(*target) < kFollowDistance * kFollowDistance)
                {
                    continue;
                }
                if (HeldActors::Move(*actor, place))
                {
                    ++s_followed;
                }
            }
        }

        void LogSummary(float a_delta)
        {
            s_summaryElapsed += FrameTime::Clamp(a_delta);
            if (s_summaryElapsed < kSummaryIntervalSeconds)
            {
                return;
            }
            if (s_batches != 0 || s_added != 0 || s_removed != 0)
            {
                std::size_t standIns = 0;
                std::size_t dead = 0;
                for (const auto& [id, enemy] : s_enemies)
                {
                    standIns += enemy.copy.actor ? 1 : 0;
                    dead += (enemy.copy.to.flags & Multiplayer::EnemyFlags::kDead) != 0 ? 1 : 0;
                }
                const auto replay = EnemyCopy::ConsumeReplayCounts();
                logs::debug(
                    "Leader enemies: epoch={} roster={} standIns={} dead={} held={} followed={} added={} removed={} "
                    "batches={} states={} unknownStates={} events={} replayed={} skipped={} dropped={} stale={} "
                    "seconds={:.1f} paused={}",
                    s_scope.epoch, s_enemies.size(), standIns, dead, HeldActors::Count(), s_followed, s_added,
                    s_removed, s_batches, s_states, s_unknownStates, s_events, replay.replayed, replay.skipped,
                    replay.dropped, replay.stale, s_summaryElapsed, s_paused);
            }
            else
            {
                (void)EnemyCopy::ConsumeReplayCounts();
            }
            ResetCounters();
        }
    }

    void RegisterEventSinks()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }
        auto* ui = RE::UI::GetSingleton();
        if (!ui)
        {
            logs::critical("Unable to register the shared enemy menu event sink");
            return;
        }
        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Unable to register the shared enemy combat event sink");
            return;
        }
        ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuEventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESCombatEvent>(CombatEventSink::GetSingleton());
        registered = true;
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        PROFILE_FUNCTION();
        if (!a_changes.connected || a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            SetScope({}, "connection");
        }
        if (a_changes.enemyEventsLost && s_scope.epoch != 0)
        {
            logs::warn("Leader enemy messages were lost; the roster is incomplete: epoch={} roster={}", s_scope.epoch,
                s_enemies.size());
        }
        for (auto& event : a_changes.enemyEvents)
        {
            Accept(std::move(event));
        }
        a_changes.enemyEvents.clear();
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Enemies");
        if (!GameThread::Require("EnemyMirror::Sync"))
        {
            return;
        }
        const bool member = IsHoldingMember();
        if (!member)
        {
            HeldActors::ReleaseAll("not sharing a party's enemies");
            SetScope({}, "not sharing a party's enemies");
            s_pendingKills.clear();
            return;
        }
        if (!a_player || !a_inWorld)
        {
            ReleaseForLoad("out of the world");
            return;
        }

        s_holdScanElapsed += FrameTime::Clamp(a_delta);
        if (s_holdScanElapsed >= kHoldScanIntervalSeconds || s_holdScanRequested.exchange(false))
        {
            s_holdScanElapsed = 0.0F;
            HoldLocalActors(*a_player);
        }
        if (s_scope.epoch == 0)
        {
            return;
        }
        // Read only when an enemy dies or revives.
        std::optional<bool> counts;
        for (auto& [id, enemy] : s_enemies)
        {
            // Before the stand-in's own sync, which would kill the stand-in this pass.
            if (enemy.deathSeen != IsDeadForLeader(enemy.copy))
            {
                if (!counts)
                {
                    counts = CountsPartyKills();
                }
                TakeDeath(id, enemy, *a_player, *counts, false);
            }
            EnemyCopy::Sync(enemy.copy, enemy.info, s_leaderTime, a_delta);
        }
        // After the stand-ins moved this pass.
        s_followElapsed += FrameTime::Clamp(a_delta);
        if (s_followElapsed >= kFollowIntervalSeconds)
        {
            s_followElapsed = 0.0F;
            FollowEnemies();
        }
        PublishFighting();
        LogSummary(a_delta);
    }

    void SyncPaused()
    {
        auto* ui = RE::UI::GetSingleton();
        if (ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) && GameThread::Require("EnemyMirror::SyncPaused"))
        {
            ReleaseForLoad("loading screen");
        }
    }

    void OnGameLoadStarted()
    {
        if (GameThread::IsAuthoritative())
        {
            ReleaseForLoad("save load");
        }
    }

    void OnGameSave()
    {
        if (!GameThread::Require("EnemyMirror::OnGameSave"))
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            EnemyCopy::SetExcludedFromSaves(enemy.copy, true);
        }
        s_excludedFromSaves = true;
        HeldActors::PrepareForSave();
    }

    void RestoreAfterSave()
    {
        HeldActors::RestoreAfterSave();
        if (!s_excludedFromSaves)
        {
            return;
        }
        auto* saveLoadGame = RE::BGSSaveLoadGame::GetSingleton();
        if (saveLoadGame && saveLoadGame->GetSaveGameSaving())
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            EnemyCopy::SetExcludedFromSaves(enemy.copy, false);
        }
        s_excludedFromSaves = false;
    }

    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles)
    {
        if (s_scope.epoch == 0)
        {
            return;
        }
        for (const auto& [id, enemy] : s_enemies)
        {
            const auto& actor = enemy.copy.actor;
            if (!actor || !actor->ready || actor->dead || enemy.copy.maximumHealth <= 0.0F)
            {
                continue;
            }
            a_handles.push_back(actor->handle);
            a_targets.push_back(HitCapture::Target{ .actorHandle = actor->handle.native_handle(),
                .level = enemy.info.level,
                .damage = true,
                .enemy = id,
                .maximumHealth = enemy.copy.maximumHealth });
        }
    }

    bool IsPaused()
    {
        return s_paused;
    }

    void OnHitSent(Multiplayer::EnemyID a_id)
    {
        if (const auto enemy = s_enemies.find(a_id); enemy != s_enemies.end())
        {
            EnemyCopy::AcceptSentHit(enemy->second.copy);
        }
    }

    std::optional<Attacker> FindAttacker(Multiplayer::EnemyID a_id)
    {
        const auto enemy = s_enemies.find(a_id);
        if (enemy == s_enemies.end() || !enemy->second.copy.actor || !enemy->second.copy.actor->ready)
        {
            return std::nullopt;
        }
        auto standIn = enemy->second.copy.actor->handle.get();
        if (!standIn)
        {
            return std::nullopt;
        }
        return Attacker{ .standIn = std::move(standIn), .level = enemy->second.info.level };
    }
}
