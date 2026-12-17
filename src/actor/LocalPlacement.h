#pragma once

#include <RE/Skyrim.h>

#include <optional>

// Moves one of the local game's own actors to where a shared enemy shows.
namespace LocalPlacement
{
    // Where another actor stands, moved into its cell, or else a position, taken only when it lies
    // in the local actor's own cell.
    struct Place
    {
        RE::Actor* placeOf{ nullptr };
        std::optional<RE::NiPoint3> position;
        float heading{ 0.0F };
    };

    // Game thread: false when a_place names nowhere the actor may go. A moved actor leaves its
    // furniture first.
    bool Move(RE::Actor& a_actor, const Place& a_place);
}
