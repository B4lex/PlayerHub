#pragma once

#include <RE/Skyrim.h>

#include <cstdint>

namespace ActorHealth
{
    inline constexpr std::uint16_t kFullPerMille = 1000;

    // Of the actor's maximum health, fortify effects included; full without a positive maximum.
    [[nodiscard]] std::uint16_t ReadPerMille(RE::Actor& a_actor);
}
