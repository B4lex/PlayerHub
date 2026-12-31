#include "ui/DraggedPosition.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace UI
{
    namespace
    {
        // Rounded, so a corner stored from whole pixels comes back as the same pixels.
        ImVec2 ToCorner(const Config::UISettings& a_ui, const DraggedPosition::Settings& a_settings)
        {
            const auto& display = ImGui::GetIO().DisplaySize;
            return ImVec2{ std::round(a_ui.*a_settings.horizontal * 0.01F * display.x),
                std::round(display.y - a_ui.*a_settings.vertical * 0.01F * display.y) };
        }
    }

    ImVec2 DraggedPosition::Get() const
    {
        return moved ? corner : ToCorner(Config::Get()->ui, settings);
    }

    void DraggedPosition::Follow(const ImVec2& a_minimum, const ImVec2& a_maximum)
    {
        if (!held)
        {
            return;
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            Release();
            return;
        }
        // A click without a drag moves nothing.
        if (!moved && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            return;
        }
        moved = true;
        const auto delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0F);
        corner = ImVec2{ std::clamp(std::round(origin.x + delta.x), a_minimum.x, a_maximum.x),
            std::clamp(std::round(origin.y + delta.y), a_minimum.y, a_maximum.y) };
    }

    void DraggedPosition::Grab(const ImVec2& a_corner, ImGuiHoveredFlags a_hover)
    {
        if (held)
        {
            if (moved)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
            return;
        }
        // The chat's field is active while the player types, which would otherwise keep the
        // window from being hovered.
        const auto hover
            = a_hover | ImGuiHoveredFlags_NoPopupHierarchy | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem;
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsAnyItemHovered()
            || !ImGui::IsWindowHovered(hover))
        {
            return;
        }
        held = true;
        moved = false;
        origin = a_corner;
        corner = a_corner;
    }

    void DraggedPosition::Release()
    {
        if (!held)
        {
            return;
        }
        held = false;
        if (!std::exchange(moved, false))
        {
            return;
        }

        const auto live = Config::Get();
        auto config = *live;
        Store(config.ui, settings, corner);
        if (config.ui == live->ui)
        {
            return;
        }
        (void)Config::Apply(std::move(config));
    }

    void DraggedPosition::Store(Config::UISettings& a_ui, const Settings& a_settings, const ImVec2& a_corner)
    {
        const auto& display = ImGui::GetIO().DisplaySize;
        if (display.x <= 0.0F || display.y <= 0.0F)
        {
            return;
        }
        // A value that already puts the corner there stays, such as a slider's whole percent.
        const auto current = ToCorner(a_ui, a_settings);
        if (current.x != a_corner.x)
        {
            a_ui.*a_settings.horizontal = std::clamp(a_corner.x / display.x * 100.0F, 0.0F, a_settings.maximum);
        }
        if (current.y != a_corner.y)
        {
            a_ui.*a_settings.vertical
                = std::clamp((display.y - a_corner.y) / display.y * 100.0F, 0.0F, a_settings.maximum);
        }
    }
}
