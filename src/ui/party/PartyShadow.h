#pragma once

#include <imgui.h>

#include <span>

namespace UI::PartyShadow
{
    // The smoke behind the party panel's rows on the window's draw list, under what lies over it:
    // a_centers are the rows' portrait centres, top to bottom on one column and evenly spaced,
    // a_radius the portraits' radius, and a_right where the band behind the rows has faded out.
    void Draw(std::span<const ImVec2> a_centers, float a_radius, float a_right);
}
