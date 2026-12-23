#pragma once

#include <RE/Skyrim.h>

#include <optional>

// Where one of the local game's own actors is, and its move to where a shared enemy shows.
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

    [[nodiscard]] bool IsInAttachedCell(const RE::Actor& a_actor);

    // Whether a_place names somewhere the actor may go.
    [[nodiscard]] bool IsReachable(const RE::Actor& a_actor, const Place& a_place);

    // Game thread: false when a_place is not reachable, or the actor is in furniture.
    bool Move(RE::Actor& a_actor, const Place& a_place);
}
