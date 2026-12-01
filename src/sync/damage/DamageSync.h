#pragma once

#include "network/ServerClient.h"
#include "sync/PeerState.h"

#include <RE/Skyrim.h>

// Party damage: sends the local player's captured party hits and applies the hits
// party members dealt it.
namespace DamageSync
{
    // Game thread.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // Game thread, after PartySync::Sync, so the party is this pass's.
    void Sync(Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld);
}
