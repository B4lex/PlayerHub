#pragma once

#include <RE/Skyrim.h>

#include <span>

namespace PrecisionIsolation
{
    void Initialize();

    void Exclude(RE::ActorHandle a_handle);
    void Release(RE::ActorHandle a_handle);
    // Game thread: the excluded stand-ins Precision keeps in its world as targets.
    void SetHittable(std::span<const RE::ActorHandle> a_handles);

    void Update(const RE::TESObjectCELL& a_playerCell, float a_deltaTime);
}
