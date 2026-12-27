#pragma once

#include "actor/ActorAnimation.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorHealth.h"
#include "actor/ActorMovement.h"
#include "actor/ActorShapeshift.h"
#include "actor/ArrowPresentation.h"
#include "actor/ProjectileAim.h"
#include "actor/RemoteCollision.h"

#include <RE/Skyrim.h>

#include <cstdint>

struct RemoteActor
{
    RE::ActorHandle handle{};
    RE::IAnimationGraphManagerHolder* animationGraphHolder{ nullptr };
    ActorMovement::State movement;
    ActorAnimation::State animation;
    ActorFurniture::State furniture;
    ActorShapeshift::State shapeshift;
    ArrowPresentation::State arrows;
    ProjectileAim::State aim;
    // The beast form the actor's base was built with.
    Multiplayer::Shapeshift form{ Multiplayer::Shapeshift::kNone };
    // Main-loop passes, only used to throttle initialization logs.
    std::uint32_t initializationWaitFrames{ 0 };
    float readyElapsed{ 0.0F };
    bool ready{ false };
    RemoteCollision::State collision;
    // The peer is in the local player's party.
    bool partyMember{ false };
    // A stand-in for one of the party leader's enemies, not a peer's character.
    bool enemy{ false };
    // A stand-in of another party member's summon or follower.
    bool companion{ false };
    [[nodiscard]] bool IsSharedActor() const { return enemy || companion; }
    // A shared actor's stand-in whose race is not playable: its graph may lack the equip and unequip
    // clips whose exit annotations end a weapon transition.
    bool creature{ false };
    // A party member's own health and maximum; otherwise full health of the base record's maximum.
    ActorHealth::Target health;
    // Engine update passes left before it may die, once taken out of its furniture for it.
    std::uint32_t deathWaitPasses{ 0 };
    bool dead{ false };
};
