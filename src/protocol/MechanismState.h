#pragma once

#include "protocol/FormReference.h"
#include "protocol/Session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Multiplayer
{
    // The nanopb max_count and max_size in messages.options and the server's validate constants.
    inline constexpr std::size_t kMaximumMechanismScripts = 4;
    inline constexpr std::size_t kMaximumScriptNameLength = 64;
    inline constexpr std::size_t kMaximumScriptStateLength = 32;

    enum class DoorState : std::uint8_t
    {
        // Not a door, or a door that leads to another space.
        kNone,
        kClosed,
        kOpen
    };

    struct MechanismScript
    {
        std::string name;
        std::string state;

        bool operator==(const MechanismScript&) const = default;
    };

    // A door, lever, gate, or puzzle piece as it stands in a party member's world.
    struct MechanismState
    {
        // The sender's; 0 from the local player.
        SessionID session{ 0 };
        // From the local player: the one member it is for; 0 for all others.
        SessionID recipient{ 0 };
        FormReference object;
        // The scripts are then in the states it was activated from, and otherwise in those they
        // settled in.
        bool activated{ false };
        DoorState door{ DoorState::kNone };
        bool unlocked{ false };
        std::vector<MechanismScript> scripts;
    };

    // A Papyrus script's or state's name.
    [[nodiscard]] inline bool IsValidScriptText(std::string_view a_text, std::size_t a_maximumLength)
    {
        return !a_text.empty() && a_text.size() <= a_maximumLength
            && std::ranges::all_of(a_text, [](char a_character) { return a_character > ' ' && a_character <= '~'; });
    }

    [[nodiscard]] inline bool IsValidMechanismState(const MechanismState& a_state)
    {
        return IsValidFormReference(a_state.object, false) && a_state.door <= DoorState::kOpen
            && a_state.scripts.size() <= kMaximumMechanismScripts
            && std::ranges::all_of(a_state.scripts,
                [](const MechanismScript& a_script) {
                    return IsValidScriptText(a_script.name, kMaximumScriptNameLength)
                        && IsValidScriptText(a_script.state, kMaximumScriptStateLength);
                })
            && (a_state.activated || a_state.door != DoorState::kNone || a_state.unlocked || !a_state.scripts.empty());
    }
}
