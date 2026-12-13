#pragma once

#include <RE/Skyrim.h>

namespace EnvironmentSync
{
    // Game thread: every pass right after PartySync::Sync, without a player too.
    void Sync(RE::PlayerCharacter* a_player, float a_delta);
}
