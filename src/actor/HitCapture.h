#pragma once

#include "protocol/HitState.h"
#include "protocol/Session.h"
#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// The local player's hits on party members' stand-ins: melee hits and arrows let
// through to the native actor hit for the attacker's own feedback, spell, staff,
// and shout effects measured at the magic firewall, each made harmless to the
// stand-in, and heals measured as they land; all queued for DamageSync.
namespace HitCapture
{
    struct Target
    {
        std::uint32_t actorHandle{ 0 };
        Multiplayer::SessionID session{ 0 };
        // The member's Appearance.level, which picks the reference health.
        std::uint16_t level{ 1 };
        // Whether harm lands: friendly fire is on. A heal lands on every target.
        bool damage{ false };
    };

    // The weapon effects, two populate, and recoil call detours, plus the XP call's pointer.
    inline constexpr std::size_t kTrampolineSize
        = 4 * CodeDetour::kCallDetourTrampolineSize + CodeDetour::kIndirectCallDetourTrampolineSize;

    void InstallHooks();

    // Game thread: the party members' stand-ins, which a heal may land on, and a hit while
    // friendly fire is on.
    void SetTargets(std::vector<Target> a_targets);
    // Any thread: whether a hit may land on a_target, one of those stand-ins while friendly fire is on.
    [[nodiscard]] bool IsTarget(const RE::Actor& a_target);
    // Any thread: the member session of one of those stand-ins, or 0.
    [[nodiscard]] Multiplayer::SessionID FindSession(const RE::Actor& a_standIn);
    // Any thread: the stand-in of a member session, or an empty handle.
    [[nodiscard]] RE::ObjectRefHandle FindStandIn(Multiplayer::SessionID a_session);
    // Game thread, every pass: advances the clock that times concentration and cloak contact.
    void Advance(float a_seconds);
    // Game thread: the hits captured since the last call and the spell hits due, without sequences.
    void DrainHits(std::vector<Multiplayer::Hit>& a_hits);

    // The magic firewall's thread, for an effect it keeps off a remote actor: a hostile health
    // effect of the local player's spell, staff, or shout on one of the stand-ins, added to the
    // target's open spell hit.
    void CaptureSpellEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data);
    // The magic firewall's thread, for an effect it lets onto an actor: a heal effect of the local
    // player's spell, staff, or shout on one of the stand-ins, added to the target's open heal.
    void CaptureHealEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data);
    // Hit processing's thread: the HitData of the local player's spell projectile or explosion on
    // one of the stand-ins, made harmless to it.
    void NeutralizeSpellHit(RE::Actor& a_target, RE::HitData& a_hitData);

    // The actor hit's thread. Begin returns true for a party hit, a melee hit or an
    // arrow, which runs natively until End.
    [[nodiscard]] bool Begin(
        const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target, const RE::Projectile* a_projectile);
    void End();
}
