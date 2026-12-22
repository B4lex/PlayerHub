#pragma once

#include "actor/ActorFlight.h"
#include "actor/DragonCorpse.h"
#include "actor/RemoteActor.h"
#include "protocol/EnemyState.h"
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

// One of the party leader's enemies shown in a member's world: a stand-in spawned from the
// member's own copy's base, else the leader's resolved base, or a wisp when the member's game
// lacks it, or a vanilla dragon for a flying one.
namespace EnemyCopy
{
    struct Sample
    {
        RE::NiPoint3 position{};
        float heading{ 0.0F };
        // A flying race's.
        float pitch{ 0.0F };
        std::uint16_t health{ Multiplayer::kMaximumEnemyHealth };
        std::uint32_t flags{ 0 };
    };

    struct TrailPoint
    {
        RE::NiPoint3 position{};
        std::uint32_t sampleTime{ 0 };
    };

    struct QueuedEvent
    {
        std::string name;
        // The leader's sample time of the message that carried it.
        std::uint32_t leaderTime{ 0 };
    };

    enum class Gait : std::uint8_t
    {
        kStanding,
        kWalking,
        kRunning
    };

    struct State
    {
        std::optional<RemoteActor> actor;
        EquipmentSync::RemoteState equipment;
        EffectSync::RemoteState effects;
        // Of the resolved base: a playable race.
        bool humanoid{ false };
        bool wisp{ false };
        // Of the resolved base: a flying race, a dragon.
        bool flies{ false };
        ActorFlight::Flight flight;
        // Spawned on its enemy's perch or in its mound: its graph goes there once it is ready.
        bool perchPending{ false };
        // Its base's script burns the corpse, which the detached stand-in's cannot.
        bool burnsWhenDead{ false };
        DragonCorpse::Burn burn;
        // The local player absorbs the soul of the burning stand-in; set by the mirror.
        bool absorbsSoul{ false };
        // Wears the leader's equipment, merged with look, through EquipmentSync; once set, kept
        // until respawn.
        bool wearsEquipment{ false };
        // The member's own copy's gear, taken at spawn with its base and scale; none wears the
        // leader's as it is.
        std::optional<EnemyLook::Look> look;
        // The copy's or else the leader's, applied once the stand-in is ready.
        float scale{ 1.0F };
        // The motion from what was shown when the newest sample arrived to that sample; to the last
        // living one while the stand-in outlives its enemy.
        Sample from;
        Sample to;
        float elapsed{ 0.0F };
        float duration{ 0.0F };
        // The latest samples' positions, oldest first, which the speed is measured over.
        std::array<TrailPoint, 8> trail{};
        std::size_t trailSize{ 0 };
        // Units per second over the trail's recent samples, horizontal but in flight.
        float speed{ 0.0F };
        // Radians per second to the newest sample.
        float headingRate{ 0.0F };
        Gait gait{ Gait::kStanding };
        float stillSeconds{ 0.0F };
        std::optional<std::uint32_t> sampleTime;
        bool sampleApplied{ false };
        float spawnWaitSeconds{ 0.0F };
        float retryRemaining{ 0.0F };
        // A creature's leader's spell hands, equipped once it is ready and again on new info.
        bool spellsPending{ false };
        std::uint8_t spellAttempts{ 0 };
        float spellRetryElapsed{ 0.0F };
        bool scaled{ false };
        bool scriptsDetached{ false };
        // Counts the leader's enemy's shouts, so a shout the stand-in already played is told from
        // the next one, which may already be released by then.
        std::uint32_t shoutID{ 0 };
        Multiplayer::FormReference shoutReference;
        // The enemy's shout in this game, or its stand-in.
        RE::TESShout* shout{ nullptr };
        // The leader's graph events still to replay, oldest first; the head was refused for
        // headRefusedSeconds.
        std::deque<QueuedEvent> events;
        float headRefusedSeconds{ 0.0F };
        // Left of the wait for a lower health after the local player's hit, which points the enemy
        // meter at the stand-in.
        float meterHitSeconds{ 0.0F };
        // Culled, without collision, and out of hits and the HUD while the member's own copy still
        // shows in its place; cleared by Remove.
        bool hidden{ false };
        // Lives on through the leader's death while the member's own copy gets ready to die in its
        // place; set by the mirror.
        bool deathDeferred{ false };
        // Neither solid nor hit by bodies or rays while the member's own copy's ragdoll takes its
        // bodies' place; cleared by Remove.
        bool passable{ false };
        // The leader's enemy's furniture, and its reference in this game; 0 for none or one this game
        // lacks.
        Multiplayer::FormReference furnitureReference;
        RE::FormID furniture{ 0 };
        // The furniture its linked reference names, which the furniture's idle conditions read.
        RE::FormID linkedFurniture{ 0 };
        // Spawned while its enemy is in furniture: concealed as while hidden until seated there or
        // until its enemy is out of furniture.
        bool awaitingSeat{ false };
        // Since its enemy stood up or woke while the stand-in is still seated: its exit waits for the
        // enemy's own exit event.
        float exitWaitSeconds{ 0.0F };
        // What the stand-in was last made, read from it once it is ready.
        std::optional<bool> ghost;
    };

    struct ReplayCounts
    {
        std::uint32_t replayed{ 0 };
        std::uint32_t skipped{ 0 };
        std::uint32_t dropped{ 0 };
        // Too late to play by the leader's newest time.
        std::uint32_t stale{ 0 };
    };

    // Game thread.
    void AcceptInfo(State& a_state, const Multiplayer::EnemyInfo& a_info);
    void AcceptState(State& a_state, const Multiplayer::EnemyState& a_enemy, std::uint32_t a_sampleTime);
    void AcceptEvents(State& a_state, std::vector<std::string>&& a_events, std::uint32_t a_leaderTime);
    // The local player's hit on the enemy was sent: its damage reaches the stand-in only through
    // the leader's health, which a later state brings.
    void AcceptSentHit(State& a_state);
    // Spawns the stand-in when due and drives it; a_leaderTime is the leader's newest
    // sample time.
    void Sync(State& a_state, const Multiplayer::EnemyInfo& a_info, std::optional<std::uint32_t> a_leaderTime,
        float a_delta);
    // Game thread.
    void SetHidden(State& a_state, bool a_hidden);
    void SetPassable(State& a_state, bool a_passable);
    // Ready, placed, given its graph state, seated where its enemy is, and wearing and holding its
    // equipment, so it can take the place of the member's own copy.
    [[nodiscard]] bool IsReadyToShow(const State& a_state);
    // Hidden, or waiting to be seated: out of sight, hits, and the HUD.
    [[nodiscard]] bool IsConcealed(const State& a_state);
    void Remove(State& a_state);
    // At a save load, whose world teardown destroys the stand-in.
    void Forget(State& a_state);
    void SetExcludedFromSaves(const State& a_state, bool a_excluded);
    // Since the last call, over every stand-in.
    [[nodiscard]] ReplayCounts ConsumeReplayCounts();
}
