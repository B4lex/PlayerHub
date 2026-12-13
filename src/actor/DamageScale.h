#pragma once

#include <cstdint>

// The world's damage yardstick: a reference enemy's health at a level, read from
// records that overhauls edit, so a hit's share means the same in every modlist.
namespace DamageScale
{
    // Game thread, once after kDataLoaded.
    void Initialize();

    // Any thread after Initialize; at least 1.
    [[nodiscard]] float GetReferenceHealth(std::uint16_t a_level);
    // A shared enemy's hit unit at its level: a tenth of the reference health.
    [[nodiscard]] float GetBaseHit(std::uint16_t a_level);
}
