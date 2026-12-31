#pragma once

#include "sync/party/PartyTeleport.h"

#include <imgui.h>

namespace UI::PortalButton
{
    // A circle around a_centerX that teleports to a member, dimmed while a_block keeps the player
    // from it. Its mark, not the circle, stands on a_baseline. The cursor is left behind the
    // button's item. True when pressed and not blocked.
    bool Draw(float a_centerX, float a_baseline, float a_radius, PartyTeleport::Block a_block);
}
