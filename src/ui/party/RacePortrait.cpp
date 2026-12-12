#include "ui/party/RacePortrait.h"
#include "text/ASCIICase.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace UI::RacePortrait
{
    namespace
    {
        constexpr float kRingFonts = 0.06F;
        constexpr float kRingAlpha = 0.9F;
        // The mark's height, per diameter.
        constexpr float kIconShare = 0.6F;
        constexpr ImVec4 kBackColor{ 0.04F, 0.03F, 0.03F, 1.0F };
        // As the party panel's offline mark.
        constexpr ImVec4 kDimmedColor{ 0.60F, 0.60F, 0.60F, 1.0F };

        // The glow in the disc fades out at this share of the radius.
        constexpr float kDiscGlowShare = 0.95F;
        constexpr float kDiscGlowAlpha = 0.23F;
        constexpr int kDiscGlowSegments = 32;

        struct RaceGlyph
        {
            std::uint32_t localFormID;
            ImWchar codepoint;
        };

        // The playable races of Skyrim.esm and their marks in the logo font. Appearance sends
        // a vampire as its playable race, so the *RaceVampire forms need none.
        constexpr std::array<RaceGlyph, 10> kRaceGlyphs{ {
            { 0x00013743, 0xE024 }, // HighElfRace
            { 0x00013740, 0xE025 }, // ArgonianRace
            { 0x00013749, 0xE026 }, // WoodElfRace
            { 0x00013741, 0xE027 }, // BretonRace
            { 0x00013742, 0xE028 }, // DarkElfRace
            { 0x00013744, 0xE029 }, // ImperialRace
            { 0x00013745, 0xE02A }, // KhajiitRace
            { 0x00013746, 0xE02B }, // NordRace
            { 0x00013747, 0xE02C }, // OrcRace
            { 0x00013748, 0xE02D }, // RedguardRace
        } };
        constexpr ImWchar kUnknownCodepoint = 0xE02E;

        ImWchar FindCodepoint(const Multiplayer::FormReference& a_race)
        {
            if (!ASCIICase::Equals(a_race.plugin, "Skyrim.esm"))
            {
                return kUnknownCodepoint;
            }
            const auto found = std::ranges::find(kRaceGlyphs, a_race.localFormID, &RaceGlyph::localFormID);
            return found != kRaceGlyphs.end() ? found->codepoint : kUnknownCodepoint;
        }

        ImU32 Fade(ImVec4 a_color, float a_alpha)
        {
            a_color.w *= a_alpha;
            return ImGui::GetColorU32(a_color);
        }

        // A fan from the centre in a_color to a clear rim.
        void DrawDiscGlow(ImDrawList* a_drawList, const ImVec2& a_center, float a_radius, ImU32 a_color)
        {
            const auto clear = a_color & ~IM_COL32_A_MASK;
            const auto uv = ImGui::GetFontTexUvWhitePixel();
            a_drawList->PrimReserve(kDiscGlowSegments * 3, kDiscGlowSegments + 1);
            const auto first = a_drawList->_VtxCurrentIdx;
            a_drawList->PrimWriteVtx(a_center, uv, a_color);
            for (int index = 0; index < kDiscGlowSegments; ++index)
            {
                const auto angle = 2.0F * std::numbers::pi_v<float> * static_cast<float>(index) / kDiscGlowSegments;
                const ImVec2 rim{ a_center.x + std::cos(angle) * a_radius, a_center.y + std::sin(angle) * a_radius };
                a_drawList->PrimWriteVtx(rim, uv, clear);
                a_drawList->PrimWriteIdx(static_cast<ImDrawIdx>(first));
                a_drawList->PrimWriteIdx(static_cast<ImDrawIdx>(first + 1 + index));
                a_drawList->PrimWriteIdx(static_cast<ImDrawIdx>(first + 1 + (index + 1) % kDiscGlowSegments));
            }
        }

    }

    void Draw(const ImVec2& a_center, float a_radius, const Multiplayer::FormReference& a_race, bool a_dimmed)
    {
        auto* const drawList = ImGui::GetWindowDrawList();
        const auto ring = (std::max)(1.0F, std::round(kRingFonts * ImGui::GetFontSize()));
        const auto accent = Theme::GetAccent();
        drawList->AddCircleFilled(a_center, a_radius, ImGui::GetColorU32(kBackColor));
        if (!a_dimmed)
        {
            DrawDiscGlow(drawList, a_center, a_radius * kDiscGlowShare, Fade(accent, kDiscGlowAlpha));
        }
        auto ringColor = Theme::GetFrameColor();
        ringColor.w *= kRingAlpha;
        // The stroke runs along the middle of its width.
        drawList->AddCircle(a_center, a_radius - ring * 0.5F, ImGui::GetColorU32(ringColor), 0, ring);

        auto* const font = Fonts::GetLogo();
        if (!font)
        {
            return;
        }
        const auto size = std::round(2.0F * a_radius * kIconShare);
        auto* const baked = font->GetFontBaked(size);
        const auto* const glyph = baked ? baked->FindGlyph(FindCodepoint(a_race)) : nullptr;
        if (!glyph || !glyph->Visible)
        {
            return;
        }
        // As ImFont::RenderText places a glyph; the logo font's em spans a mark's height from
        // the top of the line.
        const auto scale = size / baked->Size;
        const ImVec2 origin{ std::round(a_center.x - glyph->AdvanceX * scale * 0.5F),
            std::round(a_center.y - size * 0.5F) };
        const ImVec2 min{ origin.x + glyph->X0 * scale, origin.y + glyph->Y0 * scale };
        const ImVec2 max{ origin.x + glyph->X1 * scale, origin.y + glyph->Y1 * scale };
        drawList->PushTexture(font->OwnerAtlas->TexRef);
        drawList->PrimReserve(6, 4);
        drawList->PrimRectUV(min, max, ImVec2{ glyph->U0, glyph->V0 }, ImVec2{ glyph->U1, glyph->V1 },
            ImGui::GetColorU32(a_dimmed ? kDimmedColor : accent));
        drawList->PopTexture();
    }
}
