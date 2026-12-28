#pragma once

#include "sync/party/PartyTeleport.h"

#include <imgui.h>

namespace UI::PortalButton
{
    // A circle that teleports to a member, dimmed while a_block keeps the player from it. The
    // cursor is left behind the button's item. True when pressed and not blocked.
    bool Draw(const ImVec2& a_center, float a_radius, PartyTeleport::Block a_block);
}
