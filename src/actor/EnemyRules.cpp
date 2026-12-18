#include "actor/EnemyRules.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorRegistry.h"
#include "actor/SharedActorList.h"

#include <memory>

namespace EnemyRules
{
    bool MayShare(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        if (std::addressof(a_actor) == std::addressof(a_player) || ActorRegistry::IsRegistered(&a_actor)
            || a_actor.IsPlayerTeammate() || a_actor.IsCommandedActor())
        {
            return false;
        }
        // Prey: the game counts it as hostile, but in vanilla every deer, elk, fox, hare, goat,
        // chicken, and cow base is Cowardly, and no fighting creature is.
        return a_actor.AsActorValueOwner()->GetBaseActorValue(RE::ActorValue::kConfidence) > 0.0F;
    }

    bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        if (!MayShare(a_actor, a_player))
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

    bool IsListedEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        return SharedActorList::Contains(a_actor) && MayShare(a_actor, a_player)
            && !ActorFurniture::OccupiesLocalFurniture(a_actor);
    }

    bool IsDormantEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        // Ambush scripts such as masterAmbushScript keep aggression 0 until a hit, combat, or an
        // activation, typically from a trigger box the actor has as activate parent, wakes them to
        // aggression 2. At 2 the hostility decision (ID 37534) counts a Neutral reaction, which
        // draugr have toward the player through their factions' missing relation.
        if (!MayShare(a_actor, a_player)
            || a_actor.AsActorValueOwner()->GetActorValue(RE::ActorValue::kAggression) >= 1.0F)
        {
            return false;
        }
        const auto* activateRef = a_actor.extraList.GetByType<RE::ExtraActivateRef>();
        if (!activateRef || activateRef->parents.empty())
        {
            return false;
        }
        const auto reaction = a_actor.GetFactionReaction(&a_player);
        return reaction == RE::FIGHT_REACTION::kNeutral || reaction == RE::FIGHT_REACTION::kEnemy;
    }

    bool IsPlayerSide(const RE::TESObjectREFR* a_reference)
    {
        if (!a_reference)
        {
            return false;
        }
        if (a_reference->IsPlayerRef())
        {
            return true;
        }
        const auto* actor = a_reference->As<RE::Actor>();
        if (!actor || ActorRegistry::IsRegistered(actor))
        {
            return false;
        }
        if (actor->IsPlayerTeammate())
        {
            return true;
        }
        const auto commander = actor->GetCommandingActor().get();
        return commander && commander->IsPlayerRef();
    }
}
