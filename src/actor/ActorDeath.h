#pragma once

#include <RE/Skyrim.h>

struct RemoteActor;

namespace ActorDeath
{
    // Game thread, each pass before Kill: takes a living actor out of its furniture, and is true once
    // its bodies are back in the world and it may die.
    [[nodiscard]] bool PrepareKill(RemoteActor& a_remote);

    bool Kill(RemoteActor& a_remote);

    // Game thread: kills one of the local game's own actors where it stands, with the death event a
    // scripted kill sends; true when Skyrim killed it. Its graph must be active, which it is not
    // while the actor is held. a_ragdollInstant skips its death animation.
    bool KillLocal(RE::Actor& a_actor, RE::Actor* a_killer, bool a_ragdollInstant = false);

    // Game thread: the actor's active behavior graph takes events.
    [[nodiscard]] bool IsGraphActive(RE::Actor& a_actor);
}
