#include "actor/CompanionRules.h"
#include "actor/ActorRegistry.h"

#include <memory>

namespace CompanionRules
{
    namespace
    {
        // Such as a follower's summon that summons; only stops a loop of commanders.
        constexpr int kMaximumCommandDepth = 4;
    }

    bool IsCompanion(const RE::Actor& a_actor)
    {
        if (a_actor.IsPlayerRef() || ActorRegistry::IsRegistered(&a_actor) || a_actor.IsAMount())
        {
            return false;
        }
        const auto* actor = std::addressof(a_actor);
        // Keeps the actor the loop looks at.
        RE::NiPointer<RE::Actor> commander;
        for (int depth = 0; depth < kMaximumCommandDepth; ++depth)
        {
            if (!actor->IsCommandedActor())
            {
                return actor->IsPlayerRef() || actor->IsPlayerTeammate();
            }
            // Only the conjure effect sets the mark (ID 38796): a raised corpse gets a commander alone.
            if (!actor->IsSummoned())
            {
                return false;
            }
            commander = actor->GetCommandingActor();
            if (!commander)
            {
                return false;
            }
            actor = commander.get();
        }
        return false;
    }
}
