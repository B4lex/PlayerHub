#pragma once

#include "protocol/MechanismState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <vector>

// Doors, levers, gates, and puzzle pieces of the local world: what a placed object is, the state it
// stands in, and moving it.
namespace Mechanisms
{
    enum class Kind : std::uint8_t
    {
        kOther,
        kDoor,
        // Leads to another space; only its lock counts.
        kLoadDoor,
        // A lever, pull bar, or button, which moves other objects and holds no state worth sharing.
        kTrigger,
        // A gate or puzzle piece whose script holds one of several states.
        kPositioned,
        // The claw keyhole of a Hall of Stories door.
        kKeyhole
    };

    [[nodiscard]] const char* GetKindName(Kind a_kind);

    struct State
    {
        Multiplayer::DoorState door{ Multiplayer::DoorState::kNone };
        // Has a lock, and it is open.
        bool unlocked{ false };
        std::vector<Multiplayer::MechanismScript> scripts;
        // False while the object moves. A door's state is then already the one it ends in.
        bool settled{ true };

        [[nodiscard]] bool IsSamePosition(const State& a_other) const
        {
            return door == a_other.door && unlocked == a_other.unlocked && scripts == a_other.scripts;
        }
    };

    // Any thread.
    [[nodiscard]] Kind Classify(const RE::TESObjectREFR& a_object);
    // Any thread: a_kind is the object's.
    [[nodiscard]] State Read(const RE::TESObjectREFR& a_object, Kind a_kind);
    // Whether the scripts both know are in the same states; false when they share none.
    [[nodiscard]] bool HaveSameStates(const std::vector<Multiplayer::MechanismScript>& a_left,
        const std::vector<Multiplayer::MechanismScript>& a_right);
    [[nodiscard]] bool IsKeyholeOpen(const State& a_state);
    // Any thread: the object in whose name the scripts of a puzzle lever, or of a pillar linked to one,
    // activate its gate, or 0.
    [[nodiscard]] RE::FormID GetProxyActivator(RE::TESObjectREFR& a_object);
    // In an attached cell, enabled, and with its 3D.
    [[nodiscard]] bool IsLoaded(const RE::TESObjectREFR& a_object);

    // The rest runs on the game thread.

    // Opens the lock; false when there was none closed.
    bool Unlock(RE::TESObjectREFR& a_object);
    // Activates the object as if a hand did, whatever its lock, and with it the objects linked to
    // it. With a_asPlayer its scripts take the local player for the one who did.
    void Activate(RE::TESObjectREFR& a_object, bool a_asPlayer);
    // Runs the object's own scripts as after an activation by the local player, and nothing linked
    // to it.
    void AdvanceScripts(RE::TESObjectREFR& a_object);
    // Shows a claw turning in a keyhole, and nothing else.
    void TurnClaw(RE::TESObjectREFR& a_object);
    // Opens the door of a claw keyhole without the claw.
    void OpenKeyhole(const RE::TESObjectREFR& a_object);

    // The calling thread is inside Activate or AdvanceScripts.
    [[nodiscard]] bool IsMoving();
}
