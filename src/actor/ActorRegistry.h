#pragma once

#include "protocol/MovementState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

struct RemoteActor;


namespace ActorRegistry
{
    void Register(RemoteActor& a_remote, RE::Actor& a_actor);
    void Unregister(RemoteActor& a_remote);

    [[nodiscard]] bool IsRegistered(const RE::Actor* a_actor);
    [[nodiscard]] bool IsRegistered(RE::ActorHandle a_handle);
    [[nodiscard]] bool IsRegistered(RE::ObjectRefHandle a_handle);

    [[nodiscard]] bool EnableAnimationFirewall(const RemoteActor& a_remote);
    void DisableAnimationFirewall(const RemoteActor& a_remote);
    void SetFurnitureAnimationOwned(const RemoteActor& a_remote, bool a_owned);
    void SetHeldFurniture(const RemoteActor& a_remote, RE::FormID a_furnitureRefID);
    [[nodiscard]] bool IsFurnitureHeld(RE::FormID a_furnitureRefID);
    void SetNativeFurnitureExit(const RemoteActor& a_remote, bool a_exiting);
    void ObserveFurnitureExitGraphOutput(const RE::TESObjectREFR* a_holder, std::string_view a_eventName);
    [[nodiscard]] std::uint32_t ConsumeFurnitureExitClipEnds(const RemoteActor& a_remote);

    void SetCastAnimationOwned(const RemoteActor& a_remote, bool a_owned);
    [[nodiscard]] bool IsCastAnimationOwned(const RE::Actor* a_actor);
    void SetVoiceAnimationOwned(const RemoteActor& a_remote, bool a_owned);
    [[nodiscard]] bool IsVoiceAnimationOwned(const RE::Actor* a_actor);
    // The fire of the actor's held shout is skipped, as its source's failed.
    void SetVoiceFireSuppressed(const RemoteActor& a_remote, bool a_suppressed);
    [[nodiscard]] bool IsVoiceFireSuppressed(const RE::Actor* a_actor);

    void SetDead(const RemoteActor& a_remote);
    [[nodiscard]] bool IsDead(const RE::Actor* a_actor);
    void SetMounted(const RemoteActor& a_remote, bool a_mounted);
    // Skyrim polls the Speed channel from the actor's own movement, which is zero
    // for a mount moved by its transform and for a rider it carries.
    void SetGaitSpeed(const RemoteActor& a_remote, float a_speed);
    // Only a mount or a rider the gait drives, or an airborne stand-in, has one.
    [[nodiscard]] std::optional<float> GetGaitSpeed(const RE::Actor* a_actor);
    // A remote flying actor's graph reads its flight inputs from these instead of its own AI,
    // which never flies it; the turn and pitch rates are in degrees per second.
    struct FlightChannels
    {
        float targetSpeed{ 0.0F };
        float turnDelta{ 0.0F };
        float pitchDelta{ 0.0F };
    };
    void SetFlightChannels(const RemoteActor& a_remote, const FlightChannels& a_channels);
    // Once a stand-in lands: its gait drives its graph again, without flight inputs.
    void ClearFlight(const RemoteActor& a_remote);
    // Only a flying mount or an airborne stand-in has them.
    [[nodiscard]] std::optional<FlightChannels> GetFlightChannels(const RE::Actor* a_actor);
    // A flying mount, or a stand-in in the air: it has flight channels.
    [[nodiscard]] bool IsFlying(const RE::Actor& a_actor);
    void SetNetworkPlaced(const RemoteActor& a_remote, bool a_networkPlaced);
    [[nodiscard]] bool IsNetworkPlaced(const RE::Actor* a_actor);
    // Also stores it on the remote actor for its next registration.
    void SetPartyMember(RemoteActor& a_remote, bool a_member);
    [[nodiscard]] bool IsPartyMember(const RE::Actor* a_actor);
    // Also stores it, and whether its race is not playable, on the remote actor for its next
    // registration.
    void SetEnemy(RemoteActor& a_remote, bool a_creature);
    // A stand-in of a party leader's enemy.
    [[nodiscard]] bool IsEnemy(const RE::Actor* a_actor);
    // As SetEnemy, for a stand-in of another party member's summon or follower.
    void SetCompanion(RemoteActor& a_remote, bool a_creature);
    [[nodiscard]] bool IsCompanion(const RE::Actor* a_actor);
    // A stand-in of an actor another member's game runs, an enemy or a companion: it looks and plays
    // as its source does, while whom it may act on depends on which of the two it is.
    [[nodiscard]] bool IsSharedActor(const RE::Actor* a_actor);
    void SetSolid(const RemoteActor& a_remote, bool a_solid);
    // A remote actor the local player and other characters pass through.
    [[nodiscard]] bool IsPassable(const RE::Actor* a_actor);
    // One the local player passes through: also another member's companion, which is solid to
    // everything else, so that the leader's enemies' arrows and spells strike it but it never blocks a
    // doorway.
    [[nodiscard]] bool IsPassableForPlayer(const RE::Actor* a_actor);
    // Scales the actor's polled weapon speeds while its attacks catch up with the
    // source; 1 leaves them to Skyrim.
    void SetAttackSpeedScale(const RemoteActor& a_remote, float a_scale);
    [[nodiscard]] std::optional<float> GetAttackSpeedScale(const RE::Actor* a_actor);
    void SetAuthoritativeSpeed(const RemoteActor& a_remote, float a_speed);
    [[nodiscard]] std::optional<float> GetAuthoritativeSpeed(const RE::Actor* a_actor);
    // The source's locomotion, which local detection hears instead of the actor's own
    // movement: a network-placed actor never moves by its movement controller.
    void SetMovementState(const RemoteActor& a_remote, Multiplayer::MovementState a_state);
    // Only a living network-placed actor has one.
    [[nodiscard]] std::optional<Multiplayer::MovementState> GetMovementState(const RE::Actor* a_actor);
    void SetLookPitch(const RemoteActor& a_remote, float a_pitch);
    [[nodiscard]] std::optional<float> GetLookPitch(const RE::Actor* a_actor);
    // The actor the source's Target Actor spell targets: the local player or another remote actor.
    void SetCastTarget(const RemoteActor& a_remote, RE::ObjectRefHandle a_target);
    [[nodiscard]] RE::ObjectRefHandle GetCastTarget(const RE::Actor* a_actor);
    // Where a stand-in's aimed spells go in this pass; empty leaves them to Skyrim.
    struct AimTarget
    {
        RE::NiPoint3 position;
        RE::NiPoint3 velocity;
        // Its shouts alone, and not the spells of its hands.
        bool shoutsOnly{ false };

