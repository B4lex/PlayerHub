#pragma once

#include "actor/ActorFlight.h"
#include "actor/DragonCorpse.h"
#include "actor/RemoteActor.h"
#include "protocol/SharedActorState.h"
#include "protocol/Shot.h"
#include "sync/effects/EffectSync.h"
#include "sync/enemies/EnemyLook.h"
#include "sync/equipment/EquipmentSync.h"

#include <RE/Skyrim.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

// Another party member's shared actor, a leader's enemy or a companion, shown in this world: a stand-in
// spawned from the base SharedActorBase chooses.
namespace SharedActorCopy
{
    struct Sample
    {
        RE::NiPoint3 position{};
        float heading{ 0.0F };
        // A flying race's.
        float pitch{ 0.0F };
        std::uint16_t health{ Multiplayer::kMaximumSharedActorHealth };
        std::uint32_t flags{ 0 };
        // A flying race's.
        Multiplayer::PartyActor lookTarget;
        // Its graph's Speed and Direction.
        float speed{ 0.0F };
        float direction{ 0.0F };
    };

    struct TrailPoint
    {
        RE::NiPoint3 position{};
        std::uint32_t sampleTime{ 0 };
    };

    struct QueuedEvent
    {
        std::string name;
        // The owner's sample time of the message that carried it.
        std::uint32_t ownerTime{ 0 };
    };

    struct QueuedShot
    {
        Multiplayer::Shot shot;
        // As a queued event's.
        std::uint32_t ownerTime{ 0 };
    };

    enum class Gait : std::uint8_t
    {
        kStanding,
        kWalking,
        kRunning
    };

    struct State
    {
        // Set once, before the first Sync.
        Multiplayer::RosterKind kind{ Multiplayer::RosterKind::kEnemies };
        std::optional<RemoteActor> actor;
        EquipmentSync::RemoteState equipment;
        EffectSync::RemoteState effects;
        // Of the resolved base: a playable race.
        bool humanoid{ false };
        // A storm atronach in place of an actor this game lacks the base and the race of; its graph
        // is not its source's.
        bool substitute{ false };
        // Of the resolved base: a flying race, a dragon.
        bool flies{ false };
        ActorFlight::Flight flight;
        // Whom its head was last turned to, for logs.
        RE::FormID lookTarget{ 0 };
        // Spawned on its source's perch or in its mound: its graph goes there once it is ready.
        bool perchPending{ false };
        DragonCorpse::Burn burn;
        // The local player absorbs the soul of the burning stand-in; set by the mirror.
        bool absorbsSoul{ false };
        // Wears the owner's equipment, merged with look, through EquipmentSync; once set, kept
        // until respawn.
        bool wearsEquipment{ false };
        // The member's own copy's gear, taken at spawn with its base and scale; none wears the
        // owner's as it is.
        std::optional<EnemyLook::Look> look;
        // The copy's or else the owner's, applied once the stand-in is ready.
        float scale{ 1.0F };
        // The motion from what was shown when the newest sample arrived to that sample; to the last
        // living one while the stand-in outlives its source.
        Sample from;
        Sample to;
        float elapsed{ 0.0F };
        float duration{ 0.0F };
        // Units per second of that motion.
        float pathSpeed{ 0.0F };
        // The latest samples' positions, oldest first, which a flying race's speed is measured over.
        std::array<TrailPoint, 8> trail{};
        std::size_t trailSize{ 0 };
        // Units per second over the trail's recent samples, horizontal but in flight.
        float speed{ 0.0F };
        // Radians per second to the newest sample.
        float headingRate{ 0.0F };
        Gait gait{ Gait::kStanding };
        std::optional<std::uint32_t> sampleTime;
        bool sampleApplied{ false };
        float spawnWaitSeconds{ 0.0F };
        float retryRemaining{ 0.0F };
        // A creature's source's spell hands, equipped once it is ready and again on new info.
        bool spellsPending{ false };
        std::uint8_t spellAttempts{ 0 };
        float spellRetryElapsed{ 0.0F };
        bool scaled{ false };
        bool scriptsDetached{ false };
        // Counts its source's shouts, so a shout the stand-in already played is told from
        // the next one, which may already be released by then.
        std::uint32_t shoutID{ 0 };
        Multiplayer::FormReference shoutReference;
        // The source's shout in this game, or its stand-in.
        RE::TESShout* shout{ nullptr };
        // The owner's graph events still to replay, oldest first; the head was refused for
        // headRefusedSeconds.
        std::deque<QueuedEvent> events;
        float headRefusedSeconds{ 0.0F };
        // The owner's shots since the last Sync, which hands them to the stand-in.
        std::vector<QueuedShot> shots;
        // Left of the wait for a lower health after the local player's hit, which points the source
        // meter at the stand-in.
        float meterHitSeconds{ 0.0F };
        // Culled, without collision, and out of hits and the HUD while the member's own copy still
        // shows in its place; cleared by Remove.
        bool hidden{ false };
        // Left of the time after its source joined a roster already streaming, within which a summoned
        // creature's stand-in spawns with the summoning portal.
        float arrivalSeconds{ 0.0F };
        // Lives on through the owner's death while the member's own copy gets ready to die in its
        // place; set by the mirror.
        bool deathDeferred{ false };
        // Neither solid nor hit by bodies or rays while the member's own copy's ragdoll takes its
        // bodies' place; cleared by Remove.
        bool passable{ false };
        // Its source's furniture, and its reference in this game; 0 for none or one this game
        // lacks.
        Multiplayer::FormReference furnitureReference;
        RE::FormID furniture{ 0 };
        // The furniture its linked reference names, which the furniture's idle conditions read.
        RE::FormID linkedFurniture{ 0 };
        // Spawned while its source is in furniture: concealed as while hidden until seated there or
        // until its source is out of furniture.
        bool awaitingSeat{ false };
        // Since its source stood up or woke while the stand-in is still seated: its exit waits for the
        // source's own exit event.
        float exitWaitSeconds{ 0.0F };
        // What the stand-in was last made, read from it once it is ready.
        std::optional<bool> ghost;
    };

