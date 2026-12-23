#pragma once

#include "protocol/FormReference.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Multiplayer
{
    // The ceilings are the server's validate.MaximumItemEffect*.
    inline constexpr std::size_t kMaximumItemEffects = 8;
    inline constexpr float kMaximumItemEffectValue = 1e6F;

    // One effect of a player-made enchantment or poison, at the item's own values.
    struct ItemEffect
    {
        FormReference effect;
        float magnitude{ 0.0F };
        std::uint32_t area{ 0 };
        std::uint32_t duration{ 0 };
        float cost{ 0.0F };

        bool operator==(const ItemEffect&) const = default;
    };

    [[nodiscard]] inline bool IsValidItemEffect(const ItemEffect& a_effect)
    {
        const auto inRange = [](float a_value) {
            return std::isfinite(a_value) && a_value >= 0.0F && a_value <= kMaximumItemEffectValue;
        };
        return !a_effect.effect.IsEmpty() && IsValidFormReference(a_effect.effect, false) && inRange(a_effect.magnitude)
            && inRange(a_effect.cost) && static_cast<float>(a_effect.area) <= kMaximumItemEffectValue
            && static_cast<float>(a_effect.duration) <= kMaximumItemEffectValue;
    }

    [[nodiscard]] inline bool AreValidItemEffects(std::span<const ItemEffect> a_effects)
    {
        return a_effects.size() <= kMaximumItemEffects && std::ranges::all_of(a_effects, IsValidItemEffect);
    }
}
