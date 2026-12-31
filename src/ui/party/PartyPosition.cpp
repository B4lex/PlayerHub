#include "ui/party/PartyPosition.h"

#include <algorithm>
#include <cmath>

namespace UI
{
    namespace
    {
        constexpr DraggedPosition::Settings kSettings{ .horizontal = &Config::UISettings::partyPositionHorizontal,
            .vertical = &Config::UISettings::partyPositionVertical,
            .maximum = Config::UISettings::kMaximumPartyPosition };

        ImVec2 GetRoom(const ImVec2& a_size)
        {
            const auto& display = ImGui::GetIO().DisplaySize;
            return ImVec2{ std::floor((std::max)(display.x - a_size.x, 0.0F)),
                std::floor((std::max)(display.y - a_size.y, 0.0F)) };
        }
    }

    PartyPosition::PartyPosition()
        : DraggedPosition(kSettings)
    {
    }

    ImVec2 PartyPosition::Get(const ImVec2& a_size) const
    {
        const auto placed = DraggedPosition::Get();
        const auto room = GetRoom(a_size);
        return ImVec2{ std::clamp(placed.x, 0.0F, room.x), std::clamp(placed.y, 0.0F, room.y) };
    }

    void PartyPosition::Follow(const ImVec2& a_size)
    {
        DraggedPosition::Follow(ImVec2{ 0.0F, 0.0F }, GetRoom(a_size));
    }

    void PartyPosition::Grab(const ImVec2& a_corner)
    {
        DraggedPosition::Grab(a_corner, ImGuiHoveredFlags_None);
    }
}
