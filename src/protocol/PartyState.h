#pragma once

#include "protocol/ChatMessage.h"
#include "protocol/FormReference.h"
#include "protocol/Session.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <variant>
#include <vector>

namespace Multiplayer
{
    using PartyID = std::uint32_t;
    using PartyInviteID = std::uint32_t;

    // The nanopb max_count of PartyState.members and the server's validate.MaximumPartyMembers.
    inline constexpr std::size_t kMaximumPartyMembers = 5;
    // Health travels in per mille of the maximum.
    inline constexpr std::uint16_t kMaximumPartyHealth = 1000;
    // The server's validate.MaximumHealthPoints, for a maximum health in whole points.
    inline constexpr std::uint32_t kMaximumHealthPoints = 1'000'000;
    // The server's validate.MaximumEnemyHealth.
    inline constexpr std::uint8_t kMaximumEnemyHealth = 100;

    enum class PartyInviteCloseReason : std::uint8_t
    {
        kAccepted = 1,
        kDeclined,
        kExpired,
        kBusy,
        kFull,
        kUnavailable,
        kCancelled,
        kDisconnected
    };

    [[nodiscard]] constexpr const char* GetPartyInviteCloseReasonName(PartyInviteCloseReason a_reason) noexcept
    {
        switch (a_reason)
        {
            case PartyInviteCloseReason::kAccepted:
                return "accepted";
            case PartyInviteCloseReason::kDeclined:
                return "declined";
            case PartyInviteCloseReason::kExpired:
                return "expired";
            case PartyInviteCloseReason::kBusy:
                return "busy";
            case PartyInviteCloseReason::kFull:
                return "full";
            case PartyInviteCloseReason::kUnavailable:
                return "unavailable";
            case PartyInviteCloseReason::kCancelled:
                return "cancelled";
            case PartyInviteCloseReason::kDisconnected:
                return "disconnected";
        }
        return "unknown";
    }

    enum class PartyChange : std::uint8_t
    {
        kNone,
        kJoined,
        kLeft,
        kKicked,
        kDisconnected,
        kReconnected,
        kTimedOut,
        kDisbanded
    };

    [[nodiscard]] constexpr const char* GetPartyChangeName(PartyChange a_change) noexcept
    {
        switch (a_change)
        {
            case PartyChange::kNone:
                return "none";
            case PartyChange::kJoined:
                return "joined";
            case PartyChange::kLeft:
                return "left";
            case PartyChange::kKicked:
                return "kicked";
            case PartyChange::kDisconnected:
                return "disconnected";
            case PartyChange::kReconnected:
                return "reconnected";
            case PartyChange::kTimedOut:
                return "timed out";
            case PartyChange::kDisbanded:
                return "disbanded";
        }
        return "unknown";
    }

    enum class FriendlyFire : std::uint8_t
    {
        // The server does not allow party damage.
        kUnavailable,
        kOff,
        kOn
    };

    [[nodiscard]] constexpr const char* GetFriendlyFireName(FriendlyFire a_state) noexcept
    {
        switch (a_state)
        {
            case FriendlyFire::kUnavailable:
                return "unavailable";
            case FriendlyFire::kOff:
                return "off";
            case FriendlyFire::kOn:
                return "on";
        }
        return "unknown";
    }

    struct PartyMember
    {
        // playerID is 0 while the member is disconnected and its seat is kept.
        PlayerIdentity player;
        std::uint16_t health{ kMaximumPartyHealth };
        // Whole points; 0 until the member sends it.
        std::uint32_t maximumHealth{ 0 };
        // 0 until the member sends its appearance.
        std::uint16_t level{ 0 };
        // Empty until the member sends its appearance.
        FormReference race;
        // Its latest Context's; all empty while it is out of the world or disconnected.
        FormReference interiorCell;
        FormReference worldspace;
        FormReference location;
    };

    struct PartyInvite
    {
        PartyInviteID id{ 0 };
        PlayerIdentity sender;
        PlayerIdentity recipient;
        // Set by the transport when the local player sent the invitation.
        bool outgoing{ false };
    };

