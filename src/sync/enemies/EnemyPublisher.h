#pragma once

#include "network/ServerClient.h"
#include "protocol/SharedActorState.h"
#include "sync/sharedactors/SharedActorPublisher.h"

#include <RE/Skyrim.h>

#include <optional>

// A party leader's side of shared enemies: which actors its game has loaded near it are shared, as a
// SharedActorPublisher::Roster, with the members near it.
namespace EnemyPublisher
{
    void RegisterEventSinks();

    // Game thread.
    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes);
    // Every pass the game advances, after PartySync::Sync; without a player too.
    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
    // Every main-loop pass the game does not advance, which the sync pass skips.
    void SyncPaused();

    // Game thread.
    [[nodiscard]] bool IsSharing();
    [[nodiscard]] std::optional<SharedActorPublisher::SharedActor> FindEnemy(Multiplayer::SharedActorID a_id);
}
