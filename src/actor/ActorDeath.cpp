#include "actor/ActorDeath.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorRegistry.h"
#include "actor/BehaviorGraphLayout.h"
#include "actor/RemoteActor.h"
#include "runtime/GameThread.h"

#include <cstdint>
#include <type_traits>

namespace ActorDeath
{
    namespace
    {
        // Engine update passes, not time, between the end of the furniture occupancy and the death. The
        // layer changes it queues run on the next updates; run after a death, they take the ragdoll
        // off the dead layer.
        constexpr std::uint32_t kFurnitureEndPasses = 2;
    }

    bool PrepareKill(RemoteActor& a_remote)
    {
        if (!GameThread::Require("PrepareRemoteActorKill"))
        {
            return false;
        }
        const auto actor = a_remote.handle.get();
        if (!actor)
        {
            return true;
        }
        if (ActorFurniture::EndOccupancy(*actor, a_remote))
        {
            a_remote.deathWaitPasses = kFurnitureEndPasses;
            return false;
        }
        return a_remote.deathWaitPasses == 0 || --a_remote.deathWaitPasses == 0;
    }

    bool Kill(RemoteActor& a_remote)
    {
        if (!GameThread::Require("KillRemoteActor"))
        {
            return false;
        }

        auto actorPtr = a_remote.handle.get();
        if (!actorPtr)
        {
            return false;
        }

        auto* actor = actorPtr.get();
        a_remote.dead = true;
        ActorFurniture::ReleaseFurniture(*actor, a_remote);
        // A dead actor is never updated again, and its body must land on the world.
        RemoteCollision::ReleaseToEngine(*actor, a_remote, "death", false);
        // Before the kill: the registry's kill and damage guards would refuse it, and the
        // survival policy would resurrect the actor.
        ActorRegistry::SetDead(a_remote);
        actor->GetActorRuntimeData().boolFlags.reset(
            RE::Actor::BOOL_FLAGS::kEssential, RE::Actor::BOOL_FLAGS::kProtected);
        actor->KillImpl(nullptr, 0.0F, false, true);

        const auto* actorState = actor->AsActorState();
        const auto lifeState = actorState ? actorState->GetLifeState() : RE::ACTOR_LIFE_STATE::kAlive;
        const bool killed = lifeState == RE::ACTOR_LIFE_STATE::kDying || lifeState == RE::ACTOR_LIFE_STATE::kDead;
        if (!killed)
        {
            logs::warn("Skyrim did not kill remote actor: actor={:08X} lifeState={} loaded3D={}",
                a_remote.handle.native_handle(), static_cast<std::underlying_type_t<RE::ACTOR_LIFE_STATE>>(lifeState),
                actor->Is3DLoaded());
        }
        return killed;
    }

    bool KillLocal(RE::Actor& a_actor, RE::Actor* a_killer, bool a_ragdollInstant)
    {
        if (!GameThread::Require("KillLocalActor"))
        {
            return false;
        }
        // With the death event, which the actor's and its quest aliases' OnDeath scripts count kills by.
        // The death starts on a later graph update: KillImpl (ID 37896) only queues
        // ActionRagdollInstant or else ActionDeathWait.
        a_actor.KillImpl(a_killer, 0.0F, true, a_ragdollInstant);

        const auto* actorState = a_actor.AsActorState();
        const auto lifeState = actorState ? actorState->GetLifeState() : RE::ACTOR_LIFE_STATE::kAlive;
        const bool killed = lifeState == RE::ACTOR_LIFE_STATE::kDying || lifeState == RE::ACTOR_LIFE_STATE::kDead;
        if (!killed)
        {
            logs::warn("Skyrim did not kill local actor: actor={:08X} lifeState={} loaded3D={}", a_actor.GetFormID(),
                static_cast<std::underlying_type_t<RE::ACTOR_LIFE_STATE>>(lifeState), a_actor.Is3DLoaded());
        }
        return killed;
    }

    bool IsKeptAlive(RE::Actor& a_actor)
    {
        if (!GameThread::Require("IsLocalActorKeptAlive"))
        {
            return true;
        }
        // Rebuilds the reference's essential and protected bits from its base and quest aliases.
        // Actor::Update (ID 37347) does it for an actor in play, but returns at once for one whose AI
        // is off, whose bits would outlive the quest stage that set them.
        using func_t = void(RE::Actor*);
        static REL::Relocation<func_t> updateEssentialFlags{ RELOCATION_ID(36245, 37227) };
        updateEssentialFlags(&a_actor);
        return a_actor.IsEssential() || a_actor.IsProtected();
    }

    bool IsDown(const RE::Actor& a_actor)
    {
        const auto* actorState = a_actor.AsActorState();
        return actorState && actorState->GetLifeState() == RE::ACTOR_LIFE_STATE::kEssentialDown;
    }

    bool BringDownLocal(RE::Actor& a_actor)
    {
        if (!GameThread::Require("BringDownLocalActor"))
        {
            return false;
        }
        // The kill handler (ID 37896) lets only the player kill a protected actor and nobody an essential
        // one (ID 37229), so without a killer either goes down instead: its life state change (ID
        // 37612) sends TESEnterBleedoutEvent.
        if (!IsDown(a_actor) && IsKeptAlive(a_actor))
        {
            a_actor.KillImpl(nullptr, 0.0F, false, false);
        }
        return IsDown(a_actor);
    }

    bool IsGraphActive(RE::Actor& a_actor)
    {
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!GameThread::Require("IsGraphActive") || !a_actor.GetAnimationGraphManager(manager) || !manager)
        {
            return false;
        }
        RE::BSSpinLockGuard lock{ manager->GetRuntimeData().updateLock };
        const auto* behavior = BehaviorGraphLayout::GetActiveBehavior(*manager);
        // The per-graph notify (ID 63591) refuses every event while isActive is clear.
        return behavior && behavior->isActive;
    }
}
