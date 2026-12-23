#include "sync/companions/CompanionMirror.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/party/PartySync.h"
#include "sync/sharedactors/SharedActorCopy.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

namespace CompanionMirror
{
    namespace
    {
        using Multiplayer::RosterEpoch;
        using Multiplayer::SharedActorID;

        constexpr float kSummaryIntervalSeconds = 5.0F;

        struct Companion
        {
            Multiplayer::SharedActorInfo info;
            SharedActorCopy::State copy{ .kind = Multiplayer::RosterKind::kCompanions };
        };

        struct Roster
        {
            Multiplayer::SessionID owner{ 0 };
            std::unordered_map<SharedActorID, Companion> companions;
            // The sample time of the owner's newest SharedActorStates or SharedActorActions; none until
            // the first.
            std::optional<std::uint32_t> ownerTime;
            bool paused{ false };
        };

        // Game thread only.
        std::unordered_map<RosterEpoch, Roster> s_rosters;
        std::uint64_t s_connectionGeneration = 0;
        bool s_excludedFromSaves = false;
        float s_summaryElapsed = 0.0F;

        void RemoveStandIns()
        {
            for (auto& [epoch, roster] : s_rosters)
            {
                for (auto& [id, companion] : roster.companions)
                {
                    SharedActorCopy::Remove(companion.copy);
                }
            }
        }

        void EndRoster(std::unordered_map<RosterEpoch, Roster>::iterator a_roster, std::string_view a_reason)
        {
            for (auto& [id, companion] : a_roster->second.companions)
            {
                SharedActorCopy::Remove(companion.copy);
            }
            logs::debug("Companion scope ended: owner={} epoch={} roster={} reason={}", a_roster->second.owner,
                a_roster->first, a_roster->second.companions.size(), a_reason);
            s_rosters.erase(a_roster);
        }

        void EndAll(std::string_view a_reason)
        {
            while (!s_rosters.empty())
            {
                EndRoster(s_rosters.begin(), a_reason);
            }
        }

        void SetScope(const Multiplayer::SharedActorScope& a_scope)
        {
            if (a_scope.epoch != 0 && s_rosters.contains(a_scope.epoch))
            {
                return;
            }
            for (auto roster = s_rosters.begin(); roster != s_rosters.end(); ++roster)
            {
                if (roster->second.owner == a_scope.owner)
                {
                    EndRoster(roster, "server");
                    break;
                }
            }
            if (a_scope.epoch != 0)
            {
                s_rosters.try_emplace(a_scope.epoch).first->second.owner = a_scope.owner;
                logs::debug("Companion scope: owner={} epoch={}", a_scope.owner, a_scope.epoch);
            }
        }

        void Accept(Roster& a_roster, Multiplayer::SharedActorInfo&& a_info)
        {
            const auto [entry, added] = a_roster.companions.try_emplace(a_info.id);
            auto& companion = entry->second;
            if (added)
            {
                logs::debug(
                    "Companion received: owner={} id={:08X} base={}|{:06X} race={}|{:06X} level={} scale={:.2f} "
                    "summoned={}",
                    a_roster.owner, a_info.id, a_info.base.plugin, a_info.base.localFormID, a_info.race.plugin,
                    a_info.race.localFormID, a_info.level, a_info.scale, a_info.summoned);
                // The first scan of an audience sends every companion before the first states.
                if (a_roster.ownerTime)
                {
                    SharedActorCopy::AnnounceArrival(companion.copy);
                }
            }
            companion.info = std::move(a_info);
            SharedActorCopy::AcceptInfo(companion.copy, companion.info);
        }

        void Accept(Roster& a_roster, Multiplayer::SharedActorRemove&& a_remove)
        {
            const auto companion = a_roster.companions.find(a_remove.id);
            if (companion == a_roster.companions.end())
            {
                return;
            }
            auto& [info, copy] = companion->second;
            SharedActorCopy::PlayDeparture(copy, info);
            SharedActorCopy::Remove(copy);
            a_roster.companions.erase(companion);
            logs::debug("Companion removed: owner={} id={:08X}", a_roster.owner, a_remove.id);
        }

        void Accept(Roster& a_roster, Multiplayer::SharedActorStates&& a_states)
        {
            a_roster.ownerTime = a_states.sampleTime;
            if (a_states.paused != a_roster.paused)
            {
                a_roster.paused = a_states.paused;
                logs::debug("Companions paused: owner={} paused={}", a_roster.owner, a_roster.paused);
            }
            for (const auto& state : a_states.actors)
            {
                if (const auto companion = a_roster.companions.find(state.id); companion != a_roster.companions.end())
                {
                    SharedActorCopy::AcceptState(companion->second.copy, state, a_states.sampleTime);
                }
            }
        }

        void Accept(Roster& a_roster, Multiplayer::SharedActorActions&& a_actions)
        {
            a_roster.ownerTime = a_actions.sampleTime;
            for (auto& graphEvents : a_actions.actors)
            {
                if (const auto companion = a_roster.companions.find(graphEvents.id);
                    companion != a_roster.companions.end())
                {
                    SharedActorCopy::AcceptEvents(
                        companion->second.copy, std::move(graphEvents.events), a_actions.sampleTime);
                    SharedActorCopy::AcceptShots(companion->second.copy, graphEvents.shots, a_actions.sampleTime);
                }
            }
        }

