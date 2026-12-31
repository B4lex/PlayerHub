#include "actor/EnemyHUD.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

namespace EnemyHUD
{
    namespace
    {
        struct StandIn
        {
            // Compared, never dereferenced: the list is replaced each pass.
            const RE::Actor* actor{ nullptr };
            RE::ActorHandle handle{};
        };

        // The HUD reads these from its own update; EnemyMirror writes them on the game thread.
        std::mutex s_lock;
        std::vector<StandIn> s_fighting;

        bool IsFightingPlayer(const RE::Actor* a_actor, const RE::Actor* a_target)
        {
            if (!a_actor || !a_target || !a_target->IsPlayerRef())
            {
                return false;
            }
            const std::scoped_lock lock(s_lock);
            return std::ranges::any_of(
                s_fighting, [a_actor](const StandIn& a_standIn) { return a_standIn.actor == a_actor; });
        }

        // Actor::IsCombatTarget (ID 38571): whether the actor's combat group targets the other.
        // The enemy meter takes a target from its message (ID 51672 + 0xB0) only while this
        // holds or the target is hurt, and its update (ID 51671 + 0x360) hides the meter once it
        // stops holding and fEnemyHealthBarTimer runs out. A stand-in never joins a combat group.
        // Both callers use only the result; callers elsewhere may read the group after a true
        // result, so the function's entry stays as it is.
        template <int Site>
        struct MeterCombatTargetHook
        {
            static bool Thunk(RE::Actor* a_actor, RE::Actor* a_other)
            {
                if (IsFightingPlayer(a_actor, a_other))
                {
                    return true;
                }
                return _original(a_actor, a_other);
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // Fills PlayerCharacter::actorsToDisplayOnTheHUDArray, which the compass shows as enemy
        // markers, with the members of every CombatManager combat group that targets the player
        // (SE ID 40237 calls the loop, ID 40257; 1.7.104 inlines it). The combat update
        // (ID 36592) calls it on the player after the CombatManager's update.
        struct HUDActorsHook
        {
            static void Thunk(RE::PlayerCharacter* a_player)
            {
                _original(a_player);
                if (!a_player)
                {
                    return;
                }
                const std::scoped_lock lock(s_lock);
                if (s_fighting.empty())
                {
                    return;
                }
                auto& actors = a_player->GetInfoRuntimeData().actorsToDisplayOnTheHUDArray;
                for (const auto& standIn : s_fighting)
                {
                    actors.push_back(standIn.handle);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        constexpr std::array<std::uint8_t, 5> kHUDActorsPrologue{
            0x40, 0x53, // push rbx
            0x55, // push rbp
            0x56, // push rsi
            0x57 // push rdi
        };
        constexpr std::array<std::uint8_t, 11> kSEHUDActorsPrologue{
            0x48, 0x83, 0xEC, 0x28, // sub rsp, 28h
            0x48, 0x81, 0xC1, 0xD8, 0x09, 0x00, 0x00 // add rcx, 9D8h
        };
        static_assert(2 * CodeDetour::kCallDetourTrampolineSize
                    + CodeDetour::EntryDetourTrampolineSize(kSEHUDActorsPrologue.size())
                == kTrampolineSize
            && kHUDActorsPrologue.size() <= kSEHUDActorsPrologue.size());
    }

    void InstallHooks()
    {
        using CodeDetour::WriteCalleeDetour;
        using Prologue = std::span<const std::uint8_t>;
        const REL::ID combatTarget(RELOCATION_ID(37618, 38571));
        MeterCombatTargetHook<0>::_original = WriteCalleeDetour(REL::ID(RELOCATION_ID(50777, 51672)), combatTarget,
            reinterpret_cast<std::uintptr_t>(&MeterCombatTargetHook<0>::Thunk), "enemy meter target");
        MeterCombatTargetHook<1>::_original = WriteCalleeDetour(REL::ID(RELOCATION_ID(50776, 51671)), combatTarget,
            reinterpret_cast<std::uintptr_t>(&MeterCombatTargetHook<1>::Thunk), "enemy meter update");
        HUDActorsHook::_original = CodeDetour::WriteEntryDetour(REL::ID(RELOCATION_ID(40237, 41240)),
            REL::Relocate(Prologue{ kSEHUDActorsPrologue }, Prologue{ kHUDActorsPrologue }),
            reinterpret_cast<std::uintptr_t>(&HUDActorsHook::Thunk), "HUD enemy actors");
    }

    void SetFighting(std::span<const RE::ActorHandle> a_standIns)
    {
        static std::vector<StandIn> fighting;
        fighting.clear();
        for (const auto handle : a_standIns)
        {
            if (const auto actor = handle.get())
            {
                fighting.push_back(StandIn{ .actor = actor.get(), .handle = handle });
            }
        }

        const std::scoped_lock lock(s_lock);
        s_fighting.swap(fighting);
    }
}
