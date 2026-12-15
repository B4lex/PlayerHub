#include "actor/ActorDeath.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorRegistry.h"
#include "actor/RemoteActor.h"
#include "runtime/GameThread.h"

#include <type_traits>

namespace ActorDeath
{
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

    bool KillLocal(RE::Actor& a_actor, const DeathPlace& a_place, RE::Actor* a_killer, bool& a_moved)
    {
        a_moved = false;
        if (!GameThread::Require("KillLocalActor"))
        {
            return false;
        }
        auto* cell = a_actor.GetParentCell();
        bool positionInCell = false;
        if (!a_place.placeOf && a_place.position && cell)
        {
            auto* tes = RE::TES::GetSingleton();
            const auto* target = cell->IsInteriorCell() ? cell : tes ? tes->GetCell(*a_place.position) : nullptr;
            positionInCell = target == cell;
        }
        a_moved = a_place.placeOf || positionInCell;
        // A seated or lying actor would die back in its furniture.
        if (a_moved)
        {
            if (const auto furniture = ActorFurniture::LeaveLocalFurniture(a_actor); furniture != 0)
            {
                logs::debug("Local actor left its furniture to die elsewhere: actor={:08X} furniture={:08X}",
                    a_actor.GetFormID(), furniture);
            }
        }
        if (a_place.placeOf && a_place.placeOf->GetParentCell() == cell)
        {
            a_actor.SetPosition(a_place.placeOf->GetPosition(), true);
            a_actor.SetHeading(a_place.placeOf->GetAngleZ());
        }
        else if (a_place.placeOf)
        {
            // Moved into the other's cell too, so the corpse is saved and unloaded with the cell it
            // lies in.
            a_actor.MoveTo(a_place.placeOf);
        }
        else if (positionInCell)
        {
            a_actor.SetPosition(*a_place.position, true);
            a_actor.SetHeading(a_place.heading);
        }
        // With the death event, which the actor's and its quest aliases' OnDeath scripts count kills by.
        a_actor.KillImpl(a_killer, 0.0F, true, false);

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
}
