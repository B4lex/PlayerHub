#include "actor/ActorHealth.h"

#include <algorithm>
#include <cmath>

namespace ActorHealth
{
    std::uint16_t ReadPerMille(RE::Actor& a_actor)
    {
        auto* values = a_actor.AsActorValueOwner();
        // The base and permanent modifiers, then the temporary one that fortify effects raise.
        const auto maximum = values->GetPermanentActorValue(RE::ActorValue::kHealth)
            + a_actor.GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kHealth);
        if (!(maximum > 0.0F))
        {
            return kFullPerMille;
        }
        const auto fraction = std::clamp(values->GetActorValue(RE::ActorValue::kHealth) / maximum, 0.0F, 1.0F);
        return static_cast<std::uint16_t>(std::lround(fraction * kFullPerMille));
    }
}
