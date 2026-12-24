#pragma once

#include <RE/Skyrim.h>

// Whom an actor's head follows. A flying race's graph turns its head, and with it its breath, to the
// target Skyrim's combat gives the actor, which a stand-in never gets on its own.
namespace HeadTracking
{
    // Game thread: the actor's current target, or null.
    [[nodiscard]] RE::NiPointer<RE::TESObjectREFR> ReadTarget(const RE::Actor& a_actor);
    // Game thread, every pass: null lets the head go.
    void SetTarget(RE::Actor& a_actor, RE::TESObjectREFR* a_target);
}
