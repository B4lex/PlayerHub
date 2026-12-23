#include "actor/HeldActors.h"
#include "actor/ActorDeath.h"
#include "actor/ActorHealth.h"
#include "actor/GroundProbe.h"
#include "actor/PrecisionIsolation.h"
#include "actor/RemoteCollision.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace HeldActors
{
    namespace
    {
        constexpr std::string_view kCollisionOwner = "held";
        // Points of health of a living actor that is not down.
        constexpr float kLivingHealth = 1.0F;
        constexpr float kSettleSeconds = 1.0F;
        // Within an actor's height above, so a ceiling is not taken for the ground.
        constexpr float kSettleProbeAbove = 96.0F;
        constexpr float kSettleProbeBelow = 256.0F;

        struct Held
        {
            RE::ActorHandle handle;
            // Only compared, to untrack an actor that is gone.
            const RE::Actor* pointer{ nullptr };
            RE::FormID formID{ 0 };
            // Where the hold took it or moved it last, to log how far it strayed.
            RE::NiPoint3 position;
            bool aiEnabled{ false };
            bool activationBlocked{ false };
            bool awake{ false };
        };

        struct Released
        {
            RE::ActorHandle handle;
            RE::NiPoint3 position;
            float elapsed{ 0.0F };
        };

        // Game thread.
        std::vector<Held> s_held;
        std::vector<Released> s_released;
        bool s_restoredForSave = false;

        // Read by engine hooks on any thread; the pointer is only compared.
        std::shared_mutex s_mutex;
        // Whether each held actor is woken.
        std::unordered_map<const RE::Actor*, bool> s_actors;
        std::atomic<std::size_t> s_count{ 0 };

        void Hide(RE::Actor& a_actor)
        {
            if (auto* root = a_actor.Get3D())
            {
                root->SetAppCulled(true);
            }
            RemoteCollision::SetHeldBodiesIsolated(a_actor, true, kCollisionOwner);
        }

        void Freeze(RE::Actor& a_actor)
        {
            a_actor.EnableAI(false);
            a_actor.SetActivationBlocked(true);
        }

        void Restore(RE::Actor& a_actor, const Held& a_held)
        {
            a_actor.EnableAI(a_held.aiEnabled);
            a_actor.SetActivationBlocked(a_held.activationBlocked);
        }

        void Track(const RE::Actor* a_actor, bool a_held)
        {
            const std::unique_lock lock{ s_mutex };
            if (a_held ? s_actors.try_emplace(a_actor, false).second : s_actors.erase(a_actor) != 0)
            {
                s_count.store(s_actors.size(), std::memory_order_relaxed);
            }
        }

        void TrackAwake(const RE::Actor* a_actor, bool a_awake)
        {
            const std::unique_lock lock{ s_mutex };
            if (const auto held = s_actors.find(a_actor); held != s_actors.end())
            {
                held->second = a_awake;
            }
        }

        void Unhold(RE::Actor& a_actor, const Held& a_held)
        {
            const auto position = a_actor.GetPosition();
            const auto strayed = position - a_held.position;
            logs::debug(
                "Restoring held local actor: actor={:08X} position=({:.1f},{:.1f},{:.1f}) "
                "strayed=({:.1f},{:.1f},{:.1f}) loaded3D={} awake={}",
                a_held.formID, position.x, position.y, position.z, strayed.x, strayed.y, strayed.z,
                a_actor.Is3DLoaded(), a_held.awake);
            if (!s_restoredForSave)
            {
                Restore(a_actor, a_held);
            }
            if (auto* root = a_actor.Get3D())
            {
                root->SetAppCulled(false);
            }
            RemoteCollision::SetHeldBodiesIsolated(a_actor, false, kCollisionOwner);
            if (a_actor.Is3DLoaded() && !a_actor.IsDead())
            {
                s_released.push_back(Released{ .handle = a_held.handle, .position = position });
            }
        }

        void LogSettledActor(RE::Actor& a_actor, const Released& a_released)
        {
            const auto position = a_actor.GetPosition();
            const auto moved = position - a_released.position;
            auto* cell = a_actor.GetParentCell();
            const auto ground = cell
                ? GroundProbe::FindSupport(*cell, position, kSettleProbeAbove, kSettleProbeBelow).ground
                : std::nullopt;
            const auto* controller = a_actor.GetCharController();
            const auto* body = controller ? controller->GetRigidBody() : nullptr;
            logs::debug(
                "Released local actor settled: actor={:08X} waited={:.2f} position=({:.1f},{:.1f},{:.1f}) "
                "moved=({:.1f},{:.1f},{:.1f}) ground={} overGround={:.1f} supported={} collides={}",
                a_actor.GetFormID(), a_released.elapsed, position.x, position.y, position.z, moved.x, moved.y, moved.z,
                ground.has_value(), ground ? position.z - ground->z : 0.0F,
                controller && controller->flags.all(RE::CHARACTER_FLAGS::kSupport),
                body && !body->collidable.broadPhaseHandle.collisionFilterInfo.QNoCollision());
        }
    }

    void Hold(RE::Actor& a_actor, std::string_view a_reason)
    {
        if (!GameThread::Require("HeldActors::Hold") || IsHeldHandle(a_actor.GetHandle())
            || !LocalPlacement::IsInAttachedCell(a_actor))
        {
            return;
        }
        const Held held{ .handle = a_actor.GetHandle(),
            .pointer = &a_actor,
            .formID = a_actor.GetFormID(),
            .position = a_actor.GetPosition(),
            .aiEnabled = a_actor.IsAIEnabled(),
            .activationBlocked = a_actor.IsActivationBlocked() };
        // Before the combat is stopped, so no hostility query picks the actor again.
        Track(&a_actor, true);
        const bool fighting = a_actor.IsInCombat();
        if (fighting)
        {
            a_actor.StopCombat();
        }
        if (!s_restoredForSave)
        {
            Freeze(a_actor);
        }
        Hide(a_actor);
        PrecisionIsolation::Exclude(held.handle);
        s_held.push_back(held);
        std::erase_if(s_released, [&held](const Released& a_released) { return a_released.handle == held.handle; });
        logs::debug("Held local actor: actor={:08X} base={:08X} reason={} aiEnabled={} fighting={} dead={}",
            a_actor.GetFormID(), a_actor.GetActorBase() ? a_actor.GetActorBase()->GetFormID() : 0, a_reason,
            held.aiEnabled, fighting, a_actor.IsDead());
    }

    bool IsHeldHandle(RE::ActorHandle a_handle)
    {
        return std::ranges::contains(s_held, a_handle, &Held::handle);
    }

    void Refresh()
    {
        if (!GameThread::Require("HeldActors::Refresh"))
        {
            return;
        }
        // Skyrim is expected to keep a reference's frozen AI and blocked activation with the cell
        // it detaches from (unconfirmed), so an actor is released as its cell detaches, before
        // Skyrim may unload the reference with it; a scan holds it again once it is back in the
        // process lists.
        std::erase_if(s_held, [](const Held& a_held) {
            const auto actor = a_held.handle.get();
            if (actor && LocalPlacement::IsInAttachedCell(*actor))
            {
                Hide(*actor);
                return false;
            }
            if (actor)
            {
                Unhold(*actor, a_held);
            }
            PrecisionIsolation::Release(a_held.handle);
            Track(a_held.pointer, false);
            logs::debug("Released held local actor: actor={:08X} reason={}", a_held.formID,
                actor ? "cell detached" : "reference gone");
            return true;
        });
    }

    bool Move(RE::Actor& a_actor, const LocalPlacement::Place& a_place)
    {
        if (!GameThread::Require("HeldActors::Move"))
        {
            return false;
        }
        const auto held = std::ranges::find(s_held, a_actor.GetHandle(), &Held::handle);
        if (held == s_held.end() || !LocalPlacement::Move(a_actor, a_place))
        {
            return false;
        }
        held->position = a_actor.GetPosition();
        // A move into another cell may load its 3D and character controller again.
        Hide(a_actor);
        return true;
    }

    void SetAwake(RE::Actor& a_actor, bool a_awake, std::string_view a_reason)
    {
        if (!GameThread::Require("HeldActors::SetAwake"))
        {
            return;
        }
        const auto held = std::ranges::find(s_held, a_actor.GetHandle(), &Held::handle);
        if (held == s_held.end() || held->awake == a_awake)
        {
            return;
        }
        held->awake = a_awake;
        TrackAwake(held->pointer, a_awake);
        if (!s_restoredForSave)
        {
            a_actor.EnableAI(a_awake ? held->aiEnabled : false);
        }
        logs::debug("Held local actor {}: actor={:08X} reason={}", a_awake ? "woke" : "froze again", held->formID,
            a_reason);
    }

    std::optional<Health> SetHealthShare(RE::Actor& a_actor, float a_share)
    {
        if (!GameThread::Require("HeldActors::SetHealthShare"))
        {
            return std::nullopt;
        }
        const auto held = std::ranges::find(s_held, a_actor.GetHandle(), &Held::handle);
        if (held == s_held.end() || held->awake || a_actor.IsDead())
        {
            return std::nullopt;
        }
        if (a_share <= 0.0F && ActorDeath::IsKeptAlive(a_actor))
        {
            const auto health = ActorHealth::SetShare(a_actor, 0.0F);
            if (ActorDeath::BringDownLocal(a_actor))
            {
                return Health{ .value = health.before + health.change, .maximum = health.maximum, .down = true };
            }
        }
        const auto maximum = ActorHealth::ReadMaximum(a_actor);
        const auto share = maximum > kLivingHealth ? (std::max)(a_share, kLivingHealth / maximum) : 1.0F;
        (void)ActorHealth::SetShare(a_actor, share);
        // Rising from a bleedout may heal the actor in full: the health callback (ID 38492) does so
        // through ID 37614 while the process's bleedout timer (+0x90) runs, which each rise sets to 2 s
        // and only Actor::Update, skipped while frozen, counts down.
        const auto health = ActorHealth::SetShare(a_actor, share);
        return Health{ .value = health.before + health.change,
            .maximum = health.maximum,
            .down = ActorDeath::IsDown(a_actor) };
    }

    void Release(RE::Actor& a_actor, std::string_view a_reason)
    {
        if (!GameThread::Require("HeldActors::Release"))
        {
            return;
        }
        const auto handle = a_actor.GetHandle();
        const auto held = std::ranges::find(s_held, handle, &Held::handle);
        if (held == s_held.end())
        {
            return;
        }
        Unhold(a_actor, *held);
        PrecisionIsolation::Release(handle);
        Track(held->pointer, false);
        logs::debug("Released held local actor: actor={:08X} reason={}", held->formID, a_reason);
        s_held.erase(held);
    }

    void ReleaseAll(std::string_view a_reason, std::span<const RE::ActorHandle> a_kept)
    {
        if (!GameThread::Require("HeldActors::ReleaseAll") || s_held.empty())
        {
            return;
        }
        const auto before = s_held.size();
        std::size_t restored = 0;
        std::erase_if(s_held, [&](const Held& a_held) {
            if (std::ranges::contains(a_kept, a_held.handle))
            {
                return false;
            }
            PrecisionIsolation::Release(a_held.handle);
            if (const auto actor = a_held.handle.get())
            {
                Unhold(*actor, a_held);
                ++restored;
            }
            else
            {
                logs::debug("Held local actor gone at release: actor={:08X}", a_held.formID);
            }
            Track(a_held.pointer, false);
            return true;
        });
        if (const auto released = before - s_held.size(); released != 0)
        {
            logs::debug("Released held local actors: held={} restored={} kept={} reason={}", released, restored,
                s_held.size(), a_reason);
        }
    }

    std::size_t Count()
    {
        return s_held.size();
    }

    void LogSettled(float a_delta)
    {
        if (s_released.empty() || !GameThread::Require("HeldActors::LogSettled"))
        {
            return;
        }
        std::erase_if(s_released, [a_delta](Released& a_released) {
            a_released.elapsed += FrameTime::Clamp(a_delta);
            if (a_released.elapsed < kSettleSeconds)
            {
                return false;
            }
            const auto actor = a_released.handle.get();
            if (actor && actor->Is3DLoaded() && !actor->IsDead() && LocalPlacement::IsInAttachedCell(*actor))
            {
                LogSettledActor(*actor, a_released);
            }
            return true;
        });
    }

    void PrepareForSave()
    {
        if (!GameThread::Require("HeldActors::PrepareForSave") || s_held.empty() || s_restoredForSave)
        {
            return;
        }
        for (const auto& held : s_held)
        {
            if (const auto actor = held.handle.get())
            {
                Restore(*actor, held);
            }
        }
        s_restoredForSave = true;
        logs::debug("Restored held local actors for the save: held={}", s_held.size());
    }

    void RestoreAfterSave()
    {
        if (!s_restoredForSave)
        {
            return;
        }
        auto* saveLoadGame = RE::BGSSaveLoadGame::GetSingleton();
        if (saveLoadGame && saveLoadGame->GetSaveGameSaving())
        {
            return;
        }
        s_restoredForSave = false;
        for (const auto& held : s_held)
        {
            if (const auto actor = held.handle.get())
            {
                Freeze(*actor);
                if (held.awake)
                {
                    actor->EnableAI(held.aiEnabled);
                }
            }
        }
    }

    bool IsHeld(const RE::Actor* a_actor)
    {
        if (!a_actor || s_count.load(std::memory_order_relaxed) == 0)
        {
            return false;
        }
        const std::shared_lock lock{ s_mutex };
        return s_actors.contains(a_actor);
    }

    bool IsFrozen(const RE::Actor* a_actor)
    {
        if (!a_actor || s_count.load(std::memory_order_relaxed) == 0)
        {
            return false;
        }
        {
            const std::shared_lock lock{ s_mutex };
            const auto held = s_actors.find(a_actor);
            if (held == s_actors.end() || held->second)
            {
                return false;
            }
        }
        return !a_actor->IsDead();
    }
}
