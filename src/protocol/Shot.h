#pragma once

#include "protocol/Offset.h"

namespace Multiplayer
{
    // An arrow or bolt an actor's bow or crossbow launched.
    struct Shot
    {
        // Its direction, as a projectile's data.angle: radians, a positive pitch looking down.
        float pitch{ 0.0F };
        float heading{ 0.0F };
        // Of a full draw, above 0; Skyrim scales the projectile's speed by it.
        float power{ 1.0F };
        // Where it left, from the shooter.
        Offset origin{};
    };
}
