#include "sync/sharedactors/SharedActorCopy.h"
#include "actor/ActorAnimation.h"
#include "actor/ActorDeath.h"
#include "actor/ActorFlight.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorHealth.h"
#include "actor/ActorMovement.h"
#include "actor/ActorRegistry.h"
#include "actor/ActorRuntime.h"
#include "actor/ActorSpawner.h"
#include "actor/AnimationEvents.h"
#include "actor/AnimationFirewall.h"
#include "actor/ArrowPresentation.h"
#include "actor/AttackDispatch.h"
#include "actor/CombatIsolation.h"
#include "actor/DragonCorpse.h"
#include "actor/DragonEffects.h"
#include "actor/GraphProbe.h"
#include "actor/HandPresentation.h"
#include "actor/HeadTracking.h"
#include "actor/ProjectileAim.h"
#include "actor/RemoteCollision.h"
#include "actor/SummonPortals.h"
#include "actor/SurvivalPolicy.h"
#include "actor/VoicePresentation.h"
#include "forms/FormLookup.h"
#include "protocol/MovementState.h"
#include "protocol/PlayerState.h"
#include "protocol/Quantization.h"
#include "runtime/FrameTime.h"
#include "runtime/Profiling.h"
#include "sync/ActorLifecycle.h"
#include "sync/enemies/EnemyLook.h"
#include "sync/party/PartyActors.h"
#include "sync/sharedactors/SharedActorBase.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace SharedActorCopy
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
        // A sample is played over the time since the source's previous one, within these bounds.
        constexpr float kMinimumMotionSeconds = 0.05F;
        constexpr float kMaximumMotionSeconds = 0.3F;
        // A flying race's speed is measured over the samples of this window, so a sample's rounding
        // does not vary it.
        constexpr float kSpeedWindowSeconds = 0.2F;
        // Vanilla NPCs walk at about 80-130 units per second and run at 300-400. The thresholds start
        // and stop running apart, so a speed near one does not flip it.
        constexpr float kStartRunningSpeed = 200.0F;
        constexpr float kStopRunningSpeed = 150.0F;
        // The source's graph speed stands this long past the motion to its sample: a late sample does
        // not stop the stand-in, and a stream that ended does not leave it walking on the spot.
        constexpr float kStaleSpeedSeconds = 0.3F;
        // A graph may refuse an event while it finishes a transition the stand-in entered later
        // than its source, such as a draw before an attack.
        constexpr float kRefusedEventRetrySeconds = 0.25F;
        // An attack, block, or dragon's roar refused while the stand-in's previous swing, shout, or
        // takeoff still plays waits for it this long. An event this much older than the owner's
        // newest batch is dropped unplayed: a stalled connection delivers its backlog at once, and
        // the stand-in would play it long after its source did.
        constexpr float kMaximumEventAgeSeconds = 1.0F;
        // Over a few seconds of the busiest actor seen (14 accepted events per second).
        constexpr std::size_t kMaximumQueuedEvents = 48;
        // A spell equip that has not reached the hand is tried again, a few times.
        constexpr float kSpellRetrySeconds = 0.5F;
        constexpr std::uint8_t kMaximumSpellAttempts = 4;
        // The owner sends an actor's exit event in the actions after the states batch whose info cleared
        // its furniture, or the next one; this covers relay jitter between the two.
        constexpr float kExitEventWaitSeconds = 0.5F;
        // Past the spawn allowance's usual wait; a stand-in spawned later, such as one whose cell loads
        // only now, was summoned long before.
        constexpr float kArrivalSeconds = 2.0F;
        // A position further and faster than any actor walks, such as a follower catching up with its
        // player or a script's move, is taken at once instead of played as a slide.
        constexpr float kJumpUnits = 500.0F;
        constexpr float kJumpSpeed = 2000.0F;

        // By roster kind.
        std::array<ReplayCounts, std::to_underlying(Multiplayer::kLastRosterKind) + 1> s_counts;

        ReplayCounts& CountsOf(const State& a_state)
        {
            return s_counts[std::to_underlying(a_state.kind)];
        }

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

        // The exit idles of furniture name their events Idle…Exit…, such as Skyrim.esm's
        // IdleSleepLayExitStart, idleSleepHoleExitStart, IdleWebExit, and IdleChairExitStart. Other
        // events a seated graph accepts, such as IdleStop, leave it seated.
        constexpr bool IsFurnitureExitEvent(std::string_view a_event)
        {
            return ASCIICase::StartsWith(a_event, "Idle") && ASCIICase::Contains(a_event, "Exit");
        }

        static_assert(IsFurnitureExitEvent("idleSleepHoleExitStart") && IsFurnitureExitEvent("IdleWebExit"));
        static_assert(!IsFurnitureExitEvent("IdleStop") && !IsFurnitureExitEvent("bashExit"));

        // A refused stop finds the graph outside what it stops, and a refused reaction of a raised block
        // finds it lowered, so retrying either only holds back the events behind it, such as the next
        // attack.
        constexpr bool IsDroppedWhenRefused(std::string_view a_event)
        {
            return (ASCIICase::EndsWith(a_event, "Stop") && !AnimationEvents::IsFlightEvent(a_event))
                || ASCIICase::Equals(a_event, "blockAnticipateStart") || ASCIICase::Equals(a_event, "blockHitStart");
        }

        // Attack starts, power attacks, a bow's draw and release, blocks, and a dragon's flight, whose
        // takeoffs and landings refuse the next one until they end. dragonbehavior.hkx takes a flight
        // roar only while cruising, and a dragon may roar as soon as its takeoff ends.
        constexpr bool WaitsForGraph(std::string_view a_event)
        {
            return ASCIICase::Contains(a_event, "attack") || ASCIICase::Equals(a_event, "blockStart")
                || ASCIICase::Equals(a_event, "roarStart") || AnimationEvents::IsFlightEvent(a_event);
        }

        // The swing or bash an event starts, whose clip owns the graph until it ends. A drawn bow is
        // none: its lower body stands or moves by the same locomotion edges as without it.
        constexpr std::optional<Network::AttackAction> GetStartedSwing(std::string_view a_event)
        {
            using ASCIICase::Contains;
            if (!Contains(a_event, "Start") || Contains(a_event, "bow"))
            {
                return std::nullopt;
            }
            if (Contains(a_event, "bash"))
            {
                return Network::AttackAction::kBash;
            }
            return Contains(a_event, "attack") ? std::optional{ Network::AttackAction::kNormal } : std::nullopt;
        }

        static_assert(GetStartedSwing("attackPowerStartForward") == Network::AttackAction::kNormal);
        static_assert(GetStartedSwing("AttackStartLungeBite") == Network::AttackAction::kNormal);
        static_assert(GetStartedSwing("bashPowerStart") == Network::AttackAction::kBash);
        static_assert(!GetStartedSwing("bowAttackStart") && !GetStartedSwing("crossbowAttackStart"));
        static_assert(!GetStartedSwing("attackStop") && !GetStartedSwing("staggerStart"));

        static_assert(IsDroppedWhenRefused("IdleStop") && IsDroppedWhenRefused("blockStop"));
        static_assert(IsDroppedWhenRefused("blockAnticipateStart") && !IsDroppedWhenRefused("blockStart"));
        static_assert(!IsDroppedWhenRefused("staggerStart") && !IsDroppedWhenRefused("HoverStop"));
        static_assert(WaitsForGraph("attackStart1HMBackSlash") && WaitsForGraph("bowAttackStart"));
        static_assert(WaitsForGraph("attackRelease") && WaitsForGraph("AttackStartLungeBite"));
        static_assert(WaitsForGraph("roarStart") && IsReplayed("roarStart"));
        static_assert(!WaitsForGraph("staggerStart") && !WaitsForGraph("IdleSleepLayExitStart"));

        static_assert(IsReplayed("attackPowerStartForward"));
        static_assert(IsReplayed("staggerStart"));
        static_assert(IsReplayed("FlyStartTakeOff") && IsReplayed("FlyStopPerchTower"));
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

        void Replay(State& a_state, RE::Actor& a_actor, std::optional<std::uint32_t> a_ownerTime, float a_delta)
        {
            auto& actorFlags = a_actor.GetActorRuntimeData().boolFlags;
            while (!a_state.events.empty())
            {
                const auto& head = a_state.events.front();
                const float age = a_ownerTime ? SecondsBetween(head.ownerTime, *a_ownerTime) : 0.0F;
                if (age > kMaximumEventAgeSeconds)
                {
                    ++CountsOf(a_state).stale;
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
                        logs::debug("Shared actor stand-in graph took a retried event: actor={:08X} event={} "
                                    "waitedSeconds={:.2f} ageSeconds={:.2f}",
                            a_actor.GetHandle().native_handle(), head.name, a_state.headRefusedSeconds, age);
                    }
                    ++CountsOf(a_state).replayed;
                    // An owned attack also holds back shouts, so a dragon's, whose breaths follow close on
                    // its bites, is left alone.
                    if (const auto swing = GetStartedSwing(head.name); swing && !a_state.flies)
                    {
                        AttackDispatch::Own(*a_state.actor, a_actor, *swing);
                    }
                    if (a_state.flies && AnimationEvents::IsFlightEvent(head.name))
                    {
                        a_state.flight.sourceEventElapsed = 0.0F;
                        logs::debug(
                            "Shared actor stand-in graph took a flight event: actor={:08X} event={} ageSeconds={:.2f}",
                            a_actor.GetHandle().native_handle(), head.name, age);
                    }
                    else if (ASCIICase::Equals(head.name, "roarStart"))
                    {
                        logs::debug("Shared actor stand-in graph took a roar: actor={:08X} ageSeconds={:.2f}",
                            a_actor.GetHandle().native_handle(), age);
                    }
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
                    logs::debug(
                        "Shared actor stand-in graph refused an event: actor={:08X} event={} waitedSeconds={:.2f} "
                        "ageSeconds={:.2f} clips=[{}]",
                        a_actor.GetHandle().native_handle(), head.name, a_state.headRefusedSeconds, age,
                        DescribeClips(a_actor));
                    ++CountsOf(a_state).dropped;
                }
                a_state.events.pop_front();
                a_state.headRefusedSeconds = 0.0F;
            }
        }

        // While the stand-in plays a furniture transition, its graph takes none of the owner's
        // events, which wait for the exit, or until they are too old.
        void DropStaleEvents(State& a_state, std::optional<std::uint32_t> a_ownerTime)
        {
            if (!a_ownerTime)
            {
                return;
            }
            const auto stale = [a_ownerTime](const QueuedEvent& a_event) {
                return SecondsBetween(a_event.ownerTime, *a_ownerTime) > kMaximumEventAgeSeconds;
            };
            const auto before = a_state.events.size();
            std::erase_if(a_state.events, stale);
            CountsOf(a_state).stale += static_cast<std::uint32_t>(before - a_state.events.size());
        }

        // After Replay, whose release the shots go with.
        void SyncShots(
            State& a_state, RemoteActor& a_remote, std::optional<std::uint32_t> a_ownerTime, float a_delta)
        {
            const auto shots = std::exchange(a_state.shots, {});
            if (IsConcealed(a_state))
            {
                ArrowPresentation::Clear(a_remote);
                return;
            }
            for (const auto& [shot, ownerTime] : shots)
            {
                if (!a_ownerTime || SecondsBetween(ownerTime, *a_ownerTime) <= kMaximumEventAgeSeconds)
                {
                    ArrowPresentation::QueueShot(a_remote, shot);
                }
            }
            ArrowPresentation::Update(a_remote, a_delta);
        }

        // Its exit included, while the info's furniture is already empty.
        bool IsSourceInFurniture(const State& a_state)
        {
            return a_state.furniture != 0 || (a_state.to.flags & Multiplayer::SharedActorFlags::kInFurniture) != 0;
        }

        // A dragon in the air, on a perch, or in a nest, mound, or trap.
        bool IsDragonOffItsFeet(const State& a_state, std::uint32_t a_flags)
        {
            return a_state.flies
                && (Multiplayer::SharedActorFlags::GetFlyState(a_flags) != Multiplayer::FlyState::kNone
                    || IsSourceInFurniture(a_state));
        }

        Sample Decode(const Multiplayer::SharedActorState& a_source)
        {
            return Sample{ .position = { a_source.x, a_source.y, a_source.z },
                .heading = a_source.heading,
                .pitch = a_source.pitch,
                .health = a_source.health,
                .flags = a_source.flags,
                .lookTarget = a_source.lookTarget,
                .speed = a_source.speed,
                .direction = a_source.direction };
        }

        bool IsSolid(const State& a_state)
        {
            return !IsConcealed(a_state) && !a_state.passable;
        }

        // Off the ground and off its perch in the owner's world.
        bool IsAirborne(const State& a_state)
        {
            return a_state.flies
                && Multiplayer::IsAirborne(Multiplayer::SharedActorFlags::GetFlyState(a_state.to.flags));
        }

        float GetTurn(float a_from, float a_to)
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
            return turn;
        }

        float BlendHeading(float a_from, float a_to, float a_fraction)
        {
            return a_from + GetTurn(a_from, a_to) * a_fraction;
        }

        Sample Shown(const State& a_state)
        {
            const float fraction
                = a_state.duration > 0.0F ? (std::min)(a_state.elapsed / a_state.duration, 1.0F) : 1.0F;
            const auto& from = a_state.from;
            const auto& to = a_state.to;
            const bool stale = a_state.elapsed > a_state.duration + kStaleSpeedSeconds;
            const bool sweeps = fraction < 1.0F && from.speed >= Multiplayer::kMinimumMovingGraphSpeed
                && to.speed >= Multiplayer::kMinimumMovingGraphSpeed;
            return Sample{ .position = from.position + (to.position - from.position) * fraction,
                .heading = BlendHeading(from.heading, to.heading, fraction),
                .pitch = std::lerp(from.pitch, to.pitch, fraction),
                .health = to.health,
                .flags = to.flags,
                .lookTarget = to.lookTarget,
                .speed = stale ? 0.0F : std::lerp(from.speed, to.speed, fraction),
                .direction = sweeps ? Multiplayer::InterpolateMovementDirection(from.direction, to.direction, fraction)
                                    : to.direction };
        }

        // A dead source's position is its ragdoll's, about hip height above its feet, and its stance is
        // gone. A stand-in that lives on until the member's own copy takes its ragdoll would rise and
        // sheathe, and hand both to the corpse, so it finishes its last living motion instead.
        void AcceptDeath(State& a_state, const Multiplayer::SharedActorState& a_source, const Sample& a_sample)
        {
            using namespace Multiplayer::SharedActorFlags;
            auto& to = a_state.to;
            if ((to.flags & kDead) == 0)
            {
                const auto offset = a_sample.position - to.position;
                logs::debug("Shared actor stand-in keeps its last living place: id={:08X} "
                            "sourceOffset=({:.1f},{:.1f},{:.1f}) sourceFlags={:#x} flags={:#x}",
                    a_source.id, offset.x, offset.y, offset.z, a_sample.flags, to.flags);
            }
            to.health = a_sample.health;
            to.flags = (a_sample.flags & ~kStance) | (to.flags & kStance);
        }

        bool IsJump(const State& a_state, const Sample& a_sample, std::uint32_t a_sampleTime)
        {
            const float distance = a_sample.position.GetDistance(a_state.to.position);
            const float since = (std::max)(SecondsBetween(*a_state.sampleTime, a_sampleTime), kMinimumMotionSeconds);
            return !a_state.flies && distance > kJumpUnits && distance / since > kJumpSpeed;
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
        // counts while it is no older than a motion plays, such as an idle actor's.
        float MeasureSpeed(const State& a_state, bool a_airborne)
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
            return std::hypot(travel.x, travel.y, a_airborne ? travel.z : 0.0F)
                / (std::max)(seconds, kMinimumMotionSeconds);
        }

        // Standing or moving as the source's graph, not by the ground it covers: a swing, a stagger, or a
        // taunt moves an actor whose legs do not walk.
        void UpdateGait(State& a_state, float a_graphSpeed)
        {
            if (IsAirborne(a_state) || a_graphSpeed < Multiplayer::kMinimumMovingGraphSpeed)
            {
                a_state.gait = Gait::kStanding;
                return;
            }
            const bool running
                = a_graphSpeed >= (a_state.gait == Gait::kRunning ? kStopRunningSpeed : kStartRunningSpeed);
            a_state.gait = running ? Gait::kRunning : Gait::kWalking;
        }

        // a_copyBase: the member's own copy's, when the stand-in is made from it.
        RE::TESNPC* ResolveBase(State& a_state, const Multiplayer::SharedActorInfo& a_info, RE::TESNPC* a_copyBase)
        {
            const auto choice = SharedActorBase::Choose(a_info, a_copyBase);
            const auto* race = choice.base ? choice.base->GetRace() : nullptr;
            a_state.substitute = choice.substitute;
            a_state.flies = ActorFlight::IsFlyingRace(race);
            a_state.humanoid = race && race->data.flags.any(RE::RACE_DATA::Flag::kPlayable);
            return choice.base;
        }

        // A creature that carries a weapon or armor (draugr, falmer, skeletons) rolls its own from
        // leveled lists at spawn, so it wears the owner's as a humanoid does. Returns whether it
        // started wearing them.
        bool UpdateWearsEquipment(State& a_state, const Multiplayer::PlayerEquipment& a_equipment)
        {
            // A dragon's armor is its script's blood and skin effects, and a substitute's its race's
            // storm, whose graph holds no weapon either.
            if (a_state.wearsEquipment || a_state.substitute || a_state.flies)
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

        Multiplayer::PlayerEquipment GetWornEquipment(const State& a_state, const Multiplayer::SharedActorInfo& a_info)
        {
            return a_state.look ? EnemyLook::Merge(a_info.equipment, *a_state.look) : a_info.equipment;
        }

        void StartWearingEquipment(State& a_state, Multiplayer::PlayerEquipment&& a_equipment)
        {
            a_state.spellsPending = false;
            EquipmentSync::AcceptRemoteEquipment(a_state.equipment, 0, std::move(a_equipment));
            EquipmentSync::OnActorSpawned(a_state.equipment);
        }

        void Spawn(State& a_state, const Multiplayer::SharedActorInfo& a_info, float a_delta)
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
            // A member's own copy of another's follower stays in play beside the stand-in, which looks as
            // its owner sees it.
            const bool enemy = a_state.kind == Multiplayer::RosterKind::kEnemies;
            auto source = enemy ? EnemyLook::FindSource(a_info) : std::nullopt;
            auto* base = ResolveBase(a_state, a_info, source ? source->base : nullptr);
            const auto& at = a_state.to;
            a_state.actor = base
                ? ActorSpawner::Spawn(base, at.position, at.heading, kSpawnSpeed, kSpawnStoppingDistance)
                : std::nullopt;
            if (!a_state.actor)
            {
                a_state.retryRemaining = kSpawnRetrySeconds;
                logs::debug("Shared actor stand-in not spawned: id={:08X} base={}|{:06X} substitute={}", a_info.id,
                    a_info.base.plugin, a_info.base.localFormID, a_state.substitute);
                return;
            }
            if (enemy)
            {
                ActorRegistry::SetEnemy(*a_state.actor, !a_state.humanoid);
            }
            else
            {
                ActorRegistry::SetCompanion(*a_state.actor, !a_state.humanoid);
            }
            a_state.linkedFurniture = 0;
            a_state.exitWaitSeconds = 0.0F;
            a_state.ghost.reset();
            a_state.flight = ActorFlight::Flight{ .replaysEvents = true };
            a_state.burn = {};
            // A perch is flown to by its flight events, never entered as furniture.
            a_state.perchPending = a_state.flies && a_state.furniture != 0;
            a_state.awaitingSeat = !a_state.flies && IsSourceInFurniture(a_state);
            if (a_state.furniture != 0 && !a_state.flies && !a_state.substitute)
            {
                // Seated or lying as its source already is, without an entry idle.
                ActorFurniture::ResumeFurniture(*a_state.actor, a_state.furniture);
            }
            RemoteCollision::SetSolid(*a_state.actor, IsSolid(a_state));
            a_state.wearsEquipment = false;
            a_state.spellsPending = true;
            a_state.spellAttempts = 0;
            a_state.spellRetryElapsed = kSpellRetrySeconds;
            a_state.scaled = false;
            a_state.scriptsDetached = false;
            a_state.sampleApplied = false;
            a_state.equipment = {};
            a_state.look = source ? std::optional{ std::move(source->look) } : std::nullopt;
            a_state.scale = source ? source->scale : a_info.scale;
            EffectSync::OnActorSpawned(a_state.effects);
            if (auto equipment = GetWornEquipment(a_state, a_info); UpdateWearsEquipment(a_state, equipment))
            {
                StartWearingEquipment(a_state, std::move(equipment));
            }
            const bool arrives = a_info.summoned && a_state.arrivalSeconds > 0.0F;
            if (arrives)
            {
                if (const auto actor = a_state.actor->handle.get())
                {
                    SummonPortals::PlayArrival(*actor);
                }
            }
            a_state.arrivalSeconds = 0.0F;
            logs::debug(
                "Spawned shared actor stand-in: kind={} id={:08X} summoned={} arrives={} base={}|{:06X} race={}|{:06X} "
                "resolved={:08X} substitute={} "
                "flies={} humanoid={} wearsEquipment={} copyLook={} furniture={:08X} actor={:08X}",
                Multiplayer::GetRosterKindName(a_state.kind), a_info.id, a_info.summoned, arrives, a_info.base.plugin,
                a_info.base.localFormID, a_info.race.plugin, a_info.race.localFormID, base->GetFormID(),
                a_state.substitute, a_state.flies, a_state.humanoid, a_state.wearsEquipment, a_state.look.has_value(),
                a_state.furniture, a_state.actor->handle.native_handle());
        }

        // The local player's hit never lowers the stand-in's own health, so the engine's health
        // callback, which points the source meter at an actor the player damaged, never runs for it;
        // the owner's lower health after a sent hit does that instead.
        void SyncHealth(State& a_state, RemoteActor& a_remote, const Sample& a_shown, float a_delta)
        {
            const ActorHealth::Target health{ .share = static_cast<float>(a_shown.health)
                    / static_cast<float>(Multiplayer::kMaximumSharedActorHealth) };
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

        void ApplyConcealment(State& a_state)
        {
            RemoteCollision::SetSolid(*a_state.actor, IsSolid(a_state));
            const auto actor = a_state.actor->handle.get();
            if (auto* root = actor ? actor->Get3D() : nullptr)
            {
                root->SetAppCulled(IsConcealed(a_state));
            }
        }

        void ResetPresentation(State& a_state)
        {
            a_state.hidden = false;
            a_state.awaitingSeat = false;
            a_state.passable = false;
            DragonCorpse::Stop(a_state.burn);
            a_state.events.clear();
            a_state.headRefusedSeconds = 0.0F;
            a_state.shots.clear();
            a_state.lookTarget = 0;
        }

        // The head and the breath follow where the target stands in this world, where the breath harms, so
        // it goes at whom it goes at in the owner's.
        void SyncLookTarget(
            State& a_state, RE::Actor& a_actor, const Sample& a_shown, const Multiplayer::SharedActorInfo& a_info)
        {
            auto target = PartyActors::Resolve(a_shown.lookTarget);
            if (target && !target->Is3DLoaded())
            {
                target = nullptr;
            }
            HeadTracking::SetTarget(a_actor, target.get());
            ProjectileAim::SetBreathTarget(*a_state.actor, a_actor, target.get());
            const auto formID = target ? target->GetFormID() : 0;
            if (std::exchange(a_state.lookTarget, formID) != formID)
            {
                logs::debug("Shared actor stand-in look target changed: id={:08X} target={:08X} session={} "
                            "companion={:08X}",
                    a_info.id, formID, a_shown.lookTarget.session, a_shown.lookTarget.companion);
            }
        }

        void Lose(State& a_state, const Multiplayer::SharedActorInfo& a_info)
        {
            logs::debug("Shared actor stand-in lost its actor: id={:08X}", a_info.id);
            Remove(a_state);
            a_state.retryRemaining = kSpawnRetrySeconds;
        }

        Multiplayer::AnimationState GetAnimationState(
            const State& a_state, const RemoteActor& a_remote, const Sample& a_shown)
        {
            using Multiplayer::MovementState;
            const bool moving = a_state.gait != Gait::kStanding;
            const bool walking = a_state.gait == Gait::kWalking;
            const bool sneaking = a_state.humanoid && (a_shown.flags & Multiplayer::SharedActorFlags::kSneaking) != 0;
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
            // A drawn weapon stays drawn while new hand objects are reconciled, as a remote player's does.
            const bool weaponDrawn = (a_shown.flags & Multiplayer::SharedActorFlags::kWeaponDrawn) != 0
                && (!a_state.wearsEquipment || EquipmentSync::IsReadyForWeaponDraw(a_state.equipment)
                    || ActorAnimation::GetTargetState(a_remote).weaponDrawn);
            return Multiplayer::AnimationState{
                .movementState = movement, .jumping = false, .weaponDrawn = weaponDrawn
            };
        }

        // EquipmentSync equips a wearer's hands; a creature's base holds its spells but equips them
        // only when its own AI fights.
        void EquipCreatureSpells(
            State& a_state, RE::Actor& a_actor, const Multiplayer::SharedActorInfo& a_info, float a_delta)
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
                logs::debug(
                    "Shared actor stand-in spell hands: id={:08X} equipped={} attempts={} right={:08X} left={:08X}",
                    a_info.id, equipped, a_state.spellAttempts,
                    a_actor.GetEquippedObject(false) ? a_actor.GetEquippedObject(false)->GetFormID() : 0,
                    a_actor.GetEquippedObject(true) ? a_actor.GetEquippedObject(true)->GetFormID() : 0);
            }
        }

        // The casts go through the stand-in's casters, as a remote player's do: its magic graph
        // interrupts a cast the caster did not request, so replayed cast events are refused.
        void SyncCasts(State& a_state, RemoteActor& a_remote, const Sample& a_shown, bool a_weaponDrawn, float a_delta)
        {
            using namespace Multiplayer::SharedActorFlags;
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

        // A shouting state after one that was not, or a charge after a release, is the source's next
        // shout, as VoiceSync::OnCheckpointPlayed counts a player's.
        void CountShout(State& a_state, const Multiplayer::SharedActorState& a_source, bool a_hasPrevious)
        {
            using namespace Multiplayer::SharedActorFlags;
            const auto flags = a_source.flags;
            if ((flags & kShouting) == 0)
            {
                return;
            }
            const auto previous = a_hasPrevious ? a_state.to.flags : 0;
            const bool continued = (previous & kShouting) != 0
                && ((previous & kShoutReleased) == 0 || (flags & kShoutReleased) != 0);
            if (a_source.shout != a_state.shoutReference)
            {
                a_state.shoutReference = a_source.shout;
                a_state.shout = EquipmentSync::ResolveShoutOrStandIn(a_source.shout);
            }
            else if (continued)
            {
                return;
            }
            ++a_state.shoutID;
        }

        void SyncShout(State& a_state, RemoteActor& a_remote, const Sample& a_shown, float a_delta)
        {
            using namespace Multiplayer::SharedActorFlags;
            const auto flags = a_shown.flags;
            VoicePresentation::ApplyShout(a_remote,
                VoicePresentation::ShoutRequest{ .shout = a_state.shout,
                    .shoutID = a_state.shoutID,
                    .shouting = (flags & kShouting) != 0,
                    .released = (flags & kShoutReleased) != 0,
                    .failed = (flags & kShoutFailed) != 0,
                    .words = GetShoutWords(flags),
                    .ignoresWeapon = IsDragonOffItsFeet(a_state, flags) },
                a_remote.ready, a_delta);
        }

        // The idles of furniture an actor waits in name it as the actor's linked reference, which every
        // placed ambusher has and a spawned stand-in lacks: Skyrim.esm's coffin, alcove, ceiling hole, and
        // web idles, the instant entries and the exits, compare its base with GetIsID run on the linked
        // reference without a keyword. The last one stays for the exit.
        void LinkFurniture(State& a_state, RE::Actor& a_actor)
        {
            if (a_state.furniture == 0 || a_state.furniture == a_state.linkedFurniture)
            {
                return;
            }
            auto* furniture = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_state.furniture);
            if (!furniture)
            {
                return;
            }
            a_actor.extraList.SetLinkedRef(furniture, nullptr);
            a_state.linkedFurniture = a_state.furniture;
        }

        void StopAwaitingSeat(State& a_state, const Multiplayer::SharedActorInfo& a_info, std::string_view a_reason)
        {
            if (!a_state.awaitingSeat)
            {
                return;
            }
            a_state.awaitingSeat = false;
            ApplyConcealment(a_state);
            const auto& remote = *a_state.actor;
            logs::debug("Shared actor stand-in stopped waiting for its seat: id={:08X} actor={:08X} furniture={:08X} "
                        "reason={} readyElapsed={:.2f}",
                a_info.id, remote.handle.native_handle(), ActorFurniture::GetTargetFurniture(remote), a_reason,
                remote.readyElapsed);
        }

        // A stand-in spawned for an actor in furniture shows once seated, or once the source is out.
        void UpdateAwaitingSeat(State& a_state, const RemoteActor& a_remote, RE::Actor& a_actor,
            const Multiplayer::SharedActorInfo& a_info)
        {
            if (ActorFurniture::IsSeated(a_actor, a_remote) && ActorFurniture::GetTargetFurniture(a_remote) != 0)
            {
                StopAwaitingSeat(a_state, a_info, "seated");
            }
            else if (!IsSourceInFurniture(a_state))
            {
                StopAwaitingSeat(a_state, a_info, "source out of furniture");
            }
        }

        // Plays the exit idle its source chose, whose event arrives with its stand-up or wake: a
        // stand-in without its source's scripts may fail the exit idles' conditions, such as Arvel's web
        // exit, which needs a variable his web's script sets. Without one the graph takes within
        // kExitEventWaitSeconds, the stand-in's own get-up chooses.
        void StartExit(State& a_state, RemoteActor& a_remote, RE::Actor& a_actor,
            const Multiplayer::SharedActorInfo& a_info, float a_delta)
        {
            a_state.exitWaitSeconds += FrameTime::Clamp(a_delta);
            auto& events = a_state.events;
            const auto exitEvent = std::ranges::find_if(
                events, [](const QueuedEvent& a_event) { return IsFurnitureExitEvent(a_event.name); });
            if (exitEvent != events.end())
            {
                // Events before the exit event were sent while the source still sat or lay; those after it,
                // such as its first attack, wait for the exit to end.
                const auto name = std::move(exitEvent->name);
                CountsOf(a_state).skipped += static_cast<std::uint32_t>(std::distance(events.begin(), exitEvent));
                events.erase(events.begin(), std::next(exitEvent));
                if (ActorFurniture::StartExitWithEvent(a_actor, a_remote, RE::BSFixedString{ name }))
                {
                    ActorFurniture::SetFurnitureState(a_remote, 0);
                    ++CountsOf(a_state).replayed;
                    return;
                }
                ++CountsOf(a_state).dropped;
                logs::warn("Shared actor stand-in graph refused its source's furniture exit: id={:08X} event={}",
                    a_info.id, name);
            }
            if (a_state.exitWaitSeconds < kExitEventWaitSeconds)
            {
                return;
            }
            std::string queued;
            for (const auto& event : events | std::views::take(8))
            {
                queued += queued.empty() ? event.name : "," + event.name;
            }
            logs::warn("Shared actor stand-in got no furniture exit event from its source, using its own get-up: "
                       "id={:08X} waitedSeconds={:.2f} queued={} events={}",
                a_info.id, a_state.exitWaitSeconds, events.size(), queued);
            ActorFurniture::SetFurnitureState(a_remote, 0);
        }

        // A script may make its source a ghost, as Arvel's package does while his web holds
        // him, so that swings aimed at both reach the web.
        void SyncGhost(
            State& a_state, RE::Actor& a_actor, const Sample& a_shown, const Multiplayer::SharedActorInfo& a_info)
        {
            const bool ghost = (a_shown.flags & Multiplayer::SharedActorFlags::kGhost) != 0;
            if (!a_state.ghost)
            {
                a_state.ghost = a_actor.IsGhost();
            }
            if (*a_state.ghost == ghost)
            {
                return;
            }
            a_state.ghost = ghost;
            CombatIsolation::SetGhost(a_actor, ghost);
            logs::debug("Shared actor stand-in ghost changed: id={:08X} actor={:08X} ghost={} applied={}", a_info.id,
                a_actor.GetFormID(), ghost, a_actor.IsGhost() == ghost);
        }

        // The instant entries of Skyrim.esm's dragon perches and mounds, which its idles send a dragon
        // loaded on one; null for any other furniture.
        const char* GetPerchEvent(RE::FormID a_furniture)
        {
            struct Perch
            {
                Multiplayer::FormReference base;
                const char* event;
            };
            static const std::array kPerches{
                Perch{ { "Skyrim.esm", 0x0001CC4A }, "EnterPerchAmpInstant" },
                Perch{ { "Skyrim.esm", 0x0001E595 }, "EnterPerchTowerInstant" },
                Perch{ { "Skyrim.esm", 0x000AA934 }, "EnterPerchRockL02Instant" },
                Perch{ { "Skyrim.esm", 0x0006CF46 }, "EnterPerchTowerAttackInstant" },
                Perch{ { "Skyrim.esm", 0x000C4E54 }, "EnterFurnitureNestInstant" },
                Perch{ { "Skyrim.esm", 0x000CAB95 }, "EnterFurnitureMoundInstant" },
                Perch{ { "Skyrim.esm", 0x0001A315 }, "EnterFurnitureTrapInstant" },
                Perch{ { "Dawnguard.esm", 0x0000700C }, "EnterPerchLakeDiveInstant" },
            };
            const auto* furniture = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_furniture);
            const auto* base = furniture ? furniture->GetBaseObject() : nullptr;
            for (const auto& perch : kPerches)
            {
                if (base && FormLookup::ResolveFormID(perch.base) == base->GetFormID())
                {
                    return perch.event;
                }
            }
            return nullptr;
        }

        // One perched before the stand-in spawned; later ones come as the flight events that land on
        // them.
        void EnterPerch(State& a_state, RE::Actor& a_actor, const Multiplayer::SharedActorInfo& a_info)
        {
            a_state.perchPending = false;
            const char* event = a_state.furniture != 0 && !IsAirborne(a_state) ? GetPerchEvent(a_state.furniture)
                                                                               : nullptr;
            const bool accepted
                = event && AnimationFirewall::NotifyNetworkAnimationGraph(a_actor, RE::BSFixedString{ event });
            logs::debug("Shared actor stand-in spawned on a perch: id={:08X} actor={:08X} furniture={:08X} event={} "
                        "accepted={}",
                a_info.id, a_actor.GetFormID(), a_state.furniture, event ? event : "none", accepted);
        }

        // As a peer's furniture: an entry once the stand-in's locomotion has settled, and an exit with
        // its source's. Returns whether the furniture owns the stand-in.
        bool SyncFurniture(State& a_state, RemoteActor& a_remote, RE::Actor& a_actor,
            const Multiplayer::SharedActorInfo& a_info, float a_delta)
        {
            LinkFurniture(a_state, a_actor);
            const auto target = ActorFurniture::GetTargetFurniture(a_remote);
            if (target == a_state.furniture)
            {
                a_state.exitWaitSeconds = 0.0F;
            }
            else if (a_state.furniture == 0 && ActorFurniture::IsSeated(a_actor, a_remote))
            {
                StartExit(a_state, a_remote, a_actor, a_info, a_delta);
            }
            else if (a_state.furniture == 0 || ActorFurniture::IsFurnitureInteractionPlaying(a_remote)
                     || ActorAnimation::IsAnimationStateSettled(a_remote))
            {
                ActorFurniture::SetFurnitureState(a_remote, a_state.furniture);
            }
            return ActorFurniture::IsFurnitureInteractionPlaying(a_remote);
        }
    }

    void AcceptInfo(State& a_state, const Multiplayer::SharedActorInfo& a_info)
    {
        EffectSync::AcceptSharedActorEffects(a_state.effects, a_info.id, a_info.effects);
        if (a_info.furniture != a_state.furnitureReference)
        {
            a_state.furnitureReference = a_info.furniture;
            a_state.furniture = a_info.furniture.IsEmpty() ? 0 : FormLookup::ResolveFormID(a_info.furniture);
            logs::debug("Shared actor stand-in's furniture changed: id={:08X} reference={}|{:06X} furniture={:08X}",
                a_info.id, a_info.furniture.plugin, a_info.furniture.localFormID, a_state.furniture);
        }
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
            logs::debug("Shared actor stand-in started wearing its source's equipment: id={:08X}", a_info.id);
            StartWearingEquipment(a_state, std::move(equipment));
        }
        else
        {
            a_state.spellsPending = true;
            a_state.spellAttempts = 0;
            a_state.spellRetryElapsed = kSpellRetrySeconds;
        }
    }

    void AcceptState(State& a_state, const Multiplayer::SharedActorState& a_source, std::uint32_t a_sampleTime)
    {
        auto sample = Decode(a_source);
        CountShout(a_state, a_source, a_state.sampleTime.has_value());
        if (a_state.sampleTime && a_state.actor && !a_state.actor->dead
            && (sample.flags & Multiplayer::SharedActorFlags::kDead) != 0)
        {
            AcceptDeath(a_state, a_source, sample);
            a_state.sampleTime = a_sampleTime;
            return;
        }
        a_state.headingRate = 0.0F;
        if (!a_state.sampleTime || IsJump(a_state, sample, a_sampleTime))
        {
            a_state.from = sample;
            a_state.duration = 0.0F;
            a_state.pathSpeed = 0.0F;
            a_state.trailSize = 0;
        }
        else
        {
            const float since = SecondsBetween(*a_state.sampleTime, a_sampleTime);
            a_state.from = Shown(a_state);
            a_state.duration = std::clamp(since, kMinimumMotionSeconds, kMaximumMotionSeconds);
            a_state.pathSpeed = a_state.from.position.GetDistance(sample.position) / a_state.duration;
            a_state.headingRate
                = GetTurn(a_state.to.heading, sample.heading) / (std::max)(since, kMinimumMotionSeconds);
        }
        AddToTrail(a_state, sample.position, a_sampleTime);
        a_state.to = sample;
        a_state.speed = MeasureSpeed(a_state, IsAirborne(a_state));
        a_state.elapsed = 0.0F;
        a_state.sampleTime = a_sampleTime;
        a_state.sampleApplied = false;
    }

    void AcceptEvents(State& a_state, std::vector<std::string>&& a_events, std::uint32_t a_ownerTime)
    {
        // Events reach only a stand-in that can play them; a later sample sets the rest.
        const bool playable = a_state.actor && a_state.actor->ready && !a_state.actor->dead;
        for (auto& event : a_events)
        {
            if (playable && a_state.substitute)
            {
                event = SharedActorBase::GetSubstituteEvent(event);
            }
            if (!playable || event.empty() || !IsReplayed(event))
            {
                ++CountsOf(a_state).skipped;
                continue;
            }
            if (a_state.events.size() == kMaximumQueuedEvents)
            {
                a_state.events.pop_front();
                a_state.headRefusedSeconds = 0.0F;
                ++CountsOf(a_state).dropped;
            }
            a_state.events.push_back(QueuedEvent{ .name = std::move(event), .ownerTime = a_ownerTime });
        }
    }

    void AcceptShots(State& a_state, const std::vector<Multiplayer::Shot>& a_shots, std::uint32_t a_ownerTime)
    {
        if (!a_state.actor || !a_state.actor->ready || a_state.actor->dead)
        {
            return;
        }
        for (const auto& shot : a_shots)
        {
            a_state.shots.push_back({ .shot = shot, .ownerTime = a_ownerTime });
        }
    }

    void AcceptSentHit(State& a_state)
    {
        a_state.meterHitSeconds = ActorHealth::kMeterHitSeconds;
    }

    void Sync(State& a_state, const Multiplayer::SharedActorInfo& a_info, std::optional<std::uint32_t> a_ownerTime,
        float a_delta)
    {
        PROFILE_FUNCTION();
        if (!a_state.sampleTime)
        {
            return;
        }
        a_state.arrivalSeconds = (std::max)(a_state.arrivalSeconds - FrameTime::Clamp(a_delta), 0.0F);
        if (!a_state.actor)
        {
            if ((a_state.to.flags & Multiplayer::SharedActorFlags::kDead) != 0)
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
        const auto shown = Shown(a_state);
        UpdateGait(a_state, shown.speed);
        auto& remote = *a_state.actor;
        if (IsConcealed(a_state))
        {
            KeepHidden(remote);
        }
        const bool dead = (shown.flags & Multiplayer::SharedActorFlags::kDead) != 0;
        if (remote.dead)
        {
            // A corpse is left to the engine; one the owner's game revived is spawned again.
            if (!dead)
            {
                logs::debug("Shared actor stand-in revived: id={:08X}", a_info.id);
                Remove(a_state);
            }
            else if (a_state.flies && a_info.dragonScript)
            {
                if (const auto corpse = remote.handle.get())
                {
                    DragonCorpse::Advance(a_state.burn, *corpse, a_state.absorbsSoul, a_delta);
                }
            }
            return;
        }
        if (dead && remote.ready && !a_state.deathDeferred)
        {
            StopAwaitingSeat(a_state, a_info, "source died");
            a_state.events.clear();
            ActorFlight::Release(remote, a_state.flight);
            VoicePresentation::Release(remote);
            if (!ActorDeath::PrepareKill(remote))
            {
                return;
            }
            if (remote.companion)
            {
                SurvivalPolicy::DispelScriptedAbilities(remote);
            }
            const bool killed = ActorDeath::Kill(remote);
            logs::debug("Shared actor stand-in died: id={:08X} killed={}", a_info.id, killed);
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
            // An actor in furniture lies or hangs where the ground probe would not put it, such as a
            // spider in its ceiling hole, and a dragon flies there.
            ActorMovement::SetTargetMovement(
                remote, a_state.to.position, a_state.speed, false,
                !IsSourceInFurniture(a_state) && !IsAirborne(a_state), false);
        }
        const bool airborne = IsAirborne(a_state);
        ActorMovement::SetAnimationSample(
            remote, airborne ? a_state.speed : shown.speed, airborne ? 0.0F : shown.direction);
        // On foot a turn shows by its samples alone; in flight its rate banks the body too.
        const float headingRate = airborne && a_state.elapsed < a_state.duration ? a_state.headingRate : 0.0F;
        // On foot at the motion's own speed: slower, the stand-in would fall behind while its source
        // speeds up, and jump the rest once it stands.
        ActorMovement::SetTargetTransform(remote, shown.position, shown.heading, headingRate, shown.pitch,
            airborne ? a_state.speed : a_state.pathSpeed);

        bool furniturePlaying = false;
        if (const auto actor = remote.handle.get(); actor && remote.ready)
        {
            // A substitute's graph has no furniture: it waits concealed until its source is out.
            if (!a_state.substitute && !a_state.flies)
            {
                furniturePlaying = SyncFurniture(a_state, remote, *actor, a_info, a_delta);
            }
            UpdateAwaitingSeat(a_state, remote, *actor, a_info);
            SyncGhost(a_state, *actor, shown, a_info);
        }
        const auto target = GetAnimationState(a_state, remote, shown);
        if (!furniturePlaying && remote.ready && ActorAnimation::IsAnimationStateSettledExceptLanding(remote)
            && ActorAnimation::GetTargetState(remote) != target)
        {
            ActorAnimation::SetAnimationState(remote, target);
        }
        const ActorFlight::Request flight{ .flight = a_state.flight,
            .state = Multiplayer::SharedActorFlags::GetFlyState(shown.flags),
            .wing = Multiplayer::SharedActorFlags::GetWingState(shown.flags) };
        if (!ActorRuntime::Update(remote, a_delta, furniturePlaying ? std::nullopt : std::optional{ target },
                a_state.flies ? &flight : nullptr))
        {
            Lose(a_state, a_info);
            return;
        }
        if (remote.ready)
        {
            if (a_state.spellsPending)
            {
                if (const auto actor = remote.handle.get())
                {
                    EquipCreatureSpells(a_state, *actor, a_info, a_delta);
                }
            }
            SyncCasts(a_state, remote, shown, target.weaponDrawn, a_delta);
            if (!a_state.substitute)
            {
                // A substitute's graph has no voice events, so a shout would hold its voice unfired.
                SyncShout(a_state, remote, shown, a_delta);
            }
            EffectSync::SyncSharedActorEffects(a_state.effects, a_info.id, remote, a_delta);
        }
        if (remote.ready && a_state.perchPending)
        {
            if (const auto actor = remote.handle.get())
            {
                EnterPerch(a_state, *actor, a_info);
            }
        }
        // After the movement update, which may send the step an attack waits for.
        if (remote.ready && !a_state.events.empty())
        {
            if (a_state.furniture != 0 && !a_state.flies)
            {
                // Sent while the source stays in its furniture: its exit event comes only after the info
                // that clears it.
                CountsOf(a_state).skipped += static_cast<std::uint32_t>(a_state.events.size());
                a_state.events.clear();
            }
            else if (ActorFurniture::IsFurnitureInteractionPlaying(remote))
            {
                DropStaleEvents(a_state, a_ownerTime);
            }
            else if (const auto actor = remote.handle.get())
            {
                Replay(a_state, *actor, a_ownerTime, a_delta);
            }
        }
        if (remote.ready)
        {
            SyncShots(a_state, remote, a_ownerTime, a_delta);
        }
        if (remote.ready && !a_state.scriptsDetached)
        {
            a_state.scriptsDetached = ActorSpawner::DetachScripts(remote);
        }
        if (remote.ready && a_state.flies)
        {
            DragonEffects::Play(remote, a_info.dragonScript && !IsConcealed(a_state));
            if (const auto actor = remote.handle.get())
            {
                SyncLookTarget(a_state, *actor, shown, a_info);
            }
        }
        if (remote.ready && !a_state.scaled)
        {
            a_state.scaled = true;
            if (const auto actor = remote.handle.get(); actor && std::abs(a_state.scale - 1.0F) > 0.001F)
            {
                actor->SetScale(a_state.scale);
            }
        }
    }

    void AnnounceArrival(State& a_state)
    {
        a_state.arrivalSeconds = kArrivalSeconds;
    }

    void PlayDeparture(const State& a_state, const Multiplayer::SharedActorInfo& a_info)
    {
        if (!a_info.summoned || !a_state.actor || !a_state.actor->ready || IsConcealed(a_state))
        {
            return;
        }
        if (const auto actor = a_state.actor->handle.get(); actor && actor->Is3DLoaded())
        {
            SummonPortals::PlayDeparture(*actor);
        }
    }

    ReplayCounts ConsumeReplayCounts(Multiplayer::RosterKind a_kind)
    {
        return std::exchange(s_counts[std::to_underlying(a_kind)], {});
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
        ApplyConcealment(a_state);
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
        RemoteCollision::SetSolid(*a_state.actor, IsSolid(a_state));
        if (const auto actor = a_state.actor->handle.get())
        {
            RemoteCollision::SetSkeletonIsolated(*actor, *a_state.actor, a_passable, "ragdoll transfer");
        }
    }

    bool IsReadyToShow(const State& a_state)
    {
        const auto& actor = a_state.actor;
        return actor && actor->ready && actor->readyElapsed >= kShowSettleSeconds && !a_state.awaitingSeat
            && ActorAnimation::IsAnimationStateSettledExceptLanding(*actor)
            && (!a_state.wearsEquipment || EquipmentSync::IsSettled(a_state.equipment));
    }

    bool IsConcealed(const State& a_state)
    {
        return a_state.hidden || a_state.awaitingSeat;
    }

    void Remove(State& a_state)
    {
        ResetPresentation(a_state);
        if (a_state.actor)
        {
            VoicePresentation::Release(*a_state.actor);
            ActorSpawner::Remove(*a_state.actor);
            a_state.actor.reset();
        }
    }

    void Forget(State& a_state)
    {
        ResetPresentation(a_state);
        if (a_state.actor)
        {
            VoicePresentation::Forget(*a_state.actor);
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
