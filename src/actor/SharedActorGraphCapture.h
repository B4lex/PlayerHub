#pragma once

#include "protocol/SharedActorState.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <vector>

// The graph input events the local player's shared actors accept, queued in order for each roster's
// publisher.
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
    };

    [[nodiscard]] const RE::IAnimationGraphManagerHolder* GetHolder(const RE::Actor& a_actor);

    // Game thread: the kind's actors whose accepted graph input is queued. An empty list stops the
    // kind's capture and clears its queue.
    void SetWatched(Multiplayer::RosterKind a_kind, std::vector<Watched> a_watched);

    // Any thread: the Character graph input hook calls it for an event the graph of an actor that
    // is not remote accepted.
    void Observe(const RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName);

    // Game thread: moves the kind's queued events, in order, to the end of a_events; returns how many
    // were dropped since the last call because the queue was full.
    std::size_t Drain(Multiplayer::RosterKind a_kind, std::vector<Captured>& a_events);
}
