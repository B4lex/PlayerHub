#pragma once

#include "actor/HitCapture.h"
#include "network/ServerClient.h"
#include "protocol/Session.h"
#include "protocol/SharedActorState.h"

#include <RE/Skyrim.h>

#include <vector>

// The other party members' companions near the local player, shown as stand-ins: a roster per owner whose
// scope the local player is in.
namespace CompanionMirror
{
    // Game thread, after EnemyMirror::QueueNetworkChanges: moves its rosters' events out.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // Every pass the game advances; without a player too.
    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
    // Every pass while the game is paused.
    void SyncPaused();

    // Game thread: the live stand-ins the leader's enemies fight, and their handles for Precision.
    void AppendHitTargets(std::vector<HitCapture::Target>& a_targets, std::vector<RE::ActorHandle>& a_handles);
    // Game thread: the live stand-in of a member's companion, which applies its hits on the local
    // leader's enemies, or null.
    [[nodiscard]] RE::NiPointer<RE::Actor> FindStandIn(
        Multiplayer::SessionID a_owner, Multiplayer::SharedActorID a_companion);

    // kPreLoadGame, before Skyrim starts tearing the world down.
    void OnGameLoadStarted();

    // Before the save writer runs, and on the first pass after it.
    void OnGameSave();
    void RestoreAfterSave();
}
