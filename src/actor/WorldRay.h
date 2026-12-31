#pragma once

#include <RE/Skyrim.h>

#include <optional>

namespace WorldRay
{
    // A pick between two points in game units, without a filter.
    [[nodiscard]] RE::bhkPickData MakePick(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to);

    using LayerTest = bool(RE::COL_LAYER);

    // How far from a_from to a_to, 0 to 1, the ray first meets a body on an accepted layer. It passes
    // the other bodies a character collides with.
    [[nodiscard]] std::optional<float> Cast(
        RE::bhkWorld& a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, LayerTest* a_accepts);
}
