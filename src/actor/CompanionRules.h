#pragma once

#include <RE/Skyrim.h>

namespace CompanionRules
{
    // Any thread: a follower of the local player, or a creature it or a follower summoned. Not the
    // dead a player raised, nor what those summon, nor a summoned mount, which mount sync shows.
    [[nodiscard]] bool IsCompanion(const RE::Actor& a_actor);
}
