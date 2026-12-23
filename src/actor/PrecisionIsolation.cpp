#include "actor/PrecisionIsolation.h"
#include "actor/ActorRegistry.h"
#include "actor/CombatIsolation.h"
#include "actor/HeldActors.h"
#include "actor/HitCapture.h"
#include "runtime/FrameTime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace PrecisionIsolation
{
    namespace
    {
        // PRECISION_API::InterfaceVersion::V3 (PrecisionAPI.h), the first with
        // ToggleDisableActor. Every version returns the same IVPrecision4 object.
        constexpr std::uint8_t kInterfaceVersion3 = 2;
        // IVPrecision1::AddPreHitCallback is the first virtual function.
        constexpr std::size_t kAddPreHitCallbackSlot = 0;
        // IVPrecision3::ToggleDisableActor follows IVPrecision1's nine and
        // IVPrecision2's five virtual functions and IVPrecision3's first nine; the
        // interfaces have no virtual destructor.
        constexpr std::size_t kToggleDisableActorSlot = 23;
        // Precision clears its disabled actors on its first pass after the
        // player's Havok world changes, then waits fWorldChangedWaitTime (0.4 s by
        // default) before adding actors to its world again.
        constexpr float kWorldChangeReassertSeconds = 1.0F;

        // PRECISION_API's PreHitModifier, PreHitCallbackReturn, and the leading
        // members of PrecisionHitData. Precision runs pre-hit callbacks from its
        // main-thread update, before its hit stop, impulses, hit events, and the actor
        // hit, and drops the hit when any returns bIgnoreHit. Both sides use the MSVC
        // STL without iterator debugging, so std::function and std::vector match.
        struct PreHitModifier
        {
            std::uint8_t type;
            std::uint8_t operation;
            float value;
        };

        struct PreHitCallbackReturn
        {
            bool ignoreHit{ false };
            std::vector<PreHitModifier> modifiers;
        };

        struct PrecisionHitData
        {
            RE::Actor* attacker;
            RE::TESObjectREFR* target;
        };

        using PreHitCallback = std::function<PreHitCallbackReturn(const PrecisionHitData&)>;

        using RequestPluginAPIFunction = void* (*)(std::uint8_t);
        // x64 passes `this` as the first argument, so the member functions can be
        // called through their vtable slots.
        using AddPreHitCallbackFunction = std::uint8_t (*)(void*, SKSE::PluginHandle, PreHitCallback&&);
        using ToggleDisableActor = bool (*)(void*, RE::ActorHandle, bool);

        void* s_precision{ nullptr };
        ToggleDisableActor s_toggleDisableActor{ nullptr };
        // Without the pre-hit filter no stand-in is made hittable.
        bool s_preHitFilter{ false };
        std::vector<RE::ActorHandle> s_excluded;
        std::vector<RE::ActorHandle> s_hittable;
        // Compared for identity only; never dereferenced.
        const RE::bhkWorld* s_playerWorld{ nullptr };
        float s_reassertRemaining{ 0.0F };

        void SetDisabled(RE::ActorHandle a_handle, bool a_disabled)
        {
            s_toggleDisableActor(s_precision, a_handle, a_disabled);
        }

        [[nodiscard]] bool IsHittable(RE::ActorHandle a_handle)
        {
            return std::ranges::contains(s_hittable, a_handle);
        }

        // A hittable stand-in's replayed swings also get Precision attack collisions;
        // only the local player's hit on a target and another captured attacker's on a stand-in it
        // may land on pass. A held actor neither takes nor deals a hit. Precision may process a
        // contact after its stand-in was removed.
        PreHitCallbackReturn OnPreHit(const PrecisionHitData& a_hit)
        {
            if (CombatIsolation::IsStaleHit(a_hit.attacker, a_hit.target))
            {
                logs::debug("Ignored stale Precision hit: attacker={:08X} target={:08X}",
                    a_hit.attacker ? a_hit.attacker->GetFormID() : 0, a_hit.target ? a_hit.target->GetFormID() : 0);
                return PreHitCallbackReturn{ .ignoreHit = true };
            }
            const auto* target = a_hit.target ? a_hit.target->As<RE::Actor>() : nullptr;
            if (HeldActors::IsHeld(a_hit.attacker) || HeldActors::IsHeld(target))
            {
                return PreHitCallbackReturn{ .ignoreHit = true };
            }
            const bool remoteAttacker = ActorRegistry::IsRegistered(a_hit.attacker);
            const bool remoteTarget = ActorRegistry::IsRegistered(target);
            if (!remoteAttacker && !remoteTarget)
            {
                return {};
            }
            const bool captured = !remoteAttacker && a_hit.attacker && target
                && (a_hit.attacker->IsPlayerRef()
                        ? HitCapture::IsTarget(*target)
                        : HitCapture::MayLand(a_hit.attacker, target));
            return PreHitCallbackReturn{ .ignoreHit = !captured };
        }

        void AddPreHitCallback()
        {
            const auto add = reinterpret_cast<AddPreHitCallbackFunction>(
                (*static_cast<void***>(s_precision))[kAddPreHitCallbackSlot]);
            const auto result = add(s_precision, SKSE::GetPluginHandle(), PreHitCallback{ &OnPreHit });
            s_preHitFilter = result == 0;
            if (!s_preHitFilter)
            {
                logs::warn("Precision refused the pre-hit callback (result {}); party members stay excluded from "
                           "Precision, so its weapon collisions cannot hit them",
                    result);
            }
        }
    }

    void Initialize()
    {
        const auto module = REX::W32::GetModuleHandleW(L"Precision.dll");
        if (!module)
        {
            logs::debug("Precision is not loaded");
            return;
        }

        const auto request = reinterpret_cast<RequestPluginAPIFunction>(REX::W32::GetProcAddress(module, "RequestPluginAPI"));
        s_precision = request ? request(kInterfaceVersion3) : nullptr;
        if (!s_precision)
        {
            logs::warn("Precision is loaded without interface V3; remote actors keep its attack collisions, and only "
                       "the actor hit hook drops their hits");
            return;
        }

        s_toggleDisableActor
            = reinterpret_cast<ToggleDisableActor>((*static_cast<void***>(s_precision))[kToggleDisableActorSlot]);
        AddPreHitCallback();
        logs::info("Precision interface V3 found; remote actors are excluded from Precision except as party hit "
                   "targets");
    }

    void Exclude(RE::ActorHandle a_handle)
    {
        if (!s_toggleDisableActor)
        {
            return;
        }
        s_excluded.push_back(a_handle);
        if (!IsHittable(a_handle))
        {
            SetDisabled(a_handle, true);
        }
    }

    void Release(RE::ActorHandle a_handle)
    {
        if (!s_toggleDisableActor)
        {
            return;
        }
        std::erase(s_hittable, a_handle);
        if (std::erase(s_excluded, a_handle) > 0)
        {
            SetDisabled(a_handle, false);
        }
    }

    void SetHittable(std::span<const RE::ActorHandle> a_handles)
    {
        if (!s_toggleDisableActor || !s_preHitFilter)
        {
            return;
        }
        for (const auto& handle : s_excluded)
        {
            const bool hittable = std::ranges::contains(a_handles, handle);
            if (hittable != IsHittable(handle))
            {
                SetDisabled(handle, !hittable);
            }
        }
        s_hittable.assign(a_handles.begin(), a_handles.end());
    }

    void Update(const RE::TESObjectCELL& a_playerCell, float a_deltaTime)
    {
        if (!s_toggleDisableActor)
        {
            return;
        }

        const auto* world = a_playerCell.GetbhkWorld();
        if (world != s_playerWorld)
        {
            s_playerWorld = world;
            s_reassertRemaining = kWorldChangeReassertSeconds;
            logs::debug("Player Havok world changed; reasserting Precision exclusion for {} remote actors",
                std::ranges::count_if(s_excluded, [](RE::ActorHandle a_handle) { return !IsHittable(a_handle); }));
        }
        if (s_reassertRemaining <= 0.0F)
        {
            return;
        }

        s_reassertRemaining -= FrameTime::Clamp(a_deltaTime);
        for (const auto& handle : s_excluded)
        {
            if (!IsHittable(handle))
            {
                SetDisabled(handle, true);
            }
        }
    }
}
