#pragma once

#include <imgui.h>

namespace UI
{
    class PartyManage
    {
    public:
        // Draws the button above the party panel, while the panel shows.
        void Draw(bool a_closeMenu);
        void Hide();

        [[nodiscard]] bool IsMenuOpen() const { return menuOpen; }
        [[nodiscard]] bool IsHovered() const;

    private:
        bool shown{ false };
        bool menuOpen{ false };
        ImVec2 shownMin;
        ImVec2 shownMax;
        ImVec2 menuMin;
        ImVec2 menuMax;
    };
}
