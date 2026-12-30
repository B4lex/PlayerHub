#include "sync/SyncCoordinator.h"
#include "actor/ActorMovement.h"
#include "actor/ActorRegistry.h"
#include "actor/ActorRuntime.h"
#include "actor/ArrowPresentation.h"
#include "actor/AttackDispatch.h"
#include "actor/GameplayPolicy.h"
#include "actor/PrecisionIsolation.h"
#include "actor/RemoteCollision.h"
#include "actor/RemoteLights.h"
#include "network/ServerClient.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/ActorLifecycle.h"
#include "sync/CheckpointPublisher.h"
#include "sync/PeerState.h"
#include "sync/SyncFrame.h"
#include "sync/animation/AnimationSync.h"
#include "sync/appearance/AppearanceSync.h"
#include "sync/chat/PlayerActivation.h"
#include "sync/chat/PlayerDetails.h"
#include "sync/combat/CombatSync.h"
#include "sync/companions/CompanionMirror.h"
#include "sync/companions/CompanionPublisher.h"
#include "sync/customanimation/GraphEventSurvey.h"
#include "sync/customanimation/GraphTrace.h"
#include "sync/death/DeathSync.h"
#include "sync/effects/EffectSync.h"
#include "sync/enemies/EnemyMirror.h"
#include "sync/enemies/EnemyPublisher.h"
#include "sync/environment/EnvironmentSync.h"
#include "sync/equipment/EquipmentSync.h"
#include "sync/furniture/FurnitureSync.h"
#include "sync/idle/IdleSync.h"
#include "sync/mount/MountSync.h"
#include "sync/nameplates/NameplateSync.h"
#include "sync/movement/MovementSync.h"
#include "sync/look/DefaultLook.h"
#include "sync/mechanisms/MechanismSync.h"
#include "sync/presence/PresenceSync.h"
#include "sync/shapeshift/ShapeshiftSync.h"
#include "sync/skeleton/PoseWindow.h"
#include "sync/skeleton/SkeletonSync.h"
#include "sync/voice/VoiceSync.h"
#include "sync/damage/DamageSync.h"
#include "sync/destruction/DestructionSync.h"
#include "sync/party/PartySync.h"
#include "sync/trade/TradeSync.h"
#include "sync/unsynced/UnsyncedCells.h"
#include "sync/voicechat/VoiceChatSync.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace SyncCoordinator
{
    namespace
    {
        Peers s_peers;
        std::uint64_t s_peersConnectionGeneration = 0;
        AnimationSync::LocalState s_localAnimation;
        CheckpointPublisher::State s_publisher;
        bool s_actorsExcludedFromSaves = false;

        struct LocalFurnitureActivation
        {
            RE::FormID furnitureRefID{ 0 };
            bool deferred{ false };
        };

        // Skyrim activates on a worker thread.
        std::mutex s_localFurnitureActivationsLock;
        std::vector<LocalFurnitureActivation> s_localFurnitureActivations;
        std::atomic<RE::FormID> s_localActorActivation{ 0 };

        RemoteFrame GetRemoteFrame(Multiplayer::PeerSlot a_playerID, const PeerState& a_peer)
        {
            const auto& checkpoint = a_peer.playout.GetPlayed();
            return RemoteFrame{ .playerID = a_playerID,
                .checkpoint = checkpoint,
                .next = a_peer.playout.GetNext(),
                .pose = a_peer.playout.GetPose(),
                .cellID = a_peer.space.cellID,
                .worldspaceID = a_peer.space.worldspaceID,
                .furnitureRefID = a_peer.furniture.refID };
        }

        void RemovePeersFromLostConnection(Peers& a_peers, const Network::RemotePlayerChanges& a_changes)
        {
            if (a_changes.connected && a_changes.connectionGeneration == s_peersConnectionGeneration)
            {
                return;
            }
            if (a_changes.connected)
            {
                s_peersConnectionGeneration = a_changes.connectionGeneration;
            }
            if (a_peers.empty())
            {
                return;
            }

            for (auto& [playerID, peer] : a_peers)
            {
                ActorLifecycle::RemoveActor(peer);
            }
            logs::debug(
                "Removed {} remote player actors after losing the server connection: connected={} "
                "connectionGeneration={}",
                a_peers.size(), a_changes.connected, static_cast<unsigned long long>(a_changes.connectionGeneration));
            a_peers.clear();
        }

        void ForgetWorldState(PeerState& a_peer)
        {
            ActorLifecycle::RemoveActor(a_peer);
            a_peer.lifecycle = {};
            a_peer.combat = {};
            a_peer.shapeshift = {};
            a_peer.idle = {};
            a_peer.skeleton = {};
            a_peer.voiceChat = {};
            a_peer.space = {};
            a_peer.furniture = {};
            a_peer.playout.Reset();
            a_peer.appliedSequence = 0;
        }

        void ApplyNetworkChanges(Peers& a_peers)
        {
            PROFILE_FUNCTION();
            PLUGIN_TIME_STAGE("Network changes");
            PROFILE_ALLOCATIONS("network changes");
            auto changes = Network::DrainRemotePlayerChanges();
            PROFILE_PLOT("Inbound checkpoints", changes.transforms.size());
            PROFILE_PLOT("Inbound actions", changes.animationActions.size());
            PROFILE_PLOT("Inbound appearance, equipment, effects",
                changes.appearances.size() + changes.equipment.size() + changes.effects.size());
            RemovePeersFromLostConnection(a_peers, changes);

            for (const auto& playerID : changes.exitedPlayerIDs)
            {
                const auto peer = a_peers.find(playerID);
                if (peer == a_peers.end())
                {
                    continue;
                }

                const bool hadActor = peer->second.lifecycle.actor.has_value();
                ForgetWorldState(peer->second);
                logs::debug("Removed remote player {} from the world after PeerLeave: hadActor={}", playerID,
                    hadActor);
            }

            for (const auto& playerID : changes.disconnectedPlayerIDs)
            {
                const auto peer = a_peers.find(playerID);
                if (peer == a_peers.end())
                {
                    continue;
                }

                ActorLifecycle::RemoveActor(peer->second);
                a_peers.erase(peer);
                logs::debug("Removed remote player actor {} after its disconnect", playerID);
            }

            for (auto& update : changes.transforms)
            {
                auto& playout = a_peers[update.playerID].playout;
                const auto sequence = update.transform.sequence;
                if (!playout.Push(std::move(update.transform), update.received))
                {
                    const auto* newest = playout.GetNewest();
                    logs::debug("Checkpoint playout ignored stale checkpoint: player={} sequence={} newestSequence={}",
                        update.playerID, static_cast<unsigned long long>(sequence),
                        static_cast<unsigned long long>(newest ? newest->sequence : 0));
                }
            }

            for (auto& update : changes.appearances)
            {
                auto& state = a_peers[update.playerID];
                AppearanceSync::AcceptRemoteAppearance(state.appearance, update.playerID, std::move(update.appearance));
            }

            for (auto& update : changes.equipment)
            {
                auto& state = a_peers[update.playerID];
                EquipmentSync::AcceptRemoteEquipment(state.equipment, update.playerID, std::move(update.equipment));
            }

            for (auto& update : changes.effects)
            {
                auto& state = a_peers[update.playerID];
                EffectSync::AcceptRemoteEffects(state.effects, update.playerID, std::move(update.effects));
            }

            for (auto& action : changes.animationActions)
            {
                const auto peer = a_peers.find(action.playerID);
                const bool known = peer != a_peers.end();
                const auto* newest = known ? peer->second.playout.GetNewest() : nullptr;
                if (action.idle)
                {
                    IdleSync::AcceptRemoteAction(known ? &peer->second.idle : nullptr, newest, std::move(action));
                    continue;
                }
                if (action.beast != Multiplayer::BeastAction::kNone)
                {
                    ShapeshiftSync::AcceptRemoteAction(
                        known ? &peer->second.shapeshift : nullptr, newest, std::move(action));
                    continue;
                }
                if (!action.power.IsEmpty())
                {
                    VoiceSync::AcceptRemoteAction(known ? &peer->second.voice : nullptr, newest, std::move(action));
                    continue;
                }
                CombatSync::AcceptRemoteAction(known ? &peer->second.combat : nullptr, newest, std::move(action));
            }

            PlayerDetails::Accept(changes.inspections);
            TradeSync::QueueNetworkChanges(changes);
            PartySync::QueueNetworkChanges(changes);
            DamageSync::QueueNetworkChanges(changes);
            DestructionSync::QueueNetworkChanges(changes);
            MechanismSync::QueueNetworkChanges(changes);
            EnemyPublisher::QueueNetworkChanges(changes);
            CompanionPublisher::QueueNetworkChanges(changes);
            // Each moves out only its own rosters' events.
            EnemyMirror::QueueNetworkChanges(changes);
            CompanionMirror::QueueNetworkChanges(changes);
        }

        void PlayCheckpoints(Peers& a_peers)
        {
            PROFILE_FUNCTION();
            PLUGIN_TIME_STAGE("Checkpoint playout");
            const auto now = CheckpointPlayout::Clock::now();
            for (auto& [playerID, peer] : a_peers)
            {
                peer.playout.Advance(playerID, now, [&peer](const CheckpointUpdate& a_update) {
                    MovementSync::OnCheckpointPlayed(peer.space, a_update);
                    FurnitureSync::OnCheckpointPlayed(peer.furniture, a_update);
                    AnimationSync::OnCheckpointPlayed(a_update);
                    CombatSync::OnCheckpointPlayed(peer.combat, a_update);
                    ShapeshiftSync::OnCheckpointPlayed(peer.shapeshift, a_update);
                    IdleSync::OnCheckpointPlayed(peer.idle, a_update);
                    VoiceSync::OnCheckpointPlayed(peer.voice, a_update);
                });
            }
        }

        void YieldActivatedFurniture(Peers& a_peers, RE::PlayerCharacter& a_player)
        {
            PROFILE_FUNCTION();
            std::vector<LocalFurnitureActivation> activations;
            {
                const std::scoped_lock lock{ s_localFurnitureActivationsLock };
                activations.swap(s_localFurnitureActivations);
            }

            const LocalFrame local{ .player = a_player };
            for (const auto& activation : activations)
            {
                auto* furniture = RE::TESForm::LookupByID<RE::TESObjectREFR>(activation.furnitureRefID);
                const bool held = furniture && FurnitureSync::IsHeldByLocalPlayer(local, *furniture);
                logs::debug("Observed local furniture activation: furniture={:08X} resolved={} deferred={} held={}",
                    activation.furnitureRefID, furniture != nullptr, activation.deferred, held);
                if (!furniture || held)
                {
                    continue;
                }

                std::size_t yielded = 0;
                for (auto& [playerID, peer] : a_peers)
                {
                    if (!peer.lifecycle.actor
                        || !FurnitureSync::BlocksLocalActivation(local, *furniture, *peer.lifecycle.actor))
                    {
                        continue;
                    }
                    ActorLifecycle::YieldFurniture(
                        GetRemoteFrame(playerID, peer), peer, activation.furnitureRefID, "local activation");
                    ++yielded;
                }
                if (yielded == 0 && !activation.deferred)
                {
                    continue;
                }

                // ActivateRef already ran the reference's scripts; only the furniture's
                // own activation is repeated.
                const bool reactivated = furniture->ActivateRef(&a_player, 0, nullptr, 1, true);
                logs::debug(
                    "Reactivated furniture for the local player after hiding {} remote actors: furniture={:08X} "
                    "deferred={} reactivated={}",
                    yielded, activation.furnitureRefID, activation.deferred, reactivated);
            }
        }

        void OpenActivatedPlayerMenu(const Peers& a_peers)
        {
            const auto actorID = s_localActorActivation.exchange(0, std::memory_order_acq_rel);
            auto* actor = actorID != 0 ? RE::TESForm::LookupByID<RE::Actor>(actorID) : nullptr;
            if (!actor)
            {
                return;
            }
            const auto handle = actor->GetHandle().native_handle();
            for (const auto& [playerID, peer] : a_peers)
            {
                const auto& lifecycle = peer.lifecycle;
                if ((lifecycle.actor && lifecycle.actor->handle.native_handle() == handle)
                    || (lifecycle.mount && lifecycle.mount->actor.handle.native_handle() == handle))
                {
                    PlayerActivation::Activate(playerID);
                    return;
                }
            }
        }

        void ServePlayerDetails(const Peers& a_peers)
        {
            const auto playerID = PlayerDetails::TakeRequest();
            if (!playerID)
            {
                return;
            }
            const auto peer = a_peers.find(*playerID);
            PlayerDetails::Serve(*playerID, peer != a_peers.end() ? &peer->second : nullptr);
        }

        void RestoreSaveEligibility(Peers& a_peers)
        {
            if (!s_actorsExcludedFromSaves)
            {
                return;
            }
            auto* saveLoadGame = RE::BGSSaveLoadGame::GetSingleton();
            if (saveLoadGame && saveLoadGame->GetSaveGameSaving())
            {
                return;
            }

            // The flag is only meant for the save writer; its other engine uses
            // concern references pending destruction, so it is not kept longer.
            for (auto& [playerID, peer] : a_peers)
            {
                ActorLifecycle::SetExcludedFromSaves(peer, false);
            }
            s_actorsExcludedFromSaves = false;
        }

        void SyncLocalPlayer(RE::PlayerCharacter& a_player, float a_delta)
        {
            PROFILE_FUNCTION();
            PLUGIN_TIME_STAGE("Local player");
            PROFILE_ALLOCATIONS("local player");
            const LocalFrame local{ .player = a_player };

            const bool transformed = ShapeshiftSync::ObserveLocalForm(local) != Multiplayer::Shapeshift::kNone;
            auto capturedAttack = CombatSync::CaptureLocalAttack(local);
            if (transformed)
            {
                // A beast form's attacks travel as beast actions.
                capturedAttack.reset();
            }
            const bool handPresentationStarted = CombatSync::CaptureLocalHandPresentation(local);
            const bool shoutStarted = VoiceSync::CaptureLocalVoice(local, transformed);
            const auto graphEpoch = AnimationSync::ObserveLocalGraphEpoch(s_localAnimation, local);
            AnimationSync::ObserveLocalMovement(s_localAnimation, local, a_delta);
#ifndef NDEBUG
            GraphEventSurvey::LogLocalGraphEvents(local, a_delta);
            GraphTrace::Update(local, a_delta);
#endif
            // Flush equipment before a captured attack, hand presentation, or shout is published,
            // so peers receive a weapon or shout swap ahead of its use.
            EquipmentSync::SyncEquipment(
                local, a_delta, capturedAttack.has_value() || handPresentationStarted || shoutStarted);
            CombatSync::QueueLocalAttacks(capturedAttack, graphEpoch.changed);
            CombatSync::QueueLocalShots(graphEpoch.changed, a_delta);
            VoiceSync::QueueLocalPowers(transformed, graphEpoch.changed);
            ShapeshiftSync::QueueLocalActions(graphEpoch.changed);
            // Before idles, which end the held idle when a window opens, and before the
            // checkpoint, whose pose the window gates.
            const bool poseWindowOpened = PoseWindow::Update(local, transformed, graphEpoch.changed, a_delta);
            IdleSync::QueueLocalIdles(local, transformed, poseWindowOpened, graphEpoch.changed, a_delta);
            const auto publication = CheckpointPublisher::PublishLocalCheckpoint(
                s_publisher, s_localAnimation, local, a_delta, graphEpoch.epoch);
            switch (publication.status)
            {
                case CheckpointPublisher::Status::kDisconnected:
                    CombatSync::DiscardLocalCombat();
                    ShapeshiftSync::DiscardLocalActions();
                    IdleSync::DiscardLocalIdles();
                    VoiceSync::DiscardLocalVoice();
                    PoseWindow::Discard();
                    break;
                case CheckpointPublisher::Status::kPublished:
                    // The checkpoint always precedes the action it anchors.
                    CombatSync::PublishLocalAttacks(publication.checkpoint);
                    ShapeshiftSync::PublishLocalActions(publication.checkpoint);
                    IdleSync::PublishLocalIdles(publication.checkpoint);
                    VoiceSync::PublishLocalPowers(publication.checkpoint);
                    break;
                default:
                    break;
            }
            AppearanceSync::SyncAppearance(local, transformed, a_delta);
            EffectSync::SyncLocalEffects(local, a_delta);
        }

        void SyncPeer(Multiplayer::PeerSlot a_playerID, PeerState& a_peer, const LocalFrame& a_local,
            RE::FormID a_localCellID, RE::FormID a_localWorldspaceID, RE::TESObjectREFR* a_localFurniture,
            bool a_localCellUnsynced, float a_delta)
        {
            PROFILE_FUNCTION();
            PLUGIN_TIME_STAGE("Remote players");
            const auto remote = GetRemoteFrame(a_playerID, a_peer);
            PROFILE_ALLOCATIONS("SyncPeer");
            auto& lifecycle = a_peer.lifecycle;
            const bool partyMember = PartySync::IsMember(a_playerID);
            if (lifecycle.actor)
            {
                ActorRegistry::SetPartyMember(*lifecycle.actor, partyMember);
                RemoteCollision::SetSolid(*lifecycle.actor, partyMember);
            }
            if (lifecycle.mount)
            {
                RemoteCollision::SetSolid(lifecycle.mount->actor, partyMember);
            }

            // An unsynced cell holds nobody else, so its peers are treated as elsewhere.
            const bool isInLocalSpace
                = !a_localCellUnsynced && MovementSync::IsInLocalSpace(remote, a_localCellID, a_localWorldspaceID);
            const bool changedSpawnedSpace = ActorLifecycle::HasChangedSpawnedSpace(a_peer);
            AppearanceSync::SyncAppearance(a_peer.appearance, a_delta);
            if (lifecycle.actor && isInLocalSpace && !changedSpawnedSpace)
            {
                // The appearance respawn also takes the current form.
                if (AppearanceSync::RequiresRespawn(a_peer.appearance))
                {
                    ActorLifecycle::RetireForAppearanceChange(remote, a_peer);
                }
                else if (AppearanceSync::RequiresShapeshift(a_peer.appearance, remote.checkpoint.shapeshift))
                {
                    ActorLifecycle::RetireForShapeshift(remote, a_peer);
                }
            }
            if (lifecycle.actor && a_localCellUnsynced)
            {
                ActorLifecycle::RetireForUnsyncedCell(remote, a_peer);
            }
            else if (lifecycle.actor && (!isInLocalSpace || changedSpawnedSpace))
            {
                ActorLifecycle::RetireForSpaceChange(remote, a_peer, a_localCellID, a_localWorldspaceID);
            }

            CombatSync::AgeRemoteActions(remote, a_peer.combat, a_delta);
            ShapeshiftSync::AgeRemoteActions(remote, a_peer.shapeshift, a_delta);
            IdleSync::AgeRemoteActions(remote, a_peer.idle, a_delta);
            VoiceSync::AgeRemoteActions(remote, a_peer.voice, a_delta);
            EffectSync::AgeRemoteEffects(a_peer.effects, a_peer.playout.GetDelay(), a_delta);
            if (!isInLocalSpace)
            {
                CombatSync::ClearRemoteActions(a_peer.combat);
                ShapeshiftSync::ClearRemoteActions(a_peer.shapeshift);
                IdleSync::ClearRemoteActions(a_peer.idle);
                VoiceSync::ClearRemoteActions(a_peer.voice);
                return;
            }
            if (lifecycle.actor)
            {
                EffectSync::SyncEffects(a_peer.effects, a_playerID, *lifecycle.actor, a_delta);
            }
            if (lifecycle.actor && DeathSync::SyncDeath(remote, a_peer))
            {
                auto& actor = *lifecycle.actor;
                SkeletonSync::ReleaseSkeleton(a_peer.skeleton, actor);
                VoiceSync::ClearRemote(a_peer.voice, actor);
                if (auto liveActor = actor.handle.get())
                {
                    AppearanceSync::ApplyActorPresentation(
                        a_peer.appearance, a_playerID, *liveActor, actor.ready, a_delta);
                }
                else
                {
                    ActorLifecycle::OnActorLost(remote, a_peer);
                }
                return;
            }
            if (lifecycle.actor)
            {
                ActorLifecycle::RetireWhenStranded(remote, a_peer, a_delta);
            }
            if (lifecycle.yieldedFurnitureRefID != remote.furnitureRefID)
            {
                if (const auto* reason = FurnitureSync::FindFurnitureYieldReason(
                        a_local, remote, a_localFurniture, lifecycle.actor ? &*lifecycle.actor : nullptr))
                {
                    ActorLifecycle::YieldFurniture(remote, a_peer, remote.furnitureRefID, reason);
                }
            }

            if (lifecycle.actor && MountSync::SyncMount(remote, a_peer, a_delta))
            {
                auto& actor = *lifecycle.actor;
                SkeletonSync::ReleaseSkeleton(a_peer.skeleton, actor);
                CombatSync::ClearRemoteActions(a_peer.combat, actor);
                IdleSync::ClearRemoteActions(a_peer.idle);
                VoiceSync::ClearRemote(a_peer.voice, actor);
                EquipmentSync::SyncEquipment(a_peer.equipment, a_playerID, actor, a_delta);
                const bool readyForWeaponDraw = EquipmentSync::IsReadyForWeaponDraw(a_peer.equipment);
                if (!MountSync::UpdateRider(remote, a_peer, readyForWeaponDraw, a_delta))
                {
                    ActorLifecycle::OnActorLost(remote, a_peer);
                }
                else if (auto liveActor = actor.handle.get())
                {
                    AppearanceSync::ApplyActorPresentation(
                        a_peer.appearance, a_playerID, *liveActor, actor.ready, a_delta);
                }
            }
            else if (lifecycle.actor)
            {
                auto& actor = *lifecycle.actor;
                // Only a vampire lord holds and wears items in a beast form.
                const bool beast = actor.form != Multiplayer::Shapeshift::kNone;
                MovementSync::SyncMovement(remote, a_peer.appliedSequence, actor);
                MovementSync::SyncAim(remote, actor, a_delta);
                if (beast)
                {
                    EquipmentSync::SyncBeastEquipment(a_peer.equipment, a_playerID, actor, a_delta);
                }
                else
                {
                    EquipmentSync::SyncEquipment(a_peer.equipment, a_playerID, actor, a_delta);
                }
                const bool handsSettled = beast || EquipmentSync::AreHandsSettled(a_peer.equipment);
                const bool readyForWeaponDraw = beast || EquipmentSync::IsReadyForWeaponDraw(a_peer.equipment);

                bool furniturePlaying = FurnitureSync::SyncFurniture(remote, actor);
                const bool attackPlaying = AttackDispatch::IsPlaying(actor);
                if (!attackPlaying && !furniturePlaying)
                {
                    AnimationSync::SyncAnimation(remote, actor, readyForWeaponDraw, a_delta);
                }
                furniturePlaying = FurnitureSync::SyncFurnitureEntry(remote, actor, attackPlaying, furniturePlaying);
                if (!furniturePlaying && beast)
                {
                    ShapeshiftSync::SyncBeast(remote, a_peer.shapeshift, actor, a_delta);
                }
                else if (!furniturePlaying)
                {
                    // Ends an idle the source's new state does not outlast before the
                    // other stages start on that state.
                    IdleSync::SyncIdle(remote, a_peer.idle, actor, handsSettled,
                        CombatSync::HasQueuedActions(a_peer.combat));
                    CombatSync::SyncCombat(remote, a_peer.combat, actor, handsSettled);
                    CombatSync::SyncHandPresentation(remote, actor, handsSettled, a_delta);
                    CombatSync::SyncShots(remote, a_peer.combat, actor, a_delta);
                    VoiceSync::SyncVoice(
                        remote, a_peer.voice, actor, EquipmentSync::GetShout(a_peer.equipment), a_delta);
                }
                else
                {
                    ArrowPresentation::Clear(actor);
                    VoiceSync::ClearRemote(a_peer.voice, actor);
                }
                const auto presentableState = furniturePlaying
                    ? std::nullopt
                    : std::optional{ AnimationSync::GetPresentableState(remote, actor, readyForWeaponDraw) };

                if (!ActorRuntime::Update(actor, a_delta, presentableState))
                {
                    ActorLifecycle::OnActorLost(remote, a_peer);
                }
                else if (auto liveActor = actor.handle.get())
                {
                    SkeletonSync::SyncSkeleton(remote, a_peer.skeleton, actor, *liveActor,
                        actor.ready && !beast && !furniturePlaying, a_delta);
                    AppearanceSync::ApplyActorPresentation(
                        a_peer.appearance, a_playerID, *liveActor, actor.ready, a_delta);
                }
            }

            if (lifecycle.actor)
            {
                return;
            }
            if (lifecycle.yieldedFurnitureRefID != 0 && lifecycle.yieldedFurnitureRefID == remote.furnitureRefID
                && FurnitureSync::IsVacated(a_local, lifecycle.yieldedFurnitureRefID))
            {
                ActorLifecycle::EndFurnitureYield(remote, a_peer);
            }
            ActorLifecycle::SpawnWhenDue(remote, a_peer, a_delta);
        }
    }

    void OnFrame(RE::PlayerCharacter* a_player, float a_delta)
    {
        PROFILE_FUNCTION();
        PROFILE_PLOT("Remote peers", s_peers.size());
        // A pass that returns before the peers are synced leaves no plates behind.
        NameplateSync::Clear();
        RestoreSaveEligibility(s_peers);
        EnemyMirror::RestoreAfterSave();
        CompanionMirror::RestoreAfterSave();
        GameplayPolicy::Update();
        DefaultLook::Refresh();
        ApplyNetworkChanges(s_peers);
        ServePlayerDetails(s_peers);
        PlayCheckpoints(s_peers);
        ActorLifecycle::RefillSpawnAllowance(a_delta);
        PartySync::Sync(a_player, a_delta);
        EnvironmentSync::Sync(a_player, a_delta);
        if (!a_player)
        {
            DamageSync::Sync(s_peers, nullptr, false, a_delta);
            DestructionSync::Sync(s_peers, nullptr, false, a_delta);
            MechanismSync::Sync(s_peers, nullptr, false, a_delta);
            EnemyPublisher::Sync(nullptr, false, a_delta);
            CompanionPublisher::Sync(nullptr, false, a_delta);
            EnemyMirror::Sync(nullptr, false, a_delta);
            CompanionMirror::Sync(nullptr, false, a_delta);
            (void)UnsyncedCells::UpdateLocal(nullptr);
            VoiceChatSync::UpdateLocal(nullptr, false);
            return;
        }

        YieldActivatedFurniture(s_peers, *a_player);
        OpenActivatedPlayerMenu(s_peers);
        const bool inWorld = PresenceSync::SyncPresence(LocalFrame{ .player = *a_player });
        VoiceChatSync::UpdateLocal(a_player, inWorld);
        DamageSync::Sync(s_peers, a_player, inWorld, a_delta);
        DestructionSync::Sync(s_peers, a_player, inWorld, a_delta);
        EnemyPublisher::Sync(a_player, inWorld, a_delta);
        CompanionPublisher::Sync(a_player, inWorld, a_delta);
        if (inWorld)
        {
            SyncLocalPlayer(*a_player, a_delta);
        }
        else
        {
            // Attacks captured before leaving would otherwise anchor to the first checkpoint after returning.
            CombatSync::DiscardLocalCombat();
            ShapeshiftSync::DiscardLocalActions();
            IdleSync::DiscardLocalIdles();
            PoseWindow::Discard();
        }
        TradeSync::Sync(*a_player, inWorld, a_delta);

        auto* localCell = a_player->GetParentCell();
        const bool localCellUnsynced = UnsyncedCells::UpdateLocal(localCell);
        MechanismSync::Sync(s_peers, a_player, inWorld && localCell && !localCellUnsynced, a_delta);
        if (!localCell)
        {
            EnemyMirror::Sync(a_player, false, a_delta);
            CompanionMirror::Sync(a_player, false, a_delta);
            return;
        }
        PrecisionIsolation::Update(*localCell, a_delta);

        const LocalFrame local{ .player = *a_player };
        const auto localCellID = localCell->GetFormID();
        const auto localWorldspaceID = MovementSync::GetWorldspaceID(*a_player);
        const auto localFurniture = a_player->GetOccupiedFurniture().get();
        ActorMovement::BeginPass();
        for (auto& [playerID, peer] : s_peers)
        {
            SyncPeer(playerID, peer, local, localCellID, localWorldspaceID, localFurniture.get(), localCellUnsynced,
                a_delta);
        }
        PROFILE_PLOT("Remote actors", std::ranges::count_if(s_peers, [](const auto& a_entry) {
            return a_entry.second.lifecycle.actor.has_value();
        }));
        // After the peers, within the pass's ground probe budget.
        EnemyMirror::Sync(a_player, inWorld, a_delta);
        CompanionMirror::Sync(a_player, inWorld, a_delta);
        // Before the plates, which show who speaks.
        VoiceChatSync::UpdatePeers(s_peers, *a_player, *localCell, localCellUnsynced, a_delta);
        NameplateSync::Update(s_peers, *a_player, a_delta);
        if (const auto* camera = RE::Main::WorldRootCamera())
        {
            RemoteLights::Update(camera->world.translate, !s_peers.empty());
        }
    }

    void OnPausedFrame()
    {
        PROFILE_FUNCTION();
        EnemyPublisher::SyncPaused();
        CompanionPublisher::SyncPaused();
        EnemyMirror::SyncPaused();
        CompanionMirror::SyncPaused();
    }

    void QueueLocalFurnitureActivation(RE::FormID a_furnitureRefID, bool a_deferred)
    {
        const std::scoped_lock lock{ s_localFurnitureActivationsLock };
        s_localFurnitureActivations.push_back({ .furnitureRefID = a_furnitureRefID, .deferred = a_deferred });
    }

    void QueueLocalActorActivation(RE::FormID a_actorID)
    {
        s_localActorActivation.store(a_actorID, std::memory_order_release);
    }

    void OnGameSave()
    {
        if (!GameThread::Require("ExcludeRemoteActorsFromSave"))
        {
            // Touching peers here would race the main loop; the save keeps actors.
            return;
        }

        std::size_t excluded = 0;
        for (auto& [playerID, peer] : s_peers)
        {
            if (peer.lifecycle.actor)
            {
                ActorLifecycle::SetExcludedFromSaves(peer, true);
                ++excluded;
            }
        }
        // Every peer is restored, so an actor spawned after this is unaffected.
        s_actorsExcludedFromSaves = true;
        EnemyMirror::OnGameSave();
        CompanionMirror::OnGameSave();
        logs::debug("Excluded {} remote player actors from game save", excluded);
    }
}
