#pragma once

#include "actor/Mechanisms.h"

#include <RE/Skyrim.h>

#include <vector>

// Which doors and mechanisms the local player's side used, and which objects those then activated.
namespace MechanismCapture
{
    struct Activation
    {
        RE::FormID object{ 0 };
        Mechanisms::Kind kind{ Mechanisms::Kind::kOther };
        // By the player's side itself, not by an object it used.
        bool direct{ false };
        // Members replay it: used directly, or by an object they do not replay.
        bool replayed{ false };
        Mechanisms::State before;
    };

    // kDataLoaded.
    void RegisterEventSink();

    // Any thread: whether activations are queued for Take.
    void SetWatching(bool a_watching);

    // Game thread: the activations since the last call.
    void Take(std::vector<Activation>& a_activations);
}
