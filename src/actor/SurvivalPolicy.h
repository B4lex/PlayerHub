#pragma once

#include "actor/ActorHealth.h"
#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>

struct RemoteActor;

namespace SurvivalPolicy
{
    // The DoDamage health write's call detour.
    inline constexpr std::size_t kTrampolineSize = CodeDetour::kCallDetourTrampolineSize;

    void InstallHooks();
    void RegisterEventSinks();

    // a_health: the health the actor keeps (RemoteActor::health).
    void ApplyRemoteReplicaPolicy(RE::Actor& a_actor, const ActorHealth::Target& a_health);

    void AssertDoNothingPackage(RE::Actor& a_actor);
    void SanitizeRemoteCombatState(RE::Actor& a_actor, bool a_mayResetPackage);

    // Game thread. Ends the script effects of an actor's abilities before it dies, whose OnDying may
    // place an explosion without an owner, as FlameAtronachEffectScript does: it would harm the local
    // player.
    void DispelScriptedAbilities(const RemoteActor& a_remote);
}
