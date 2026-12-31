#pragma once

#include "protocol/SharedActorState.h"

#include <RE/Skyrim.h>

#include <string_view>

// What a shared actor's stand-in is spawned from when this game may lack the actor's own base.
namespace SharedActorBase
{
    struct Choice
    {
        RE::TESNPC* base{ nullptr };
        // A storm atronach for an actor whose race this game lacks too: its graph is not its
        // source's, so it takes GetSubstituteEvent's events.
        bool substitute{ false };
    };

    // Game thread. a_copyBase, the member's own copy's or null, comes first, then the owner's
    // base, a base of its race, and last a vanilla dragon for a flying actor or the substitute.
    [[nodiscard]] Choice Choose(const Multiplayer::SharedActorInfo& a_info, RE::TESNPC* a_copyBase);

    // The substitute's own event for one of its source's strikes, staggers, or recoils; empty for
    // any other.
    [[nodiscard]] std::string_view GetSubstituteEvent(std::string_view a_event);
}
