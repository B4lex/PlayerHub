#pragma once

#include "protocol/EnemyState.h"

#include <RE/Skyrim.h>

#include <string_view>

// What a leader's enemy's stand-in is spawned from when this game may lack the enemy's own base.
namespace EnemyBase
{
    struct Choice
    {
        RE::TESNPC* base{ nullptr };
        // A storm atronach for an enemy whose race this game lacks too: its graph is not its
        // enemy's, so it takes GetSubstituteEvent's events.
        bool substitute{ false };
    };

    // Game thread. a_copyBase, the member's own copy's or null, comes first, then the leader's
    // base, a base of its race, and last a vanilla dragon for a flying enemy or the substitute.
    [[nodiscard]] Choice Choose(const Multiplayer::EnemyInfo& a_info, RE::TESNPC* a_copyBase);

    // The substitute's own event for one of its enemy's strikes, staggers, or recoils; empty for
    // any other.
    [[nodiscard]] std::string_view GetSubstituteEvent(std::string_view a_event);
}
