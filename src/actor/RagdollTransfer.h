#pragma once

#include <RE/Skyrim.h>

#include <cstddef>

// Carries one actor's ragdoll bodies over to another actor of the same skeleton, so a corpse
// continues from where and how the other's body was.
namespace RagdollTransfer
{
    struct Match
    {
        std::size_t sourceBodies{ 0 };
        std::size_t targetBodies{ 0 };
        std::size_t matched{ 0 };
        bool scaleMatches{ false };
        // The fastest linear velocity Transfer wrote, in game units per second.
        float maximumSpeed{ 0.0F };

        // Every ragdoll body of each actor pairs with one of the other's.
        [[nodiscard]] bool Complete() const
        {
            return scaleMatches && matched > 0 && matched == sourceBodies && matched == targetBodies;
        }
    };

    // Game thread: pairs the two actors' ragdoll bodies by the bone node each one moves.
    [[nodiscard]] Match MatchBodies(RE::Actor& a_source, RE::Actor& a_target);

    // Game thread: every body of the actor's ragdoll is simulated, none keyframed by its graph.
    [[nodiscard]] bool IsSimulated(RE::Actor& a_actor);

    // Game thread: each paired body of a_target takes the position, rotation, and velocities of
    // a_source's; writes nothing unless the match is complete.
    Match Transfer(RE::Actor& a_source, RE::Actor& a_target);
}
