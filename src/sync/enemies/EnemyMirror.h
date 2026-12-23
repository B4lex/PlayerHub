#pragma once

#include "actor/HitCapture.h"
#include "network/ServerClient.h"
#include "protocol/EnemyState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <vector>

// A party member's side of shared enemies: while in a party, its own hostile actors and followers
// are held out of play; while in its leader's enemy scope, the leader's enemies are shown as
// stand-ins.
namespace EnemyMirror
{
    void RegisterEventSinks();

    // Game thread, after EnemyPublisher::QueueNetworkChanges: moves the enemy events out.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // Every pass the game advances; without a player too.
    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
    // Every pass while the game is paused.
    void SyncPaused();

    // Game thread: the live stand-ins the local player's hits on are sent to the leader, and their
    // handles for Precision.
    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles);
    // Game thread: the leader's enemies are frozen in its paused game, so hits on them are dropped.
    [[nodiscard]] bool IsPaused();
    // Game thread: the local player's hit on a_id went to the leader.
    void OnHitSent(Multiplayer::EnemyID a_id);

    struct Attacker
    {
        RE::NiPointer<RE::Actor> standIn;
        // Its EnemyInfo.level, by which the leader measured its hits.
        std::uint16_t level{ 1 };
    };
    // Game thread: the live stand-in of a_id, which applies its hits on the local player.
    [[nodiscard]] std::optional<Attacker> FindAttacker(Multiplayer::EnemyID a_id);

    // kPreLoadGame, before Skyrim starts tearing the world down.
    void OnGameLoadStarted();

    // Before the save writer runs, and on the first pass after it.
    void OnGameSave();
    void RestoreAfterSave();
}
