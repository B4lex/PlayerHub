#include "actor/HeldActors.h"
#include "actor/PrecisionIsolation.h"
#include "actor/RemoteCollision.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <unordered_set>
#include <vector>

namespace HeldActors
{
    namespace
    {
        constexpr std::string_view kCollisionOwner = "held";

        struct Held
        {
            RE::ActorHandle handle;
            bool aiEnabled{ false };
            bool activationBlocked{ false };
        };

        // Game thread.
        std::vector<Held> s_held;
        bool s_restoredForSave = false;

        // Read by engine hooks on any thread; the pointer is only compared.
        std::shared_mutex s_mutex;
        std::unordered_set<const RE::Actor*> s_actors;
        std::atomic<std::size_t> s_count{ 0 };

        void Hide(RE::Actor& a_actor)
        {
            if (auto* root = a_actor.Get3D())
            {
                root->SetAppCulled(true);
            }
            RemoteCollision::SetCharacterBodyIsolated(a_actor, true, kCollisionOwner);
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
            if (a_held ? s_actors.insert(a_actor).second : s_actors.erase(a_actor) != 0)
            {
                s_count.store(s_actors.size(), std::memory_order_relaxed);
            }
        }
    }

    void Hold(RE::Actor& a_actor, std::string_view a_reason)
    {
        if (!GameThread::Require("HeldActors::Hold") || IsHeldHandle(a_actor.GetHandle()))
        {
            return;
        }
        const Held held{ .handle = a_actor.GetHandle(),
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
        logs::debug("Held local actor: actor={:08X} base={:08X} reason={} aiEnabled={} fighting={} dead={}",
            a_actor.GetFormID(), a_actor.GetActorBase() ? a_actor.GetActorBase()->GetFormID() : 0, a_reason,
            held.aiEnabled, fighting, a_actor.IsDead());
    }

    bool IsHeldHandle(RE::ActorHandle a_handle)
    {
        return std::ranges::contains(s_held, a_handle, &Held::handle);
    }

    void Reassert()
    {
        if (!GameThread::Require("HeldActors::Reassert"))
        {
            return;
        }
        for (const auto& held : s_held)
        {
            if (const auto actor = held.handle.get())
            {
                Hide(*actor);
            }
        }
    }

    void ReleaseAll(std::string_view a_reason)
    {
        if (!GameThread::Require("HeldActors::ReleaseAll") || s_held.empty())
        {
            return;
        }
        std::size_t restored = 0;
        for (const auto& held : s_held)
        {
            PrecisionIsolation::Release(held.handle);
            const auto actor = held.handle.get();
            if (!actor)
            {
                continue;
            }
            if (!s_restoredForSave)
            {
                Restore(*actor, held);
            }
            if (auto* root = actor->Get3D())
            {
                root->SetAppCulled(false);
            }
            RemoteCollision::SetCharacterBodyIsolated(*actor, false, kCollisionOwner);
            ++restored;
        }
        logs::debug("Released held local actors: held={} restored={} reason={}", s_held.size(), restored, a_reason);
        s_held.clear();
        // An actor that was gone at release left its pointer behind.
        const std::unique_lock lock{ s_mutex };
        s_actors.clear();
        s_count.store(0, std::memory_order_relaxed);
    }

    std::size_t Count()
    {
        return s_held.size();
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
}
