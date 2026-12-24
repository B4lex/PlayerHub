#pragma once

#include "sync/party/PartyTeleport.h"

#include <imgui.h>

namespace UI::PortalButton
{
    // A circle over the lower right of a member's portrait, which teleports to that member; dimmed
    // while a_block keeps the player from it. The cursor is left behind the button's item. True
    // when pressed and not blocked.
    bool Draw(const ImVec2& a_portraitCenter, float a_portraitRadius, PartyTeleport::Block a_block);
}
