#include "ui/party/PortalButton.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cmath>

namespace UI::PortalButton
{
    namespace
    {
        constexpr float kRadiusFonts = 0.55F;
        // The dark ring that sets the button off from the portrait's mark.
        constexpr float kRingFonts = 0.12F;
        // How far the button reaches below the portrait, to cover less of its mark.
        constexpr float kDropFonts = 0.15F;
        // The mark's height, per diameter.
        constexpr float kGlyphShare = 0.7F;
        constexpr float kIdleAlpha = 0.90F;
        constexpr float kPressedAlpha = 0.75F;
        constexpr ImVec4 kBlockedColor{ 0.45F, 0.45F, 0.45F, 1.0F };
        // U+E031 of the logo font.
        constexpr const char* kPortalGlyph = "\xEE\x80\xB1";
    }

    bool Draw(const ImVec2& a_portraitCenter, float a_portraitRadius, PartyTeleport::Block a_block)
    {
        const auto fontSize = ImGui::GetFontSize();
        const bool blocked = a_block != PartyTeleport::Block::kNone;
        const auto radius = std::round(kRadiusFonts * fontSize);
        const auto offset = a_portraitRadius - radius;
        const ImVec2 center{ std::round(a_portraitCenter.x + offset),
            std::round(a_portraitCenter.y + offset + kDropFonts * fontSize) };
        ImGui::SetCursorScreenPos(ImVec2{ center.x - radius, center.y - radius });
        const bool pressed = ImGui::InvisibleButton("##Teleport", ImVec2{ 2.0F * radius, 2.0F * radius });

        auto color = blocked ? kBlockedColor : Theme::GetAccent();
        if (!blocked)
        {
            color.w = ImGui::IsItemActive() ? kPressedAlpha : ImGui::IsItemHovered() ? 1.0F : kIdleAlpha;
        }
        auto ring = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
        ring.w = 1.0F;
        auto* const drawList = ImGui::GetWindowDrawList();
        drawList->AddCircleFilled(
            center, radius + (std::max)(1.0F, std::round(kRingFonts * fontSize)), ImGui::GetColorU32(ring));
        drawList->AddCircleFilled(center, radius, ImGui::GetColorU32(color));
        if (auto* const font = Fonts::GetLogo())
        {
            // The logo font's em spans the mark's height from the top of the line.
            const auto glyph = std::round(2.0F * radius * kGlyphShare);
            drawList->AddText(font, glyph,
                ImVec2{ std::round(center.x - glyph * 0.5F), std::round(center.y - glyph * 0.5F) },
                ImGui::GetColorU32(blocked ? Theme::kOnState : Theme::GetOnAccent()), kPortalGlyph);
        }
        ImGui::SetItemTooltip(
            "%s", Text::GetCString(blocked ? PartyTeleport::GetBlockText(a_block) : Text::ID::kPartyTeleport));
        return pressed && !blocked;
    }
}
