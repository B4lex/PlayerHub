#pragma once

#include <imgui.h>

#include <optional>

namespace UI::HealthBar
{
    struct Health
    {
        float share{ 1.0F };
        // At least share: what the bar still shows of a drop.
        float trail{ 1.0F };
    };

    // On the window's draw list, the track from a_min (rounded to whole pixels) of a_size, whole
    // pixels too; its shadow lies outside it. Without a_health the track is empty.
    // a_seed (0..1) moves the grain, so bars side by side differ.
    void Draw(const ImVec2& a_min, const ImVec2& a_size, const std::optional<Health>& a_health, float a_seed);
}
