#include "ui/chat/ChatPosition.h"

#include <algorithm>
#include <cmath>

namespace UI
{
    namespace
    {
        constexpr DraggedPosition::Settings kSettings{ .horizontal = &Config::UISettings::chatPositionHorizontal,
            .vertical = &Config::UISettings::chatPositionVertical,
            .maximum = Config::UISettings::kMaximumChatPosition };
    }

    ChatPosition::ChatPosition()
        : DraggedPosition(kSettings)
    {
    }

    void ChatPosition::Follow(const ImVec2& a_frameSize)
    {
        // Whole pixels, so the room from the corner holds the frame.
        const auto& display = ImGui::GetIO().DisplaySize;
        DraggedPosition::Follow(ImVec2{ 0.0F, (std::min)(std::ceil(a_frameSize.y), display.y) },
            ImVec2{ std::floor((std::max)(display.x - a_frameSize.x, 0.0F)), display.y });
    }

    void ChatPosition::Grab(const ImVec2& a_corner)
    {
        DraggedPosition::Grab(a_corner, ImGuiHoveredFlags_ChildWindows);
    }

    void ChatPosition::Store(Config::UISettings& a_ui, const ImVec2& a_corner)
    {
        DraggedPosition::Store(a_ui, kSettings, a_corner);
    }
}
