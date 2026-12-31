#pragma once

#include "protocol/SharedActorState.h"

#include <RE/Skyrim.h>

// Party members and their companions as every member's game knows them, by session and companion ID, and
// the actor each one is in this world.
namespace PartyActors
{
    // Game thread: empty for an actor that is neither, and for a companion no member is shown.
    [[nodiscard]] Multiplayer::PartyActor Identify(const RE::Actor& a_actor);
    // Game thread: the local player, its companion, or a stand-in; null while it is not in this world.
    [[nodiscard]] RE::NiPointer<RE::TESObjectREFR> Resolve(const Multiplayer::PartyActor& a_actor);
}
