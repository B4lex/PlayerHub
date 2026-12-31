#pragma once

#include <RE/Skyrim.h>

struct RemoteActor;

namespace ActorFurniture
{
    enum class EntryGate : std::uint8_t
    {
        kNone,
        kReferenceUnavailable,
        kSpawnSettling,
        kAnimationUnsettled,
        kAnimationBlocked,
        kAlignment,
        kNoFreeMarker,
        kMarkerDistance
    };

    enum class ExitPhase : std::uint8_t
    {
        kNone,
        kNative,
        kForced
    };

    struct State
    {
        RE::FormID targetFurnitureRefID{ 0 };
        RE::FormID requestedFurnitureRefID{ 0 };
        float furnitureRetryRemaining{ 0.0F };
        float furnitureTransitionElapsed{ 0.0F };
        RE::SIT_SLEEP_STATE loggedSitSleepState{ RE::SIT_SLEEP_STATE::kNormal };
        bool furnitureAnimationOwned{ false };
        // Native entry reports success before the occupancy it records is
        // observable, and sometimes records none at all.
        bool occupancyObserved{ false };
        EntryGate loggedEntryGate{ EntryGate::kNone };
        // IdleFurnitureExit leaves the furniture graph node outright.
        bool furnitureExitGraphForced{ false };
        ExitPhase exitPhase{ ExitPhase::kNone };
        float exitReleaseElapsed{ 0.0F };
        bool exitClipEnded{ false };
        bool targetHeldByOtherActor{ false };
        RE::FormID resumeFurnitureRefID{ 0 };
    };

    [[nodiscard]] RE::SIT_SLEEP_STATE GetSitSleepState(const RE::Actor& a_actor);
    // 0 for none.
    [[nodiscard]] RE::FormID GetOccupiedFurnitureRefID(RE::Actor& a_actor);

    void SetFurnitureState(RemoteActor& a_remote, RE::FormID a_furnitureRefID);
    void ResumeFurniture(RemoteActor& a_remote, RE::FormID a_furnitureRefID);
    [[nodiscard]] RE::FormID GetTargetFurniture(const RemoteActor& a_remote);
    [[nodiscard]] bool IsFurnitureInteractionPlaying(const RemoteActor& a_remote);
    [[nodiscard]] bool IsTargetHeldByOtherActor(const RemoteActor& a_remote);

    // A deleted actor keeps its marker reservation, and the engine then refuses
    // every entry point on that furniture to a replacement actor until it expires.
    void ReleaseFurniture(RE::Actor& a_actor, RemoteActor& a_remote);

    // Game thread: ends a living actor's occupancy where it is, seated or exiting, and puts its
    // bodies back in the world over its next updates. False when it occupies nothing.
    bool EndOccupancy(RE::Actor& a_actor, RemoteActor& a_remote);

    // Seated or lying in the furniture it entered, not exiting.
    [[nodiscard]] bool IsSeated(RE::Actor& a_actor, const RemoteActor& a_remote);

    // Game thread: a seated actor's exit idle event, which the graph plays in place of the get-up's
    // own choice. False when it is not seated or the graph refuses the event.
    bool StartExitWithEvent(RE::Actor& a_actor, RemoteActor& a_remote, const RE::BSFixedString& a_event);

    // Game thread: a dragon's perch poses set the sitting state without a furniture request, and one
    // that has left its perch sits no more.
    void EndPerchPose(RE::Actor& a_actor);

    // Also counts furniture the actor has only chosen.
    [[nodiscard]] bool OccupiesLocalFurniture(RE::Actor& a_actor);
    // From the start of its entry to the end of its exit. The Sit procedure (ID 37330) records an
    // actor's furniture before it walks there and leaves its sit state Normal until the entry starts;
    // a fight on the way leaves the record in place. A flying race counts by the record too, since a
    // dragon's perch is recorded before its pose sets the sitting state.
    [[nodiscard]] bool IsInLocalFurniture(RE::Actor& a_actor);

    // Game thread: a local actor taken out of its furniture with the engine's instant exit, whose
    // graph must be active. True when it no longer occupies any.
    bool LeaveLocalFurniture(RE::Actor& a_actor);

    [[nodiscard]] bool HoldsFurniture(RE::Actor& a_actor, const RemoteActor& a_remote, RE::TESObjectREFR& a_furniture);

    [[nodiscard]] bool HasMarkerReservation(RE::Actor& a_actor, RE::TESObjectREFR& a_furniture);

    [[nodiscard]] bool HasAvailableMarker(RE::Actor& a_user, RE::TESObjectREFR& a_furniture);
    [[nodiscard]] bool HasAvailableMarkerBeside(
        RE::Actor& a_user, RE::Actor& a_occupant, RE::TESObjectREFR& a_furniture);

    [[nodiscard]] bool AdvanceFurnitureInteraction(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime);
}
