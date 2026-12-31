#include "ui/widgets/Controls.h"
#include "text/Text.h"
#include "text/UTF8Case.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <string>

namespace UI::Controls
{
    namespace
    {
        constexpr float kToggleWidthFonts = 2.375F;
        constexpr float kToggleHeightFonts = 1.25F;
        constexpr float kToggleKnobInsetFonts = 0.1875F;
        constexpr float kToggleSeconds = 0.12F;
        constexpr float kRuleGapFonts = 0.85F;
        constexpr float kGroupScale = 0.8125F;
        constexpr float kWindowTitleScale = 1.25F;
        // U+E009 and U+E00A of the logo font.
        constexpr const char* kCloseGlyph = "\xEE\x80\x89";
        constexpr const char* kResetGlyph = "\xEE\x80\x8A";

        constexpr ImVec4 kToggleOffKnob{ 0.72F, 0.71F, 0.69F, 1.0F };
        constexpr ImVec4 kBlack{ 0.0F, 0.0F, 0.0F, 1.0F };
        constexpr float kPrimaryPressedShade = 0.14F;
        constexpr ImVec4 kDangerPressed{ 0.80F, 0.30F, 0.26F, 1.0F };

        int KeepTab(ImGuiInputTextCallbackData*)
        {
            return 0;
        }

