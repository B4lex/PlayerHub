#include "network/ServerKey.h"
#include "config/PluginConfig.h"
#include "text/ASCIICase.h"

#include <cstdint>
#include <format>

namespace Network
{
    namespace
    {
        const Config::ServerAddress& GetOfficialAddress()
        {
            static const auto address = Config::GetDefaultServerAddress();
            return address;
        }
    }

    // A custom server's URL keys its lines in PlayerHub.session and PlayerHub.players, so it leaves out
    // the scheme's own port, as a URL is usually written, and stays the same however the port was entered.
    std::string ToWebSocketURL(const Config::ServerAddress& a_address)
    {
        const std::string_view scheme = a_address.tls ? "wss" : "ws";
        const std::uint16_t schemePort = a_address.tls ? 443 : 80;
        return a_address.port == schemePort ? std::format("{}://{}/ws", scheme, a_address.host)
                                            : std::format("{}://{}:{}/ws", scheme, a_address.host, a_address.port);
    }

    std::string ToServerKey(const Config::ServerAddress& a_address)
    {
        return a_address == GetOfficialAddress() ? std::string{ kOfficialServerKey } : ToWebSocketURL(a_address);
    }

    std::string_view DescribeServer(std::string_view a_server)
    {
        return a_server == kOfficialServerKey ? "the official server" : "a custom server";
    }

    bool IsLegacyOfficialServerKey(std::string_view a_server)
    {
        // Earlier releases keyed the official server by its URL. Only the host is compared: any scheme
        // and port on the current or the legacy official host counts.
        constexpr std::string_view legacyAddress = PLAYERHUB_LEGACY_SERVER_ADDRESS;
        constexpr std::string_view legacyHost = legacyAddress.substr(0, legacyAddress.find(':'));
        for (const std::string_view prefix : { "ws://", "wss://" })
        {
            if (a_server.starts_with(prefix))
            {
                a_server.remove_prefix(prefix.size());
                const auto host = a_server.substr(0, a_server.find_first_of(":/"));
                return ASCIICase::Equals(host, GetOfficialAddress().host)
                    || (!legacyHost.empty() && ASCIICase::Equals(host, legacyHost));
            }
        }
        return false;
    }
}
