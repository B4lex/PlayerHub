#pragma once

#include "protocol/HitState.h"
#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <chrono>
#include <cstddef>

// A network hit on a local victim, applied through the native actor hit with a stand-in as the
// aggressor, so armor, block, perks, stagger, reactions, blood, and sounds are the engine's own:
// a party member's or a shared enemy's hit on the local player, and, in a party leader's world, a
// member's hit on one of its shared enemies. Its effects, and a spell hit's only, are damage
// spells the stand-in casts on the victim; a melee hit's or arrow's weapon enchantment and poison
// are cast natively beside them. A heal is a silent heal spell the stand-in casts on the player.
namespace HitApplication
{
    using Clock = std::chrono::steady_clock;

    // Three call detours, plus the victim XP calls' pointers (two sites on SE).
    inline constexpr std::size_t kTrampolineSize
        = 3 * CodeDetour::kCallDetourTrampolineSize + 2 * CodeDetour::kIndirectCallDetourTrampolineSize;

    void InstallHooks();

    // Game thread, every pass with a player: the block history.
    void Update(RE::PlayerCharacter& a_player);

    // Game thread. a_hitTime is the hit's estimated time on this client's clock, which picks the
    // player's block; a_level is the level the hit was measured by.
    void Apply(RE::PlayerCharacter& a_player, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit,
        Clock::time_point a_hitTime, std::uint16_t a_level);
    // Game thread: a hit on one of the actors the local player shares: a member's or its companion's on
    // one of the leader's enemies, or an enemy's on the local player's companion. a_actor's own block
    // decides; a_level is the enemy's published level, by which the hit was measured.
    void ApplyToActor(
        RE::Actor& a_actor, std::uint16_t a_level, RE::Actor& a_standIn, const Multiplayer::Hit& a_hit);

    // The actor hit's and hit processing's thread: whether this is the hit Apply runs.
    [[nodiscard]] bool IsNetworkHit(const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target);
    // Any thread: whether a_item is one of the damage or heal spells Apply casts.
    [[nodiscard]] bool IsHitSpell(const RE::MagicItem* a_item);
    // The thread adding a cast's targets: whether a_item is the weapon enchantment or poison
    // Apply is casting on the player.
    [[nodiscard]] bool IsCastItem(const RE::MagicItem* a_item);
}
