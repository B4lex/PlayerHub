#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace UI
{
    // A line of text pieces measured before it is drawn, so it can be centered. The pieces'
    // text must outlive the line.
    class PromptLine
    {
    public:
        PromptLine() = default;
        PromptLine(const PromptLine&) = delete;
        PromptLine& operator=(const PromptLine&) = delete;

        enum class Tone
        {
            kNormal,
            kAccent,
            kDisabled
        };

        // a_minimumWidth keeps the piece's width while its text changes, as a countdown's does.
        void Add(std::string_view a_text, Tone a_tone, float a_gap, float a_minimumWidth = 0.0F);

        // The format's text, with a_name in the accent color where the format has its field.
        void AddMessage(std::string_view a_format, std::string_view a_name);

        // The key's label in the accent color and the action's text; nothing for an unbound key.
        void AddKey(std::uint32_t a_key, std::string_view a_action);

        // The seconds left of a_total, once per line.
        void AddCountdown(std::uint32_t a_seconds, float a_total);

        [[nodiscard]] float GetWidth() const;
        [[nodiscard]] bool IsEmpty() const { return count == 0; }

        // Centered in a_width from the cursor.
        void Draw(float a_width) const;

    private:
        struct Piece
        {
            std::string_view text;
            Tone tone{ Tone::kNormal };
            // Space before the piece.
            float gap{ 0.0F };
            float width{ 0.0F };
        };

        std::string countdown;
        std::array<Piece, 8> pieces{};
        std::size_t count{ 0 };
    };

    // The message line, a gap, and the hints line, each centered on the wider of the two.
    void DrawPromptLines(const PromptLine& a_message, const PromptLine& a_hints);
}
