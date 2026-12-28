#pragma once

#include <imgui.h>

namespace UI::HealthBar
{
    struct Health
    {
        float share{ 0.0F };
        // At least share: what the bar still shows of a drop.
        float trail{ 0.0F };
    };

    // On the window's draw list, the framed bar from a_min (rounded to whole pixels) of a_size, whole
    // pixels too; the outline around the frame lies outside it. a_seed (0..1) moves the grain, so bars
    // side by side differ.
    void Draw(const ImVec2& a_min, const ImVec2& a_size, const Health& a_health, float a_seed);
}
