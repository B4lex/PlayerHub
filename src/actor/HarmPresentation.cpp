#include "actor/HarmPresentation.h"
#include "actor/ActorRegistry.h"
#include "actor/HitCapture.h"
#include "actor/PartySpellHealth.h"
#include "actor/SkillUse.h"
#include "forms/FormLookup.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace HarmPresentation
{
    namespace
    {
        using Multiplayer::FormReference;
        using Archetype = RE::EffectSetting::Archetype;

        // Value modifiers whose scripts change more than a value: Wabbajack's transforms or removes
        // its target (DA15WabbajackEffectSCRIPT), and the others leave an ash pile in the cell when
        // the target dies (magicAttachAshPileOnDeath, DLC2AttachAshPileOnDeath25).
        const std::array kRefusedEffects{
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x09B246 }, // DA15WabbajackFF
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x0F3F0C }, // PerkDisintegrateConcAimed
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x0F3F0D }, // PerkDisintegrateFFAimed
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x0F3F0F }, // PerkDisintegrateFFAimedArea
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x0F3F10 }, // PerkDisintegrateConcAimedArea100
            FormReference{ .plugin = "Skyrim.esm", .localFormID = 0x0D22FA }, // ShockDamageMassConcAimed
            FormReference{ .plugin = "Dragonborn.esm", .localFormID = 0x039FA5 }, // DLC2MKMiraakStaffSpellEffect
            FormReference{ .plugin = "Dragonborn.esm", .localFormID = 0x0265A4 }, // dlc2DBDragonBreathEffect
            FormReference{ .plugin = "Dragonborn.esm", .localFormID = 0x01FF2B }, // DLC2VoiceDisintegrateFFAimed
        };

        // AddTarget runs on any thread that casts.
        thread_local bool t_withholdsSkill = false;
        bool s_skillHookInstalled = false;

        // These archetypes act on their target through ValueModifierEffect::ModifyActorValue alone,
        // and an absorb effect pays its caster through a second call of it
        // (AbsorbEffect vfuncs 0x1B and 0x1D, IDs 34019 and 34020, SE 33246 and 33247).
        bool IsHarmfulValueModifier(const RE::EffectSetting& a_effect)
        {
            switch (a_effect.GetArchetype())
            {
                case Archetype::kValueModifier:
                case Archetype::kDualValueModifier:
                case Archetype::kPeakValueModifier:
                case Archetype::kAbsorb:
                    return a_effect.IsHostile() || a_effect.IsDetrimental();
                default:
                    return false;
            }
        }

        bool IsRefusedEffect(const RE::EffectSetting& a_effect)
        {
            static const auto formIDs = [] {
                std::array<RE::FormID, kRefusedEffects.size()> resolved{};
                std::ranges::transform(kRefusedEffects, resolved.begin(), FormLookup::ResolveFormID);
                return resolved;
            }();
            return std::ranges::contains(formIDs, a_effect.GetFormID());
        }

        // Actor::UseSkill (vfunc 0xF7) for the caster of a fire-and-forget effect that attached
        // (ID 34526 + 0x27F, SE 33742 + 0x25C). Two party members could otherwise level each other
        // without end.
        struct CasterSkillHook
        {
            static void Thunk(RE::Actor* a_actor, RE::ActorValue a_skill, float a_points, RE::TESForm* a_advance,
                std::uint32_t a_arg5)
            {
                if (t_withholdsSkill)
                {
                    return;
                }
                SkillUse::CallOriginal(a_actor, a_skill, a_points, a_advance, a_arg5);
            }
        };
    }

    void InstallHooks()
    {
        s_skillHookInstalled = CodeDetour::WriteIndirectCallDetour(REL::ID(RELOCATION_ID(33742, 34526)),
            REL::Relocate(0x25C, 0x27F), SkillUse::kCall, reinterpret_cast<std::uintptr_t>(&CasterSkillHook::Thunk),
            "party effect caster skill");
        logs::debug("Party harm presentation hooks: skill={} valueCut={}", s_skillHookInstalled,
            PartySpellHealth::IsInstalled());
    }

    bool IsPresentable(const RE::EffectSetting& a_effect)
    {
        return PartySpellHealth::IsInstalled() && IsHarmfulValueModifier(a_effect) && !IsRefusedEffect(a_effect);
    }

    bool MayPresent(RE::MagicTarget& a_target, const RE::MagicTarget::AddTargetData& a_data)
    {
        const auto* base = a_data.effect ? a_data.effect->baseEffect : nullptr;
        if (!base || !IsPresentable(*base) || !HitCapture::IsCapturedHarm(a_target, a_data))
        {
            return false;
        }
        return s_skillHookInstalled || ActorRegistry::IsEnemy(a_target.GetTargetAsActor());
    }

    // The engine scales a concentration effect's skill XP by the share of its magnitude that
    // ValueModifierEffect::value says landed (vfunc 0x18, ID 35088, SE 34288). A cut change on a
    // shared enemy counts as landed, since the enemy takes it in the leader's world; one on a party
    // member's stand-in gives no XP.
    bool CutChange(RE::ValueModifierEffect& a_effect, RE::Actor& a_actor, float a_value, RE::ActorValue a_actorValue)
    {
        const auto* base = a_effect.GetBaseObject();
        if (!base || !IsHarmfulValueModifier(*base) || !ActorRegistry::IsRegistered(std::addressof(a_actor))
            || a_effect.caster == a_actor.GetHandle())
        {
            return false;
        }
        if (a_actorValue == a_effect.actorValue && ActorRegistry::IsEnemy(std::addressof(a_actor)))
        {
            a_effect.value = a_value;
        }
        return true;
    }

    // The local player's gain from an absorb effect sets `value` too, which would give XP for a party
    // member's stand-in. A recovering effect needs it to take the gain back when it ends.
    void OnChangeApplied(RE::ValueModifierEffect& a_effect, const RE::Actor& a_actor, float a_value)
    {
        using EffectFlag = RE::EffectSetting::EffectSettingData::Flag;
        const auto* base = a_effect.GetBaseObject();
        if (a_value <= 0.0F || !a_actor.IsPlayerRef() || !base || base->GetArchetype() != Archetype::kAbsorb
            || base->data.flags.any(EffectFlag::kRecover))
        {
            return;
        }
        const auto* target = a_effect.GetTargetActor();
        if (ActorRegistry::IsRegistered(target) && !ActorRegistry::IsEnemy(target))
        {
            a_effect.value = 0.0F;
        }
    }

    SkillGuard::SkillGuard(RE::MagicTarget& a_target)
        : _previous(std::exchange(t_withholdsSkill, !ActorRegistry::IsEnemy(a_target.GetTargetAsActor())))
    {
    }

    SkillGuard::~SkillGuard()
    {
        t_withholdsSkill = _previous;
    }
}
