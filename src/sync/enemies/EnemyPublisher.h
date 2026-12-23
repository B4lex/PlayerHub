#pragma once

#include "network/ServerClient.h"
#include "protocol/EnemyState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>

// A party leader's side of shared enemies: while the server names an audience, it shares the
// hostile actors its game has loaded near it with the members near it.
namespace EnemyPublisher
{
    struct Enemy
    {
        RE::NiPointer<RE::Actor> actor;
        // Its EnemyInfo.level, by which the members measured their hits on it.
        std::uint16_t level{ 1 };
    };

    void RegisterEventSinks();

    // Game thread.
    void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes);
    // Every pass the game advances, after PartySync::Sync; without a player too.
    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
    // Every main-loop pass the game does not advance, which the sync pass skips.
    void SyncPaused();

    // Game thread.
    [[nodiscard]] bool IsSharing();
    [[nodiscard]] std::optional<Enemy> FindEnemy(Multiplayer::EnemyID a_id);
}
