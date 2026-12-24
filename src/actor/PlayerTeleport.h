#pragma once

#include <RE/Skyrim.h>

// The local player's move to any place of its own game, loaded or not.
namespace PlayerTeleport
{
    struct Place
    {
        // One of the two.
        RE::TESObjectCELL* interior{ nullptr };
        RE::TESWorldSpace* worldspace{ nullptr };
        RE::NiPoint3 position;
        float heading{ 0.0F };
    };

    // Game thread: queues the move, which the engine makes before the next pass, behind a loading
    // screen unless the place is loaded.
    bool Move(RE::PlayerCharacter& a_player, const Place& a_place);

    // Game thread, at a_place with its cell loaded.
    [[nodiscard]] bool HasArrived(const RE::PlayerCharacter& a_player, const Place& a_place);

    // Game thread: moves the player from where it stands to free ground beside it, facing back.
    // False when there is none.
    bool StepAside(RE::PlayerCharacter& a_player);
}
