#pragma once

#include <RE/Skyrim.h>

#include <optional>

// Where the local player's spells and shouts go, which peers' stand-ins aim theirs at.
namespace AimCapture
{
    // Game thread: the point the aimed spell or shout this caster charges, holds, or casts would strike if it
    // left now, or a far one on its way when nothing is in it. Empty for any other delivery, and without a
    // spell.
    [[nodiscard]] std::optional<RE::NiPoint3> FindStrikePoint(
        RE::PlayerCharacter& a_player, RE::MagicSystem::CastingSource a_source);
}
