#pragma once

#include "protocol/Shot.h"

#include <RE/Skyrim.h>

#include <vector>

struct RemoteActor;

// The arrows and bolts a remote actor's stand-in launches for its source's shots. They fly and stick as
// Skyrim's own but harm nothing: the source's own arrow sends its hits.
namespace ArrowPresentation
{
    struct PendingShot
    {
        Multiplayer::Shot shot;
        float elapsed{ 0.0F };
    };

    struct State
    {
        // Oldest first.
        std::vector<PendingShot> pending;
        // Left of the time a release the stand-in's graph already played waits for its shot.
        float releaseSeconds{ 0.0F };
    };

    void InstallHooks();

    // Game thread.
    void QueueShot(RemoteActor& a_remote, const Multiplayer::Shot& a_shot);
    // Every pass a stand-in may show its shots: launches the oldest one with the release of the stand-in's
    // own bow or crossbow clip.
    void Update(RemoteActor& a_remote, float a_delta);
    void Clear(RemoteActor& a_remote);
}
