#pragma once

#include <RE/Skyrim.h>

#include <cstdint>

namespace ActorHealth
{
    inline constexpr std::uint16_t kFullPerMille = 1000;

    // The base and permanent modifiers, then the temporary one that fortify effects raise.
    [[nodiscard]] float ReadMaximum(RE::Actor& a_actor);

    // Of the actor's maximum health, fortify effects included; full without a positive maximum.
    [[nodiscard]] std::uint16_t ReadPerMille(RE::Actor& a_actor);
}
