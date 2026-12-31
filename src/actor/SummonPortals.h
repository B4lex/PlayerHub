#pragma once

#include <RE/Skyrim.h>

// The portals a conjured creature comes and goes through, which a stand-in, spawned and removed as an
// ordinary actor, does not bring by itself.
namespace SummonPortals
{
    // Game thread.
    void PlayArrival(RE::Actor& a_actor);
    void PlayDeparture(RE::Actor& a_actor);
}
