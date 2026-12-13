#include "sync/enemies/EnemyCopy.h"
#include "actor/ActorAnimation.h"
#include "actor/ActorDeath.h"
#include "actor/ActorMovement.h"
#include "actor/ActorRegistry.h"
#include "actor/ActorRuntime.h"
#include "actor/ActorSpawner.h"
#include "actor/AnimationEvents.h"
#include "actor/AnimationFirewall.h"
#include "forms/FormLookup.h"
#include "protocol/Quantization.h"
#include "runtime/FrameTime.h"
#include "runtime/Profiling.h"
#include "sync/ActorLifecycle.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <cmath>
#include <numbers>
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
        // A sample is played over the time since the enemy's previous one, within these bounds.
        constexpr float kMinimumMotionSeconds = 0.05F;
        constexpr float kMaximumMotionSeconds = 0.3F;
        // Below the first, an enemy stands; below the second, it walks. Vanilla NPCs walk at about
        // 80-130 units per second and run at 300-400.
        constexpr float kStandingSpeed = 15.0F;
        constexpr float kWalkingSpeed = 200.0F;
        // EncWisp, the floating light of Skyrim.esm, for a base this game does not have.
        const Multiplayer::FormReference kWispBase{ "Skyrim.esm", 0x0002C3C7 };
        // A graph may refuse an event while it finishes a transition the stand-in entered later
        // than its source, such as a draw before an attack.
        constexpr float kRefusedEventRetrySeconds = 0.25F;
        // Over a few seconds of the busiest enemy seen (14 accepted events per second).
        constexpr std::size_t kMaximumQueuedEvents = 48;

        ReplayCounts s_counts;

        // Events the stand-in's own state already sends: movement from its samples, death from
        // DEAD, and, on a humanoid, draws and equips from WEAPON_DRAWN and its equipment. Kill
        // moves are pairs a stand-in never plays.
        constexpr bool IsReplayed(std::string_view a_event, bool a_humanoid)
        {
            using ASCIICase::Contains;
            using ASCIICase::Equals;
            using ASCIICase::StartsWith;
            for (const std::string_view locomotion : { "moveStart", "moveStop", "SprintStart", "SprintStop",
                     "sneakStart", "sneakStop", "IdleForceDefaultState" })
            {
                if (Equals(a_event, locomotion))
                {
                    return false;
                }
            }
            if (StartsWith(a_event, "turn") || StartsWith(a_event, "Cyclic") || Equals(a_event, "Ragdoll")
                || Contains(a_event, "Death") || Contains(a_event, "KillMove") || Contains(a_event, "Paired"))
            {
                return false;
            }
            return !a_humanoid || !AnimationEvents::IsWeaponTransitionTraceEvent(a_event);
        }

        static_assert(IsReplayed("attackPowerStartForward", true));
        static_assert(IsReplayed("staggerStart", true));
        static_assert(IsReplayed("weaponDraw", false));
        static_assert(!IsReplayed("weaponDraw", true));
        static_assert(!IsReplayed("MagicForceEquipLeft", true));
        static_assert(!IsReplayed("moveStart", false));
        static_assert(!IsReplayed("TurnLeft", false));
        static_assert(!IsReplayed("DeathAnimation", false));
        static_assert(!IsReplayed("KillMoveTrollA", false));

        void Replay(State& a_state, RE::Actor& a_actor, float a_delta)
        {
            while (!a_state.events.empty())
            {
                const RE::BSFixedString event{ a_state.events.front() };
                if (!AnimationFirewall::NotifyNetworkAnimationGraph(a_actor, event))
                {
                    a_state.headRefusedSeconds += FrameTime::Clamp(a_delta);
                    if (a_state.headRefusedSeconds < kRefusedEventRetrySeconds)
                    {
                        return;
                    }
                    logs::debug("Enemy stand-in graph refused an event: actor={:08X} event={}",
                        a_actor.GetHandle().native_handle(), a_state.events.front());
                    ++s_counts.dropped;
                }
                else
                {
                    ++s_counts.replayed;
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

        RE::TESNPC* ResolveBase(State& a_state, const Multiplayer::EnemyInfo& a_info)
        {
            auto* base = FormLookup::ResolveForm<RE::TESNPC>(a_info.base);
            a_state.wisp = !base || base->IsPlayer();
            if (a_state.wisp)
            {
                base = FormLookup::ResolveForm<RE::TESNPC>(kWispBase);
            }
            const auto* race = base ? base->GetRace() : nullptr;
            a_state.humanoid = !a_state.wisp && race && race->data.flags.any(RE::RACE_DATA::Flag::kPlayable);
            return base;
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
            auto* base = ResolveBase(a_state, a_info);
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
            ActorRegistry::SetEnemy(*a_state.actor);
            a_state.scaled = false;
            a_state.scriptsDetached = false;
            a_state.maximumHealth = 0.0F;
            a_state.sampleApplied = false;
            a_state.equipment = {};
            if (a_state.humanoid)
            {
                EquipmentSync::AcceptRemoteEquipment(
                    a_state.equipment, 0, Multiplayer::PlayerEquipment{ a_info.equipment });
                EquipmentSync::OnActorSpawned(a_state.equipment);
            }
            logs::debug(
                "Spawned enemy stand-in: enemy={:08X} base={}|{:06X} resolved={:08X} wisp={} humanoid={} "
                "actor={:08X} dead={}",
                a_info.id, a_info.base.plugin, a_info.base.localFormID, base->GetFormID(), a_state.wisp,
                a_state.humanoid, a_state.actor->handle.native_handle(),
                (at.flags & Multiplayer::EnemyFlags::kDead) != 0);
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
            const bool moving = a_state.speed >= kStandingSpeed && a_state.elapsed < a_state.duration;
            const bool walking = a_state.speed < kWalkingSpeed;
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
            const bool weaponDrawn = a_state.humanoid && (a_shown.flags & Multiplayer::EnemyFlags::kWeaponDrawn) != 0
                && EquipmentSync::IsReadyForWeaponDraw(a_state.equipment);
            return Multiplayer::AnimationState{
                .movementState = movement, .jumping = false, .weaponDrawn = weaponDrawn
            };
        }
    }

    void AcceptInfo(State& a_state, const Multiplayer::EnemyInfo& a_info)
    {
        if (a_state.actor && a_state.humanoid)
        {
            EquipmentSync::AcceptRemoteEquipment(
                a_state.equipment, 0, Multiplayer::PlayerEquipment{ a_info.equipment });
        }
    }

    void AcceptState(State& a_state, const Multiplayer::EnemyState& a_enemy, std::uint32_t a_sampleTime)
    {
        auto sample = Decode(a_enemy);
        if (!a_state.sampleTime)
        {
            a_state.from = sample;
            a_state.duration = 0.0F;
            a_state.speed = 0.0F;
        }
        else
        {
            const auto sinceMilliseconds
                = (a_sampleTime + Network::kSampleTimeModulus - *a_state.sampleTime) % Network::kSampleTimeModulus;
            const float since = static_cast<float>(sinceMilliseconds) / 1000.0F;
            a_state.from = Shown(a_state);
            a_state.duration = std::clamp(since, kMinimumMotionSeconds, kMaximumMotionSeconds);
            const auto travel = sample.position - a_state.to.position;
            a_state.speed = std::hypot(travel.x, travel.y) / (std::max)(since, kMinimumMotionSeconds);
        }
        a_state.to = sample;
        a_state.elapsed = 0.0F;
        a_state.sampleTime = a_sampleTime;
        a_state.sampleApplied = false;
    }

    void AcceptEvents(State& a_state, std::vector<std::string>&& a_events)
    {
        // Events reach only a stand-in that can play them; a later sample sets the rest. A wisp's
        // graph is not its source's.
        const bool playable = a_state.actor && a_state.actor->ready && !a_state.actor->dead && !a_state.wisp;
        for (auto& event : a_events)
        {
            if (!playable || !IsReplayed(event, a_state.humanoid))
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
            a_state.events.push_back(std::move(event));
        }
    }

    void Sync(State& a_state, const Multiplayer::EnemyInfo& a_info, float a_delta)
    {
        PROFILE_FUNCTION();
        if (!a_state.sampleTime)
        {
            return;
        }
        if (!a_state.actor)
        {
            Spawn(a_state, a_info, a_delta);
            if (!a_state.actor)
            {
                return;
            }
        }
        a_state.elapsed += FrameTime::Clamp(a_delta);
        const auto shown = Shown(a_state);
        auto& remote = *a_state.actor;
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
        if (dead && remote.ready)
        {
            a_state.events.clear();
            const bool killed = ActorDeath::Kill(remote);
            logs::debug("Enemy stand-in died: enemy={:08X} killed={}", a_info.id, killed);
            return;
        }

        remote.health = ActorHealth::Target{ .share
            = static_cast<float>(shown.health) / static_cast<float>(Multiplayer::kMaximumEnemyHealth) };
        if (a_state.humanoid)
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
        // After the movement update, which may send the step an attack waits for.
        if (remote.ready && !a_state.events.empty())
        {
            if (const auto actor = remote.handle.get())
            {
                Replay(a_state, *actor, a_delta);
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
            if (const auto actor = remote.handle.get(); actor && std::abs(a_info.scale - 1.0F) > 0.001F)
            {
                actor->SetScale(a_info.scale);
            }
        }
    }

    ReplayCounts ConsumeReplayCounts()
    {
        return std::exchange(s_counts, {});
    }

    void Remove(State& a_state)
    {
        a_state.events.clear();
        a_state.headRefusedSeconds = 0.0F;
        if (a_state.actor)
        {
            ActorSpawner::Remove(*a_state.actor);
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