        bool FilledButton(const char* a_label, const ImVec2& a_size, const ImVec4& a_fill, const ImVec4& a_pressed,
            const ImVec4& a_text)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ a_fill.x, a_fill.y, a_fill.z, 0.90F });
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, a_fill);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, a_pressed);
            ImGui::PushStyleColor(ImGuiCol_Text, a_text);
            const bool pressed = ImGui::Button(a_label, a_size);
            ImGui::PopStyleColor(4);
            return pressed;
        }

        // The item spacing on either side is part of the gap. The item has no width of its own, which
        // would keep a window sized to its content from getting narrower.
        void DrawRule(float a_gapBelow)
        {
            const auto& style = ImGui::GetStyle();
            const auto thickness = (std::max)(style.WindowBorderSize, 1.0F);
            const auto above = GetRuleGap() - style.ItemSpacing.y;
            const auto position = ImGui::GetCursorScreenPos();
            const ImVec2 min{ position.x, position.y + above };
            const ImVec2 max{ min.x + ImGui::GetContentRegionAvail().x, min.y + thickness };
            ImGui::Dummy(ImVec2{ 0.0F, above + thickness + a_gapBelow - style.ItemSpacing.y });
            ImGui::GetWindowDrawList()->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Separator));
        }
    }

    float GetToggleWidth()
    {
        return std::floor(kToggleWidthFonts * ImGui::GetFontSize());
    }

    bool Toggle(const char* a_id, bool& a_value)
    {
        const auto fontSize = ImGui::GetFontSize();
        const auto frameHeight = ImGui::GetFrameHeight();
        const ImVec2 size{ GetToggleWidth(), std::floor(kToggleHeightFonts * fontSize) };
        const auto position = ImGui::GetCursorScreenPos();

        const bool pressed = ImGui::InvisibleButton(a_id, ImVec2{ size.x, frameHeight });
        if (pressed)
        {
            a_value = !a_value;
        }

        auto& place = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), a_value ? 1.0F : 0.0F);
        const float step = ImGui::GetIO().DeltaTime / kToggleSeconds;
        place = a_value ? (std::min)(place + step, 1.0F) : (std::max)(place - step, 0.0F);

        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 trackMin{ position.x, position.y + std::floor((frameHeight - size.y) * 0.5F) };
        const ImVec2 trackMax{ trackMin.x + size.x, trackMin.y + size.y };
        const float radius = size.y * 0.5F;
        const auto offTrack = Theme::Tint(hovered ? 0.20F : 0.13F);
        const auto onTrack = hovered ? Theme::GetAccent() : Theme::Accent(0.88F);
        auto& list = *ImGui::GetWindowDrawList();
        list.AddRectFilled(trackMin, trackMax, ImGui::GetColorU32(Theme::Mix(offTrack, onTrack, place)), radius);
        list.AddCircleFilled(ImVec2{ trackMin.x + radius + (size.x - size.y) * place, trackMin.y + radius },
            radius - kToggleKnobInsetFonts * fontSize,
            ImGui::GetColorU32(Theme::Mix(kToggleOffKnob, ImGui::GetStyleColorVec4(ImGuiCol_Text), place)));
        return pressed;
    }

    bool PrimaryButton(const char* a_label, const ImVec2& a_size)
    {
        const auto accent = Theme::GetAccent();
        return FilledButton(
            a_label, a_size, accent, Theme::Mix(accent, kBlack, kPrimaryPressedShade), Theme::GetOnAccent());
    }

    bool DangerButton(const char* a_label, const ImVec2& a_size)
    {
        return FilledButton(a_label, a_size, Theme::kNegative, kDangerPressed, Theme::kOnState);
    }

    bool IconButton(const char* a_id, Icon a_icon, float a_size, const IconStyle& a_style)
    {
        const auto size = a_size > 0.0F ? a_size : ImGui::GetFrameHeight();
        const auto position = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton(a_id, ImVec2{ size, size });
        const bool hovered = ImGui::IsItemHovered();

        auto& list = *ImGui::GetWindowDrawList();
        if (hovered)
        {
            list.AddRectFilled(position, ImVec2{ position.x + size, position.y + size },
                ImGui::GetColorU32(Theme::Tint(ImGui::IsItemActive() ? 0.16F : 0.10F)),
                ImGui::GetStyle().FrameRounding);
        }
        if (auto* const font = Fonts::GetLogo())
        {
            const auto glyph = std::round(a_style.glyphFonts * ImGui::GetFontSize());
            const auto inset = std::floor((size - glyph) * 0.5F);
            auto color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            if (hovered)
            {
                color = a_style.hoveredColor ? ImGui::GetColorU32(*a_style.hoveredColor)
                                             : ImGui::GetColorU32(ImGuiCol_Text);
            }
            list.AddText(font, glyph, ImVec2{ position.x + inset, position.y + inset }, color,
                a_icon == Icon::kClose ? kCloseGlyph : kResetGlyph);
        }
        return pressed;
    }

    bool SearchField(const char* a_id, std::span<char> a_buffer)
    {
        ImGui::SetNextItemWidth(-FLT_MIN);
        return ImGui::InputTextWithHint(
            a_id, Text::GetCString(Text::ID::kSearchHint), a_buffer.data(), a_buffer.size(),
            ImGuiInputTextFlags_CallbackCompletion, &KeepTab);
    }

    float GetRuleGap()
    {
        return std::floor(kRuleGapFonts * ImGui::GetFontSize());
    }

    void Rule()
    {
        DrawRule(GetRuleGap());
    }

    void RuleAboveRow()
    {
        DrawRule(GetRuleGap() - ImGui::GetStyle().FramePadding.y);
    }

    void GroupHeading(std::string_view a_name, bool a_gapAbove)
    {
        static std::string s_name;
        const auto& style = ImGui::GetStyle();
        if (a_gapAbove)
        {
            ImGui::Dummy(ImVec2{ 0.0F, style.ItemSpacing.y });
        }
        s_name.clear();
        UTF8Case::AppendUpper(s_name, a_name);
        ImGui::PushFont(Fonts::GetHeading(), style.FontSizeBase * kGroupScale);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(s_name.data(), s_name.data() + s_name.size());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    bool WindowTitle(const char* a_closeID, const char* a_title)
    {
        const auto top = ImGui::GetCursorPosY();
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::PushFont(Fonts::GetHeading(), ImGui::GetStyle().FontSizeBase * kWindowTitleScale);
        ImGui::TextUnformatted(a_title);
        const auto titleHeight = ImGui::GetTextLineHeight();
        ImGui::PopFont();
        const auto titleBottom = ImGui::GetCursorPosY();
        // Centered on the title, whose height alone places the rule under them.
        ImGui::SetCursorPos(ImVec2{
            right - ImGui::GetFrameHeight(), top + std::floor((titleHeight - ImGui::GetFrameHeight()) * 0.5F) });
        const bool closed = IconButton(a_closeID, Icon::kClose);
        ImGui::SetCursorPosY(titleBottom);
        Rule();
        return closed;
    }

    void MutedTextWrapped(const char* a_text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", a_text);
        ImGui::PopStyleColor();
    }

    float ItemText(std::string_view a_text)
    {
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        const ImVec4 clip{ min.x, min.y, max.x, max.y };
        const auto top = std::floor(min.y + (max.y - min.y - ImGui::GetTextLineHeight()) * 0.5F);
        ImGui::GetWindowDrawList()->AddText(nullptr, 0.0F, ImVec2{ min.x, top }, ImGui::GetColorU32(ImGuiCol_Text),
            a_text.data(), a_text.data() + a_text.size(), 0.0F, &clip);
        return top;
    }

    void AccentedText(std::string_view a_format, std::span<const std::string_view> a_arguments)
    {
        std::array<Text::Piece, 8> pieces;
        const auto count = Text::Split(a_format, pieces);
        for (std::size_t i = 0; i < count; ++i)
        {
            if (i > 0)
            {
                ImGui::SameLine(0.0F, 0.0F);
            }
            const auto argument = static_cast<std::size_t>(pieces[i].argument);
            const bool accented = pieces[i].argument >= 0 && argument < a_arguments.size();
            const auto text = accented ? a_arguments[argument] : pieces[i].text;
            if (accented)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::GetAccent());
            }
            ImGui::TextUnformatted(text.data(), text.data() + text.size());
            if (accented)
            {
                ImGui::PopStyleColor();
            }
        }
    }

    void StripedBox(ImDrawList& a_list, const ImVec2& a_min, const ImVec2& a_max, float a_strip, ImU32 a_stripColor,
        ImU32 a_bodyColor, float a_rounding)
    {
        // ImGui clamps a rect's rounding to its width, so a strip drawn as its own rect gets near-square
        // corners that stick out of the body's curve. Both halves are clipped from one rounded rect instead;
        // the seam is a whole pixel because backends truncate the scissor, and the outer clip edges leave
        // room for the anti-aliased fringe.
        const auto seam = std::floor(a_min.x + a_strip);
        a_list.PushClipRect(ImVec2{ a_min.x - 1.0F, a_min.y - 1.0F }, ImVec2{ seam, a_max.y + 1.0F }, true);
        a_list.AddRectFilled(a_min, a_max, a_stripColor, a_rounding);
        a_list.PopClipRect();
        a_list.PushClipRect(ImVec2{ seam, a_min.y - 1.0F }, ImVec2{ a_max.x + 1.0F, a_max.y + 1.0F }, true);
        a_list.AddRectFilled(a_min, a_max, a_bodyColor, a_rounding);
        a_list.PopClipRect();
    }
}