        bool operator==(const AimTarget&) const = default;
    };
    void SetAimTarget(const RemoteActor& a_remote, const std::optional<AimTarget>& a_target);
    [[nodiscard]] std::optional<AimTarget> GetAimTarget(const RE::Actor* a_actor);
    [[nodiscard]] std::optional<AimTarget> GetAimTarget(RE::ObjectRefHandle a_handle);

    struct GraphInput
    {
        std::uint32_t actorHandle{ 0 };
        bool animationFirewallEnabled{ false };
        bool furnitureAnimationOwned{ false };
        bool castAnimationOwned{ false };
        bool voiceAnimationOwned{ false };
        bool dead{ false };
        bool mounted{ false };
        bool gaitDriven{ false };
        bool flightDriven{ false };
        bool creature{ false };
    };

    [[nodiscard]] std::optional<GraphInput> FindGraphInput(const RE::IAnimationGraphManagerHolder* a_holder);
    void RecordSwimTransition(const RE::IAnimationGraphManagerHolder* a_holder, bool a_started);
    [[nodiscard]] std::uint32_t RecordBlockedGraphEvent(
        const RE::IAnimationGraphManagerHolder* a_holder, const char* a_eventName);

    struct GraphOutputObservation
    {
        std::uint32_t actorHandle{ 0 };
        std::uint32_t landingCompletionCount{ 0 };
        std::uint32_t weaponCompletionCount{ 0 };
        std::uint32_t bashExitCount{ 0 };
        bool traceWeaponEvent{ false };
        bool expectedWeaponDrawn{ false };
    };

    [[nodiscard]] GraphOutputObservation ObserveGraphOutputEvent(const RE::TESObjectREFR* a_holder,
        std::string_view a_eventName, bool a_isJumpLandEnd, bool a_shouldTraceWeaponEvent);

    void SetAuthoritativeDirection(const RemoteActor& a_remote);
    [[nodiscard]] std::optional<float> GetAuthoritativeDirection(const RE::Actor* a_actor);
    void SetAuthoritativeWeaponDrawnState(const RemoteActor& a_remote, bool a_weaponDrawn);
    [[nodiscard]] std::optional<bool> GetAuthoritativeWeaponDrawnState(const RE::Actor& a_actor);

    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> BlockMagicEffect(const RE::MagicTarget* a_target);
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> BlockHealthDamage(const RE::Actor* a_actor);
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> BlockHealthActorValueDamage(
        const RE::ActorValueOwner* a_actorValueOwner);
    std::pair<std::uint32_t, std::uint32_t> RequestHitObservation(const RE::Actor* a_actor);
    // A party hit's TESHitEvent on the stand-in, which its own reaction does not follow.
    void MarkPartyHit(const RE::Actor* a_actor);
    [[nodiscard]] bool ConsumePartyHitMark(const RE::Actor* a_actor);
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> RecordCombatSanitization(const RE::Actor& a_actor);

    [[nodiscard]] std::uint32_t ConsumeHitObservations(const RemoteActor& a_remote);
    [[nodiscard]] std::uint32_t ConsumeSwimStarts(const RemoteActor& a_remote);
    [[nodiscard]] std::uint32_t ConsumeSwimStops(const RemoteActor& a_remote);
    [[nodiscard]] std::uint32_t ConsumeWeaponTransitionEnds(const RemoteActor& a_remote);
    [[nodiscard]] std::uint32_t ConsumeJumpLandEnds(const RemoteActor& a_remote);
    [[nodiscard]] std::uint32_t ConsumeCombatSanitizationRequests(const RE::Actor& a_actor);
    [[nodiscard]] std::uint32_t ConsumeBashExits(const RE::Actor& a_actor);
    [[nodiscard]] std::uint32_t ConsumeArrowReleases(const RE::Actor& a_actor);
    // The same annotation, counted apart for ArrowPresentation.
    [[nodiscard]] std::uint32_t ConsumeShotReleases(const RE::Actor& a_actor);
    // DragonEffects' event bits. Recorded on any thread.
    void RecordDragonEffect(const RE::TESObjectREFR* a_holder, std::uint32_t a_eventBit);
    [[nodiscard]] std::uint32_t ConsumeDragonEffects(const RemoteActor& a_remote);

    void SetLandingCompletionObservation(const RE::Actor& a_actor, bool a_allowed);
    void ArmJumpLandEndObservation(const RE::Actor& a_actor);
}
