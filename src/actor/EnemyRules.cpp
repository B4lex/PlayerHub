#include "actor/EnemyRules.h"
#include "actor/ActorRegistry.h"

#include <memory>

namespace EnemyRules
{
    namespace
    {
        // Such as a follower's raised mage's summon; only stops a loop of commanders.
        constexpr int kMaximumCommandDepth = 4;

        bool IsFightingPlayer(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            if (a_actor.IsHostileToActor(&a_player))
            {
                return true;
            }
            const auto target = a_actor.GetActorRuntimeData().currentCombatTarget.get();
            return target && target.get() == &a_player;
        }
    }

    RE::NiPointer<RE::Actor> GetCommander(const RE::Actor& a_actor)
    {
        return a_actor.IsCommandedActor() ? a_actor.GetCommandingActor() : RE::NiPointer<RE::Actor>{};
    }

    bool MayShare(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        if (std::addressof(a_actor) == std::addressof(a_player) || ActorRegistry::IsRegistered(&a_actor)
            || IsPlayerSide(&a_actor))
        {
            return false;
        }
        if (a_actor.IsCommandedActor())
        {
            // Without its commander, whose side it is on is unknown.
            return GetCommander(a_actor) != nullptr;
        }
        // A summon's death ends its command (ID 38800), so a dead one no longer names its side; the
        // summoned mark, which only the conjure effect sets (ID 38796), stays.
        if (a_actor.IsDead() && a_actor.IsSummoned())
        {
            return false;
        }
        // Prey: the game counts it as hostile, but in vanilla every deer, elk, fox, hare, goat,
        // chicken, and cow base is Cowardly, and no fighting creature is.
        return a_actor.AsActorValueOwner()->GetBaseActorValue(RE::ActorValue::kConfidence) > 0.0F;
    }

    bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        if (IsFightingPlayer(a_actor, a_player))
        {
            return true;
        }
        // The hostility decision (ID 37534) finds a commanded actor hostile only to one already in
        // combat with it or its commander, so an enemy's summon that has met nobody yet, or fights only
        // a member's stand-in, is judged by its commander.
        auto commander = GetCommander(a_actor);
        for (int depth = 1; commander && depth < kMaximumCommandDepth; ++depth)
        {
            if (IsFightingPlayer(*commander, a_player))
            {
                return true;
            }
            commander = GetCommander(*commander);
        }
        return false;
    }

    bool IsDormantEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
    {
        // Ambush scripts such as masterAmbushScript keep aggression 0 until a hit, combat, or an
        // activation, typically from a trigger box the actor has as activate parent, wakes them to
        // aggression 2. At 2 the hostility decision (ID 37534) counts a Neutral reaction, which
        // draugr have toward the player through their factions' missing relation.
        if (a_actor.AsActorValueOwner()->GetActorValue(RE::ActorValue::kAggression) >= 1.0F)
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
        const auto* actor = a_reference ? a_reference->As<RE::Actor>() : nullptr;
        // Keeps the actor the loop looks at.
        RE::NiPointer<RE::Actor> commander;
        for (int depth = 0; actor && depth < kMaximumCommandDepth; ++depth)
        {
            if (actor->IsPlayerRef())
            {
                return true;
            }
            if (ActorRegistry::IsRegistered(actor))
            {
                return false;
            }
            if (actor->IsPlayerTeammate())
            {
                return true;
            }
            commander = GetCommander(*actor);
            actor = commander.get();
        }
        return false;
    }
}
