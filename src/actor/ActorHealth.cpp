#include "actor/ActorHealth.h"

#include <algorithm>
#include <cmath>

namespace ActorHealth
{
    namespace
    {
        // Within this share of the maximum health counts as held, so float error and a frame of
        // regeneration are not written back every pass.
        constexpr float kHoldTolerance = 0.0005F;
        // Maximums travel in whole points.
        constexpr float kMaximumTolerance = 0.5F;

        // The below-maximum flag in AIProcess::cachedValues (ID 38488, SE 37539), which the enemy
        // meter's target check (ID 38450) reads: set by a drop below the maximum, cleared by a
        // rise to it. The health callback (ID 38492) calls it before anything else.
        void UpdateDamagedFlag(RE::Actor& a_actor, RE::ActorValue a_value, float a_old, float a_delta)
        {
            using func_t = void(RE::Actor*, RE::ActorValue, float, float);
            static REL::Relocation<func_t> func{ RELOCATION_ID(37539, 38488) };
            func(std::addressof(a_actor), a_value, a_old, a_delta);
        }

        // A drop written to the damage modifier, past ModActorValue: its health callback (ID 38492)
        // would set the race's injured graph variable (ID 37223) below its injured health share.
        void WriteDrop(RE::Actor& a_actor, float a_current, float a_target, float a_maximum)
        {
            a_actor.GetActorRuntimeData().healthModifiers.modifiers[RE::ACTOR_VALUE_MODIFIER::kDamage]
                = a_target - a_maximum;
            MarkStale(a_actor, RE::ActorValue::kHealth);
            UpdateDamagedFlag(a_actor, RE::ActorValue::kHealth, a_current, a_target - a_current);
        }

        Hold ReadHealth(RE::Actor& a_actor)
        {
            return Hold{ .before = a_actor.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth),
                .maximum = ReadMaximum(a_actor) };
        }

        void MoveToShare(RE::Actor& a_actor, Hold& a_hold, float a_share)
        {
            if (!(a_hold.maximum > 0.0F))
            {
                return;
            }
            const auto target = std::clamp(a_share, 0.0F, 1.0F) * a_hold.maximum;
            const auto tolerance = kHoldTolerance * a_hold.maximum;
            if (a_hold.before < target - tolerance)
            {
                a_hold.change = target - a_hold.before;
                a_actor.AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, a_hold.change);
            }
            else if (a_hold.before > target + tolerance)
            {
                a_hold.change = target - a_hold.before;
                WriteDrop(a_actor, a_hold.before, target, a_hold.maximum);
            }
        }
    }

    float ReadMaximum(RE::Actor& a_actor)
    {
        return a_actor.AsActorValueOwner()->GetPermanentActorValue(RE::ActorValue::kHealth)
            + a_actor.GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kHealth);
    }

    std::uint16_t ReadPerMille(RE::Actor& a_actor)
    {
        auto* values = a_actor.AsActorValueOwner();
        const auto maximum = ReadMaximum(a_actor);
        if (!(maximum > 0.0F))
        {
            return kFullPerMille;
        }
        const auto fraction = std::clamp(values->GetActorValue(RE::ActorValue::kHealth) / maximum, 0.0F, 1.0F);
        const auto perMille = static_cast<std::uint16_t>(std::lround(fraction * kFullPerMille));
        return fraction > 0.0F ? (std::max)(perMille, std::uint16_t{ 1 }) : perMille;
    }

    void MarkStale(RE::Actor& a_actor, RE::ActorValue a_value)
    {
        using func_t = void(RE::Actor*, RE::ActorValue);
        static REL::Relocation<func_t> func{ RELOCATION_ID(37534, 38483) };
        func(std::addressof(a_actor), a_value);
    }

    Hold HoldTarget(RE::Actor& a_actor, const Target& a_target)
    {
        auto hold = ReadHealth(a_actor);
        if (!std::isfinite(hold.maximum) || !std::isfinite(hold.before))
        {
            return hold;
        }
        // The plugin's permanent modifier for the target maximum, 0 for the base record's own;
        // it moves health by as much as the maximum.
        auto& permanent
            = a_actor.GetActorRuntimeData().healthModifiers.modifiers[RE::ACTOR_VALUE_MODIFIER::kPermanent];
        const auto desired
            = a_target.maximum == 0 ? 0.0F : static_cast<float>(a_target.maximum) - (hold.maximum - permanent);
        if (std::abs(desired - permanent) > kMaximumTolerance)
        {
            const auto delta = desired - permanent;
            permanent = desired;
            MarkStale(a_actor, RE::ActorValue::kHealth);
            hold.before += delta;
            hold.maximum += delta;
        }
        MoveToShare(a_actor, hold, a_target.share);
        return hold;
    }

    Hold SetShare(RE::Actor& a_actor, float a_share)
    {
        auto hold = ReadHealth(a_actor);
        if (std::isfinite(hold.maximum) && std::isfinite(hold.before))
        {
            MoveToShare(a_actor, hold, a_share);
        }
        return hold;
    }

    void TargetEnemyMeter(RE::Actor& a_actor)
    {
        // ID 52844 (SE 51906) queues HUD message 8 with the reference handle to the HUD menu,
        // whose EnemyHealth object (ID 51672) takes the actor if it is hostile or damaged.
        using func_t = void(const std::uint32_t*);
        static REL::Relocation<func_t> func{ RELOCATION_ID(51906, 52844) };
        const std::uint32_t handle = a_actor.GetHandle().native_handle();
        func(std::addressof(handle));
    }
}
