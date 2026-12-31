#pragma once

#include "protocol/SharedActorState.h"
#include "protocol/EquipmentState.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <vector>

// A stand-in made from the member's own copy of its enemy: the copy's base and the gear the
// member's world rolled for it, merged with the leader's hands.
namespace EnemyLook
{
    struct Weapon
    {
        Multiplayer::FormReference form;
        std::uint8_t weaponType{ 0 };
    };

    struct Look
    {
        // Shields included; Merge keeps one only while the leader's enemy wears one.
        std::vector<Multiplayer::EquipmentArmor> armor;
        // Equipped first, right hand before left, then carried; each form once.
        std::vector<Weapon> weapons;
        Multiplayer::FormReference ammo;
        bool ammoIsBolt{ false };
    };

    struct Source
    {
        RE::TESNPC* base{ nullptr };
        float scale{ 1.0F };
        Look look;
    };

    // Game thread. What a stand-in of a_info's enemy is made from when the member's own copy, the
    // reference SharedActorInfo.reference names, is loaded, alive, and of the leader's enemy's race or one
    // with its behavior graph; none otherwise.
    [[nodiscard]] std::optional<Source> FindSource(const Multiplayer::SharedActorInfo& a_info);

    // The copy's armor, and in each of the leader's weapon hands and its ammo the copy's item of
    // the same type when it has one; everything else is the leader's.
    [[nodiscard]] Multiplayer::PlayerEquipment Merge(const Multiplayer::PlayerEquipment& a_leader, const Look& a_look);
}
