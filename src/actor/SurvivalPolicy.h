#pragma once

#include "actor/ActorHealth.h"

#include <RE/Skyrim.h>

namespace SurvivalPolicy
{
    void InstallHooks();
    void RegisterEventSinks();

    // a_health: the health the actor keeps (RemoteActor::health).
    void ApplyRemoteReplicaPolicy(RE::Actor& a_actor, const ActorHealth::Target& a_health);

    void AssertDoNothingPackage(RE::Actor& a_actor);
    void SanitizeRemoteCombatState(RE::Actor& a_actor, bool a_mayResetPackage);
}
