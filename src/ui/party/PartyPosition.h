#pragma once

#include "ui/DraggedPosition.h"

#include <imgui.h>

namespace UI
{
    // The upper left corner of the panel's window, kept on screen for the window's size.
    class PartyPosition : public DraggedPosition
    {
    public:
        PartyPosition();

        [[nodiscard]] ImVec2 Get(const ImVec2& a_size) const;

        void Follow(const ImVec2& a_size);

        void Grab(const ImVec2& a_corner);
    };
}
