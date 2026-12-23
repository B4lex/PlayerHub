#pragma once

#include "runtime/CodeDetour.h"

#include <cstddef>

// The leader's enemies count for several times their own health, by cutting the damage they take
// where it lands. Their health values stay the engine's, so nothing of it reaches a save.
namespace EnemyHealthScale
{
    // The damage entry detour and the four lethal prediction call detours.
    inline constexpr std::size_t kTrampolineSize
        = CodeDetour::EntryDetourTrampolineSize(10) + 4 * CodeDetour::kCallDetourTrampolineSize;

    void InstallHooks();

    // Any thread: how many times its own health an enemy of the local player counts for; 1 leaves
    // damage as it is.
    void SetFactor(float a_factor);
}
