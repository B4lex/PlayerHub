#pragma once

#include <imgui.h>

namespace UI
{
    class PartyPosition
    {
    public:
        // The upper left corner of the panel's window, kept on screen for a_size.
        [[nodiscard]] ImVec2 Get(const ImVec2& a_size) const;

        [[nodiscard]] bool IsHeld() const { return held; }

        void Follow(const ImVec2& a_size);

        // In the panel's window, after its items.
        void Grab(const ImVec2& a_corner);

        void Release();

    private:
        bool held{ false };
        bool moved{ false };
        ImVec2 origin;
        ImVec2 corner;
    };
}
