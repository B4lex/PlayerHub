#pragma once

#include "actor/LocalPlacement.h"

#include <RE/Skyrim.h>

struct RemoteActor;

namespace ActorDeath
{
    bool Kill(RemoteActor& a_remote);

    // Game thread: kills one of the local game's own actors, moved first to a_place, with the death
    // event a scripted kill sends. a_moved tells whether it was moved.
    bool KillLocal(RE::Actor& a_actor, const LocalPlacement::Place& a_place, RE::Actor* a_killer, bool& a_moved);
}
