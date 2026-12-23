#pragma once

#include "sync/sharedactors/SharedActorPublisher.h"

#include <span>

// The local player's companions fight the party leader's enemies' stand-ins. In vanilla the player's own
// combat brings them in, but the player never enters combat with a stand-in.
namespace CompanionCombat
{
    // Game thread.
    void Update(std::span<const SharedActorPublisher::Tracked> a_companions, float a_delta);
}
