#pragma once

#include "protocol/HitState.h"
#include "protocol/Session.h"
#include "protocol/SharedActorState.h"
#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// Hits on stand-ins, queued for DamageSync: the local player's on party members' stand-ins and,
// in a member's world, its and its companions' on the leader's shared enemies' stand-ins; and, in the
// leader's world, its shared enemies' hits on the stand-ins of party members and their companions. Melee hits and arrows are let through to the
// native actor hit for the attacker's own feedback, spell, staff, and shout effects are measured
// at the magic firewall, each made harmless to the stand-in, and heals are measured as they land.
namespace HitCapture
{
    struct Target
    {
        std::uint32_t actorHandle{ 0 };
        // The member of a party member's or its companion's stand-in; 0 on a shared enemy's.
        Multiplayer::SessionID session{ 0 };
        // The member's Appearance.level or the shared actor's SharedActorInfo.level, which picks the
        // reference health.
        std::uint16_t level{ 1 };
        // Whether the local player's harm lands: friendly fire is on, or the target is an enemy. A
        // heal lands on every party member's stand-in. A shared enemy's harm lands whatever it says,
        // and nothing of the local player's lands on another member's companion.
        bool damage{ false };
        // A shared enemy's stand-in in a member's world.
        Multiplayer::SharedActorID enemy{ 0 };
        // The stand-in of session's companion.
        Multiplayer::SharedActorID companion{ 0 };
        // A shared enemy's stand-in the member's companions fight: its enemy is in combat, or the
        // member's side has just hit it.
        bool engaged{ false };
    };

    // An actor of the local game whose hits on stand-ins are captured beside the local player's: one of
    // the leader's shared enemies, on members' and their companions' stand-ins, or a companion of the
    // local player, on the leader's enemies' stand-ins. Exactly one ID is set.
    struct Attacker
    {
        std::uint32_t actorHandle{ 0 };
        Multiplayer::SharedActorID enemy{ 0 };
        Multiplayer::SharedActorID companion{ 0 };
        // Its SharedActorInfo.level, which picks the reference health of an enemy's hits.
        std::uint16_t level{ 1 };
    };

    // The weapon effects, two populate, incoming damage, and recoil call detours, plus the XP call's pointer.
    inline constexpr std::size_t kTrampolineSize
        = 5 * CodeDetour::kCallDetourTrampolineSize + CodeDetour::kIndirectCallDetourTrampolineSize;

    void InstallHooks();

    // Game thread: the party members' stand-ins, which a heal may land on, and a hit while
    // friendly fire is on, and the stand-ins of shared enemies and of other members' companions.
    void SetTargets(std::vector<Target> a_targets);
    // Game thread: the local player's shared enemies or companions; empty when it shares none.
    void SetAttackers(Multiplayer::RosterKind a_kind, std::vector<Attacker> a_attackers);
    // Any thread: whether a_actor is one of either.
    [[nodiscard]] bool IsAttacker(const RE::Actor& a_actor);
    // Any thread: whether it is one of the shared enemies, or one of the companions.
    [[nodiscard]] bool IsSharedEnemy(const RE::Actor& a_actor);
    [[nodiscard]] bool IsOwnCompanion(const RE::Actor& a_actor);
    // Any thread: whether a hit of a_attacker, one of either, may land on a_standIn.
    [[nodiscard]] bool MayLand(const RE::Actor* a_attacker, const RE::Actor* a_standIn);
    // Any thread: whether a_enemy is one of the shared enemies and a_standIn a party member's or its
    // companion's stand-in, which fight each other.
    [[nodiscard]] bool IsEnemyEngagement(const RE::Actor* a_enemy, const RE::Actor* a_standIn);
    // Any thread: whether a_companion is one of the companions and a_standIn an engaged shared enemy's
    // stand-in.
    [[nodiscard]] bool IsCompanionEngagement(const RE::Actor* a_companion, const RE::Actor* a_standIn);
    // Any thread: whether a hit may land on a_target, one of those stand-ins while friendly fire is on.
    [[nodiscard]] bool IsTarget(const RE::Actor& a_target);
    // Any thread: the member session of a party member's own stand-in, or 0.
    [[nodiscard]] Multiplayer::SessionID FindSession(const RE::Actor& a_standIn);
    // Any thread: the member or companion a stand-in shows, or an empty one.
    [[nodiscard]] Multiplayer::PartyActor FindPartyActor(const RE::Actor& a_standIn);
    // Any thread: the stand-in of a member session, or an empty handle.
    [[nodiscard]] RE::ObjectRefHandle FindStandIn(Multiplayer::SessionID a_session);
    // Game thread, every pass: advances the clock that times concentration and cloak contact.
    void Advance(float a_seconds);
    // Game thread: the hits captured since the last call and the spell hits due, without sequences.
    void DrainHits(std::vector<Multiplayer::Hit>& a_hits);

    // The magic firewall's thread, for an effect it keeps off a remote actor: a hostile health
    // effect of the local player's or its companion's spell, staff, or shout, or of a shared enemy's
    // spell or staff, on a stand-in it may land on, added to the target's open spell hit.
    void CaptureSpellEffect(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data);
    // The magic firewall's thread: whether an effect comes from the local player on one of the
    // stand-ins while its harm lands there, or from another attacker on one it may land on.
    // Unlike the captures above, it also holds for a weapon's enchantment and poison and for a
    // shared enemy's shout.
    [[nodiscard]] bool IsCapturedHarm(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data);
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
