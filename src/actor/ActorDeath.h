#pragma once

#include "actor/LocalPlacement.h"

#include <RE/Skyrim.h>

struct RemoteActor;

namespace ActorDeath
{
    bool Kill(RemoteActor& a_remote);

    struct LocalKill
    {
        bool killed{ false };
        bool moved{ false };
    };

    // Game thread: kills one of the local game's own actors, moved first to a_place, with the death
    // event a scripted kill sends. Its graph must be active, which it is not while the actor is held.
    LocalKill KillLocal(RE::Actor& a_actor, const LocalPlacement::Place& a_place, RE::Actor* a_killer);

    // Game thread: the actor's active behavior graph takes events.
    [[nodiscard]] bool IsGraphActive(RE::Actor& a_actor);
}
