#pragma once

#include <RE/Skyrim.h>

namespace EnemyRules
{
    // An actor a party leader shares, and a member holds out of play: hostile to the player or
    // fighting it, and not prey, a follower, a summon, or a remote actor.
    [[nodiscard]] bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player);
}
