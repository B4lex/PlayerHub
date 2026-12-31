#pragma once

#include "protocol/AppearanceState.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace UI
{
    // The search field over a list of names, each folded by ChatRoster::FoldName.
    class NameSearch
    {
    public:
        // As high as the chat's filters. Whether the text changed.
        bool Draw(const char* a_id);

        void Clear();

        [[nodiscard]] bool IsEmpty() const { return folded.empty(); }

        [[nodiscard]] bool Matches(std::string_view a_folded) const { return a_folded.contains(folded); }

        // The indices of the rows that match by their folded name.
        template <class Row>
        void Filter(const std::vector<Row>& a_rows, std::vector<std::uint32_t>& a_matches) const
        {
            a_matches.clear();
            for (std::uint32_t index = 0; index < a_rows.size(); ++index)
            {
                if (Matches(a_rows[index].folded))
                {
                    a_matches.push_back(index);
                }
            }
        }

    private:
        std::array<char, Multiplayer::PlayerAppearance::kMaximumNameLength + 1> text{};
        std::string folded;
    };
}
