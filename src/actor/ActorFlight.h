#pragma once

#include "protocol/FlyState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <limits>

struct RemoteActor;

// Drives the own flight graph of a remote flying mount or a dragon's stand-in from its source's fly
// state.
namespace ActorFlight
{
    struct Flight
    {
        Multiplayer::FlyState requested{ Multiplayer::FlyState::kNone };
        bool started{ false };
        float requestedElapsed{ 0.0F };
        float reconcileElapsed{ 0.0F };
        // Seconds between graph checks, longer after a rejected correction.
        float reconcileInterval{ 0.25F };
        // A transition event the graph rejected, sent again until it takes it.
        const char* pendingEvent{ nullptr };
        float flapThreshold{ 0.0F };
        float featherThreshold{ 0.0F };
        bool hasWingThresholds{ false };
        float previousTargetPitch{ 0.0F };
        bool hasPreviousTargetPitch{ false };
        float pitchRate{ 0.0F };
        bool moving{ false };
        std::uint32_t rejectedEvents{ 0 };
        std::uint32_t corrections{ 0 };
        // The source's own flight events are replayed to the graph (SharedActorCopy), so a state change
        // sends none, except the first, which finds the graph on the ground.
        bool replaysEvents{ false };
        // Since the graph took a flight event of the source's, or one sent in its place.
        float sourceEventElapsed{ std::numeric_limits<float>::infinity() };
        // The graph reads its flight channels.
        bool driven{ false };
        float diagnosticElapsed{ 0.0F };
    };

    // What a remote flying actor shows, but a mount, which its rider's checkpoint gives.
    struct Request
    {
        Flight& flight;
        Multiplayer::FlyState state{ Multiplayer::FlyState::kNone };
        Multiplayer::WingState wing{ Multiplayer::WingState::kNone };
    };

    [[nodiscard]] bool IsFlyingRace(const RE::TESRace* a_race);
    [[nodiscard]] bool IsFlyingRace(const RE::Actor& a_actor);
    [[nodiscard]] Multiplayer::FlyState ReadFlyState(const RE::Actor& a_actor);
    // A local flying actor's wing stroke while it cruises.
    [[nodiscard]] Multiplayer::WingState ReadWingState(RE::Actor& a_actor, Multiplayer::FlyState a_state);

    // Its graph reads its gait again, as once a stand-in lands or dies.
    void Release(const RemoteActor& a_remote, Flight& a_flight);

    // a_speed is the source's speed along its flight.
    void Apply(RE::Actor& a_actor, const RemoteActor& a_remote, Flight& a_flight, Multiplayer::FlyState a_state,
        Multiplayer::WingState a_wing, float a_speed, float a_deltaTime);
}
