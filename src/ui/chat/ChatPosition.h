#pragma once

#include "ui/DraggedPosition.h"

#include <imgui.h>

namespace UI
{
    // The lower left corner of the open chat's frame.
    class ChatPosition : public DraggedPosition
    {
    public:
        ChatPosition();

        void Follow(const ImVec2& a_frameSize);

        void Grab(const ImVec2& a_corner);

        static void Store(Config::UISettings& a_ui, const ImVec2& a_corner);
    };
}
