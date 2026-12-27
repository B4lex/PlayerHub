#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <optional>

struct RemoteActor;

// Aims a dragon stand-in's breath at whom its enemy's dragon looks at. Skyrim's combat aims a dragon's
// balls, and its head a dragon's flames; a stand-in has no combat, and a head a few degrees off leaves
// a player standing in flames that never touch it.
namespace BreathAim
{
    inline constexpr std::size_t kTrampolineSize = CodeDetour::kCallDetourTrampolineSize;

    // As TESObjectREFR::data.angle: the heading clockwise from +Y, the pitch positive downwards.
    struct Angles
    {
        float heading{ 0.0F };
        float pitch{ 0.0F };
    };

    void InstallHooks();

    // Game thread, every pass. Null, or a target the head cannot turn to, leaves the breath to the mouth.
    void SetTarget(const RemoteActor& a_remote, RE::Actor& a_actor, const RE::TESObjectREFR* a_target);

    // Any thread: the angles at which the projectile of an actor's spell leaves a_origin, for a stand-in's
    // shout with a target; empty leaves them as they are.
    [[nodiscard]] std::optional<Angles> AimLaunch(
        const RE::Actor* a_shooter, const RE::MagicItem* a_spell, const RE::NiPoint3& a_origin);
}
