#include "actor/PlayerDown.h"
#include "actor/ActorHealth.h"
#include "actor/EffectPresentation.h"
#include "actor/SelfEffects.h"
#include "forms/FormLookup.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <span>
#include <utility>

namespace PlayerDown
{
    namespace
    {
        using Flag = RE::Actor::BOOL_FLAGS;
        using Bit = RE::Actor::BOOL_BITS;
        using Knock = RE::KNOCK_STATE_ENUM;

        constexpr float kDownSeconds = 10.0F;
        constexpr float kGetUpHealthShare = 0.10F;
        constexpr float kKnockRetrySeconds = 0.5F;
        constexpr float kGetUpGraceSeconds = 3.0F;

        // Philter of the Phantom's ghost shader and alpha script, purely a look. Effect sync sends
        // it to peers as any presented effect on the player.
        const Multiplayer::FormReference kGetUpLook{ .plugin = "Skyrim.esm", .localFormID = 0x103647 };

        // Written on the game thread; the flag update hook reads it on any actor update thread and
        // the kill hook on the thread that runs the kill task.
        std::atomic_bool s_protected{ false };
        std::atomic_bool s_killCaught{ false };
        bool s_down = false;
        bool s_gettingUp = false;
        bool s_checkLoaded = false;
        float s_downSeconds = 0.0F;
        float s_knockWaitSeconds = 0.0F;
        float s_standingSeconds = 0.0F;
        float s_getUpHealth = 0.0F;
        std::uint32_t s_getUpKillsDropped = 0;

        RE::ACTOR_LIFE_STATE GetLifeState(const RE::PlayerCharacter& a_player)
        {
            const auto* state = a_player.AsActorState();
            return state ? state->GetLifeState() : RE::ACTOR_LIFE_STATE::kAlive;
        }

        float GetValue(const RE::PlayerCharacter& a_player, RE::ActorValue a_value)
        {
            return a_player.AsActorValueOwner()->GetActorValue(a_value);
        }

        // HandleHealthDamage (Actor vfunc 0x104) only queues the kill at 0 health; it reaches
        // KillImpl when the task runs.
        bool IsAliveAtZero(const RE::PlayerCharacter& a_player)
        {
            return GetLifeState(a_player) == RE::ACTOR_LIFE_STATE::kAlive
                && GetValue(a_player, RE::ActorValue::kHealth) <= 0.0F;
        }

