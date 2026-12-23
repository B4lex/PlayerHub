#pragma once

#include "protocol/FormReference.h"

#include <imgui.h>

namespace UI::RacePortrait
{
    enum class State
    {
        kOnline,
        kOffline,
        kDown,
    };

    // The race's mark of the logo font on the window's draw list; an empty or unknown race shows
    // the unknown mark, a disconnected member the offline mark, and a member who is down the down
    // mark.
    void Draw(const ImVec2& a_center, float a_radius, const Multiplayer::FormReference& a_race, State a_state);
}
