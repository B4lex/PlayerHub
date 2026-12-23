#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

// The local player's protection from death while in a party: a kill becomes a held ragdoll and a
// get-up instead.
namespace PlayerDown
{
    // The entry detour on the essential flag update; the 1.5.97 prologue is the longer one.
    inline constexpr std::size_t kTrampolineSize = CodeDetour::EntryDetourTrampolineSize(6);

    void InstallHooks();

    // Game thread, every pass with a player, before party hits are applied. a_seconds is the
    // clamped frame time, 0 for a pass that does not advance the game.
    void Update(RE::PlayerCharacter& a_player, bool a_inParty, float a_seconds);

    // kPreLoadGame and kNewGame: the loaded game starts unprotected.
    void ForgetProtection();

    // Down in the party ragdoll, getting up from it, or brought to 0 health with the kill still to
    // come.
    [[nodiscard]] bool IsDown(const RE::PlayerCharacter& a_player);
}
