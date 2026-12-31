#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <optional>

struct RemoteActor;

// Aims the projectiles of a stand-in's spells and shouts where their source's go. Skyrim aims the
// player's by the camera, an enemy's by its combat, and a dragon's flames by its head. A stand-in has
// neither camera nor combat, and its graph's aim eases after its source's; a few degrees off, a bolt
// passes over a target, and a player stands in flames that never touch it.
namespace ProjectileAim
{
    inline constexpr std::size_t kTrampolineSize = 2 * CodeDetour::kCallDetourTrampolineSize;

    // As TESObjectREFR::data.angle: the heading clockwise from +Y, the pitch positive downwards.
    struct Angles
    {
        float heading{ 0.0F };
        float pitch{ 0.0F };
    };

    [[nodiscard]] Angles AnglesOf(const RE::NiPoint3& a_direction);
    [[nodiscard]] RE::NiPoint3 DirectionOf(const Angles& a_angles);

    // Of a remote player's stand-in.
    struct State
    {
        std::optional<RE::NiPoint3> point;
        // Since the source last sent it.
        float heldSeconds{ 0.0F };
    };

    void InstallHooks();

    // Game thread, every pass. Where the source's aimed spell or shout would strike, for every aimed
    // spell of its stand-in; empty while the source casts and shouts nothing.
    void SetPoint(RemoteActor& a_remote, const std::optional<RE::NiPoint3>& a_point, float a_delta);

    // Game thread, every pass, for a dragon's stand-in, whose breath goes at whom its enemy's dragon
    // looks at. Null, or a target the head cannot turn to, leaves the breath to the mouth.
    void SetBreathTarget(const RemoteActor& a_remote, RE::Actor& a_actor, const RE::TESObjectREFR* a_target);

    // Any thread: the angles at which the projectile of an actor's spell leaves a_origin, for a stand-in
    // with a target; empty leaves them as they are.
    [[nodiscard]] std::optional<Angles> AimLaunch(
        const RE::Actor* a_shooter, const RE::MagicItem* a_spell, const RE::NiPoint3& a_origin);
}
