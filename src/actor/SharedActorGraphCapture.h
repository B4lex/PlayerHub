#pragma once

#include "protocol/SharedActorState.h"
#include "protocol/Shot.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <optional>
#include <vector>

// The graph input events the local player's shared actors accept, and the shots they fire, queued in order
// for each roster's publisher.
namespace SharedActorGraphCapture
{
    struct Watched
    {
        const RE::IAnimationGraphManagerHolder* holder{ nullptr };
        Multiplayer::SharedActorID id{ 0 };
        Multiplayer::RosterKind kind{ Multiplayer::RosterKind::kEnemies };
    };

    struct Captured
    {
        Multiplayer::SharedActorID id{ 0 };
        RE::BSFixedString event;
        // Replaces the event.
        std::optional<Multiplayer::Shot> shot;
    };

    [[nodiscard]] const RE::IAnimationGraphManagerHolder* GetHolder(const RE::Actor& a_actor);

    // Game thread: the kind's actors whose accepted graph input and shots are queued. An empty list stops the
    // kind's capture and clears its queue.
    void SetWatched(Multiplayer::RosterKind a_kind, std::vector<Watched> a_watched);

    // Any thread: the Character graph input hook calls it for an event the graph of an actor that
    // is not remote accepted.
    void Observe(const RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName);
    // Any thread: ShotCapture calls it for a shot of an actor other than the player.
    void ObserveShot(const RE::IAnimationGraphManagerHolder* a_holder, const Multiplayer::Shot& a_shot);

    // Game thread: moves the kind's queued events and shots, in order, to the end of a_events; returns how many
    // were dropped since the last call because the queue was full.
    std::size_t Drain(Multiplayer::RosterKind a_kind, std::vector<Captured>& a_events);
}
