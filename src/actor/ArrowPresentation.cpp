#include "actor/ArrowPresentation.h"
#include "actor/ActorConstants.h"
#include "actor/ActorMovement.h"
#include "actor/ActorRegistry.h"
#include "actor/RemoteActor.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"

#include <RE/Skyrim.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace ArrowPresentation
{
    namespace
    {
        using ActorConstants::ShouldLogOccurrence;

        // A shot arrives with the checkpoint or batch after its source's release, and the stand-in's
        // graph may play its own release a little before or after that.
        constexpr float kReleaseSeconds = 0.5F;
        // A stand-in whose graph plays no release, such as one still drawing late, launches after this.
        constexpr float kReleaseWaitSeconds = 1.0F;
        constexpr std::size_t kMaximumPending = 8;

        PROFILE_HOOK_COUNTER(s_arrowActivationProfile, "arrow activation");

        struct Launcher
        {
            RE::TESObjectWEAP* weapon{ nullptr };
            RE::TESAmmo* ammo{ nullptr };
        };

        RE::TESObjectWEAP* AsLauncher(RE::TESForm* a_form)
        {
            auto* weapon = a_form ? a_form->As<RE::TESObjectWEAP>() : nullptr;
            return weapon && (weapon->IsBow() || weapon->IsCrossbow()) ? weapon : nullptr;
        }

        // A creature's stand-in keeps its base's inventory, which its suppressed AI may leave unequipped.
        Launcher FindLauncher(RE::Actor& a_actor)
        {
            Launcher launcher{ .weapon = AsLauncher(a_actor.GetEquippedObject(false)) };
            const auto inventory = a_actor.GetInventory(
                [](RE::TESBoundObject& a_object) { return a_object.IsAmmo() || AsLauncher(&a_object) != nullptr; });
            bool worn = false;
            for (const auto& [object, data] : inventory)
            {
                const auto& [count, entry] = data;
                if (count <= 0)
                {
                    continue;
                }
                if (auto* ammo = object->As<RE::TESAmmo>())
                {
                    const bool wears = entry && entry->IsWorn();
                    if (ammo->GetRuntimeData().data.projectile && (!launcher.ammo || (wears && !worn)))
                    {
                        launcher.ammo = ammo;
                        worn = wears;
                    }
                }
                else if (!launcher.weapon)
                {
                    launcher.weapon = AsLauncher(object);
                }
            }
            return launcher;
        }

        // Fire plays the weapon's own sound, which only crossbows have among the vanilla launchers; a bow's
        // release sound is in its clip.
        void PlayFireSound(const RE::TESObjectWEAP& a_weapon, const RE::NiPoint3& a_origin)
        {
            auto* audio = RE::BSAudioManager::GetSingleton();
            RE::BSSoundHandle handle;
            if (!a_weapon.attackSound || !audio || !audio->GetSoundHandle(handle, a_weapon.attackSound))
            {
                return;
            }
            handle.SetPosition(a_origin);
            handle.Play();
        }

        void Launch(const RemoteActor& a_remote, RE::Actor& a_actor, const PendingShot& a_pending, bool a_released)
        {
            const auto& shot = a_pending.shot;
            const auto launcher = FindLauncher(a_actor);
            if (!launcher.weapon || !launcher.ammo)
            {
                logs::debug("Remote actor launched no arrow: actor={:08X} weapon={:08X} ammo={:08X}",
                    a_remote.handle.native_handle(), launcher.weapon ? launcher.weapon->GetFormID() : 0,
                    launcher.ammo ? launcher.ammo->GetFormID() : 0);
                return;
            }
            // Not the stand-in's own bow: a player's arrow leaves the first-person one, and flies beside it.
            // Nor its own height, which follows the local ground, while the shot aims at the source's world.
            const auto source = ActorMovement::GetSourcePosition(a_actor, a_remote);
            const auto origin = source + RE::NiPoint3{ shot.origin.x, shot.origin.y, shot.origin.z };
            RE::Projectile::LaunchData data{ std::addressof(a_actor), origin, { .x = shot.pitch, .z = shot.heading },
                launcher.ammo, launcher.weapon };
            // Without its ammo a landed arrow is not added to the inventory of the actor it struck
            // (ID 44031), and IsVisualArrow knows it.
            data.ammoSource = nullptr;
            data.combatController = nullptr;
            RE::ProjectileHandle handle;
            RE::Projectile::Launch(std::addressof(handle), data);
            const auto projectile = handle.get();
            if (projectile)
            {
                // Before the projectile manager's first update of it. ProcessImpacts (ID 44123, SE 42943)
                // skips the hit, its damage to objects, and its events for a projectile without damage
                // or a spell, and Launch gives the draw's power to the player's arrows alone.
                auto& runtime = projectile->GetProjectileRuntimeData();
                runtime.weaponDamage = 0.0F;
                runtime.power = shot.power;
                PlayFireSound(*launcher.weapon, origin);
            }
            logs::debug("Remote actor launched an arrow: actor={:08X} weapon={:08X} ammo={:08X} launched={} "
                        "pitch={:.3f} heading={:.3f} power={:.2f} origin=({:.0f},{:.0f},{:.0f}) "
                        "groundOffset={:.1f} released={} waitedSeconds={:.3f}",
                a_remote.handle.native_handle(), launcher.weapon->GetFormID(), launcher.ammo->GetFormID(),
                projectile != nullptr, shot.pitch, shot.heading, shot.power, shot.origin.x, shot.origin.y,
                shot.origin.z, a_actor.GetPosition().z - source.z, a_released, a_pending.elapsed);
        }

        // An arrow Skyrim lets an actor pick up has its ammo. The test holds for one whose shooter is gone,
        // too, and for one a save brought back.
        bool IsVisualArrow(const RE::TESObjectREFR* a_reference)
        {
            return a_reference && a_reference->Is(RE::FormType::ProjectileArrow)
                && !static_cast<const RE::Projectile*>(a_reference)->GetProjectileRuntimeData().ammoSource;
        }

        // Activating a landed arrow (ID 17143, SE 16760) picks up its ammo without checking that it has any.
        struct ActivateHook
        {
            static bool Thunk(RE::BGSProjectile* a_this, RE::TESObjectREFR* a_targetRef,
                RE::TESObjectREFR* a_activatorRef, std::uint8_t a_arg3, RE::TESBoundObject* a_object,
                std::int32_t a_targetCount)
            {
                PROFILE_HOOK(s_arrowActivationProfile);
                if (IsVisualArrow(a_targetRef))
                {
                    static std::atomic_uint32_t refusedCount{ 0 };
                    if (const auto count = ++refusedCount; ShouldLogOccurrence(count))
                    {
                        logs::debug("Refused to pick up a remote actor's arrow: reference={:08X} count={}",
                            a_targetRef->GetFormID(), count);
                    }
                    return false;
                }
                return PROFILE_HOOK_ORIGINAL(
                    _original(a_this, a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The HUD's crosshair update shows no prompt when this returns false.
        struct ActivateTextHook
        {
            static bool Thunk(RE::BGSProjectile* a_this, RE::TESObjectREFR* a_targetRef, RE::BSString& a_text)
            {
                PROFILE_HOOK(s_arrowActivationProfile);
                if (IsVisualArrow(a_targetRef))
                {
                    return false;
                }
                return PROFILE_HOOK_ORIGINAL(_original(a_this, a_targetRef, a_text));
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> projectileVTable{ RE::VTABLE_BGSProjectile[0] };
        ActivateHook::_original = projectileVTable.write_vfunc(0x37, ActivateHook::Thunk);
        ActivateTextHook::_original = projectileVTable.write_vfunc(0x4C, ActivateTextHook::Thunk);
        logs::debug("Installed remote actor arrow pickup hooks");
    }

    void LogLanding(const RE::Projectile& a_projectile, const RE::NiPoint3& a_location)
    {
        const auto& runtime = a_projectile.GetProjectileRuntimeData();
        const auto shooter = runtime.shooter.get();
        const auto* actor = shooter ? shooter->As<RE::Actor>() : nullptr;
        if (!a_projectile.Is(RE::FormType::ProjectileArrow) || !actor
            || (!actor->IsPlayerRef() && !ActorRegistry::IsRegistered(actor)))
        {
            return;
        }
        logs::debug("Arrow landed: shooter={:08X} remote={} position=({:.1f},{:.1f},{:.1f}) distance={:.0f}",
            runtime.shooter.native_handle(), !actor->IsPlayerRef(), a_location.x, a_location.y, a_location.z,
            runtime.distanceMoved);
    }

    void QueueShot(RemoteActor& a_remote, const Multiplayer::Shot& a_shot)
    {
        auto& pending = a_remote.arrows.pending;
        if (pending.size() >= kMaximumPending)
        {
            pending.erase(pending.begin());
        }
        pending.push_back({ .shot = a_shot });
    }

    void Update(RemoteActor& a_remote, float a_delta)
    {
        PROFILE_FUNCTION();
        if (!GameThread::Require("UpdateRemoteArrows"))
        {
            return;
        }
        const auto actor = a_remote.handle.get();
        if (!actor)
        {
            return;
        }
        auto& state = a_remote.arrows;
        const float delta = FrameTime::Clamp(a_delta);
        state.releaseSeconds = (std::max)(state.releaseSeconds - delta, 0.0F);
        if (ActorRegistry::ConsumeShotReleases(*actor) != 0)
        {
            state.releaseSeconds = kReleaseSeconds;
        }
        if (state.pending.empty())
        {
            return;
        }
        for (auto& pending : state.pending)
        {
            pending.elapsed += delta;
        }
        const bool released = state.releaseSeconds > 0.0F;
        if (!released && state.pending.front().elapsed < kReleaseWaitSeconds)
        {
            return;
        }
        const auto pending = state.pending.front();
        state.pending.erase(state.pending.begin());
        state.releaseSeconds = 0.0F;
        if (actor->Is3DLoaded())
        {
            Launch(a_remote, *actor, pending, released);
        }
    }

    void Clear(RemoteActor& a_remote)
    {
        a_remote.arrows = {};
    }
}
