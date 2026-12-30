#pragma once

#include "network/ServerClient.h"
#include "sync/PeerState.h"

#include <RE/Skyrim.h>

// The party's doors and mechanisms: sends what the local player's side used, moves the local copies
// of what the members used, and hands a leader's to the members it meets.
namespace MechanismSync
{
    // Game thread.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // Game thread, after PartySync::Sync, so the party is this pass's.
    void Sync(const Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
}
