#pragma once

#include "protocol/EnemyState.h"

#include <RE/Skyrim.h>

#include <cstddef>
#include <vector>

// The graph input events a party leader's shared enemies accept, queued in order for the publisher.
namespace EnemyGraphCapture
{
    struct Watched
    {
        const RE::IAnimationGraphManagerHolder* holder{ nullptr };
        Multiplayer::EnemyID id{ 0 };
    };

    struct Captured
    {
        Multiplayer::EnemyID id{ 0 };
        RE::BSFixedString event;
    };

    [[nodiscard]] const RE::IAnimationGraphManagerHolder* GetHolder(const RE::Actor& a_actor);

    // Game thread: the actors whose accepted graph input is queued. An empty list stops the
    // capture and clears the queue.
    void SetWatched(std::vector<Watched> a_watched);

    // Any thread: the Character graph input hook calls it for an event the graph of an actor that
    // is not remote accepted.
    void Observe(const RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName);

    // Game thread: moves the queued events, in order, to the end of a_events; returns how many were
    // dropped since the last call because the queue was full.
    std::size_t Drain(std::vector<Captured>& a_events);
}
