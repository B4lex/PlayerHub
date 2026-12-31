#pragma once

#include "protocol/FormReference.h"

#include <optional>
#include <string>

namespace Forms
{
    // The local name of where a player's context says it is. Empty when none of its forms has a
    // name in the local load order, unset when it names none, as out of the world.
    [[nodiscard]] std::optional<std::string> GetLocationName(const Multiplayer::FormReference& a_interiorCell,
        const Multiplayer::FormReference& a_worldspace, const Multiplayer::FormReference& a_location);
}
