#pragma once

#include <RE/Skyrim.h>

#include <cstddef>

namespace CombatIsolation
{
    // Trampoline bytes InstallHooks needs: seven entry detours, each a gateway of
    // the moved prologue plus two 14-byte absolute jumps, and a call detour's jump.
    // 1.7.104 has the longer prologues.
    inline constexpr std::size_t kTrampolineSize = 4 * (5 + 2 * 14) + (6 + 2 * 14) + 2 * (7 + 2 * 14) + 14;

    void InstallHooks();

    // Any thread.
    void SetInParty(bool a_inParty);

    // Game thread. Swings and projectiles pass through a ghost to what else they reach.
    void SetGhost(RE::Actor& a_actor, bool a_ghost);
}
