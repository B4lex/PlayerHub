#include "actor/ActorHealth.h"

#include <algorithm>
#include <cmath>

namespace ActorHealth
{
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
        return static_cast<std::uint16_t>(std::lround(fraction * kFullPerMille));
    }
}
