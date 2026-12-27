#pragma once

#include "protocol/PlayerState.h"
#include "sync/SyncFrame.h"

#include <cstdint>
#include <deque>
#include <optional>

struct RemoteActor;

namespace RE
{
    class Actor;
}

namespace CombatSync
{
    struct PendingAnimationAction
    {
        Network::AnimationAction action;
        float age{ 0.0F };
        // Time since its anchor checkpoint played.
        float dueElapsed{ 0.0F };
        std::uint32_t dispatchAttempts{ 0 };
        float retryElapsed{ 0.0F };
    };

    struct PendingShot
    {
        Network::AnimationAction action;
        float age{ 0.0F };
    };

    struct RemoteState
    {
        std::deque<PendingAnimationAction> pendingAnimationActions;
        // A party member's shots, apart from its attacks: a shot waits only for its checkpoint.
        std::deque<PendingShot> pendingShots;
        float attackSpeedScale{ 1.0F };
        float attackCatchUpPeakScale{ 1.0F };
    };

    struct HandCast
    {
        bool casting{ false };
        bool released{ false };
        // The spell's delivery is Target Actor.
        bool targetsActor{ false };
    };

    // The cast of a hand that holds a spell, scroll, or staff.
    [[nodiscard]] HandCast ReadHandCast(RE::Actor& a_actor, bool a_leftHand);

    [[nodiscard]] std::optional<Network::Attack> CaptureLocalAttack(const LocalFrame& a_local);
    [[nodiscard]] bool CaptureLocalHandPresentation(const LocalFrame& a_local);
    [[nodiscard]] Multiplayer::HandPresentation SampleLocalHandPresentation();
    // Where the aimed spell of a casting hand or the shout would strike, from a_position.
    [[nodiscard]] std::optional<Multiplayer::Offset> SampleLocalAim(const LocalFrame& a_local,
        const Multiplayer::HandPresentation& a_hands, const Multiplayer::VoicePresentation& a_voice,
        const RE::NiPoint3& a_position);
    void QueueLocalAttacks(std::optional<Network::Attack> a_capturedAttack, bool a_graphEpochChanged);
    void QueueLocalShots(bool a_graphEpochChanged, float a_delta);
    void DiscardLocalCombat();
    void PublishLocalAttacks(const Network::PlayerTransform& a_checkpoint);

    void OnCheckpointPlayed(RemoteState& a_state, const CheckpointUpdate& a_update);
    void AcceptRemoteAction(
        RemoteState* a_state, const Network::PlayerTransform* a_checkpoint, Network::AnimationAction&& a_action);

    void AgeRemoteActions(const RemoteFrame& a_remote, RemoteState& a_state, float a_delta);
    void ClearRemoteActions(RemoteState& a_state);
    void ClearRemoteActions(RemoteState& a_state, RemoteActor& a_actor);
    [[nodiscard]] bool HasQueuedActions(const RemoteState& a_state);
    void SyncCombat(const RemoteFrame& a_remote, RemoteState& a_state, RemoteActor& a_actor, bool a_handsSettled);
    void SyncHandPresentation(const RemoteFrame& a_remote, RemoteActor& a_actor, bool a_handsSettled, float a_delta);
    void SyncShots(const RemoteFrame& a_remote, RemoteState& a_state, RemoteActor& a_actor, float a_delta);
}
