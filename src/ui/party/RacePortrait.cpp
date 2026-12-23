#include "ui/party/RacePortrait.h"
#include "text/ASCIICase.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace UI::RacePortrait
{
    namespace
    {
        // The mark's height, per diameter.
        constexpr float kIconShare = 0.6F;
        constexpr ImVec4 kStateColor{ 0.60F, 0.60F, 0.60F, 1.0F };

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
        constexpr ImWchar kOfflineCodepoint = 0xE022;
        constexpr ImWchar kDownCodepoint = 0xE023;

        ImWchar FindCodepoint(const Multiplayer::FormReference& a_race)
        {
            if (!ASCIICase::Equals(a_race.plugin, "Skyrim.esm"))
            {
                return kUnknownCodepoint;
            }
            const auto found = std::ranges::find(kRaceGlyphs, a_race.localFormID, &RaceGlyph::localFormID);
            return found != kRaceGlyphs.end() ? found->codepoint : kUnknownCodepoint;
        }
    }

    void Draw(const ImVec2& a_center, float a_radius, const Multiplayer::FormReference& a_race, State a_state)
    {
        auto* const drawList = ImGui::GetWindowDrawList();
        const auto accent = Theme::GetAccent();

        auto* const font = Fonts::GetLogo();
        if (!font)
        {
            return;
        }
        const auto size = std::round(2.0F * a_radius * kIconShare);
        auto* const baked = font->GetFontBaked(size);
        const auto codepoint = a_state == State::kOffline ? kOfflineCodepoint
            : a_state == State::kDown                     ? kDownCodepoint
                                                          : FindCodepoint(a_race);
        const auto* const glyph = baked ? baked->FindGlyph(codepoint) : nullptr;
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
            ImGui::GetColorU32(a_state == State::kOnline ? accent : kStateColor));
        drawList->PopTexture();
    }
}