    // An ID of 0 refuses the local player's oldest unanswered request.
    struct PartyInviteClose
    {
        PartyInviteID id{ 0 };
        PartyInviteCloseReason reason{ PartyInviteCloseReason::kCancelled };
    };

    // The local player's whole party after a change; an ID of 0 when it is in none.
    struct PartyState
    {
        PartyID id{ 0 };
        SessionID leader{ 0 };
        // In joining order, the leader first.
        std::vector<PartyMember> members;
        PartyChange change{ PartyChange::kNone };
        SessionID subject{ 0 };
        FriendlyFire friendlyFire{ FriendlyFire::kUnavailable };
        bool sharedTime{ false };
        bool sharedWeather{ false };
        bool sharedEnemies{ false };
        // Extra health of the leader's enemies for each other connected member, in percent.
        std::uint8_t enemyHealth{ 0 };
        bool sharedMechanisms{ false };

        [[nodiscard]] const PartyMember* FindMember(SessionID a_session) const
        {
            const auto found = std::ranges::find(
                members, a_session, [](const PartyMember& a_member) { return a_member.player.session; });
            return found != members.end() ? std::addressof(*found) : nullptr;
        }
    };

    // How many times its own health an enemy of the leader counts for.
    [[nodiscard]] inline float GetEnemyHealthFactor(const PartyState& a_party)
    {
        const auto connected = std::ranges::count_if(
            a_party.members, [](const PartyMember& a_member) { return a_member.player.playerID != 0; });
        if (!a_party.sharedEnemies || connected < 2)
        {
            return 1.0F;
        }
        return 1.0F + static_cast<float>(connected - 1) * static_cast<float>(a_party.enemyHealth) / 100.0F;
    }

    // The leader's settings for its party, all of them in each message.
    struct PartySettings
    {
        bool friendlyFire{ false };
        bool sharedTime{ false };
        bool sharedWeather{ false };
        bool sharedEnemies{ false };
        std::uint8_t enemyHealth{ 0 };
        bool sharedMechanisms{ false };
    };

    struct PartyVitals
    {
        SessionID session{ 0 };
        std::uint16_t health{ kMaximumPartyHealth };
        std::uint32_t maximumHealth{ 0 };
    };

    // A weather's classification, by its lowest flag.
    enum class WeatherClass : std::uint8_t
    {
        kNone,
        kPleasant,
        kCloudy,
        kRainy,
        kSnow
    };

    inline constexpr float kHoursPerDay = 24.0F;

    // The leader's time of day, and its weather while outdoors.
    struct PartyEnvironment
    {
        // 0 to below kHoursPerDay.
        float hour{ 0.0F };
        // Empty while the leader is indoors, with the weather empty and kNone.
        FormReference worldspace;
        // Empty for a weather without a plugin.
        FormReference weather;
        WeatherClass weatherClass{ WeatherClass::kNone };
    };

    [[nodiscard]] inline bool IsValidPartyEnvironment(const PartyEnvironment& a_environment)
    {
        if (!std::isfinite(a_environment.hour) || a_environment.hour < 0.0F || a_environment.hour >= kHoursPerDay
            || a_environment.weatherClass > WeatherClass::kSnow)
        {
            return false;
        }
        if (a_environment.worldspace.IsEmpty())
        {
            return a_environment.weather.IsEmpty() && a_environment.weatherClass == WeatherClass::kNone;
        }
        return IsValidFormReference(a_environment.worldspace, false) && IsValidFormReference(a_environment.weather, true);
    }

    // The answer to a teleport request: where the member stands.
    struct PartyDestination
    {
        SessionID session{ 0 };
        // At most one of the two; neither when the member cannot be teleported to.
        FormReference interiorCell;
        FormReference worldspace;
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
        // Radians.
        float heading{ 0.0F };

        [[nodiscard]] bool HasSpace() const noexcept { return !interiorCell.IsEmpty() || !worldspace.IsEmpty(); }
    };

    using PartyEvent
        = std::variant<PartyInvite, PartyInviteClose, PartyState, PartyVitals, PartyEnvironment, PartyDestination>;
}
