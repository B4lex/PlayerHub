#pragma once

#include <RE/Skyrim.h>

#include <cstdint>

namespace ActorHealth
{
    inline constexpr std::uint16_t kFullPerMille = 1000;

    // The base and permanent modifiers, then the temporary one that fortify effects raise.
    [[nodiscard]] float ReadMaximum(RE::Actor& a_actor);

    // Of the actor's maximum health, fortify effects included; full without a positive maximum.
    [[nodiscard]] std::uint16_t ReadPerMille(RE::Actor& a_actor);

    // Marks the actor value stale in AIProcess::cachedValues (ID 38483, SE 37534), as
    // ModActorValue (ID 38468 + 0x17A) does after writing a modifier: GetActorValue (ID 38462)
    // returns the cached value while it is not stale.
    void MarkStale(RE::Actor& a_actor, RE::ActorValue a_value);

    // The health a remote actor keeps.
    struct Target
    {
        // 0..1 of the maximum.
        float share{ 1.0F };
        // Whole points; 0 keeps the base record's.
        std::uint32_t maximum{ 0 };

        bool operator==(const Target&) const = default;
    };

    struct Hold
    {
        float before{ 0.0F };
        float maximum{ 0.0F };
        // Of the current health; 0 when it was already at the share.
        float change{ 0.0F };
    };

    // Game thread: a remote actor's maximum through its permanent health modifier, which the
    // plugin owns on remote actors, then its health at the share of that maximum.
    Hold HoldTarget(RE::Actor& a_actor, const Target& a_target);

    // Game thread: any actor's health at a share, 0..1, of its own maximum. A drop skips the engine's
    // damage handling, so it neither kills the actor nor puts it into bleedout; a rise to 1 point
    // or more ends a bleedout.
    Hold SetShare(RE::Actor& a_actor, float a_share);

    // How long a hit sent to another player waits for the lower health it causes, which returns
    // through the server, to point the enemy meter at the stand-in hit.
    inline constexpr float kMeterHitSeconds = 2.0F;

    // Game thread: points the enemy health meter at the actor, as the health callback does when
    // the player changes an actor's health.
    void TargetEnemyMeter(RE::Actor& a_actor);
}
