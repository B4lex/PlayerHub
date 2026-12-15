#pragma once

#include <RE/Skyrim.h>

#include <optional>

struct RemoteActor;

namespace ActorDeath
{
    bool Kill(RemoteActor& a_remote);

    // Where a local actor dies: where another actor stands, moved into its cell, or else a
    // position, taken only when it lies in the local actor's own cell.
    struct DeathPlace
    {
        RE::Actor* placeOf{ nullptr };
        std::optional<RE::NiPoint3> position;
        float heading{ 0.0F };
    };

    // Game thread: kills one of the local game's own actors, moved first to a_place, with the death
    // event a scripted kill sends. a_moved tells whether it was moved.
    bool KillLocal(RE::Actor& a_actor, const DeathPlace& a_place, RE::Actor* a_killer, bool& a_moved);
}
