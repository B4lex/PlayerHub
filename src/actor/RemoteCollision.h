#pragma once

#include <RE/Skyrim.h>

#include <cstddef>
#include <string_view>

struct RemoteActor;

namespace RemoteCollision
{
    // Trampoline bytes InstallHooks needs: one call detour.
    inline constexpr std::size_t kTrampolineSize = 14;

    struct State
    {
        bool networkPlaced{ false };
        bool solid{ false };
        bool skeletonIsolated{ false };
        float skeletonRecheckElapsed{ 0.0F };
    };

    void InstallHooks();

    // Takes effect from the next PlaceByNetwork.
    void SetSolid(RemoteActor& a_remote, bool a_solid);

    void PlaceByNetwork(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime);

    void ReleaseToEngine(RE::Actor& a_actor, RemoteActor& a_remote, std::string_view a_owner, bool a_carried);

    // Skyrim may rewrite the bone bodies' filters around seating or rebuild the 3D.
    void IsolateCarriedSkeleton(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime);

    // The bone bodies without collision or ray hits, or with them again; ReleaseToEngine also
    // restores them.
    void SetSkeletonIsolated(RE::Actor& a_actor, RemoteActor& a_remote, bool a_isolated, std::string_view a_owner);

    // A local actor's character body and, while it lives, its bone bodies without collision or
    // ray hits, while the plugin holds it out of play. Repeated isolation changes only what differs;
    // a living actor given back regains its contacts, such as the ground's.
    void SetHeldBodiesIsolated(RE::Actor& a_actor, bool a_isolated, std::string_view a_owner);
}
