#pragma once

namespace UI::PartyManage
{
    // Draws the panel's buttons side by side, centered in a_width from the current window's
    // cursor: Manage for the leader only, then Disband for the leader or Leave for a member.
    // Whether Manage was pressed.
    [[nodiscard]] bool Draw(bool a_localLeader, float a_width);
}
