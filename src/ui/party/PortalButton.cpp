#include "ui/party/PortalButton.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"

#include <cmath>

namespace UI::PortalButton
{
    namespace
    {
        // The mark's height, per diameter.
        constexpr float kGlyphShare = 0.8F;
        // From the mark's middle to the bottom of its strokes, per height: 8.5 of enter.svg's 24.
        constexpr float kGlyphReach = 8.5F / 24.0F;
        constexpr float kIdleAlpha = 0.90F;
        constexpr float kPressedAlpha = 0.75F;
        constexpr ImVec4 kBlockedColor{ 0.45F, 0.45F, 0.45F, 1.0F };
        // U+E031 of the logo font.
        constexpr const char* kEnterGlyph = "\xEE\x80\xB1";
    }

    bool Draw(float a_centerX, float a_baseline, float a_radius, PartyTeleport::Block a_block)
    {
        const bool blocked = a_block != PartyTeleport::Block::kNone;
        // An even height keeps the mark centered on whole pixels.
        const auto half = std::round(a_radius * kGlyphShare);
        const ImVec2 center{ a_centerX, std::round(a_baseline - 2.0F * half * kGlyphReach) };
        ImGui::SetCursorScreenPos(ImVec2{ center.x - a_radius, center.y - a_radius });
        const bool pressed = ImGui::InvisibleButton("##Teleport", ImVec2{ 2.0F * a_radius, 2.0F * a_radius });

        auto color = blocked ? kBlockedColor : Theme::GetAccent();
        if (!blocked)
        {
            color.w = ImGui::IsItemActive() ? kPressedAlpha : ImGui::IsItemHovered() ? 1.0F : kIdleAlpha;
        }
        auto* const drawList = ImGui::GetWindowDrawList();
        drawList->AddCircleFilled(center, a_radius, ImGui::GetColorU32(color));
        if (auto* const font = Fonts::GetLogo())
        {
            // The logo font's em spans the mark's height from the top of the line.
            drawList->AddText(font, 2.0F * half, ImVec2{ center.x - half, center.y - half },
                ImGui::GetColorU32(blocked ? Theme::kOnState : Theme::GetOnAccent()), kEnterGlyph);
        }
        ImGui::SetItemTooltip(
            "%s", Text::GetCString(blocked ? PartyTeleport::GetBlockText(a_block) : Text::ID::kPartyTeleport));
        return pressed && !blocked;
    }
}