        // Rebuilds the reference's essential and protected bits from the base record and quest
        // aliases (ID 37227, SE 36245). The player's update (ID 40447) runs it every frame, and
        // the kill handler (ID 37896 + 0xA9) runs it right before it checks the bit, so a bit
        // set anywhere else never reaches the kill. The bit keeps NPC kill moves off the player
        // and turns a kill that misses the KillImpl hook into a bleedout instead of a death.
        struct EssentialFlagUpdateHook
        {
            static void Thunk(RE::Actor* a_actor)
            {
                _original(a_actor);
                if (s_protected.load(std::memory_order_relaxed) && a_actor && a_actor->IsPlayerRef())
                {
                    a_actor->GetActorRuntimeData().boolFlags.set(Flag::kEssential);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Every kill of the player reaches PlayerCharacter::KillImpl (vfunc 0x10E, ID 40733, SE
        // 39646), the kill handler's (ID 37896, SE 36872) only caller for the player: Actor::Kill
        // (ID 37316) queues task 10 (ID 36911), and the task runner (ID 36991 + 0x674) clears the
        // process's kill-pending byte (ID 37319) before the call, so a dropped call leaves no kill
        // pending.
        struct KillHook
        {
            static void Thunk(RE::PlayerCharacter* a_player, RE::Actor* a_attacker, float a_damage, bool a_sendEvent,
                bool a_ragdollInstant)
            {
                if (s_protected.load(std::memory_order_relaxed))
                {
                    s_killCaught.store(true, std::memory_order_relaxed);
                    return;
                }
                _original(a_player, a_attacker, a_damage, a_sendEvent, a_ragdollInstant);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Both knocks put the player's camera into its bleedout state through ID 40151, which
        // pushes the current state (ID 50874) as the one the knock finish (ID 39897) returns to.
        // The AFK auto-vanity orbit would be that state, so the camera leaves it first.
        void LeaveAutoVanityCamera()
        {
            auto* camera = RE::PlayerCamera::GetSingleton();
            if (camera && camera->IsCurrentState(RE::CameraState::kAutoVanity, RE::CameraState::kAutoVanity))
            {
                camera->ForceThirdPerson();
                logs::debug("Party down left the auto-vanity camera");
            }
        }

        // Both knocks need Actor::BOOL_BITS::kParalyzed set first to hold. The knock state machine
        // (ID 39896, SE 38859) only counts down a timer for kExplode and kOut while the bit is
        // set, and the knock finish (ID 39897, SE 38860) refuses it, so clearing the bit lets the
        // engine get the actor up.
        //
        // AIProcess::KnockExplosion (ID 39895, SE 38858), behind PushActorAway, ragdolls limp from
        // the current pose: from the actor's own position the push direction is zero, so it
        // collapses in place. It ragdolls the player only while PlayerCharacter vfunc 0xC5 is
        // true, a byte the player's 3D load sets when the skeleton has ragdoll collision; else it
        // only pushes the character controller. The paralysis knock-out, KnockParalyze (ID 39894,
        // SE 38857), is the fallback: it also runs two passes over the ragdoll's bodies (ID 78103
        // into IDs 78101 and 78102) that KnockExplosion skips, and the actor falls stiff in its pose.
        bool Collapse(RE::PlayerCharacter& a_player)
        {
            auto* process = a_player.GetActorRuntimeData().currentProcess;
            const auto* state = a_player.AsActorState();
            if (!process || !state)
            {
                return false;
            }
            LeaveAutoVanityCamera();
            process->KnockExplosion(&a_player, a_player.GetPosition(), 0.0F);
            if (state->GetKnockState() != Knock::kNormal)
            {
                return true;
            }
            process->KnockParalyze(&a_player);
            const bool knocked = state->GetKnockState() != Knock::kNormal;
            logs::debug("Party down fell back to the paralysis knock-out: knocked={}", knocked);
            return knocked;
        }

        // A direct write: the player stays alive while down, so the engine regenerates health each
        // update, and this takes it back each pass. Without the stale mark GetActorValue keeps
        // returning the cached value.
        void HoldHealthAtZero(RE::PlayerCharacter& a_player)
        {
            a_player.GetActorRuntimeData().healthModifiers.modifiers[RE::ACTOR_VALUE_MODIFIER::kDamage] =
                -ActorHealth::ReadMaximum(a_player);
            ActorHealth::MarkStale(a_player, RE::ActorValue::kHealth);
        }

        void HoldHealthAtLeast(RE::PlayerCharacter& a_player, float a_health)
        {
            const auto health = GetValue(a_player, RE::ActorValue::kHealth);
            if (health < a_health)
            {
                a_player.AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, a_health - health);
            }
        }

        // The engine's get-up (ID 40150, SE 39085) starts by dealing fall damage (ID 37336, SE
        // 36346) for the height lost since the ragdoll began, with only a quarter of the usual free
        // height, and then quits while a kill is pending. It resets the height only after that
        // check, so a fall that costs more than the get-up health would queue a kill on every
        // frame, each one dropped, and the player would never stand. 0 means no fall; the
        // in-air character state (ID 80098) only raises it back to the current height.
        void ClearFallHeight(RE::PlayerCharacter& a_player)
        {
            if (auto* controller = a_player.GetCharController())
            {
                controller->fallStartHeight = 0.0F;
            }
        }

        float ReadFallHeight(const RE::PlayerCharacter& a_player)
        {
            const auto* controller = a_player.GetCharController();
            return controller && controller->fallStartHeight != 0.0F
                ? controller->fallStartHeight - a_player.GetPositionZ()
                : 0.0F;
        }

        RE::EffectSetting* GetGetUpLook()
        {
            auto* effect = FormLookup::ResolveForm<RE::EffectSetting>(kGetUpLook);
            return effect && SelfEffects::IsPresented(*effect) ? effect : nullptr;
        }

        void ShowGetUpLook(RE::PlayerCharacter& a_player)
        {
            auto* effect = GetGetUpLook();
            if (!effect || !EffectPresentation::Apply(a_player, *effect, 0.0F))
            {
                logs::warn("Party down get-up look could not be shown: effect={:08X}",
                    effect ? effect->GetFormID() : 0U);
            }
        }

        // Its spell lasts a day, so a save made during the get-up keeps it.
        void HideGetUpLook(RE::PlayerCharacter& a_player)
        {
            if (auto* effect = GetGetUpLook(); effect && EffectPresentation::IsApplied(a_player, *effect))
            {
                EffectPresentation::Remove(a_player, *effect);
            }
        }

        void Begin(RE::PlayerCharacter& a_player, const char* a_cause)
        {
            s_down = true;
            s_downSeconds = 0.0F;
            s_knockWaitSeconds = 0.0F;
            const auto health = GetValue(a_player, RE::ActorValue::kHealth);
            a_player.GetActorRuntimeData().boolBits.set(Bit::kParalyzed);
            const bool knocked = Collapse(a_player);
            HoldHealthAtZero(a_player);
            const auto* state = a_player.AsActorState();
            logs::debug("Party down started: cause={} health={:.1f} knocked={} knockState={}", a_cause, health,
                knocked, state ? static_cast<std::uint32_t>(state->GetKnockState()) : 0U);
        }

        void GetUp(RE::PlayerCharacter& a_player)
        {
            s_down = false;
            // A paralysis effect still running keeps the ragdoll; its callback clears the bit when
            // it ends.
            const auto paralysis = GetValue(a_player, RE::ActorValue::kParalysis);
            if (paralysis <= 0.0F)
            {
                a_player.GetActorRuntimeData().boolBits.reset(Bit::kParalyzed);
            }
            const auto maximum = ActorHealth::ReadMaximum(a_player);
            const auto getUpHealth = std::clamp(maximum * kGetUpHealthShare, 1.0F, (std::max)(maximum, 1.0F));
            a_player.AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, getUpHealth);
            s_gettingUp = true;
            s_standingSeconds = 0.0F;
            s_getUpHealth = getUpHealth;
            s_getUpKillsDropped = 0;
            const auto fallHeight = ReadFallHeight(a_player);
            ClearFallHeight(a_player);
            ShowGetUpLook(a_player);
            logs::debug("Party down ended: seconds={:.1f} health={:.1f} paralysis={:.1f} fallHeight={:.0f}",
                s_downSeconds, GetValue(a_player, RE::ActorValue::kHealth), paralysis, fallHeight);
        }

        void Hold(RE::PlayerCharacter& a_player, float a_seconds)
        {
            s_downSeconds += a_seconds;
            // A paralysis effect that ends meanwhile clears the bit through its actor value
            // callback (ID 38498).
            a_player.GetActorRuntimeData().boolBits.set(Bit::kParalyzed);
            HoldHealthAtZero(a_player);

            const auto* state = a_player.AsActorState();
            const auto knock = state ? state->GetKnockState() : Knock::kNormal;
            if (knock == Knock::kNormal || knock == Knock::kGetUp)
            {
                s_knockWaitSeconds += a_seconds;
                if (s_knockWaitSeconds >= kKnockRetrySeconds)
                {
                    s_knockWaitSeconds = 0.0F;
                    logs::debug("Party down knocked again: knockState={} seconds={:.1f}",
                        static_cast<std::uint32_t>(knock), s_downSeconds);
                    Collapse(a_player);
                }
            }
            else
            {
                s_knockWaitSeconds = 0.0F;
            }

            if (s_downSeconds >= kDownSeconds)
            {
                GetUp(a_player);
            }
        }

        // Health stays at least at the get-up health until the knock state has been kNormal for
        // kGetUpGraceSeconds, so enemies that kept attacking cannot down the player again during
        // the get-up; a knock meanwhile starts the count again, and its fall is cleared too.
        void HoldGettingUp(RE::PlayerCharacter& a_player, float a_seconds, bool a_killCaught)
        {
            if (a_killCaught && ++s_getUpKillsDropped == 1)
            {
                logs::debug("Party down kill dropped while getting up: standingSeconds={:.1f}", s_standingSeconds);
            }
            HoldHealthAtLeast(a_player, s_getUpHealth);
            const auto* state = a_player.AsActorState();
            if (state && state->GetKnockState() != Knock::kNormal)
            {
                ClearFallHeight(a_player);
                s_standingSeconds = 0.0F;
                return;
            }
            s_standingSeconds += a_seconds;
            if (s_standingSeconds >= kGetUpGraceSeconds)
            {
                s_gettingUp = false;
                HideGetUpLook(a_player);
                logs::debug("Party down get-up protection ended: health={:.1f} killsDropped={}",
                    GetValue(a_player, RE::ActorValue::kHealth), s_getUpKillsDropped);
            }
        }

        constexpr std::array<std::uint8_t, 5> kEssentialFlagUpdatePrologue{
            0x48, 0x89, 0x5C, 0x24, 0x10 // mov [rsp+10h], rbx
        };
        constexpr std::array<std::uint8_t, 6> kSEEssentialFlagUpdatePrologue{
            0x40, 0x53, // push rbx
            0x48, 0x83, 0xEC, 0x20 // sub rsp, 20h
        };
        static_assert(CodeDetour::EntryDetourTrampolineSize(kSEEssentialFlagUpdatePrologue.size()) == kTrampolineSize
            && kEssentialFlagUpdatePrologue.size() <= kSEEssentialFlagUpdatePrologue.size());
    }

    void InstallHooks()
    {
        using Prologue = std::span<const std::uint8_t>;
        EssentialFlagUpdateHook::_original = CodeDetour::WriteEntryDetour(REL::ID(RELOCATION_ID(36245, 37227)),
            REL::Relocate(Prologue{ kSEEssentialFlagUpdatePrologue }, Prologue{ kEssentialFlagUpdatePrologue }),
            reinterpret_cast<std::uintptr_t>(&EssentialFlagUpdateHook::Thunk), "essential flag update");
        REL::Relocation<std::uintptr_t> playerVTable{ RE::VTABLE_PlayerCharacter[0] };
        KillHook::_original = playerVTable.write_vfunc(0x10E, KillHook::Thunk);
        logs::debug("Party down hooks: essentialFlagUpdate={}", EssentialFlagUpdateHook::_original.address() != 0);
    }

    void Update(RE::PlayerCharacter& a_player, bool a_inParty, float a_seconds)
    {
        if (!GameThread::Require("PlayerDown::Update"))
        {
            return;
        }
        const bool killCaught = s_killCaught.exchange(false, std::memory_order_relaxed);
        const bool checkLoaded = std::exchange(s_checkLoaded, false);
        if (checkLoaded)
        {
            HideGetUpLook(a_player);
        }
        if (s_gettingUp)
        {
            HoldGettingUp(a_player, a_seconds, killCaught);
        }
        else if (!s_down && GetLifeState(a_player) == RE::ACTOR_LIFE_STATE::kAlive)
        {
            // A save made while down holds health at 0 and may hold the paralyzed bit without a
            // paralysis effect: the down goes on from the load.
            const bool leftover = checkLoaded
                && (GetValue(a_player, RE::ActorValue::kHealth) <= 0.0F
                    || (a_player.GetActorRuntimeData().boolBits.all(Bit::kParalyzed)
                        && GetValue(a_player, RE::ActorValue::kParalysis) <= 0.0F));
            if (killCaught)
            {
                Begin(a_player, "kill");
            }
            else if (leftover)
            {
                Begin(a_player, "load");
            }
            else if (a_inParty && IsAliveAtZero(a_player))
            {
                Begin(a_player, "health");
            }
        }
        else if (s_down)
        {
            Hold(a_player, a_seconds);
        }

        // A party that ends while the player is down keeps the protection until the get-up ends,
        // and an essential-down keeps it so Actor::Update (ID 37347) does not kill an
        // essential-down actor whose flag is off.
        const bool protect = a_inParty || s_down || s_gettingUp
            || GetLifeState(a_player) == RE::ACTOR_LIFE_STATE::kEssentialDown;
        if (protect != s_protected.load(std::memory_order_relaxed))
        {
            s_protected.store(protect, std::memory_order_relaxed);
            if (EssentialFlagUpdateHook::_original.address() != 0)
            {
                // Through the hook: on with the protection, else the engine's own value.
                EssentialFlagUpdateHook::Thunk(&a_player);
            }
            logs::debug("Party death protection {}: inParty={} down={} gettingUp={} essential={}",
                protect ? "on" : "off", a_inParty, s_down, s_gettingUp,
                a_player.GetActorRuntimeData().boolFlags.all(Flag::kEssential));
        }
    }

    void ForgetProtection()
    {
        if (s_protected.exchange(false, std::memory_order_relaxed))
        {
            logs::debug("Party death protection forgotten: a game is loading");
        }
        s_killCaught.store(false, std::memory_order_relaxed);
        s_down = false;
        s_gettingUp = false;
        s_checkLoaded = true;
    }

    bool IsDown(const RE::PlayerCharacter& a_player)
    {
        return s_down || s_gettingUp || IsAliveAtZero(a_player);
    }
}
