#pragma once

#include <string_view>

namespace Text
{
    [[nodiscard]] constexpr std::string_view Trim(std::string_view a_text, std::string_view a_space = " \t\r\n")
    {
        const auto first = a_text.find_first_not_of(a_space);
        if (first == std::string_view::npos)
        {
            return {};
        }
        return a_text.substr(first, a_text.find_last_not_of(a_space) - first + 1);
    }
}
