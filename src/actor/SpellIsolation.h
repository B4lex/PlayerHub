#pragma once

#include "runtime/CodeDetour.h"

#include <RE/Skyrim.h>

#include <cstddef>

namespace SpellIsolation
{
    // Call sites InstallHooks detours on the runtime with the most of them (AE).
    inline constexpr std::size_t kCallDetourCount = 16;
    // Trampoline bytes InstallHooks needs: two entry detours with 5-byte
    // prologues and the call detours.
    inline constexpr std::size_t kTrampolineSize
        = 2 * CodeDetour::EntryDetourTrampolineSize(5) + kCallDetourCount * CodeDetour::kCallDetourTrampolineSize;

    void InstallHooks();
    [[nodiscard]] bool IsolatesNativeCasts();
    // Any thread: the actor a magic source acts for, the actor itself or the owner of its
    // projectile, explosion, or hazard, when a_matches accepts it; null otherwise.
    [[nodiscard]] RE::NiPointer<RE::Actor> FindSourceActor(
        const RE::TESObjectREFR* a_source, bool (*a_matches)(const RE::Actor&));
    // Whether a knock on a local actor may land: false inside a remote explosion's
    // targets pass for an actor GameplayPolicy::MayReach refuses.
    [[nodiscard]] bool MayKnock(RE::Actor& a_actor);
    // FindSourceActor for a remote actor.
    [[nodiscard]] RE::NiPointer<RE::Actor> GetRemoteSourceActor(const RE::TESObjectREFR* a_source);
}
