#pragma once

#include "network/ServerClient.h"
#include "protocol/SharedActorState.h"
#include "sync/sharedactors/SharedActorPublisher.h"

#include <RE/Skyrim.h>

#include <optional>

// The owner's side of companions: the local player's summons and followers, shared as a
// SharedActorPublisher::Roster with the party members near it.
namespace CompanionPublisher
{
    // Game thread.
    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes);
    // Every pass the game advances; without a player too.
    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
    // Every main-loop pass the game does not advance, which the sync pass skips.
    void SyncPaused();

    [[nodiscard]] std::optional<SharedActorPublisher::SharedActor> FindCompanion(Multiplayer::SharedActorID a_id);
}
