#pragma once

#include <RE/Skyrim.h>

#include <cstdint>

namespace GameplayPolicy
{
    // What a remote actor's effect or hit comes from, which picks the [Gameplay]
    // setting that governs it and whether it may reach the local world.
    enum class Source : std::uint8_t
    {
        kSpell,
        // A spell that restores health and does no harm (IsHeal).
        kHeal,
        kShout,
        kAttack,
    };

    // Main loop only. The queries below are safe from any thread.
    void Update();

    // Whether a remote player's spells, or shouts and powers, cast natively. A party member's and
    // its companions' always do, and so do a shared enemy's stand-in's shouts; the [Gameplay]
    // settings choose for everyone else.
    [[nodiscard]] bool ShowsSpellEffects(bool a_partyMember);
    [[nodiscard]] bool ShowsSpellEffects(const RE::Actor* a_actor);
    [[nodiscard]] bool ShowsShoutEffects(const RE::Actor* a_actor);

    // Whether what the party does counts for this world's quests ([Gameplay] QuestingMode).
    [[nodiscard]] bool IsQuestingMode();
    // The killer the local world counts a kill for: in questing mode, the local player in place
    // of a remote player's stand-in.
    [[nodiscard]] RE::Actor* GetCountedKiller(RE::Actor* a_killer);

    // An effect that restores health: a beneficial value modifier on health.
    [[nodiscard]] bool IsHealEffect(const RE::EffectSetting& a_effect);
    // A spell, staff, or scroll with a heal effect and no hostile or detrimental one.
    [[nodiscard]] bool IsHeal(const RE::MagicItem* a_item);

    // A shout's word spell, not a power. A shared enemy's harms each member and its companions in the
    // member's own world, where its stand-in shouts natively, so no hit from the leader's carries it. Stand-ins
    // cast no powers of an enemy, whose harm stays in its hits.
    [[nodiscard]] bool IsShoutSpell(const RE::MagicItem* a_item);

    [[nodiscard]] Source Classify(const RE::MagicItem* a_item);
    [[nodiscard]] Source Classify(const RE::Projectile& a_projectile);
    [[nodiscard]] Source Classify(RE::Explosion& a_explosion);
    // Any thread: what the projectile that left an explosion was, which the explosion itself does not
    // keep. Classify then returns it for the explosion.
    void RememberSource(RE::Explosion& a_explosion, Source a_source);
    // A reference acting for a remote actor: the actor itself, or its projectile,
    // explosion, or hazard.
    [[nodiscard]] Source Classify(RE::TESObjectREFR& a_source);

    // Whether a remote actor's source may act on the local world, the player included:
    // a party member's spell or shout while friendly fire is on, and its heal always, and a
    // shared enemy's stand-in's shout.
    [[nodiscard]] bool MayAffectWorld(Source a_source, const RE::Actor* a_actor);
    // Whether a remote actor's spells and melee hits damage destructible objects: a party
    // member's always, whatever friendly fire says.
    [[nodiscard]] bool MayDamageObjects(const RE::Actor* a_actor);
    // Whether a source that may act on the local world may act on this target: a shared
    // enemy's stand-in no actor but the local player and its companions, a heal only the local player and remote
    // actors, anything else all but a local actor that is not hostile to the player.
    [[nodiscard]] bool MayReach(Source a_source, const RE::Actor* a_caster, RE::TESObjectREFR* a_target);
    // Whether a native spell fire of a remote actor shows what the spell does.
    [[nodiscard]] bool ShowsNativeFire(const RE::MagicItem* a_spell, const RE::Actor* a_actor);
}
