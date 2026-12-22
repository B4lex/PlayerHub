#include "actor/PartySpellHealth.h"
#include "actor/ActorConstants.h"
#include "actor/GameplayPolicy.h"
#include "actor/HarmPresentation.h"
#include "actor/HitApplication.h"
#include "actor/HitCapture.h"
#include "actor/SpellIsolation.h"
#include "runtime/Profiling.h"

#include <array>
#include <atomic>

namespace PartySpellHealth
{
    namespace
    {
        constexpr std::array<std::uint8_t, 6> kModifyActorValuePrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x57, // push rdi
            0x41, 0x54 // push r12
        };
        // Past `test rdx, rdx; je` to the return, which only guards against a null actor.
        constexpr std::ptrdiff_t kModifyActorValueOffset = 9;

        PROFILE_HOOK_COUNTER(s_healthProfile, "party spell health");

        // ActiveEffect::caster holds the handle of MagicTarget::AddTargetData::caster
        // (ActiveEffect constructor, ID 34049 + 0x124): the casting actor, or the
        // projectile, explosion, or hazard that applied the effect for it. A remote
        // actor's effect reaches the local player only while GameplayPolicy lets its
        // source reach the local world; one that outlasts that, such as a burn when
        // friendly fire turns off, is still cut.
        bool IsRemoteEffect(const RE::ActiveEffect& a_effect)
        {
            const auto caster = RE::TESObjectREFR::LookupByHandle(a_effect.caster.native_handle());
            return caster && SpellIsolation::GetRemoteSourceActor(caster.get());
        }

        // The member's party hit carries a remote effect's health loss, and its heal the health
        // a heal effect restores. A gain from anything else, such as a fortify, stays native.
        bool IsSyncedChange(const RE::ValueModifierEffect& a_effect, float a_value)
        {
            if (a_value < 0.0F)
            {
                return true;
            }
            const auto* base = a_value > 0.0F ? a_effect.GetBaseObject() : nullptr;
            return base && GameplayPolicy::IsHealEffect(*base);
        }

        // ValueModifierEffect::ModifyActorValue (vfunc 0x20, ID 35086, SE 34286) applies
        // every value modifier archetype's change: health loss through Actor::DoDamage,
        // anything else through the damage or temporary modifier. Its own vtable slot
        // serves the peak, accumulating, and absorb effects; the dual value modifier
        // (ID 34324) and value-and-conditions (ID 35067) overrides call it directly once
        // per actor value, so a frost spell's stamina loss stays a separate call. The value
        // is the signed change; an actor value of kNone means the effect's own. Skipping
        // the call also leaves ValueModifierEffect::value unchanged, so a recovering
        // effect restores nothing when it ends.
        struct ModifyActorValueHook
        {
            static void Thunk(
                RE::ValueModifierEffect* a_effect, RE::Actor* a_actor, float a_value, RE::ActorValue a_actorValue)
            {
                const auto actorValue = a_actorValue == RE::ActorValue::kNone ? a_effect->actorValue : a_actorValue;
                if (a_value != 0.0F && HarmPresentation::CutChange(*a_effect, *a_actor, a_value, actorValue))
                {
                    return;
                }
                // A member's hit on a party leader's shared enemy carries its effects' health loss too.
                if (a_value != 0.0F && actorValue == RE::ActorValue::kHealth
                    && (a_actor->IsPlayerRef() || HitCapture::IsAttacker(*a_actor))
                    && !HitApplication::IsHitSpell(a_effect->spell) && IsSyncedChange(*a_effect, a_value))
                {
                    PROFILE_HOOK(s_healthProfile);
                    if (IsRemoteEffect(*a_effect))
                    {
                        static std::atomic_uint32_t cutCount{ 0 };
                        if (const auto count = ++cutCount; ActorConstants::ShouldLogOccurrence(count))
                        {
                            const auto* base = a_effect->GetBaseObject();
                            logs::debug(
                                "Cut remote spell health change: actor={:08X} spell={:08X} effect={:08X} "
                                "value={:.2f} count={}",
                                a_actor->GetFormID(), a_effect->spell ? a_effect->spell->GetFormID() : 0,
                                base ? base->GetFormID() : 0, a_value, count);
                        }
                        return;
                    }
                }
                _original(a_effect, a_actor, a_value, a_actorValue);
                HarmPresentation::OnChangeApplied(*a_effect, *a_actor, a_value);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        ModifyActorValueHook::_original = CodeDetour::WriteEntryDetour(REL::ID(RELOCATION_ID(34286, 35086)),
            kModifyActorValuePrologue, reinterpret_cast<std::uintptr_t>(&ModifyActorValueHook::Thunk),
            "party spell health", kModifyActorValueOffset);
        logs::debug("Party spell health hook: modifyActorValue={}", IsInstalled());
    }

    bool IsInstalled()
    {
        return ModifyActorValueHook::_original.address() != 0;
    }
}
