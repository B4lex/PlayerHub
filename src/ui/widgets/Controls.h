#pragma once

#include <imgui.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace UI::Controls
{
    enum class Icon : std::uint8_t
    {
        kClose,
        kReset
    };

    bool Toggle(const char* a_id, bool& a_value);
    [[nodiscard]] float GetToggleWidth();

    bool PrimaryButton(const char* a_label, const ImVec2& a_size = ImVec2{ 0.0F, 0.0F });

    bool DangerButton(const char* a_label, const ImVec2& a_size = ImVec2{ 0.0F, 0.0F });

    struct IconStyle
    {
        float glyphFonts{ 0.75F };
        // The text color when null.
        const ImVec4* hoveredColor{ nullptr };
    };

    // A square of a_size, the frame height when 0.
    bool IconButton(const char* a_id, Icon a_icon, float a_size = 0.0F, const IconStyle& a_style = {});

    // A full-width text field with a "Search" hint. It keeps Tab, which would
    // otherwise move the keyboard to the next item.
    bool SearchField(const char* a_id, std::span<char> a_buffer);

    // Between a rule and what is next to it, the same on both sides.
    [[nodiscard]] float GetRuleGap();

    // A line across the content, GetRuleGap() from the items before and after it.
    void Rule();

    // A rule before a row that centers its text in a frame, with the gap measured to the text.
    void RuleAboveRow();

    // A group's name in muted capitals, over its rows. a_gapAbove sets it apart from what is above it.
    void GroupHeading(std::string_view a_name, bool a_gapAbove);

    // A window's heading with a close button at the end of its row, and a rule under them. Whether the
    // button was pressed.
    bool WindowTitle(const char* a_closeID, const char* a_title);

    void MutedTextWrapped(const char* a_text);

    // The last item's text, cut off at its right edge. The top of the text on screen.
    float ItemText(std::string_view a_text);

    // A text format on one line, with each field's argument in the accent color.
    void AccentedText(std::string_view a_format, std::span<const std::string_view> a_arguments);

    void StripedBox(ImDrawList& a_list, const ImVec2& a_min, const ImVec2& a_max, float a_strip, ImU32 a_stripColor,
        ImU32 a_bodyColor, float a_rounding);
}
