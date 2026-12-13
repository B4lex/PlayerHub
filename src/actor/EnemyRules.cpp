#include "actor/EnemyRules.h"
#include "actor/ActorRegistry.h"

#include <memory>

namespace EnemyRules
{
    bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        if (std::addressof(a_actor) == std::addressof(a_player) || ActorRegistry::IsRegistered(&a_actor)
            || a_actor.IsPlayerTeammate() || a_actor.IsCommandedActor())
        {
            return false;
        }
        // Prey: the game counts it as hostile, but in vanilla every deer, elk, fox, hare, goat,
        // chicken, and cow base is Cowardly, and no fighting creature is.
        if (a_actor.AsActorValueOwner()->GetBaseActorValue(RE::ActorValue::kConfidence) <= 0.0F)
        {
            return false;
        }
        if (a_actor.IsHostileToActor(&a_player))
        {
            return true;
        }
        const auto target = a_actor.GetActorRuntimeData().currentCombatTarget.get();
        return target && target.get() == &a_player;
    }
}
