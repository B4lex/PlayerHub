#pragma once

#include "protocol/Session.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Network::PlayerFilterStore
{
    // A player's voice volume in percent.
    inline constexpr std::uint8_t kDefaultVolume = 100;
    inline constexpr std::uint8_t kMaximumVolume = 200;

    struct Entry
    {
        Multiplayer::SessionID session{ 0 };
        std::string name;
        bool friended{ false };
        bool muted{ false };
        bool vanished{ false };
        std::uint8_t volume{ kDefaultVolume };
    };

    // An entry with nothing set is dropped.
    [[nodiscard]] bool IsKept(const Entry& a_entry);

    void Copy(std::string_view a_server, std::vector<Entry>& a_entries);

    void CopyVanished(std::string_view a_server, std::vector<Multiplayer::SessionID>& a_sessions);

    bool Save(std::string_view a_server, const Entry& a_entry);
}
