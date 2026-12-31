#include "ui/widgets/PromptLine.h"
#include "config/SettingsSchema.h"
#include "text/Text.h"
#include "ui/Theme.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace UI
{
    namespace
    {
        constexpr float kHintGapFonts = 0.5F;
    }

    void PromptLine::Add(std::string_view a_text, Tone a_tone, float a_gap, float a_minimumWidth)
    {
        if (count == pieces.size())
        {
            return;
        }
        const auto textWidth = ImGui::CalcTextSize(a_text.data(), a_text.data() + a_text.size()).x;
        pieces[count++]
            = Piece{ .text = a_text, .tone = a_tone, .gap = a_gap, .width = (std::max)(textWidth, a_minimumWidth) };
    }

    void PromptLine::AddMessage(std::string_view a_format, std::string_view a_name)
    {
        std::array<Text::Piece, 4> split;
        const auto parts = Text::Split(a_format, split);
        for (std::size_t i = 0; i < parts; ++i)
        {
            const bool name = split[i].argument == 0;
            Add(name ? a_name : split[i].text, name ? Tone::kAccent : Tone::kNormal, 0.0F);
        }
    }

    void PromptLine::AddKey(std::uint32_t a_key, std::string_view a_action)
    {
        const auto key = Config::FormatKeyLabel(a_key);
        if (key.empty())
        {
            return;
        }
        Add(key, Tone::kAccent, count == 0 ? 0.0F : ImGui::GetStyle().ItemSpacing.x);
        Add(a_action, Tone::kNormal, ImGui::CalcTextSize(" ").x);
    }

    void PromptLine::AddCountdown(std::uint32_t a_seconds, float a_total)
    {
        // Short enough for the small-string buffer, so no allocation per frame.
        countdown = Text::Format(Text::ID::kPromptSeconds, a_seconds);
        const auto longest = Text::Format(Text::ID::kPromptSeconds, static_cast<std::uint32_t>(std::ceil(a_total)));
        // Laid out at the width of the longest count, so the centered line does not shift
        // as the count loses a digit.
        Add(countdown, Tone::kDisabled, count == 0 ? 0.0F : ImGui::GetStyle().ItemSpacing.x,
            ImGui::CalcTextSize(longest.c_str()).x);
    }

    float PromptLine::GetWidth() const
    {
        float width = 0.0F;
        for (std::size_t i = 0; i < count; ++i)
        {
            width += pieces[i].gap + pieces[i].width;
        }
        return width;
    }

    void PromptLine::Draw(float a_width) const
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((a_width - GetWidth()) * 0.5F));
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& piece = pieces[i];
            if (i > 0)
            {
                ImGui::SameLine(0.0F, piece.gap);
            }
            if (piece.tone != Tone::kNormal)
            {
                ImGui::PushStyleColor(ImGuiCol_Text,
                    piece.tone == Tone::kAccent ? Theme::GetAccent() : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }
            ImGui::TextUnformatted(piece.text.data(), piece.text.data() + piece.text.size());
            if (piece.tone != Tone::kNormal)
            {
                ImGui::PopStyleColor();
            }
            const auto drawn = ImGui::GetItemRectSize().x;
            if (piece.width > drawn)
            {
                ImGui::SameLine(0.0F, 0.0F);
                ImGui::Dummy(ImVec2{ piece.width - drawn, 0.0F });
            }
        }
    }

    void DrawPromptLines(const PromptLine& a_message, const PromptLine& a_hints)
    {
        const auto width = (std::max)(a_message.GetWidth(), a_hints.GetWidth());
        a_message.Draw(width);
        ImGui::Dummy(ImVec2{ 0.0F, std::floor(kHintGapFonts * ImGui::GetFontSize()) });
        a_hints.Draw(width);
    }
}
