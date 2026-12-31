#pragma once

#include "protocol/ItemEffect.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <span>
#include <vector>

namespace RuntimeMagicItem
{
    enum class Kind : std::uint8_t
    {
        kEnchantment,
        kPoison
    };

    // A player-made enchantment's or poison's effects for a peer to rebuild, at most
    // kMaximumItemEffects; an effect whose record cannot be referenced is left out.
    [[nodiscard]] std::vector<Multiplayer::ItemEffect> ReadEffects(const RE::MagicItem& a_item);

    // A runtime item of the effects this game has, the same one for equal effects; nullptr when
    // none resolves or the cap on built items is reached. Game thread only.
    [[nodiscard]] RE::MagicItem* Get(Kind a_kind, std::span<const Multiplayer::ItemEffect> a_effects);
}