        // Moves out only what is of one of the rosters.
        void Accept(Multiplayer::SharedActorEvent& a_event)
        {
            std::visit(
                [](auto& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Multiplayer::SharedActorScope>)
                    {
                        if (a_value.kind == Multiplayer::RosterKind::kCompanions)
                        {
                            SetScope(a_value);
                        }
                    }
                    else if constexpr (!std::is_same_v<T, Multiplayer::SharedActorAudience>)
                    {
                        if (const auto roster = s_rosters.find(a_value.epoch); roster != s_rosters.end())
                        {
                            Accept(roster->second, std::move(a_value));
                        }
                    }
                },
                a_event);
        }

        void SetExcludedFromSaves(bool a_excluded)
        {
            for (const auto& [epoch, roster] : s_rosters)
            {
                for (const auto& [id, companion] : roster.companions)
                {
                    SharedActorCopy::SetExcludedFromSaves(companion.copy, a_excluded);
                }
            }
            s_excludedFromSaves = a_excluded;
        }

        void LogSummary(float a_delta)
        {
            s_summaryElapsed += FrameTime::Clamp(a_delta);
            if (s_summaryElapsed < kSummaryIntervalSeconds)
            {
                return;
            }
            s_summaryElapsed = 0.0F;
            const auto replay = SharedActorCopy::ConsumeReplayCounts(Multiplayer::RosterKind::kCompanions);
            std::size_t companions = 0;
            std::size_t standIns = 0;
            for (const auto& [epoch, roster] : s_rosters)
            {
                companions += roster.companions.size();
                for (const auto& [id, companion] : roster.companions)
                {
                    standIns += companion.copy.actor ? 1 : 0;
                }
            }
            if (companions != 0)
            {
                logs::debug(
                    "Companions: owners={} companions={} standIns={} replayed={} skipped={} dropped={} stale={}",
                    s_rosters.size(), companions, standIns, replay.replayed, replay.skipped, replay.dropped,
                    replay.stale);
            }
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        PROFILE_FUNCTION();
        if (!a_changes.connected || a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            EndAll("connection");
        }
        for (auto& event : a_changes.sharedActorEvents)
        {
            Accept(event);
        }
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        if (s_rosters.empty())
        {
            return;
        }
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Companions");
        if (!GameThread::Require("CompanionMirror::Sync"))
        {
            return;
        }
        // The server ends the scopes with the party; until its message arrives, nobody's companions show.
        if (!a_player || !a_inWorld || PartySync::GetParty().id == 0)
        {
            RemoveStandIns();
            return;
        }
        for (auto& [epoch, roster] : s_rosters)
        {
            for (auto& [id, companion] : roster.companions)
            {
                SharedActorCopy::Sync(companion.copy, companion.info, roster.ownerTime, a_delta);
            }
        }
        LogSummary(a_delta);
    }

    void SyncPaused()
    {
        auto* ui = RE::UI::GetSingleton();
        if (ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) && GameThread::Require("CompanionMirror::SyncPaused"))
        {
            RemoveStandIns();
        }
    }

    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles)
    {
        for (const auto& [epoch, roster] : s_rosters)
        {
            for (const auto& [id, companion] : roster.companions)
            {
                const auto& actor = companion.copy.actor;
                if (!actor || !actor->ready || actor->dead || SharedActorCopy::IsConcealed(companion.copy))
                {
                    continue;
                }
                a_handles.push_back(actor->handle);
                a_targets.push_back(HitCapture::Target{ .actorHandle = actor->handle.native_handle(),
                    .session = roster.owner,
                    .level = companion.info.level,
                    .companion = id });
            }
        }
    }

    RE::NiPointer<RE::Actor> FindStandIn(Multiplayer::SessionID a_owner, Multiplayer::SharedActorID a_companion)
    {
        for (const auto& [epoch, roster] : s_rosters)
        {
            if (roster.owner != a_owner)
            {
                continue;
            }
            const auto companion = roster.companions.find(a_companion);
            const bool live = companion != roster.companions.end() && companion->second.copy.actor
                && companion->second.copy.actor->ready;
            return live ? companion->second.copy.actor->handle.get() : nullptr;
        }
        return nullptr;
    }

    void OnGameLoadStarted()
    {
        // As EnemyMirror::OnGameLoadStarted: the load destroys the stand-ins, and disabling one here
        // crashes it.
        if (!GameThread::IsAuthoritative())
        {
            return;
        }
        for (auto& [epoch, roster] : s_rosters)
        {
            for (auto& [id, companion] : roster.companions)
            {
                SharedActorCopy::Forget(companion.copy);
            }
        }
    }

    void OnGameSave()
    {
        if (GameThread::Require("CompanionMirror::OnGameSave"))
        {
            SetExcludedFromSaves(true);
        }
    }

    void RestoreAfterSave()
    {
        if (!s_excludedFromSaves)
        {
            return;
        }
        auto* saveLoadGame = RE::BGSSaveLoadGame::GetSingleton();
        if (saveLoadGame && saveLoadGame->GetSaveGameSaving())
        {
            return;
        }
        SetExcludedFromSaves(false);
    }
}
