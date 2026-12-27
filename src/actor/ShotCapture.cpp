#include "actor/ShotCapture.h"
#include "actor/ProjectileAim.h"
#include "actor/SharedActorGraphCapture.h"
#include "runtime/CodeDetour.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"

#include <RE/Skyrim.h>

#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

namespace ShotCapture
{
    namespace
    {
        static_assert(CodeDetour::kCallDetourTrampolineSize == kTrampolineSize);

        PROFILE_HOOK_COUNTER(s_weaponFireProfile, "weapon fire");

        // The launch call's arguments, by which it is found when another plugin already detours it.
        constexpr std::array<std::uint8_t, 8> kLaunchSetupSE{
            0x48, 0x8D, 0x55, 0x60, // lea rdx, [rbp+60h]
            0x48, 0x8D, 0x4D, 0xC0 // lea rcx, [rbp-40h]
        };
        constexpr std::array<std::uint8_t, 8> kLaunchSetupAE{
            0x48, 0x8D, 0x55, 0x30, // lea rdx, [rbp+30h]
            0x48, 0x8D, 0x4D, 0x88 // lea rcx, [rbp-78h]
        };

        // What a projectile's GetGravity of 1 takes from its vertical speed each second (ID 44197, SE 42990).
        constexpr float kGravity = 686.379F;
        // Longer than a projectile's 3D takes to load; the player's aim in the launch data stands in after it.
        constexpr float kFinalAimWaitSeconds = 0.25F;
        // More than the player fires before a pass; the game thread takes none in a loading screen.
        constexpr std::size_t kMaximumPending = 8;

        struct Pending
        {
            RE::ProjectileHandle projectile;
            Multiplayer::Shot launched;
            float elapsed{ 0.0F };
        };

        // The projectile's initialization (ID 44222), run by the projectile manager once its 3D has loaded,
        // aims the player's arrow from the camera (ID 44200) after the launch, and adds the player's own
        // velocity to that of its arrow alone (ID 44184). The same call then updates it for the first time
        // (ID 44122): gravity has already turned an arrow whose aim is known.
        std::optional<ProjectileAim::Angles> GetLaunchAngles(RE::Projectile& a_projectile)
        {
            const auto& runtime = a_projectile.GetProjectileRuntimeData();
            if (runtime.livingTime <= 0.0F)
            {
                return std::nullopt;
            }
            auto velocity = runtime.linearVelocity;
            velocity.z += a_projectile.GetGravity() * kGravity * runtime.livingTime;
            return ProjectileAim::AnglesOf(velocity);
        }

        std::mutex s_lock;
        std::deque<Pending> s_pending;

        // A weapon's fire (ID 18102, SE 17693) launches its projectile (ID 44108, SE 42928) once, with an
        // NPC's final aim. Launch sets the projectile's power: the player's from the draw, 1 for any other.
        struct WeaponLaunchHook
        {
            static RE::ProjectileHandle* Thunk(
                RE::ProjectileHandle* a_result, RE::Projectile::LaunchData& a_data)
            {
                PROFILE_HOOK(s_weaponFireProfile);
                auto* result = PROFILE_HOOK_ORIGINAL(_original(a_result, a_data));
                const auto* shooter = a_data.shooter ? a_data.shooter->As<RE::Actor>() : nullptr;
                const auto projectile = result ? result->get() : nullptr;
                if (!shooter || !projectile)
                {
                    return result;
                }
                const auto origin = a_data.origin - shooter->GetPosition();
                const Multiplayer::Shot shot{ .pitch = a_data.angleX,
                    .heading = a_data.angleZ,
                    .power = projectile->GetProjectileRuntimeData().power,
                    .origin = { .x = origin.x, .y = origin.y, .z = origin.z } };
                if (!shooter->IsPlayerRef())
                {
                    SharedActorGraphCapture::ObserveShot(SharedActorGraphCapture::GetHolder(*shooter), shot);
                    return result;
                }
                const std::scoped_lock lock{ s_lock };
                if (s_pending.size() < kMaximumPending)
                {
                    s_pending.push_back({ .projectile = *result, .launched = shot });
                }
                return result;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        WeaponLaunchHook::_original = CodeDetour::WriteCalleeDetour(REL::ID(RELOCATION_ID(17693, 18102)),
            REL::ID(RELOCATION_ID(42928, 44108)), reinterpret_cast<std::uintptr_t>(&WeaponLaunchHook::Thunk),
            "weapon projectile launch", REL::Module::IsAE() ? kLaunchSetupAE : kLaunchSetupSE);
        logs::debug("Shot capture hook: weaponLaunch={}", WeaponLaunchHook::_original.address() != 0);
    }

    void TakePlayerShots(std::vector<Multiplayer::Shot>& a_shots, float a_delta)
    {
        if (!GameThread::Require("TakePlayerShots"))
        {
            return;
        }
        const std::scoped_lock lock{ s_lock };
        for (auto& pending : s_pending)
        {
            pending.elapsed += FrameTime::Clamp(a_delta);
        }
        while (!s_pending.empty())
        {
            const auto& pending = s_pending.front();
            auto shot = pending.launched;
            if (const auto projectile = pending.projectile.get())
            {
                if (const auto angles = GetLaunchAngles(*projectile))
                {
                    shot.pitch = angles->pitch;
                    shot.heading = angles->heading;
                }
                else if (pending.elapsed < kFinalAimWaitSeconds)
                {
                    return;
                }
            }
            a_shots.push_back(shot);
            s_pending.pop_front();
        }
    }

    void DiscardPlayerShots()
    {
        const std::scoped_lock lock{ s_lock };
        s_pending.clear();
    }
}
