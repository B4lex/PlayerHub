#include "ui/widgets/LocationLabel.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"
#include "ui/chat/ChatStyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace UI::LocationLabel
{
    namespace
    {
        // U+E00D of the logo font.
        constexpr const char* kPinGlyph = "\xEE\x80\x8D";
    }

    const char* GetText(const std::optional<std::string>& a_location)
    {
        if (!a_location)
        {
            return Text::GetCString(Text::ID::kPlayerMenuOutOfWorld);
        }
        return a_location->empty() ? Text::GetCString(Text::ID::kPlayerMenuUnknownLocation) : a_location->c_str();
    }

    float GetPinWidth()
    {
        auto* const iconFont = Fonts::GetLogo();
        return iconFont
            ? std::round(iconFont->CalcTextSizeA(ChatStyle::FindDigitRows().height, FLT_MAX, 0.0F, kPinGlyph).x)
            : 0.0F;
    }

    float GetBaseline()
    {
        // As ImGui rounds it when it places a glyph.
        return std::round(ImGui::GetFontBaked()->Ascent);
    }

    float GetMiddle()
    {
        // By the outlines: a baked glyph's box rounds out to whole pixels, which moves its middle up.
        const auto capital = Fonts::FindTextBounds(U'H');
        const auto lowercase = Fonts::FindTextBounds(U'x');
        if (!capital || !lowercase)
        {
            const auto digit = ChatStyle::FindDigitRows();
            return digit.top + digit.height * 0.5F;
        }
        // Names are mostly small letters, so the capitals' middle alone looks too high.
        return GetBaseline()
             + (capital->top + capital->bottom + lowercase->top + lowercase->bottom) * 0.25F
                   * ImGui::GetFontBaked()->Size;
    }

    void DrawPin(const ImVec2& a_lineMin)
    {
        if (auto* const iconFont = Fonts::GetLogo())
        {
            const auto height = ChatStyle::FindDigitRows().height;
            // The tip is at the bottom of the logo font's em, which spans the height.
            ImGui::GetWindowDrawList()->AddText(iconFont, height,
                ImVec2{ a_lineMin.x, std::round(a_lineMin.y + GetBaseline() - height) },
                ImGui::GetColorU32(Theme::GetAccent()), kPinGlyph);
        }
    }

    bool DrawName(const char* a_text, const ImVec4& a_color, float a_maximumWidth)
    {
        const auto min = ImGui::GetCursorScreenPos();
        const auto size = ImGui::CalcTextSize(a_text);
        const auto width = (std::min)(size.x, (std::max)(a_maximumWidth, 0.0F));
        ImGui::PushStyleColor(ImGuiCol_Text, a_color);
        const bool cut = width < size.x;
        if (cut)
        {
            ImGui::Dummy(ImVec2{ width, ImGui::GetTextLineHeight() });
            // It clips to the rectangle, and the shipped font's descenders reach below the line.
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), min, ImVec2{ min.x + width, min.y + 2.0F * size.y },
                min.x + width, a_text, nullptr, &size);
        }
        else
        {
            ImGui::TextUnformatted(a_text);
        }
        ImGui::PopStyleColor();
        return cut;
    }

    void Draw(const char* a_text, const ImVec4& a_color)
    {
        if (const auto width = GetPinWidth(); width > 0.0F)
        {
            DrawPin(ImGui::GetCursorScreenPos());
            ImGui::Dummy(ImVec2{ width, ImGui::GetTextLineHeight() });
            ImGui::SameLine(0.0F, std::floor(ChatStyle::kIconGapFonts * ImGui::GetFontSize()));
        }
        DrawName(a_text, a_color);
    }
}
