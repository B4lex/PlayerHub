#pragma once

#include "protocol/HitState.h"
#include "protocol/Session.h"
#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// The local player's hits on party members' stand-ins: let through to the native
// actor hit for the attacker's own feedback, measured, made harmless to the
// stand-in, and queued for DamageSync.
namespace HitCapture
{
    struct Target
    {
        std::uint32_t actorHandle{ 0 };
        Multiplayer::SessionID session{ 0 };
        // The member's Appearance.level, which picks the reference health.
        std::uint16_t level{ 1 };
    };

    // The weapon effects, two populate, and recoil call detours, plus the XP call's pointer.
    inline constexpr std::size_t kTrampolineSize
        = 4 * CodeDetour::kCallDetourTrampolineSize + CodeDetour::kIndirectCallDetourTrampolineSize;

    void InstallHooks();

    // Game thread: the stand-ins a hit may land on, empty while friendly fire is off.
    void SetTargets(std::vector<Target> a_targets);
    // Any thread: whether a_target is one of those stand-ins.
    [[nodiscard]] bool IsTarget(const RE::Actor& a_target);
    // Game thread: the hits captured since the last call, without sequences.
    void DrainHits(std::vector<Multiplayer::Hit>& a_hits);

    // The actor hit's thread. Begin returns true for a party hit, a melee hit or an
    // arrow, which runs natively until End.
    [[nodiscard]] bool Begin(
        const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target, const RE::Projectile* a_projectile);
    void End();
}
