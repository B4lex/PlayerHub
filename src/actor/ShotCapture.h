#pragma once

#include "protocol/Shot.h"

#include <cstddef>
#include <vector>

// The arrows and bolts fired from bows and crossbows in this world: the local player's are kept here,
// its shared actors' go to SharedActorGraphCapture.
namespace ShotCapture
{
    inline constexpr std::size_t kTrampolineSize = 14;

    void InstallHooks();

    // Game thread, once per pass: moves the player's shots whose final aim is known to the end of
    // a_shots, oldest first.
    void TakePlayerShots(std::vector<Multiplayer::Shot>& a_shots, float a_delta);
    void DiscardPlayerShots();
}
