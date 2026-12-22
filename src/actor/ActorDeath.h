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

    // Game thread: a local actor that no hit may kill, essential or protected by its base or a quest
    // alias as of now.
    [[nodiscard]] bool IsKeptAlive(RE::Actor& a_actor);
    // Down in the engine's essential bleedout.
    [[nodiscard]] bool IsDown(const RE::Actor& a_actor);
    // Game thread: puts a living local actor that is kept alive into the essential bleedout, as a
    // lethal hit does, with the event its and its quest aliases' OnEnterBleedout scripts wait for;
    // true when it is down. Its health must be 0.
    bool BringDownLocal(RE::Actor& a_actor);

    // Game thread: the actor's active behavior graph takes events.
    [[nodiscard]] bool IsGraphActive(RE::Actor& a_actor);
}
