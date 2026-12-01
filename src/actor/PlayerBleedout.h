#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

// The local player's protection from death while in a party: the reference
// essential flag turns every kill into the engine's essential bleedout.
namespace PlayerBleedout
{
    // The entry detour on the essential flag update; the 1.5.97 prologue is the longer one.
    inline constexpr std::size_t kTrampolineSize = CodeDetour::EntryDetourTrampolineSize(6);

    void InstallHooks();

    // Game thread, every pass with a player, before party hits are applied. a_seconds is the
    // clamped frame time, 0 for a pass that does not advance the game.
    void Update(RE::PlayerCharacter& a_player, bool a_inParty, float a_seconds);

    // kPreLoadGame and kNewGame: the loaded game starts unprotected.
    void ForgetProtection();

    // Down in bleedout, or brought to 0 health with the kill still queued.
    [[nodiscard]] bool IsDown(const RE::PlayerCharacter& a_player);
}
