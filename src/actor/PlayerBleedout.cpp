#include "actor/PlayerBleedout.h"
#include "actor/ActorHealth.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <span>

namespace PlayerBleedout
{
    namespace
    {
        using Flag = RE::Actor::BOOL_FLAGS;

        constexpr float kDownSeconds = 10.0F;
        constexpr float kGetUpHealthShare = 0.10F;
        // Far past kDownSeconds, so the engine's countdown never ends a held bleedout even when one
        // long frame runs it ahead of the clamped frame time the hold counts.
        constexpr float kEngineTimerHoldSeconds = 60.0F;
        constexpr float kGetUpRetrySeconds = 1.0F;

        // Written on the game thread; the flag update hook reads it on any actor update thread.
        std::atomic_bool s_protected{ false };
        bool s_inBleedout = false;
        // This bleedout began in a party, so it lasts kDownSeconds and ends at kGetUpHealthShare.
        bool s_held = false;
        float s_bleedoutSeconds = 0.0F;
        float s_getUpSeconds = 0.0F;

        RE::ACTOR_LIFE_STATE GetLifeState(const RE::PlayerCharacter& a_player)
        {
            const auto* state = a_player.AsActorState();
            return state ? state->GetLifeState() : RE::ACTOR_LIFE_STATE::kAlive;
        }

        bool IsDownState(const RE::PlayerCharacter& a_player, RE::ACTOR_LIFE_STATE a_lifeState)
        {
            if (a_lifeState == RE::ACTOR_LIFE_STATE::kEssentialDown)
            {
                return true;
            }
            // HandleHealthDamage (Actor vfunc 0x104) only queues the kill at 0 health (ID 36911,
            // task 10); the kill handler (ID 37896) reads the essential flag when the task runs.
            return a_lifeState == RE::ACTOR_LIFE_STATE::kAlive
                && a_player.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth) <= 0.0F;
        }

        // Rebuilds the reference's essential and protected bits from the base record and quest
        // aliases (ID 37227, SE 36245). The player's update (ID 40447) runs it every frame, and
        // the kill handler (ID 37896 + 0xA9) runs it right before it checks the bit, so a bit
        // set anywhere else never reaches the kill.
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

        // Entering essential-down (SetLifeState, ID 37612) starts AIProcess::essentialDownTimer at
        // 2 s, or fEssentialDeathTime for an NPC in combat. Actor::Update (ID 37347 + 0x8BF) counts
        // it down unless kNoBleedoutRecovery is set, and at 0 stops combat, sets the actor alive, and
        // refills health. The health callback (ID 38492 + 0x59) does the same at once when health
        // rises to 1 or more through ModActorValue while essential-down and the timer is positive;
        // with the timer at 0 it only sets the actor alive, skipping the stop and the bleedout
        // animation flag clear.
        void HoldEngineTimer(RE::PlayerCharacter& a_player)
        {
            if (auto* process = a_player.GetActorRuntimeData().currentProcess)
            {
                process->essentialDownTimer = kEngineTimerHoldSeconds;
            }
        }

        // Marks the actor value stale in AIProcess::cachedValues (ID 38483, SE 37534), as
        // ModActorValue (ID 38468 + 0x17A) does after writing a modifier. GetActorValue (ID 38462)
        // returns the cached health while it is not stale, so without this a direct modifier write
        // stays invisible to every reader, including the health callback: it adds the rise to the
        // cached value, which still held the killing blow's health, and kept the player down.
        void MarkActorValueStale(RE::Actor& a_actor, RE::ActorValue a_value)
        {
            using func_t = void(RE::Actor*, RE::ActorValue);
            static REL::Relocation<func_t> func{ RELOCATION_ID(37534, 38483) };
            func(std::addressof(a_actor), a_value);
        }

        // Bypasses ModActorValue, so the health callback does not end essential-down. The get-up
        // needs health at 0 or more: the callback gets the player up only when the old value plus
        // the rise reaches 1, and the killing blow, or a hit while down, leaves it below 0.
        void HoldHealthAtZero(RE::PlayerCharacter& a_player, float a_maximum)
        {
            a_player.GetActorRuntimeData().healthModifiers.modifiers[RE::ACTOR_VALUE_MODIFIER::kDamage] = -a_maximum;
            MarkActorValueStale(a_player, RE::ActorValue::kHealth);
        }

