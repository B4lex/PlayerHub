#pragma once

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <vector>

// Destruction stages of placed objects: which stage changes the local player's side caused, and
// moving an object to a health a party member's world reported.
namespace DestructionStages
{
    enum class ApplyResult : std::uint8_t
    {
        kApplied,
        // Its health was already at or below the target.
        kReached,
        kNotDestructible,
        // Disabled, deleted, or without 3D, which the engine's stage update needs.
        kNotLoaded,
        // A step took no health, as an engine rule refused the damage.
        kRefused
    };

    // kDataLoaded.
    void RegisterEventSinks();

    // Any thread: whether stage changes are queued for TakeChanged.
    void SetWatching(bool a_watching);

    // Any thread: a destructible update of a_object on behalf of a_cause, before the engine
    // applies it.
    void NoteDamage(const RE::TESObjectREFR* a_object, const RE::TESObjectREFR* a_cause);

    // Game thread: drops a_actor's damage to a_object for the next a_seconds, which a health
    // Apply already set includes.
    void IgnoreDamage(const RE::TESObjectREFR& a_object, const RE::Actor& a_actor, double a_seconds);
    // Game thread, once per pass: counts the ignored spans down.
    void AdvanceIgnored(double a_seconds);
    // Any thread.
    [[nodiscard]] bool IsDamageIgnored(const RE::TESObjectREFR& a_object, const RE::Actor& a_actor);

    // Game thread: the objects whose stage rose since the last call while the local player's side
    // had just damaged them, each once.
    void TakeChanged(std::vector<RE::FormID>& a_objects);

    // Game thread: the object's destruction health in per mille of its maximum, 0 only with none
    // left; empty for an object that takes no destruction damage.
    [[nodiscard]] std::optional<std::uint16_t> ReadHealth(const RE::TESObjectREFR& a_object);

    // Game thread: damages the object, stage by stage, until its health is at most a_health per
    // mille. The stage changes this causes are not queued.
    [[nodiscard]] ApplyResult Apply(RE::TESObjectREFR& a_object, std::uint16_t a_health);

    [[nodiscard]] const char* GetApplyResultName(ApplyResult a_result);
}
