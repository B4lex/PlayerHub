#include "sync/enemies/EnemyCopy.h"
#include "actor/ActorAnimation.h"
#include "actor/ActorDeath.h"
#include "actor/ActorHealth.h"
#include "actor/ActorMovement.h"
#include "actor/ActorRegistry.h"
#include "actor/ActorRuntime.h"
#include "actor/ActorSpawner.h"
#include "actor/AnimationEvents.h"
#include "actor/AnimationFirewall.h"
#include "actor/GraphProbe.h"
#include "actor/HandPresentation.h"
#include "actor/RemoteCollision.h"
#include "actor/VoicePresentation.h"
#include "forms/FormLookup.h"
#include "protocol/Quantization.h"
#include "runtime/FrameTime.h"
#include "runtime/Profiling.h"
#include "sync/ActorLifecycle.h"
#include "sync/enemies/EnemyLook.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace EnemyCopy
{
    namespace
    {
        // ActorSpawner's movement parameters; a stand-in is placed by its samples.
        constexpr float kSpawnSpeed = 550.0F;
        constexpr float kSpawnStoppingDistance = 1.0F;
        constexpr float kSpawnRetrySeconds = 1.0F;
        // Readiness counts once the 3D, controller, and graph exist; this much later the stand-in
        // has been placed and its graph has posed it.
        constexpr float kShowSettleSeconds = 0.1F;
        // How long a sent hit waits for the leader's lower health, which returns through the server.
        constexpr float kMeterHitSeconds = 2.0F;
        // A sample is played over the time since the enemy's previous one, within these bounds.
        constexpr float kMinimumMotionSeconds = 0.05F;
        constexpr float kMaximumMotionSeconds = 0.3F;
        // The speed is measured over the samples of this window, so an enemy shuffling in place
        // or a sample's rounding does not read as walking. The leader sends a moving or fighting
        // enemy every 0.05 s and the rest every 0.2 s.
        constexpr float kSpeedWindowSeconds = 0.2F;
        // Vanilla NPCs walk at about 80-130 units per second and run at 300-400. Each pair of
        // thresholds starts and stops a gait apart, so a speed near one does not flip it.
        constexpr float kStartMovingSpeed = 30.0F;
        constexpr float kStandingSpeed = 15.0F;
        constexpr float kStartRunningSpeed = 200.0F;
        constexpr float kStopRunningSpeed = 150.0F;
        // A stand-in stops only after this long below kStandingSpeed: a late sample, whose motion
        // ends before it arrives, does not stop it.
        constexpr float kStopHoldSeconds = 0.2F;
        // EncWisp, the floating light of Skyrim.esm, for a base this game does not have.
        const Multiplayer::FormReference kWispBase{ "Skyrim.esm", 0x0002C3C7 };
        // A graph may refuse an event while it finishes a transition the stand-in entered later
        // than its source, such as a draw before an attack.
        constexpr float kRefusedEventRetrySeconds = 0.25F;
        // An attack or block refused while the stand-in's previous swing or shout still plays waits
        // for it this long. An event this much older than the leader's newest batch is dropped
        // unplayed: a stalled connection delivers its backlog at once, and the stand-in would play
        // it long after its enemy did.
        constexpr float kMaximumEventAgeSeconds = 1.0F;
        // Over a few seconds of the busiest enemy seen (14 accepted events per second).
        constexpr std::size_t kMaximumQueuedEvents = 48;
        // A spell equip that has not reached the hand is tried again, a few times.
        constexpr float kSpellRetrySeconds = 0.5F;
        constexpr std::uint8_t kMaximumSpellAttempts = 4;

        ReplayCounts s_counts;

        // Events the stand-in's own state already sends: movement and turns from its samples,
        // death from DEAD, draws and equips from WEAPON_DRAWN and its equipment, casts from its
        // casters, and shouts from its voice. Kill moves are pairs a stand-in never plays. A wolf's
        // graph refuses replayed moveForward and moveBackward, and a replayed canned turn holds it
        // in CannedTurnState, where it refuses the movement state's events too, while the samples
        // already turn it.
        constexpr bool IsReplayed(std::string_view a_event)
        {
            using ASCIICase::Contains;
            using ASCIICase::Equals;
            using ASCIICase::StartsWith;
            for (const std::string_view locomotion :
                { "SprintStart", "SprintStop", "sneakStart", "sneakStop", "IdleForceDefaultState" })
            {
                if (Equals(a_event, locomotion))
                {
                    return false;
                }
            }
            if (StartsWith(a_event, "move") || StartsWith(a_event, "turn") || StartsWith(a_event, "cannedTurn")
                || StartsWith(a_event, "Cyclic") || Equals(a_event, "Ragdoll") || Contains(a_event, "Death")
                || Contains(a_event, "KillMove") || Contains(a_event, "Paired"))
            {
                return false;
            }
            return !AnimationEvents::IsWeaponTransitionTraceEvent(a_event)
                && !AnimationEvents::IsCombatStanceEvent(a_event) && !AnimationEvents::IsCastAnimationEvent(a_event)
                && !AnimationEvents::IsVoiceAnimationEvent(a_event);
        }

        // A refused stop finds the graph outside what it stops, so retrying it only holds back the
        // events behind it.
        constexpr bool IsDroppedWhenRefused(std::string_view a_event)
        {
            return ASCIICase::EndsWith(a_event, "Stop");
        }

        // Attack starts, power attacks, a bow's draw and release, and blocks.
        constexpr bool WaitsForGraph(std::string_view a_event)
        {
            return ASCIICase::Contains(a_event, "attack") || ASCIICase::Equals(a_event, "blockStart");
        }

        static_assert(IsDroppedWhenRefused("IdleStop") && IsDroppedWhenRefused("blockStop"));
        static_assert(!IsDroppedWhenRefused("staggerStart"));
        static_assert(WaitsForGraph("attackStart1HMBackSlash") && WaitsForGraph("bowAttackStart"));
        static_assert(WaitsForGraph("attackRelease") && WaitsForGraph("AttackStartLungeBite"));
        static_assert(!WaitsForGraph("staggerStart") && !WaitsForGraph("IdleSleepLayExitStart"));

        static_assert(IsReplayed("attackPowerStartForward"));
        static_assert(IsReplayed("staggerStart"));
        static_assert(!IsReplayed("Spell_FireForget_LH"));
        static_assert(!IsReplayed("weaponDraw"));
        static_assert(!IsReplayed("combatStanceStart"));
        static_assert(!IsReplayed("MRh_SpellAimedConcentrationStart"));
        static_assert(!IsReplayed("BeginCastLeft"));
        static_assert(!IsReplayed("shoutStart") && !IsReplayed("MT_BreathExhaleShort") && !IsReplayed("shoutStop"));
        static_assert(!IsReplayed("MagicForceEquipLeft"));
        static_assert(!IsReplayed("moveStart"));
        static_assert(!IsReplayed("moveForward"));
        static_assert(!IsReplayed("moveBackward"));
        static_assert(!IsReplayed("TurnLeft"));
        static_assert(!IsReplayed("cannedTurnLeft180"));
        static_assert(!IsReplayed("cannedTurnRight90Flee"));
        static_assert(!IsReplayed("DeathAnimation"));
        static_assert(!IsReplayed("KillMoveTrollA"));

        float SecondsBetween(std::uint32_t a_earlier, std::uint32_t a_later)
        {
            const auto milliseconds
                = (a_later + Network::kSampleTimeModulus - a_earlier) % Network::kSampleTimeModulus;
            return static_cast<float>(milliseconds) / 1000.0F;
        }

        std::string DescribeClips([[maybe_unused]] RE::Actor& a_actor)
        {
#ifndef NDEBUG
            return GraphProbe::DescribeActiveClips(a_actor);
#else
            return {};
#endif
        }

        void Replay(State& a_state, RE::Actor& a_actor, std::optional<std::uint32_t> a_leaderTime, float a_delta)
        {
            auto& actorFlags = a_actor.GetActorRuntimeData().boolFlags;
            while (!a_state.events.empty())
            {
                const auto& head = a_state.events.front();
                const float age = a_leaderTime ? SecondsBetween(head.leaderTime, *a_leaderTime) : 0.0F;
                if (age > kMaximumEventAgeSeconds)
                {
                    ++s_counts.stale;
                    a_state.events.pop_front();
                    a_state.headRefusedSeconds = 0.0F;
                    continue;
                }
                const RE::BSFixedString event{ head.name };
                // As AttackDispatch does: the persistent flags that keep a stand-in's AI from
                // fighting also make its graph refuse a replayed attack. No AI update runs
                // inside this synchronous call.
                const bool castingDisabled = actorFlags.all(RE::Actor::BOOL_FLAGS::kCastingDisabled);
                actorFlags.reset(RE::Actor::BOOL_FLAGS::kAttackingDisabled, RE::Actor::BOOL_FLAGS::kCastingDisabled);
                const bool accepted = AnimationFirewall::NotifyNetworkAnimationGraph(a_actor, event);
                actorFlags.set(RE::Actor::BOOL_FLAGS::kAttackingDisabled);
                if (castingDisabled)
                {
                    actorFlags.set(RE::Actor::BOOL_FLAGS::kCastingDisabled);
                }
                if (accepted)
                {
                    if (a_state.headRefusedSeconds > 0.0F)
                    {
                        logs::debug("Enemy stand-in graph took a retried event: actor={:08X} event={} "
                                    "waitedSeconds={:.2f} ageSeconds={:.2f}",
                            a_actor.GetHandle().native_handle(), head.name, a_state.headRefusedSeconds, age);
                    }
                    ++s_counts.replayed;
                }
                else
                {
                    a_state.headRefusedSeconds += FrameTime::Clamp(a_delta);
                    const float retrySeconds
                        = WaitsForGraph(head.name) ? kMaximumEventAgeSeconds : kRefusedEventRetrySeconds;
                    if (!IsDroppedWhenRefused(head.name) && a_state.headRefusedSeconds < retrySeconds)
                    {
                        return;
                    }
                    logs::debug("Enemy stand-in graph refused an event: actor={:08X} event={} waitedSeconds={:.2f} "
                                "ageSeconds={:.2f} clips=[{}]",
                        a_actor.GetHandle().native_handle(), head.name, a_state.headRefusedSeconds, age,
                        DescribeClips(a_actor));
                    ++s_counts.dropped;
                }
                a_state.events.pop_front();
                a_state.headRefusedSeconds = 0.0F;
            }
        }

        Sample Decode(const Multiplayer::EnemyState& a_enemy)
        {
            return Sample{ .position = { a_enemy.x, a_enemy.y, a_enemy.z },
                .heading = a_enemy.heading,
                .health = a_enemy.health,
                .flags = a_enemy.flags };
        }

        float BlendHeading(float a_from, float a_to, float a_fraction)
        {
            constexpr float kPi = std::numbers::pi_v<float>;
            float turn = std::fmod(a_to - a_from, 2.0F * kPi);
            if (turn > kPi)
            {
                turn -= 2.0F * kPi;
            }
            else if (turn < -kPi)
            {
                turn += 2.0F * kPi;
            }
            return a_from + turn * a_fraction;
        }

        Sample Shown(const State& a_state)
        {
            const float fraction
                = a_state.duration > 0.0F ? (std::min)(a_state.elapsed / a_state.duration, 1.0F) : 1.0F;
            const auto& from = a_state.from;
            const auto& to = a_state.to;
            return Sample{ .position = from.position + (to.position - from.position) * fraction,
                .heading = BlendHeading(from.heading, to.heading, fraction),
                .health = to.health,
                .flags = to.flags };
        }

        void AddToTrail(State& a_state, const RE::NiPoint3& a_position, std::uint32_t a_sampleTime)
        {
            auto& trail = a_state.trail;
            if (a_state.trailSize == trail.size())
            {
                std::shift_left(trail.begin(), trail.end(), 1);
                --a_state.trailSize;
            }
            trail[a_state.trailSize++] = TrailPoint{ .position = a_position, .sampleTime = a_sampleTime };
        }

        // From the oldest sample within the window to the newest; the previous sample alone
        // counts while it is no older than a motion plays, such as an idle enemy's.
        float MeasureSpeed(const State& a_state)
        {
            if (a_state.trailSize < 2)
            {
                return 0.0F;
            }
            const auto& trail = a_state.trail;
            const auto& newest = trail[a_state.trailSize - 1];
            const TrailPoint* start = nullptr;
            float seconds = 0.0F;
            for (std::size_t i = a_state.trailSize - 1; i-- > 0;)
            {
                const float age = SecondsBetween(trail[i].sampleTime, newest.sampleTime);
                if (age > (start ? kSpeedWindowSeconds : kMaximumMotionSeconds))
                {
                    break;
                }
                start = &trail[i];
                seconds = age;
            }
            if (!start)
            {
                return 0.0F;
            }
            const auto travel = newest.position - start->position;
            return std::hypot(travel.x, travel.y) / (std::max)(seconds, kMinimumMotionSeconds);
        }

        void UpdateGait(State& a_state, float a_delta)
        {
            // A sample's speed counts while its motion plays.
            const float speed = a_state.elapsed < a_state.duration ? a_state.speed : 0.0F;
            const bool moving = a_state.gait != Gait::kStanding;
            if (speed >= (moving ? kStandingSpeed : kStartMovingSpeed))
            {
                a_state.stillSeconds = 0.0F;
                const bool running
                    = speed >= (a_state.gait == Gait::kRunning ? kStopRunningSpeed : kStartRunningSpeed);
                a_state.gait = running ? Gait::kRunning : Gait::kWalking;
                return;
            }
            a_state.stillSeconds += FrameTime::Clamp(a_delta);
            if (a_state.stillSeconds >= kStopHoldSeconds)
            {
                a_state.gait = Gait::kStanding;
            }
        }

        // a_copyBase: the member's own copy's, when the stand-in is made from it.
        RE::TESNPC* ResolveBase(State& a_state, const Multiplayer::EnemyInfo& a_info, RE::TESNPC* a_copyBase)
        {
            auto* base = a_copyBase ? a_copyBase : FormLookup::ResolveForm<RE::TESNPC>(a_info.base);
            a_state.wisp = !base || base->IsPlayer();
            if (a_state.wisp)
            {
                base = FormLookup::ResolveForm<RE::TESNPC>(kWispBase);
            }
            const auto* race = base ? base->GetRace() : nullptr;
            a_state.humanoid = !a_state.wisp && race && race->data.flags.any(RE::RACE_DATA::Flag::kPlayable);
            return base;
        }

        // A creature that carries a weapon or armor (draugr, falmer, skeletons) rolls its own from
        // leveled lists at spawn, so it wears the leader's as a humanoid does. Returns whether it
        // started wearing them.
        bool UpdateWearsEquipment(State& a_state, const Multiplayer::PlayerEquipment& a_equipment)
        {
            if (a_state.wearsEquipment || a_state.wisp)
            {
                return false;
            }
            const auto holdsWeapon = [](const std::optional<Multiplayer::EquipmentHand>& a_hand) {
                return a_hand && a_hand->kind == Multiplayer::EquipmentHandKind::kWeapon;
            };
            a_state.wearsEquipment = a_state.humanoid || !a_equipment.armor.empty()
                || holdsWeapon(a_equipment.rightHand) || holdsWeapon(a_equipment.leftHand);
            return a_state.wearsEquipment;
        }

        Multiplayer::PlayerEquipment GetWornEquipment(const State& a_state, const Multiplayer::EnemyInfo& a_info)
        {
            return a_state.look ? EnemyLook::Merge(a_info.equipment, *a_state.look) : a_info.equipment;
        }

        void StartWearingEquipment(State& a_state, Multiplayer::PlayerEquipment&& a_equipment)
        {
            a_state.spellsPending = false;
            EquipmentSync::AcceptRemoteEquipment(a_state.equipment, 0, std::move(a_equipment));
            EquipmentSync::OnActorSpawned(a_state.equipment);
        }

        void Spawn(State& a_state, const Multiplayer::EnemyInfo& a_info, float a_delta)
        {
            if (a_state.retryRemaining > 0.0F)
            {
                a_state.retryRemaining = (std::max)(a_state.retryRemaining - FrameTime::Clamp(a_delta), 0.0F);
                return;
            }
            if (!ActorSpawner::IsSpawnLocationLoaded(a_state.to.position)
                || !ActorLifecycle::TakeSpawnAllowance(a_state.spawnWaitSeconds, a_delta))
            {
                return;
            }
            a_state.spawnWaitSeconds = 0.0F;
            auto source = EnemyLook::FindSource(a_info);
            auto* base = ResolveBase(a_state, a_info, source ? source->base : nullptr);
            const auto& at = a_state.to;
            a_state.actor = base
                ? ActorSpawner::Spawn(base, at.position, at.heading, kSpawnSpeed, kSpawnStoppingDistance)
                : std::nullopt;
            if (!a_state.actor)
            {
                a_state.retryRemaining = kSpawnRetrySeconds;
                logs::debug("Enemy stand-in not spawned: enemy={:08X} base={}|{:06X} wisp={}", a_info.id,
                    a_info.base.plugin, a_info.base.localFormID, a_state.wisp);
                return;
            }
            ActorRegistry::SetEnemy(*a_state.actor, !a_state.humanoid);
            RemoteCollision::SetSolid(*a_state.actor, !a_state.hidden && !a_state.passable);
            a_state.wearsEquipment = false;
            a_state.spellsPending = !a_state.wisp;
            a_state.spellAttempts = 0;
            a_state.spellRetryElapsed = kSpellRetrySeconds;
            a_state.scaled = false;
            a_state.scriptsDetached = false;
            a_state.maximumHealth = 0.0F;
            a_state.sampleApplied = false;
            a_state.equipment = {};
            a_state.look = source ? std::optional{ std::move(source->look) } : std::nullopt;
            a_state.scale = source ? source->scale : a_info.scale;
            EffectSync::OnActorSpawned(a_state.effects);
            if (auto equipment = GetWornEquipment(a_state, a_info); UpdateWearsEquipment(a_state, equipment))
            {
                StartWearingEquipment(a_state, std::move(equipment));
            }
            logs::debug(
                "Spawned enemy stand-in: enemy={:08X} base={}|{:06X} resolved={:08X} wisp={} humanoid={} "
                "wearsEquipment={} copyLook={} actor={:08X}",
                a_info.id, a_info.base.plugin, a_info.base.localFormID, base->GetFormID(), a_state.wisp,
                a_state.humanoid, a_state.wearsEquipment, a_state.look.has_value(),
                a_state.actor->handle.native_handle());
        }

        // The local player's hit never lowers the stand-in's own health, so the engine's health
        // callback, which points the enemy meter at an actor the player damaged, never runs for it;
        // the leader's lower health after a sent hit does that instead.
        void SyncHealth(State& a_state, RemoteActor& a_remote, const Sample& a_shown, float a_delta)
        {
            const ActorHealth::Target health{ .share = static_cast<float>(a_shown.health)
                    / static_cast<float>(Multiplayer::kMaximumEnemyHealth) };
            const bool dropped = health.share < a_remote.health.share;
            a_remote.health = health;
            if (dropped && a_state.meterHitSeconds > 0.0F && a_remote.ready)
            {
                const auto actor = a_remote.handle.get();
                if (actor && ActorHealth::HoldTarget(*actor, health).change < 0.0F)
                {
                    a_state.meterHitSeconds = 0.0F;
                    ActorHealth::TargetEnemyMeter(*actor);
                }
            }
            a_state.meterHitSeconds = (std::max)(a_state.meterHitSeconds - FrameTime::Clamp(a_delta), 0.0F);
        }

        // The 3D loads after the spawn, and may load again, so a hidden stand-in is culled each pass.
        void KeepHidden(const RemoteActor& a_remote)
        {
            const auto actor = a_remote.handle.get();
            auto* root = actor ? actor->Get3D() : nullptr;
            if (root && !root->GetAppCulled())
            {
                root->SetAppCulled(true);
            }
        }

        void Lose(State& a_state, const Multiplayer::EnemyInfo& a_info)
        {
            logs::debug("Enemy stand-in lost its actor: enemy={:08X}", a_info.id);
            Remove(a_state);
            a_state.retryRemaining = kSpawnRetrySeconds;
        }

        Multiplayer::AnimationState GetAnimationState(const State& a_state, const Sample& a_shown)
        {
            using Multiplayer::MovementState;
            const bool moving = a_state.gait != Gait::kStanding;
            const bool walking = a_state.gait == Gait::kWalking;
            const bool sneaking = a_state.humanoid && (a_shown.flags & Multiplayer::EnemyFlags::kSneaking) != 0;
            auto movement = MovementState::kIdle;
            if (moving)
            {
                movement = walking ? (sneaking ? MovementState::kSneakingWalking : MovementState::kWalking)
                                   : (sneaking ? MovementState::kSneakingRunning : MovementState::kRunning);
            }
            else if (sneaking)
            {
                movement = MovementState::kSneakingIdle;
            }
            const bool weaponDrawn = !a_state.wisp && (a_shown.flags & Multiplayer::EnemyFlags::kWeaponDrawn) != 0
                && (!a_state.wearsEquipment || EquipmentSync::IsReadyForWeaponDraw(a_state.equipment));
            return Multiplayer::AnimationState{
                .movementState = movement, .jumping = false, .weaponDrawn = weaponDrawn
            };
        }

        // EquipmentSync equips a wearer's hands; a creature's base holds its spells but equips them
        // only when its own AI fights.
        void EquipCreatureSpells(State& a_state, RE::Actor& a_actor, const Multiplayer::EnemyInfo& a_info, float a_delta)
        {
            a_state.spellRetryElapsed += FrameTime::Clamp(a_delta);
            if (a_state.spellRetryElapsed < kSpellRetrySeconds)
            {
                return;
            }
            a_state.spellRetryElapsed = 0.0F;
            const bool equipped = EquipmentSync::EquipHandSpells(a_actor, a_info.equipment);
            a_state.spellsPending = !equipped && ++a_state.spellAttempts < kMaximumSpellAttempts;
            if (!a_state.spellsPending)
            {
                logs::debug("Enemy stand-in spell hands: enemy={:08X} equipped={} attempts={} right={:08X} left={:08X}",
                    a_info.id, equipped, a_state.spellAttempts,
                    a_actor.GetEquippedObject(false) ? a_actor.GetEquippedObject(false)->GetFormID() : 0,
                    a_actor.GetEquippedObject(true) ? a_actor.GetEquippedObject(true)->GetFormID() : 0);
            }
        }

        // The casts go through the stand-in's casters, as a remote player's do: its magic graph
        // interrupts a cast the caster did not request, so replayed cast events are refused.
        void SyncCasts(State& a_state, RemoteActor& a_remote, const Sample& a_shown, bool a_weaponDrawn, float a_delta)
        {
            using namespace Multiplayer::EnemyFlags;
            const auto flags = a_weaponDrawn ? a_shown.flags : 0;
            const bool mayStart = !a_state.wearsEquipment || EquipmentSync::AreHandsSettled(a_state.equipment);
            for (const bool leftHand : { true, false })
            {
                const bool casting = (flags & (leftHand ? kCastingLeft : kCastingRight)) != 0;
                HandPresentation::ApplySpellCast(a_remote,
                    HandPresentation::CastRequest{ .leftHand = leftHand,
                        .casting = casting,
                        .released = casting && (flags & (leftHand ? kCastReleasedLeft : kCastReleasedRight)) != 0,
                        .dual = casting && leftHand && (flags & kDualCasting) != 0 },
                    mayStart, a_delta);
            }
        }

        // A shouting state after one that was not, or a charge after a release, is the enemy's next
        // shout, as VoiceSync::OnCheckpointPlayed counts a player's.
        void CountShout(State& a_state, const Multiplayer::EnemyState& a_enemy, bool a_hasPrevious)
        {
            using namespace Multiplayer::EnemyFlags;
            const auto flags = a_enemy.flags;
            if ((flags & kShouting) == 0)
            {
                return;
            }
            const auto previous = a_hasPrevious ? a_state.to.flags : 0;
            const bool continued = (previous & kShouting) != 0
                && ((previous & kShoutReleased) == 0 || (flags & kShoutReleased) != 0);
            if (a_enemy.shout != a_state.shoutReference)
            {
                a_state.shoutReference = a_enemy.shout;
                a_state.shout = EquipmentSync::ResolveShoutOrStandIn(a_enemy.shout);
            }
            else if (continued)
            {
                return;
            }
            ++a_state.shoutID;
        }

        void SyncShout(State& a_state, RemoteActor& a_remote, const Sample& a_shown, float a_delta)
        {
            using namespace Multiplayer::EnemyFlags;
            const auto flags = a_shown.flags;
            VoicePresentation::ApplyShout(a_remote,
                VoicePresentation::ShoutRequest{ .shout = a_state.shout,
                    .shoutID = a_state.shoutID,
                    .shouting = (flags & kShouting) != 0,
                    .released = (flags & kShoutReleased) != 0,
                    .failed = (flags & kShoutFailed) != 0,
                    .words = GetShoutWords(flags) },
                a_remote.ready, a_delta);
        }
    }

    void AcceptInfo(State& a_state, const Multiplayer::EnemyInfo& a_info)
    {
        EffectSync::AcceptEnemyEffects(a_state.effects, a_info.id, a_info.effects);
        if (!a_state.actor)
        {
            return;
        }
        auto equipment = GetWornEquipment(a_state, a_info);
        if (a_state.wearsEquipment)
        {
            EquipmentSync::AcceptRemoteEquipment(a_state.equipment, 0, std::move(equipment));
        }
        else if (UpdateWearsEquipment(a_state, equipment))
        {
            logs::debug("Enemy stand-in started wearing its enemy's equipment: enemy={:08X}", a_info.id);
            StartWearingEquipment(a_state, std::move(equipment));
        }
        else if (!a_state.wisp)
        {
            a_state.spellsPending = true;
            a_state.spellAttempts = 0;
            a_state.spellRetryElapsed = kSpellRetrySeconds;
        }
    }

    void AcceptState(State& a_state, const Multiplayer::EnemyState& a_enemy, std::uint32_t a_sampleTime)
    {
        auto sample = Decode(a_enemy);
        CountShout(a_state, a_enemy, a_state.sampleTime.has_value());
        if (!a_state.sampleTime)
        {
            a_state.from = sample;
            a_state.duration = 0.0F;
            a_state.trailSize = 0;
        }
        else
        {
            const float since = SecondsBetween(*a_state.sampleTime, a_sampleTime);
            a_state.from = Shown(a_state);
            a_state.duration = std::clamp(since, kMinimumMotionSeconds, kMaximumMotionSeconds);
        }
        AddToTrail(a_state, sample.position, a_sampleTime);
        a_state.speed = MeasureSpeed(a_state);
        a_state.to = sample;
        a_state.elapsed = 0.0F;
        a_state.sampleTime = a_sampleTime;
        a_state.sampleApplied = false;
    }

    void AcceptEvents(State& a_state, std::vector<std::string>&& a_events, std::uint32_t a_leaderTime)
    {
        // Events reach only a stand-in that can play them; a later sample sets the rest. A wisp's
        // graph is not its source's.
        const bool playable = a_state.actor && a_state.actor->ready && !a_state.actor->dead && !a_state.wisp;
        for (auto& event : a_events)
        {
            if (!playable || !IsReplayed(event))
            {
                ++s_counts.skipped;
                continue;
            }
            if (a_state.events.size() == kMaximumQueuedEvents)
            {
                a_state.events.pop_front();
                a_state.headRefusedSeconds = 0.0F;
                ++s_counts.dropped;
            }
            a_state.events.push_back(QueuedEvent{ .name = std::move(event), .leaderTime = a_leaderTime });
        }
    }

    void AcceptSentHit(State& a_state)
    {
        a_state.meterHitSeconds = kMeterHitSeconds;
    }

    void Sync(State& a_state, const Multiplayer::EnemyInfo& a_info, std::optional<std::uint32_t> a_leaderTime,
        float a_delta)
    {
        PROFILE_FUNCTION();
        if (!a_state.sampleTime)
        {
            return;
        }
        if (!a_state.actor)
        {
            if ((a_state.to.flags & Multiplayer::EnemyFlags::kDead) != 0)
            {
                a_state.spawnWaitSeconds = 0.0F;
                return;
            }
            Spawn(a_state, a_info, a_delta);
            if (!a_state.actor)
            {
                return;
            }
        }
        a_state.elapsed += FrameTime::Clamp(a_delta);
        UpdateGait(a_state, a_delta);
        const auto shown = Shown(a_state);
        auto& remote = *a_state.actor;
        if (a_state.hidden)
        {
            KeepHidden(remote);
        }
        const bool dead = (shown.flags & Multiplayer::EnemyFlags::kDead) != 0;
        if (remote.dead)
        {
            // A corpse is left to the engine; one the leader's game revived is spawned again.
            if (!dead)
            {
                logs::debug("Enemy stand-in revived: enemy={:08X}", a_info.id);
                Remove(a_state);
            }
            return;
        }
        if (dead && remote.ready && !a_state.deathDeferred)
        {
            a_state.events.clear();
            VoicePresentation::Release(remote);
            const bool killed = ActorDeath::Kill(remote);
            logs::debug("Enemy stand-in died: enemy={:08X} killed={}", a_info.id, killed);
            return;
        }

        SyncHealth(a_state, remote, shown, a_delta);
        if (a_state.wearsEquipment)
        {
            EquipmentSync::SyncEquipment(a_state.equipment, 0, remote, a_delta);
        }
        if (!a_state.sampleApplied)
        {
            a_state.sampleApplied = true;
            ActorMovement::SetTargetMovement(remote, a_state.to.position, a_state.speed, false, true, false);
        }
        ActorMovement::SetAnimationSample(remote, a_state.speed, 0.0F);
        ActorMovement::SetTargetTransform(remote, shown.position, shown.heading, 0.0F, 0.0F, a_state.speed);

        const auto target = GetAnimationState(a_state, shown);
        if (remote.ready && ActorAnimation::IsAnimationStateSettledExceptLanding(remote)
            && ActorAnimation::GetTargetState(remote) != target)
        {
            ActorAnimation::SetAnimationState(remote, target);
        }
        if (!ActorRuntime::Update(remote, a_delta, target))
        {
            Lose(a_state, a_info);
            return;
        }
        if (remote.ready && !a_state.wisp)
        {
            if (a_state.spellsPending)
            {
                if (const auto actor = remote.handle.get())
                {
                    EquipCreatureSpells(a_state, *actor, a_info, a_delta);
                }
            }
            SyncCasts(a_state, remote, shown, target.weaponDrawn, a_delta);
            SyncShout(a_state, remote, shown, a_delta);
            EffectSync::SyncEnemyEffects(a_state.effects, a_info.id, remote, a_delta);
        }
        // After the movement update, which may send the step an attack waits for.
        if (remote.ready && !a_state.events.empty())
        {
            if (const auto actor = remote.handle.get())
            {
                Replay(a_state, *actor, a_leaderTime, a_delta);
            }
        }
        if (remote.ready && !a_state.scriptsDetached)
        {
            a_state.scriptsDetached = ActorSpawner::DetachScripts(remote);
        }
        if (remote.ready && !a_state.scaled)
        {
            a_state.scaled = true;
            if (const auto actor = remote.handle.get())
            {
                a_state.maximumHealth = ActorHealth::ReadMaximum(*actor);
            }
            if (const auto actor = remote.handle.get(); actor && std::abs(a_state.scale - 1.0F) > 0.001F)
            {
                actor->SetScale(a_state.scale);
            }
        }
    }

    ReplayCounts ConsumeReplayCounts()
    {
        return std::exchange(s_counts, {});
    }

    void SetHidden(State& a_state, bool a_hidden)
    {
        if (a_state.hidden == a_hidden)
        {
            return;
        }
        a_state.hidden = a_hidden;
        if (!a_state.actor)
        {
            return;
        }
        RemoteCollision::SetSolid(*a_state.actor, !a_hidden && !a_state.passable);
        if (a_hidden)
        {
            KeepHidden(*a_state.actor);
        }
        else if (const auto actor = a_state.actor->handle.get())
        {
            if (auto* root = actor->Get3D())
            {
                root->SetAppCulled(false);
            }
        }
    }

    void SetPassable(State& a_state, bool a_passable)
    {
        if (a_state.passable == a_passable)
        {
            return;
        }
        a_state.passable = a_passable;
        if (!a_state.actor)
        {
            return;
        }
        RemoteCollision::SetSolid(*a_state.actor, !a_state.hidden && !a_passable);
        if (const auto actor = a_state.actor->handle.get())
        {
            RemoteCollision::SetSkeletonIsolated(*actor, *a_state.actor, a_passable, "ragdoll transfer");
        }
    }

    bool IsReadyToShow(const State& a_state)
    {
        const auto& actor = a_state.actor;
        return actor && actor->ready && actor->readyElapsed >= kShowSettleSeconds
            && ActorAnimation::IsAnimationStateSettledExceptLanding(*actor)
            && (!a_state.wearsEquipment || EquipmentSync::IsSettled(a_state.equipment));
    }

    void Remove(State& a_state)
    {
        a_state.hidden = false;
        a_state.passable = false;
        a_state.events.clear();
        a_state.headRefusedSeconds = 0.0F;
        if (a_state.actor)
        {
            VoicePresentation::Release(*a_state.actor);
            ActorSpawner::Remove(*a_state.actor);
            a_state.actor.reset();
        }
    }

    void Forget(State& a_state)
    {
        a_state.hidden = false;
        a_state.passable = false;
        a_state.events.clear();
        a_state.headRefusedSeconds = 0.0F;
        if (a_state.actor)
        {
            ActorSpawner::Forget(*a_state.actor);
            a_state.actor.reset();
        }
    }

    void SetExcludedFromSaves(const State& a_state, bool a_excluded)
    {
        if (a_state.actor)
        {
            ActorSpawner::SetExcludedFromSaves(*a_state.actor, a_excluded);
        }
    }
}
