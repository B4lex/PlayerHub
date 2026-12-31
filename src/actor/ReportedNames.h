#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Names already logged, so each is logged once, and only the first kMaximum of them.
class ReportedNames
{
public:
    // Whether a_name is to be logged now.
    [[nodiscard]] bool Add(std::string_view a_name)
    {
        if (_names.size() >= kMaximum || std::ranges::contains(_names, a_name))
        {
            return false;
        }
        _names.emplace_back(a_name);
        return true;
    }

private:
    static constexpr std::size_t kMaximum = 32;

    std::vector<std::string> _names;
};
