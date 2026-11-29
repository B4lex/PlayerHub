#include "ui/party/PartyPosition.h"
#include "config/PluginConfig.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace UI
{
    namespace
    {
        using Config::UISettings;

        // Rounded, so a corner stored from whole pixels comes back as the same pixels.
        ImVec2 ToCorner(float a_horizontal, float a_vertical)
        {
            const auto& display = ImGui::GetIO().DisplaySize;
            return ImVec2{ std::round(a_horizontal * 0.01F * display.x),
                std::round(display.y - a_vertical * 0.01F * display.y) };
        }

        ImVec2 KeepOnScreen(const ImVec2& a_corner, const ImVec2& a_size)
        {
            const auto& display = ImGui::GetIO().DisplaySize;
            return ImVec2{ std::clamp(a_corner.x, 0.0F, std::floor((std::max)(display.x - a_size.x, 0.0F))),
                std::clamp(a_corner.y, 0.0F, std::floor((std::max)(display.y - a_size.y, 0.0F))) };
        }
    }

    ImVec2 PartyPosition::Get(const ImVec2& a_size) const
    {
        if (moved)
        {
            return KeepOnScreen(corner, a_size);
        }
        const auto config = Config::Get();
        return KeepOnScreen(ToCorner(config->ui.partyPositionHorizontal, config->ui.partyPositionVertical), a_size);
    }

    void PartyPosition::Follow(const ImVec2& a_size)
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
        corner = KeepOnScreen(ImVec2{ std::round(origin.x + delta.x), std::round(origin.y + delta.y) }, a_size);
    }

    void PartyPosition::Grab(const ImVec2& a_corner)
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
        // panel from being hovered.
        constexpr auto kHover = ImGuiHoveredFlags_NoPopupHierarchy | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem;
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsAnyItemHovered()
            || !ImGui::IsWindowHovered(kHover))
        {
            return;
        }
        held = true;
        moved = false;
        origin = a_corner;
        corner = a_corner;
    }

    void PartyPosition::Release()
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

        const auto& display = ImGui::GetIO().DisplaySize;
        if (display.x <= 0.0F || display.y <= 0.0F)
        {
            return;
        }
        const auto live = Config::Get();
        auto config = *live;
        auto& ui = config.ui;
        // A value that already puts the corner there stays.
        const auto current = ToCorner(ui.partyPositionHorizontal, ui.partyPositionVertical);
        if (current.x != corner.x)
        {
            ui.partyPositionHorizontal
                = std::clamp(corner.x / display.x * 100.0F, 0.0F, UISettings::kMaximumPartyPosition);
        }
        if (current.y != corner.y)
        {
            ui.partyPositionVertical
                = std::clamp((display.y - corner.y) / display.y * 100.0F, 0.0F, UISettings::kMaximumPartyPosition);
        }
        if (ui == live->ui)
        {
            return;
        }
        const auto horizontal = ui.partyPositionHorizontal;
        const auto vertical = ui.partyPositionVertical;
        const bool saved = Config::Apply(std::move(config));
        logs::debug(
            "Party panel moved to {:.2f}% across and {:.2f}% up{}", horizontal, vertical, saved ? "" : "; not saved");
    }
}