        // The regen step (ID 38785, SE 37831) regenerates for the clock time since lastUpdate, and
        // PlayerCharacter::Update (ID 40447 + 0x7E6) skips it while down, so the first step after
        // the get-up would regenerate the whole downtime at once.
        void SkipDowntimeRegeneration(RE::PlayerCharacter& a_player)
        {
            if (auto* processLists = RE::ProcessLists::GetSingleton())
            {
                a_player.GetActorRuntimeData().lastUpdate = processLists->GetSystemTimeClock();
            }
        }

        void GetUp(RE::PlayerCharacter& a_player, float a_health)
        {
            auto* values = a_player.AsActorValueOwner();
            // Any rise through ModActorValue runs the engine's own get-up, which refills health.
            values->RestoreActorValue(RE::ActorValue::kHealth, 1.0F);
            if (GetLifeState(a_player) == RE::ACTOR_LIFE_STATE::kEssentialDown)
            {
                s_getUpSeconds = s_bleedoutSeconds + kGetUpRetrySeconds;
                logs::warn("Party bleedout get-up failed: health={:.1f} seconds={:.1f}",
                    values->GetActorValue(RE::ActorValue::kHealth), s_bleedoutSeconds);
                return;
            }
            const auto refilled = values->GetActorValue(RE::ActorValue::kHealth);
            if (refilled > a_health)
            {
                values->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, a_health - refilled);
            }
        }

        void Hold(RE::PlayerCharacter& a_player, float a_seconds)
        {
            s_bleedoutSeconds += a_seconds;
            HoldEngineTimer(a_player);
            SkipDowntimeRegeneration(a_player);
            const auto maximum = ActorHealth::ReadMaximum(a_player);
            const auto getUpHealth = std::clamp(maximum * kGetUpHealthShare, 1.0F, (std::max)(maximum, 1.0F));
            HoldHealthAtZero(a_player, maximum);
            // A script's SetNoBleedoutRecovery keeps the player down, as it does the engine's timer.
            if (s_bleedoutSeconds >= s_getUpSeconds
                && !a_player.GetActorRuntimeData().boolFlags.all(Flag::kNoBleedoutRecovery))
            {
                GetUp(a_player, getUpHealth);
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
        logs::debug("Party bleedout hooks: essentialFlagUpdate={}", EssentialFlagUpdateHook::_original.address() != 0);
    }

    void Update(RE::PlayerCharacter& a_player, bool a_inParty, float a_seconds)
    {
        if (!GameThread::Require("PlayerBleedout::Update"))
        {
            return;
        }
        const auto lifeState = GetLifeState(a_player);
        const bool down = IsDownState(a_player, lifeState);

        // A party that ends while the player is down keeps the protection until the player is
        // back up: Actor::Update (ID 37347) kills an essential-down actor whose flag is off.
        const bool protect = a_inParty || down;
        if (protect != s_protected.load(std::memory_order_relaxed))
        {
            s_protected.store(protect, std::memory_order_relaxed);
            if (EssentialFlagUpdateHook::_original.address() != 0)
            {
                // Through the hook: on with the protection, else the engine's own value.
                EssentialFlagUpdateHook::Thunk(&a_player);
            }
            logs::debug("Party death protection {}: inParty={} down={} essential={}", protect ? "on" : "off",
                a_inParty, down, a_player.GetActorRuntimeData().boolFlags.all(Flag::kEssential));
        }

        const bool inBleedout = lifeState == RE::ACTOR_LIFE_STATE::kEssentialDown;
        if (inBleedout != s_inBleedout)
        {
            s_inBleedout = inBleedout;
            const auto health = a_player.AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
            if (inBleedout)
            {
                s_held = a_inParty;
                s_bleedoutSeconds = 0.0F;
                s_getUpSeconds = kDownSeconds;
                logs::debug("Entered bleedout: inParty={} protected={} held={} health={:.1f}", a_inParty,
                    s_protected.load(std::memory_order_relaxed), s_held, health);
            }
            else
            {
                logs::debug("Left bleedout: inParty={} protected={} held={} health={:.1f} seconds={:.1f}", a_inParty,
                    s_protected.load(std::memory_order_relaxed), s_held, health, s_bleedoutSeconds);
                s_held = false;
            }
        }
        if (inBleedout && s_held)
        {
            Hold(a_player, a_seconds);
        }
    }

    void ForgetProtection()
    {
        if (s_protected.exchange(false, std::memory_order_relaxed))
        {
            logs::debug("Party death protection forgotten: a game is loading");
        }
        s_inBleedout = false;
        s_held = false;
    }

    bool IsDown(const RE::PlayerCharacter& a_player)
    {
        return IsDownState(a_player, GetLifeState(a_player));
    }
}
