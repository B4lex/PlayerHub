#pragma once

#include "actor/LocalPlacement.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <string_view>

// The local game's own actors taken out of play while a party member sees its leader's enemies:
// hidden, frozen, out of combat and collision, and restored as they were.
namespace HeldActors
{
    // Game thread. a_shown keeps the actor's 3D visible, frozen and isolated, until Conceal.
    void Hold(RE::Actor& a_actor, std::string_view a_reason, bool a_shown = false);
    [[nodiscard]] bool IsHeldHandle(RE::ActorHandle a_handle);
    // Held and still visible.
    [[nodiscard]] bool IsShownHandle(RE::ActorHandle a_handle);
    void Conceal(RE::Actor& a_actor, std::string_view a_reason);
    // Hides 3D that Skyrim loaded again and isolates a new character controller; releases an
    // actor whose cell detached and forgets one whose reference is gone.
    void Refresh();
    // Moves a held actor, which stays hidden and isolated; false when it is not held or was not
    // moved.
    bool Move(RE::Actor& a_actor, const LocalPlacement::Place& a_place);
    // Gives a held actor its AI back, so its graph takes events again for a kill and its furniture
    // exit, while it stays hidden and isolated; a_awake false freezes it again. False when it is
    // not held.
    bool SetAwake(RE::Actor& a_actor, bool a_awake, std::string_view a_reason);
    void Release(RE::Actor& a_actor, std::string_view a_reason);
    void ReleaseAll(std::string_view a_reason);
    [[nodiscard]] std::size_t Count();

    // The AI and activation flags are restored for the save writer and taken back once the save
    // is written.
    void PrepareForSave();
    void RestoreAfterSave();

    // Any thread.
    [[nodiscard]] bool IsHeld(const RE::Actor* a_actor);
}
