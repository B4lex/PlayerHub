#pragma once

#include "protocol/FormReference.h"
#include "protocol/Session.h"

#include <cstdint>

namespace Multiplayer
{
    // ObjectDestruction.health is per mille of the object's maximum; the server's
    // validate.MaximumObjectHealth.
    inline constexpr std::uint16_t kMaximumObjectHealth = 1000;

    // A destructible object a party member's side damaged reached a new destruction stage in the
    // member's world.
    struct ObjectDestruction
    {
        // The sender's; 0 from the local player.
        SessionID session{ 0 };
        FormReference object;
        // 0 only when the object has no health left.
        std::uint16_t health{ 0 };
    };

    [[nodiscard]] inline bool IsValidObjectDestruction(const ObjectDestruction& a_destruction)
    {
        return IsValidFormReference(a_destruction.object, false) && a_destruction.health <= kMaximumObjectHealth;
    }
}