    struct ReplayCounts
    {
        std::uint32_t replayed{ 0 };
        std::uint32_t skipped{ 0 };
        std::uint32_t dropped{ 0 };
        // Too late to play by the owner's newest time.
        std::uint32_t stale{ 0 };
    };

    // Game thread.
    void AcceptInfo(State& a_state, const Multiplayer::SharedActorInfo& a_info);
    void AcceptState(State& a_state, const Multiplayer::SharedActorState& a_source, std::uint32_t a_sampleTime);
    void AcceptEvents(State& a_state, std::vector<std::string>&& a_events, std::uint32_t a_ownerTime);
    void AcceptShots(State& a_state, const std::vector<Multiplayer::Shot>& a_shots, std::uint32_t a_ownerTime);
    // The local player's hit on the source was sent: its damage reaches the stand-in only through
    // the owner's health, which a later state brings.
    void AcceptSentHit(State& a_state);
    // Spawns the stand-in when due and drives it; a_ownerTime is the owner's newest
    // sample time.
    void Sync(State& a_state, const Multiplayer::SharedActorInfo& a_info, std::optional<std::uint32_t> a_ownerTime,
        float a_delta);
    // The source joined a roster that already streams.
    void AnnounceArrival(State& a_state);
    // The source left its roster while the roster stands: a summoned creature's stand-in leaves with the
    // banishing portal. The caller removes the stand-in.
    void PlayDeparture(const State& a_state, const Multiplayer::SharedActorInfo& a_info);
    // Game thread.
    void SetHidden(State& a_state, bool a_hidden);
    void SetPassable(State& a_state, bool a_passable);
    // Ready, placed, given its graph state, seated where its source is, and wearing and holding its
    // equipment, so it can take the place of the member's own copy.
    [[nodiscard]] bool IsReadyToShow(const State& a_state);
    // Hidden, or waiting to be seated: out of sight, hits, and the HUD.
    [[nodiscard]] bool IsConcealed(const State& a_state);
    void Remove(State& a_state);
    // At a save load, whose world teardown destroys the stand-in.
    void Forget(State& a_state);
    void SetExcludedFromSaves(const State& a_state, bool a_excluded);
    // Since the last call, over every stand-in of the kind.
    [[nodiscard]] ReplayCounts ConsumeReplayCounts(Multiplayer::RosterKind a_kind);
}
