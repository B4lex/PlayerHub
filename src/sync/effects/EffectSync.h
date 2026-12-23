#pragma once

#include "protocol/EffectState.h"
#include "protocol/SharedActorState.h"
#include "protocol/PeerSlot.h"
#include "sync/SyncFrame.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <vector>

struct RemoteActor;

namespace EffectSync
{
    void SyncLocalEffects(const LocalFrame& a_local, float a_delta);

    // The actor's effects that show on it, at most one per effect, ordered by reference; a_skipped
    // counts those that cannot be sent.
    [[nodiscard]] std::vector<Multiplayer::ActiveEffect> CaptureEffects(RE::Actor& a_actor, std::uint32_t& a_skipped);

    struct ResolvedEffect
    {
        RE::EffectSetting* effect{ nullptr };
        float magnitude{ 0.0F };
        // Reapplications after the engine ended the effect while the source kept it.
        std::uint32_t reapplies{ 0 };
    };

    struct RemoteState
    {
        struct Held
        {
            Multiplayer::PlayerEffects effects;
            float elapsed{ 0.0F };
        };

        // The effects in force; newer ones wait in held for the peer's playout delay.
        std::optional<Multiplayer::PlayerEffects> latest;
        std::vector<Held> held;
        std::uint64_t resolvedRevision{ 0 };
        bool resolvedShowing{ false };
        bool resolved{ false };
        std::vector<ResolvedEffect> desired;
        // On the current actor, from EffectPresentation.
        std::vector<ResolvedEffect> applied;
        bool dirty{ true };
        float checkElapsed{ 0.0F };
    };

    void AcceptRemoteEffects(RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, Multiplayer::PlayerEffects&& a_effects);

    // Every pass, with or without an actor.
    void AgeRemoteEffects(RemoteState& a_remote, double a_holdSeconds, float a_delta);

    void OnActorSpawned(RemoteState& a_remote);

    void SyncEffects(RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, RemoteActor& a_remoteActor, float a_delta);

    // A shared actor's effects are in force at once, without a hold.
    void AcceptSharedActorEffects(
        RemoteState& a_remote, Multiplayer::SharedActorID a_id, const std::vector<Multiplayer::ActiveEffect>& a_effects);
    void SyncSharedActorEffects(
        RemoteState& a_remote, Multiplayer::SharedActorID a_id, RemoteActor& a_remoteActor, float a_delta);
}
