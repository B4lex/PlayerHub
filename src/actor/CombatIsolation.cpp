#include "actor/CombatIsolation.h"
#include "actor/ActorConstants.h"
#include "actor/ActorRegistry.h"
#include "actor/DestructionStages.h"
#include "actor/EnemyRules.h"
#include "actor/GameplayPolicy.h"
#include "actor/HeldActors.h"
#include "actor/HitApplication.h"
#include "actor/HitCapture.h"
#include "actor/SpellIsolation.h"
#include "runtime/CodeDetour.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace CombatIsolation
{
    namespace
    {
        using ActorConstants::ShouldLogOccurrence;
        using CodeDetour::EntryDetourTrampolineSize;
        using CodeDetour::WriteEntryDetour;

        PROFILE_HOOK_COUNTER(s_hostilityProfile, "hostility checks");
        PROFILE_HOOK_COUNTER(s_hitProfile, "hit isolation");
        PROFILE_HOOK_COUNTER(s_releaseProfile, "arrow release");
        PROFILE_HOOK_COUNTER(s_knockProfile, "knock explosion");

        // On a party member, the leader's enemy is the member's enemy too.
        bool IsSharedEnemyOfPlayer(const RE::Actor* a_standIn, const RE::Actor* a_other)
        {
            return a_other && a_other->IsPlayerRef() && ActorRegistry::IsEnemy(a_standIn);
        }

        enum class CombatQuery : std::uint8_t
        {
            kEngine,
            kIsolated,
            kHostile,
            // A shared enemy asks about a party member's stand-in, whose own base has no faction:
            // the engine would judge it a neutral stranger, which only a very aggressive enemy
            // attacks on sight. It answers as it would for the player. The same for the stand-in of a
            // member's companion.
            kAsPlayer,
            // The local player's companion asks about a shared enemy's stand-in that fights the party.
            // By itself the engine never sets it on one: the player never enters combat with a
            // stand-in, a commanded actor or teammate fights only what fights it or its commander, and
            // a familiar has aggression 0.
            kCompanion
        };

        CombatQuery ClassifyCombatQuery(const RE::Actor* a_actor, const RE::Actor* a_target, std::string_view a_path)
        {
            PROFILE_HOOK(s_hostilityProfile);
            // A held actor is out of play for a party member: nothing fights it, and it fights nothing.
            if (!ActorRegistry::IsRegistered(a_target) && !ActorRegistry::IsRegistered(a_actor)
                && !HeldActors::IsHeld(a_actor) && !HeldActors::IsHeld(a_target))
            {
                return CombatQuery::kEngine;
            }
            // A party leader's shared enemy and the stand-ins of a party member and its companions
            // fight; the enemy's hits go to the member through HitCapture.
            if (HitCapture::IsEnemyEngagement(a_actor, a_target))
            {
                return CombatQuery::kAsPlayer;
            }
            if (HitCapture::IsEnemyEngagement(a_target, a_actor))
            {
                return CombatQuery::kEngine;
            }
            if (HitCapture::IsCompanionEngagement(a_actor, a_target))
            {
                return CombatQuery::kCompanion;
            }
            if (HitCapture::IsCompanionEngagement(a_target, a_actor))
            {
                return CombatQuery::kHostile;
            }
            if (IsSharedEnemyOfPlayer(a_actor, a_target) || IsSharedEnemyOfPlayer(a_target, a_actor))
            {
                static std::atomic_uint32_t hostileCount{ 0 };
                const auto count = ++hostileCount;
                if (ShouldLogOccurrence(count))
                {
                    logs::debug(
                        "Shared enemy stand-in hostile to the player: path={} actor={:08X} target={:08X} "
                        "count={}",
                        a_path, a_actor ? a_actor->GetFormID() : 0, a_target ? a_target->GetFormID() : 0, count);
                }
                return CombatQuery::kHostile;
            }

            static std::atomic_uint32_t suppressedCount{ 0 };
            const auto count = ++suppressedCount;
            if (ShouldLogOccurrence(count))
            {
                logs::debug(
                    "Suppressed local hostility involving remote or held actor: path={} actor={:08X} target={:08X} "
                    "count={}",
                    a_path, a_actor ? a_actor->GetFormID() : 0, a_target ? a_target->GetFormID() : 0, count);
            }
            return CombatQuery::kIsolated;
        }

        // Whether the engine finds a shared enemy hostile to the player. It finds a commanded actor so
        // only while the player already fights it or its commander (ID 37534), which the leader may not
        // while the enemies fight a member, so an enemy's summon also answers as its commander.
        template <class Judge>
        bool IsHostileToPlayer(RE::Actor& a_enemy, Judge a_judge)
        {
            if (a_judge(a_enemy))
            {
                return true;
            }
            const auto commander = EnemyRules::GetCommander(a_enemy);
            return commander && a_judge(*commander);
        }

        bool LogPlayerHostility(const RE::Actor* a_enemy, const RE::Actor* a_standIn, bool a_hostile,
            std::string_view a_path)
        {
            static std::atomic_uint32_t count{ 0 };
            if (const auto occurrence = ++count; ShouldLogOccurrence(occurrence))
            {
                logs::debug("Shared enemy judged a party member's stand-in as the player: path={} enemy={:08X} "
                            "standIn={:08X} hostile={} count={}",
                    a_path, a_enemy->GetFormID(), a_standIn->GetFormID(), a_hostile, occurrence);
            }
            return a_hostile;
        }

        void LogSuppressedHit(const RE::Actor* a_aggressor, const RE::TESObjectREFR* a_target, std::string_view a_path)
        {
            static std::atomic_uint32_t suppressedCount{ 0 };
            const auto count = ++suppressedCount;
            if (ShouldLogOccurrence(count))
            {
                logs::debug(
                    "Suppressed hit involving remote or held actor: path={} aggressor={:08X} target={:08X} count={}",
                    a_path, a_aggressor ? a_aggressor->GetFormID() : 0, a_target ? a_target->GetFormID() : 0, count);
            }
        }

        bool IsHeldTarget(RE::TESObjectREFR* a_target)
        {
            return a_target && HeldActors::IsHeld(a_target->As<RE::Actor>());
        }

        // A held actor's attack that was already playing when it was held still reaches its hit frame.
        bool IsIsolatedSwing(const RE::Actor* a_attacker, std::string_view a_path)
        {
            PROFILE_HOOK(s_hitProfile);
            if (!ActorRegistry::IsRegistered(a_attacker) && !HeldActors::IsHeld(a_attacker))
            {
                return false;
            }
            LogSuppressedHit(a_attacker, nullptr, a_path);
            return true;
        }

        // A hit on a remote actor never lands, since its health is a replica, and
        // neither does a remote actor's weapon hit. Its spell's hit lands only where
        // GameplayPolicy lets its source reach the local world and the target. A held
        // actor neither takes nor deals a hit.
        bool IsIsolatedHit(const RE::Actor* a_aggressor, RE::TESObjectREFR* a_target,
            const RE::Projectile* a_projectile, std::string_view a_path)
        {
            PROFILE_HOOK(s_hitProfile);
            if (HeldActors::IsHeld(a_aggressor) || IsHeldTarget(a_target))
            {
                LogSuppressedHit(a_aggressor, a_target, a_path);
                return true;
            }
            const bool remoteTarget = a_target && ActorRegistry::IsRegistered(a_target->As<RE::Actor>());
            if (!remoteTarget && !ActorRegistry::IsRegistered(a_aggressor))
            {
                return false;
            }
            using GameplayPolicy::Source;
            const auto source = a_projectile ? GameplayPolicy::Classify(*a_projectile) : Source::kAttack;
            if (!remoteTarget && GameplayPolicy::MayAffectWorld(source, a_aggressor)
                && GameplayPolicy::MayReach(source, a_aggressor, a_target))
            {
                return false;
            }
            LogSuppressedHit(a_aggressor, a_target, a_path);
            return true;
        }

        bool IsRemoteActorRelease(const RE::Actor* a_actor, std::string_view a_path)
        {
            PROFILE_HOOK(s_releaseProfile);
            if (!ActorRegistry::IsRegistered(a_actor))
            {
                return false;
            }

            static std::atomic_uint32_t suppressedCount{ 0 };
            const auto count = ++suppressedCount;
            if (ShouldLogOccurrence(count))
            {
                logs::debug("Suppressed remote actor release: path={} actor={:08X} count={}", a_path,
                    a_actor->GetFormID(), count);
            }
            return true;
        }

        constexpr std::array<std::uint8_t, 5> kHostilityPrologue{
            0x44, 0x88, 0x4C, 0x24, 0x20 // mov [rsp+20h], r9b
        };
        constexpr std::array<std::uint8_t, 5> kIsHostileToActorPrologue{
            0x48, 0x89, 0x5C, 0x24, 0x10 // mov [rsp+10h], rbx
        };
        constexpr std::array<std::uint8_t, 5> kStartCombatPrologue{
            0x4C, 0x8B, 0xDC, // mov r11, rsp
            0x55, // push rbp
            0x56 // push rsi
        };
        constexpr std::array<std::uint8_t, 5> kSEStartCombatPrologue{
            0x4C, 0x8B, 0xDC, // mov r11, rsp
            0x56, // push rsi
            0x57 // push rdi
        };
        constexpr std::array<std::uint8_t, 6> kWeaponSwingHitPrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x88, 0x50, 0x10 // mov [rax+10h], dl
        };
        constexpr std::array<std::uint8_t, 5> kSEWeaponSwingHitPrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x56, // push rsi
            0x57 // push rdi
        };
        // Shared by the swing target entry and, on 1.7.104, the actor hit past its guard.
        constexpr std::array<std::uint8_t, 7> kHitPrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x48, 0x89, 0x48, 0x08 // mov [rax+8], rcx
        };
        constexpr std::array<std::uint8_t, 6> kSEActorHitPrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x57, // push rdi
            0x41, 0x54 // push r12
        };
        // The actor hit opens with test rdx, rdx; je to its ret on both runtimes.
        constexpr std::ptrdiff_t kActorHitGuardSize = 9;
        constexpr std::array<std::uint8_t, 5> kKnockExplosionPrologue{
            0x48, 0x89, 0x5C, 0x24, 0x18 // mov [rsp+18h], rbx
        };
        constexpr std::array<std::uint8_t, 5> kSEKnockExplosionPrologue{
            0x48, 0x8B, 0xC4, // mov rax, rsp
            0x55, // push rbp
            0x57 // push rdi
        };

        static_assert(EntryDetourTrampolineSize(kHostilityPrologue.size())
                + EntryDetourTrampolineSize(kIsHostileToActorPrologue.size())
                + EntryDetourTrampolineSize(kStartCombatPrologue.size())
                + EntryDetourTrampolineSize(kWeaponSwingHitPrologue.size())
                + 2 * EntryDetourTrampolineSize(kHitPrologue.size())
                + EntryDetourTrampolineSize(kKnockExplosionPrologue.size()) + CodeDetour::kCallDetourTrampolineSize
            == kTrampolineSize);
        static_assert(kSEStartCombatPrologue.size() <= kStartCombatPrologue.size()
            && kSEWeaponSwingHitPrologue.size() <= kWeaponSwingHitPrologue.size()
            && kSEActorHitPrologue.size() <= kHitPrologue.size()
            && kSEKnockExplosionPrologue.size() <= kKnockExplosionPrologue.size());

        using Prologue = std::span<const std::uint8_t>;

        // The comments below name 1.7.104 IDs and offsets. Each SE ID was matched
        // against the 1.5.97 disassembly by its code and the functions it calls.

        // The engine's hostility decision (ID 37534): aggression and faction reaction
        // toward a target. Its wrappers (IDs 37532 and 37533) serve combat group target
        // handling, StartCombat, and many AI callers.
        struct HostilityHook
        {
            static bool Thunk(RE::Actor* a_actor, RE::Actor* a_target, std::int32_t a_aggression, std::uint8_t a_mode)
            {
                switch (ClassifyCombatQuery(a_actor, a_target, "Hostility"))
                {
                    case CombatQuery::kHostile:
                    case CombatQuery::kCompanion:
                        return true;
                    case CombatQuery::kIsolated:
                        return false;
                    case CombatQuery::kAsPlayer:
                        return LogPlayerHostility(a_actor, a_target,
                            IsHostileToPlayer(*a_actor,
                                [&](RE::Actor& a_judge) {
                                    // Each judges by its own aggression, which the caller reads and truncates.
                                    const auto aggression = std::addressof(a_judge) == a_actor
                                        ? a_aggression
                                        : static_cast<std::int32_t>(a_judge.AsActorValueOwner()->GetActorValue(
                                              RE::ActorValue::kAggression));
                                    return _original(
                                        &a_judge, RE::PlayerCharacter::GetSingleton(), aggression, a_mode);
                                }),
                            "Hostility");
                    case CombatQuery::kEngine:
                        break;
                }
                return _original(a_actor, a_target, a_aggression, a_mode);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::IsHostileToActor (ID 37537). Besides the hostility decision it
        // also returns true from a faction-reaction path of its own.
        struct IsHostileToActorHook
        {
            static bool Thunk(RE::Actor* a_actor, RE::Actor* a_target)
            {
                switch (ClassifyCombatQuery(a_actor, a_target, "IsHostileToActor"))
                {
                    case CombatQuery::kHostile:
                    case CombatQuery::kCompanion:
                        return true;
                    case CombatQuery::kIsolated:
                        return false;
                    case CombatQuery::kAsPlayer:
                        return LogPlayerHostility(a_actor, a_target,
                            IsHostileToPlayer(*a_actor,
                                [](RE::Actor& a_judge) {
                                    return _original(&a_judge, RE::PlayerCharacter::GetSingleton());
                                }),
                            "IsHostileToActor");
                    case CombatQuery::kEngine:
                        break;
                }
                return _original(a_actor, a_target);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::StartCombat (ID 38561). Also reached without a hostility check, for
        // example when a remote actor's replicated swing hits a local actor. A shared
        // enemy's stand-in, hostile to the player, still never starts combat: its motion
        // and attacks are the leader's.
        struct StartCombatHook
        {
            static bool Thunk(RE::Actor* a_actor, RE::Actor* a_target, RE::CombatGroup* a_combatGroup)
            {
                const auto query = ClassifyCombatQuery(a_actor, a_target, "StartCombat");
                if (query == CombatQuery::kAsPlayer || query == CombatQuery::kCompanion)
                {
                    const bool wasInCombat = a_actor->IsInCombat();
                    const bool started = _original(a_actor, a_target, a_combatGroup);
                    static std::atomic_uint32_t count{ 0 };
                    if (const auto occurrence = ++count; !wasInCombat || ShouldLogOccurrence(occurrence))
                    {
                        logs::debug("{} started combat with a stand-in: actor={:08X} standIn={:08X} started={} "
                                    "wasInCombat={} count={}",
                            query == CombatQuery::kCompanion ? "Companion" : "Shared enemy", a_actor->GetFormID(),
                            a_target->GetFormID(), started, wasInCombat, occurrence);
                    }
                    return started;
                }
                if (query != CombatQuery::kEngine)
                {
                    return false;
                }
                return _original(a_actor, a_target, a_combatGroup);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The melee hit frame (ID 38603): sweeps the attacker's weapon reach and hits
        // the actors and objects it finds, applying damage, stagger, impulses, and hit
        // effects. Reached from the attack animation's HitFrame annotation, possibly
        // after being queued to another update pass.
        struct WeaponSwingHitHook
        {
            static void Thunk(RE::Actor* a_attacker, bool a_leftHand, bool a_hitsTarget)
            {
                if (a_hitsTarget && GameplayPolicy::MayDamageObjects(a_attacker))
                {
                    HitObjects(a_attacker, a_leftHand, a_hitsTarget);
                    return;
                }
                if (IsIsolatedSwing(a_attacker, "WeaponSwing"))
                {
                    return;
                }
                _original(a_attacker, a_leftHand, a_hitsTarget);
            }

            static void HitObjects(RE::Actor* a_attacker, bool a_leftHand, bool a_hitsTarget);

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The swing's hit target (ID 38628, Precision's
        // CalculateCurrentHitTargetForWeaponSwing): the melee hit frame is its only
        // caller in the executable, and Precision calls it directly before each hit of
        // its weapon collisions. The hit frame treats a null result as no target.
        struct SwingHitTargetHook
        {
            static RE::TESObjectREFR* Thunk(RE::Actor* a_attacker)
            {
                if (IsIsolatedSwing(a_attacker, "SwingHitTarget"))
                {
                    return nullptr;
                }
                // The original reads the attacker's process without checking it.
                if (IsStaleHit(a_attacker, nullptr))
                {
                    LogSuppressedHit(a_attacker, nullptr, "StaleSwingHitTarget");
                    return nullptr;
                }
                auto* target = _original(a_attacker);
                if (IsHeldTarget(target))
                {
                    LogSuppressedHit(a_attacker, target, "SwingHitTarget");
                    return nullptr;
                }
                return target;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Actor::IsGhost (ID 37275) as the melee hit frame first asks it, about the closest actor in
        // reach and angle (ID 38608), a pick that ignores collision. For a ghost the frame takes what
        // the weapon's reach cast strikes instead. A held copy may lie where its stand-in does, and
        // would otherwise take the swing from it or from an object there.
        struct SwingTargetGhostHook
        {
            static bool Thunk(RE::Actor* a_target)
            {
                return HeldActors::IsHeld(a_target) || _original(a_target);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The party member's stand-in whose swing HitObjects is running on this thread.
        thread_local const RE::Actor* t_objectSwingAttacker = nullptr;

        // TESObjectREFR::DamageObject (vfunc 0x42, ID 19526, SE 19124), which the swing's hit
        // target calls on the object it strikes; the call names no attacker.
        struct DamageObjectHook
        {
            static void Thunk(RE::TESObjectREFR* a_object, float a_damage, bool a_force)
            {
                if (t_objectSwingAttacker && DestructionStages::IsDamageIgnored(*a_object, *t_objectSwingAttacker))
                {
                    logs::debug("Ignored replayed object damage: actor={:08X} object={:08X} damage={:.2f}",
                        t_objectSwingAttacker->GetFormID(), a_object->GetFormID(), a_damage);
                    return;
                }
                _original(a_object, a_damage, a_force);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The swing's hit target returns an actor it strikes at once. Anything else it handles
        // itself: the impulse on the struck body, TESHitEvent, the impact effects, and the
        // reference's DamageObject (vfunc 0x42). So a party member's swing reaches objects
        // without the rest of the hit frame (the power attack's stamina, the actor hits). The
        // hit frame returns without a process, and on a thread that may not run it
        // (ShouldUseTaskQueue, ID 39033) only queues itself as a task that calls it again.
        void WeaponSwingHitHook::HitObjects(RE::Actor* a_attacker, bool a_leftHand, bool a_hitsTarget)
        {
            if (!a_attacker->GetActorRuntimeData().currentProcess)
            {
                return;
            }
            if (RE::TaskQueueInterface::ShouldUseTaskQueue())
            {
                _original(a_attacker, a_leftHand, a_hitsTarget);
                return;
            }
            const auto* outerAttacker = std::exchange(t_objectSwingAttacker, a_attacker);
            const auto* target = SwingHitTargetHook::_original(a_attacker);
            t_objectSwingAttacker = outerAttacker;
            static std::atomic_uint32_t count{ 0 };
            if (const auto occurrence = ++count; ShouldLogOccurrence(occurrence))
            {
                logs::debug("Remote party member swing hit objects only: attacker={:08X} droppedTarget={:08X} count={}",
                    a_attacker->GetFormID(), target ? target->GetFormID() : 0, occurrence);
            }
        }

        // The actor hit (ID 38627): builds HitData for the aggressor and applies
        // damage, stagger, hit effects, and the target's hit event. The melee hit frame
        // (+0x40A sweep, +0x45A primary target) and the projectile impact
        // (ID 44218 + 0x90) call it, and Precision calls it directly. A party hit and a
        // party member's hit on the local player run natively.
        struct ActorHitHook
        {
            static void Thunk(
                RE::Actor* a_aggressor, RE::TESObjectREFR* a_target, RE::Projectile* a_projectile, bool a_leftHand)
            {
                if (HitApplication::IsNetworkHit(a_aggressor, a_target))
                {
                    _original(a_aggressor, a_target, a_projectile, a_leftHand);
                    return;
                }
                // A projectile may outlive its shooter.
                if (!a_projectile && IsStaleHit(a_aggressor, a_target))
                {
                    LogSuppressedHit(a_aggressor, a_target, "StaleActorHit");
                    return;
                }
                if (HitCapture::Begin(a_aggressor, a_target, a_projectile))
                {
                    _original(a_aggressor, a_target, a_projectile, a_leftHand);
                    HitCapture::End();
                    return;
                }
                if (IsIsolatedHit(a_aggressor, a_target, a_projectile, a_projectile ? "ProjectileHit" : "ActorHit"))
                {
                    return;
                }
                _original(a_aggressor, a_target, a_projectile, a_leftHand);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // AIProcess::KnockExplosion (ID 39895): staggers or ragdolls the actor away
        // from a point. Papyrus PushActorAway (ID 56213) calls it on the target's
        // process, as do explosions, hits, and spell effects. A call from a thread
        // that may not run it is queued as a task (ID 36917) that the deferred task
        // processor (ID 36991) passes to it again, so the hook can run on any thread.
        struct KnockExplosionHook
        {
            static void Thunk(
                RE::AIProcess* a_process, RE::Actor* a_actor, const RE::NiPoint3& a_location, float a_magnitude)
            {
                PROFILE_HOOK(s_knockProfile);
                if (ActorRegistry::IsRegistered(a_actor) || HeldActors::IsHeld(a_actor))
                {
                    static std::atomic_uint32_t suppressedCount{ 0 };
                    const auto count = ++suppressedCount;
                    if (ShouldLogOccurrence(count))
                    {
                        logs::debug("Suppressed knock of remote or held actor: actor={:08X} magnitude={:.2f} count={}",
                            a_actor->GetFormID(), a_magnitude, count);
                    }
                    return;
                }
                if (a_actor && !SpellIsolation::MayKnock(*a_actor))
                {
                    return;
                }
                PROFILE_HOOK_ORIGINAL(_original(a_process, a_actor, a_location, a_magnitude));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The arrowRelease annotation handler launches the nocked arrow and spends
        // the ammo. ArrowPresentation launches a remote actor's, which harms nothing.
        struct ArrowReleaseHandlerHook
        {
            static bool Thunk(RE::AnimHandler* a_handler, RE::Actor& a_actor, const RE::BSFixedString& a_tag)
            {
                if (IsRemoteActorRelease(&a_actor, "ArrowRelease"))
                {
                    return true;
                }
                return _original(a_handler, a_actor, a_tag);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        std::atomic_bool s_inParty{ false };

        // The ShouldAttackKill condition (ID 21744 on 1.7.104) asks ID 38559 whether the subject's
        // attack would kill its Actor parameter. Every vanilla kill move root idle requires it on the
        // attacker (KillMoveFrontSideRoot and KillMoveBackSideRoot, Skyrim.esm 0x024CD4 and
        // 0x0E8458, and the dragon, werewolf, vampire lord, and Dragonborn ones). Runs on any
        // thread: TESConditionItem::IsTrue (ID 29924) reads the function from the script command
        // table on each call.
        struct ShouldAttackKillCondition
        {
            static bool Thunk(RE::TESObjectREFR* a_subject, void* a_param1, void* a_param2, double& a_result)
            {
                const bool evaluated = _original(a_subject, a_param1, a_param2, a_result);
                if (a_result != 0.0 && s_inParty.load(std::memory_order_relaxed))
                {
                    a_result = 0.0;
                    static std::atomic_uint32_t count{ 0 };
                    if (const auto occurrence = ++count; ShouldLogOccurrence(occurrence))
                    {
                        const auto* target = static_cast<const RE::TESForm*>(a_param1);
                        logs::debug("Refused kill move in a party: attacker={:08X} target={:08X} count={}",
                            a_subject ? a_subject->GetFormID() : 0, target ? target->GetFormID() : 0, occurrence);
                    }
                }
                return evaluated;
            }

            static inline RE::SCRIPT_FUNCTION::Condition_t* _original{ nullptr };
        };

        bool InstallKillMoveCondition()
        {
            // Replacing the table's pointer keeps whatever another plugin put there as the original.
            auto* command = RE::SCRIPT_FUNCTION::LocateScriptCommand("ShouldAttackKill");
            if (!command || !command->conditionFunction)
            {
                logs::warn("Combat isolation could not find the ShouldAttackKill condition; kill moves stay "
                           "possible in a party");
                return false;
            }
            ShouldAttackKillCondition::_original = command->conditionFunction;
            command->conditionFunction = ShouldAttackKillCondition::Thunk;
            return true;
        }

        void InstallReleaseHooks()
        {
            // IHandlerFunctor vfunc 1 is ExecuteHandler.
            REL::Relocation<std::uintptr_t> arrowReleaseHandlerVTable{ RE::VTABLE_ArrowReleaseHandler[0] };
            ArrowReleaseHandlerHook::_original
                = arrowReleaseHandlerVTable.write_vfunc(0x1, ArrowReleaseHandlerHook::Thunk);
            logs::debug(
                "Remote actor release hooks: arrowRelease={}", ArrowReleaseHandlerHook::_original.address() != 0);
        }
    }

    void InstallHooks()
    {
        InstallReleaseHooks();
        const bool killMoveCondition = InstallKillMoveCondition();

        HostilityHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(36534, 37534)), kHostilityPrologue,
            reinterpret_cast<std::uintptr_t>(&HostilityHook::Thunk), "hostility decision");
        IsHostileToActorHook::_original
            = WriteEntryDetour(REL::ID(RELOCATION_ID(36537, 37537)), kIsHostileToActorPrologue,
                reinterpret_cast<std::uintptr_t>(&IsHostileToActorHook::Thunk), "IsHostileToActor");
        StartCombatHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(37608, 38561)),
            REL::Relocate(Prologue{ kSEStartCombatPrologue }, Prologue{ kStartCombatPrologue }),
            reinterpret_cast<std::uintptr_t>(&StartCombatHook::Thunk), "StartCombat");
        WeaponSwingHitHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(37650, 38603)),
            REL::Relocate(Prologue{ kSEWeaponSwingHitPrologue }, Prologue{ kWeaponSwingHitPrologue }),
            reinterpret_cast<std::uintptr_t>(&WeaponSwingHitHook::Thunk), "weapon swing hit");
        SwingHitTargetHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(37674, 38628)), kHitPrologue,
            reinterpret_cast<std::uintptr_t>(&SwingHitTargetHook::Thunk), "swing hit target");
        ActorHitHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(37673, 38627)),
            REL::Relocate(Prologue{ kSEActorHitPrologue }, Prologue{ kHitPrologue }),
            reinterpret_cast<std::uintptr_t>(&ActorHitHook::Thunk), "actor hit", kActorHitGuardSize);
        KnockExplosionHook::_original = WriteEntryDetour(REL::ID(RELOCATION_ID(38858, 39895)),
            REL::Relocate(Prologue{ kSEKnockExplosionPrologue }, Prologue{ kKnockExplosionPrologue }),
            reinterpret_cast<std::uintptr_t>(&KnockExplosionHook::Thunk), "knock explosion");
        SwingTargetGhostHook::_original = CodeDetour::WriteCalleeDetour(REL::ID(RELOCATION_ID(37650, 38603)),
            REL::ID(RELOCATION_ID(36286, 37275)), reinterpret_cast<std::uintptr_t>(&SwingTargetGhostHook::Thunk),
            "swing target ghost check");
        REL::Relocation<std::uintptr_t> referenceVTable{ RE::VTABLE_TESObjectREFR[0] };
        DamageObjectHook::_original = referenceVTable.write_vfunc(0x42, DamageObjectHook::Thunk);
        logs::debug(
            "Remote actor combat isolation hooks: hostility={} isHostileToActor={} startCombat={} weaponSwingHit={} "
            "swingHitTarget={} actorHit={} knockExplosion={} swingTargetGhost={} damageObject={} "
            "killMoveCondition={}",
            HostilityHook::_original.address() != 0, IsHostileToActorHook::_original.address() != 0,
            StartCombatHook::_original.address() != 0, WeaponSwingHitHook::_original.address() != 0,
            SwingHitTargetHook::_original.address() != 0, ActorHitHook::_original.address() != 0,
            KnockExplosionHook::_original.address() != 0, SwingTargetGhostHook::_original.address() != 0,
            DamageObjectHook::_original.address() != 0, killMoveCondition);
    }

    bool IsStaleHit(const RE::Actor* a_attacker, const RE::TESObjectREFR* a_target)
    {
        return (a_attacker && (a_attacker->IsDeleted() || !a_attacker->GetActorRuntimeData().currentProcess))
            || (a_target && a_target->IsDeleted());
    }

    void SetInParty(bool a_inParty)
    {
        s_inParty.store(a_inParty, std::memory_order_relaxed);
    }

    void SetGhost(RE::Actor& a_actor, bool a_ghost)
    {
        if (!GameThread::Require("CombatIsolation::SetGhost"))
        {
            return;
        }
        // Papyrus SetGhost's setter: the ExtraGhost and the process's cached flag, which
        // Actor::IsGhost (ID 37275) reads while the actor has a process.
        using func_t = void(RE::Actor*, bool);
        static REL::Relocation<func_t> func{ RELOCATION_ID(36287, 37276) };
        func(&a_actor, a_ghost);
    }
}
