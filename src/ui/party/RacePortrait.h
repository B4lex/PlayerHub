#pragma once

#include "protocol/FormReference.h"

#include <imgui.h>

namespace UI::RacePortrait
{
    // A framed disc on the window's draw list with the race's mark of the logo font; an empty
    // or unknown race shows the unknown mark.
    void Draw(const ImVec2& a_center, float a_radius, const Multiplayer::FormReference& a_race, bool a_dimmed);
}
