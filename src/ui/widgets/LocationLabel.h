#pragma once

#include <imgui.h>

#include <cfloat>
#include <optional>
#include <string>

// Where a player is, after the logo font's location pin in the accent.
namespace UI::LocationLabel
{
    // A name found by Forms::GetLocationName, or that the location is unknown for an empty one and that
    // the player is out of the world for none. Lives as long as a_location and the language's texts.
    [[nodiscard]] const char* GetText(const std::optional<std::string>& a_location);

    // Of the pin as tall as the current font's digits; 0 without the logo font.
    [[nodiscard]] float GetPinWidth();

    // From the top of a line in the current font to its baseline.
    [[nodiscard]] float GetBaseline();

    // From the top of a line in the current font to the height its names look centered at.
    [[nodiscard]] float GetMiddle();

    // Its tip is on the baseline of the text line that starts at a_lineMin.
    void DrawPin(const ImVec2& a_lineMin);

    // As an item, cut with an ellipsis to a_maximumWidth. Whether it was cut.
    bool DrawName(const char* a_text, const ImVec4& a_color, float a_maximumWidth = FLT_MAX);

    // The pin and the text after it.
    void Draw(const char* a_text, const ImVec4& a_color);
}
