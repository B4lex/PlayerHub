#pragma once

#include "network/ServerClient.h"
#include "sync/PeerState.h"

#include <RE/Skyrim.h>

// Party object destruction: sends the destruction stages the local player's side reached, and
// moves the local copies of objects to the stages party members' sides reached.
namespace DestructionSync
{
    // Game thread.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // Game thread, after PartySync::Sync, so the party is this pass's.
    void Sync(Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
}
