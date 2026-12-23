#include "actor/EnemyHealthScale.h"
#include "actor/ActorConstants.h"
#include "actor/EnemyRules.h"
#include "actor/HitCapture.h"
#include "runtime/Profiling.h"

#include <RE/Skyrim.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace EnemyHealthScale
{
    namespace
    {
        constexpr std::array<std::uint8_t, 10> kDoDamagePrologue{
            0x48, 0x89, 0x5C, 0x24, 0x10, // mov [rsp+10h], rbx
            0x48, 0x89, 0x74, 0x24, 0x18 // mov [rsp+18h], rsi
        };
        static_assert(
            CodeDetour::EntryDetourTrampolineSize(kDoDamagePrologue.size()) + 4 * CodeDetour::kCallDetourTrampolineSize
            == kTrampolineSize);

        PROFILE_HOOK_COUNTER(s_damageProfile, "enemy health scale");

        std::atomic<float> s_factor{ 1.0F };

        // The actors the leader shares, by the same rules, since the factor counts members who are
        // too far away for the leader to have a roster. a_source is null without an attacker.
        bool IsScaled(RE::Actor& a_actor, const RE::Actor* a_source)
        {
            if (HitCapture::IsSharedEnemy(a_actor))
            {
                return true;
            }
            auto* player = RE::PlayerCharacter::GetSingleton();
            return player && EnemyRules::MayShare(a_actor, *player)
                && (EnemyRules::IsEnemy(a_actor, *player) || EnemyRules::IsPlayerSide(a_source));
        }

        // Actor::DoDamage (ID 37335, SE 36345), through which hits, value modifier effects, and
        // falls take health; a script's DamageActorValue does not. It applies the difficulty itself,
        // then tells the combat controller and counts AIProcess::trackedDamage (ID 39188) before it
        // writes the health. Scaled at the entry, they see the damage that lands, as they do with
        // the difficulty's.
        struct DoDamageHook
        {
            static bool Thunk(RE::Actor* a_actor, float a_damage, RE::Actor* a_source, bool a_dontAdjustDifficulty)
            {
                const auto factor = s_factor.load(std::memory_order_relaxed);
                if (factor > 1.0F && a_damage > 0.0F && a_actor)
                {
                    PROFILE_HOOK(s_damageProfile);
                    if (IsScaled(*a_actor, a_source))
                    {
                        const auto damage = a_damage / factor;
                        static std::atomic_uint32_t s_scaledCount{ 0 };
                        if (const auto count = ++s_scaledCount; ActorConstants::ShouldLogOccurrence(count))
                        {
                            logs::debug(
                                "Scaled damage to enemy: actor={:08X} source={:08X} damage={:.2f}->{:.2f} count={}",
                                a_actor->GetFormID(), a_source ? a_source->GetFormID() : 0, a_damage, damage, count);
                        }
                        a_damage = damage;
                    }
                }
                return _original(a_actor, a_damage, a_source, a_dontAdjustDifficulty);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // ID 37506 (SE 36506) returns a health change with the difficulty applied, for what a hit
        // or spell would do before it does it: whether a hit is fatal (ID 44017), whether the
        // player's projectile kills and gets the kill camera (ID 44283, two calls; on SE one of
        // them is in ID 43118), and whether a spell kills (ID 34416). Its other caller fills the
        // player's item descriptions.
        struct PredictedDamageHook
        {
            static float Thunk(RE::Actor* a_actor, float a_change, float a_dontAdjustDifficulty)
            {
                const auto change = _original(a_actor, a_change, a_dontAdjustDifficulty);
                const auto factor = s_factor.load(std::memory_order_relaxed);
                return factor > 1.0F && change < 0.0F && a_actor && IsScaled(*a_actor, nullptr) ? change / factor
                                                                                                : change;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        bool InstallPredictionHook(REL::ID a_caller)
        {
            const auto original = CodeDetour::WriteCalleeDetour(a_caller, REL::ID(RELOCATION_ID(36506, 37506)),
                reinterpret_cast<std::uintptr_t>(&PredictedDamageHook::Thunk), "enemy lethal prediction");
            if (original == 0)
            {
                return false;
            }
            PredictedDamageHook::_original = original;
            return true;
        }
    }

    void InstallHooks()
    {
        DoDamageHook::_original = CodeDetour::WriteEntryDetour(REL::ID(RELOCATION_ID(36345, 37335)), kDoDamagePrologue,
            reinterpret_cast<std::uintptr_t>(&DoDamageHook::Thunk), "enemy damage scale");
        if (DoDamageHook::_original.address() == 0)
        {
            return;
        }
        const bool hit = InstallPredictionHook(REL::ID(RELOCATION_ID(42845, 44017)));
        const bool spell = InstallPredictionHook(REL::ID(RELOCATION_ID(33638, 34416)));
        const bool projectile = InstallPredictionHook(REL::ID(RELOCATION_ID(43088, 44283)));
        // On AE the first detour took the first call, so this finds the second.
        const bool projectileQueue = InstallPredictionHook(REL::ID(RELOCATION_ID(43118, 44283)));
        logs::debug("Enemy health scale hooks: damage=true hit={} spell={} projectile={} projectileQueue={}", hit,
            spell, projectile, projectileQueue);
    }

    void SetFactor(float a_factor)
    {
        if (s_factor.exchange(a_factor, std::memory_order_relaxed) != a_factor)
        {
            logs::debug("Enemy health factor: {:.2f}", a_factor);
        }
    }
}
