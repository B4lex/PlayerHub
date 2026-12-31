#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <span>

// A party member's HUD shows the leader's enemies that are fighting as fighting the local player:
// the enemy health meter and the compass enemy markers.
namespace EnemyHUD
{
    // Two call detours and one entry detour whose prologue is 11 bytes on SE and 5 on AE.
    inline constexpr std::size_t kTrampolineSize
        = 2 * CodeDetour::kCallDetourTrampolineSize + CodeDetour::EntryDetourTrampolineSize(11);

    void InstallHooks();

    // Game thread: the stand-ins whose enemies fight in the leader's world; empty clears them.
    void SetFighting(std::span<const RE::ActorHandle> a_standIns);
}
