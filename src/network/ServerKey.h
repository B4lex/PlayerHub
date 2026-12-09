#pragma once

#include <string>
#include <string_view>

namespace Config
{
    struct ServerAddress;
}

namespace Network
{
    inline constexpr std::string_view kOfficialServerKey = "official";

    [[nodiscard]] std::string ToWebSocketURL(const Config::ServerAddress& a_address);

    [[nodiscard]] std::string ToServerKey(const Config::ServerAddress& a_address);

    [[nodiscard]] std::string_view DescribeServer(std::string_view a_server);

    // One-time migration of the official server's lines from its URL to kOfficialServerKey; remove it
    // with its callers and the legacy_server_address xmake option in the release after the one that
    // introduced the key.
    [[nodiscard]] bool IsLegacyOfficialServerKey(std::string_view a_server);
}
