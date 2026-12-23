#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>

// The harmful effects of a captured hit on a stand-in: attached natively, so the attacker sees
// and hears them and an absorb effect feeds it, while every value they would change on the
// stand-in is cut.
namespace HarmPresentation
{
    inline constexpr std::size_t kTrampolineSize = CodeDetour::kIndirectCallDetourTrampolineSize;

    // After PartySpellHealth's hook, which makes the cuts.
    void InstallHooks();

    // Any thread, after data load: whether a harmful effect does nothing to its target but change
    // values the cut covers. Never true while the cut's hook is missing.
    [[nodiscard]] bool IsPresentable(const RE::EffectSetting& a_effect);
    // The magic firewall's thread, for an effect it would refuse.
    [[nodiscard]] bool MayPresent(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data);
    // ModifyActorValue's thread, before it changes a_actor's a_actorValue by a_value: true for a
    // harmful effect from someone else on a remote actor, whose change must be skipped.
    [[nodiscard]] bool CutChange(
        RE::ValueModifierEffect& a_effect, RE::Actor& a_actor, float a_value, RE::ActorValue a_actorValue);
    // The same thread, after a change that was not cut.
    void OnChangeApplied(RE::ValueModifierEffect& a_effect, const RE::Actor& a_actor, float a_value);

    // Withholds the skill XP the engine gives an effect's caster as it attaches to a party member's
    // stand-in; a shared enemy's gives it.
    class SkillGuard
    {
    public:
        explicit SkillGuard(RE::MagicTarget& a_target);
        ~SkillGuard();
        SkillGuard(const SkillGuard&) = delete;
        SkillGuard& operator=(const SkillGuard&) = delete;

    private:
        bool _previous;
    };
}
