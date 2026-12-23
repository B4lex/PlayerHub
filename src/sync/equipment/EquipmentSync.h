#pragma once

#include "protocol/EquipmentState.h"
#include "sync/SyncFrame.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct RemoteActor;

namespace EquipmentSync
{
    void RegisterEventSinks();

    void SyncEquipment(const LocalFrame& a_local, float a_delta, bool a_flush);

    // Another actor's worn armor, hands, and ammo, as the local player's are captured; no default
    // outfit, shout, or vampire lord items. The revision is left 0.
    [[nodiscard]] Multiplayer::PlayerEquipment CaptureActorEquipment(RE::Actor& a_actor, std::uint32_t& a_skipped);
    // Equips each spell hand of a_equipment that this game has and the hand does not hold
    // already; other hands are left as they are. False while an equipped spell is not yet in
    // its hand.
    bool EquipHandSpells(RE::Actor& a_actor, const Multiplayer::PlayerEquipment& a_equipment);

    struct ResolvedHand
    {
        RE::TESBoundObject* object{ nullptr };
        // What a staff casts: the receiver's version of its enchantment or a stand-in.
        RE::MagicItem* staffSpell{ nullptr };
        bool twoHanded{ false };
        bool spell{ false };
    };

    struct RemoteState
    {
        std::optional<Multiplayer::PlayerEquipment> latest;
        std::uint64_t resolvedRevision{ 0 };
        bool resolved{ false };
        // [Gameplay] ShowSpellEffects when the hands were resolved.
        bool resolvedNativeSpells{ false };
        std::vector<RE::TESObjectARMO*> armor;
        ResolvedHand rightHand;
        ResolvedHand leftHand;
        RE::TESAmmo* ammo{ nullptr };
        RE::TESShout* shout{ nullptr };
        ResolvedHand beastRightHand;
        ResolvedHand beastLeftHand;
        std::vector<RE::TESObjectARMO*> beastArmor;
        // Every non-playable armor any revision resolved, kept for the peer's lifetime, so a
        // piece the source took off is removed rather than kept as the actor's effect armor.
        std::vector<RE::TESObjectARMO*> sentNonPlayableArmor;

        float checkElapsed{ 0.0F };
        float inventoryCheckElapsed{ 0.0F };
        float handDeferralElapsed{ 0.0F };
        float handsUnsettledElapsed{ 0.0F };
        std::uint32_t attempts{ 0 };
        bool exhausted{ false };
        bool armorMatches{ false };
        bool handsMatch{ false };
        bool handsDeferred{ false };
    };

    void AcceptRemoteEquipment(
        RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, Multiplayer::PlayerEquipment&& a_equipment);

    void OnActorSpawned(RemoteState& a_remote);

    void SyncEquipment(RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, RemoteActor& a_remoteActor, float a_delta);
    // A beast actor only.
    void SyncBeastEquipment(
        RemoteState& a_remote, Multiplayer::PeerSlot a_playerID, RemoteActor& a_remoteActor, float a_delta);

    [[nodiscard]] bool AreHandsSettled(const RemoteState& a_remote);
    // Hands, worn armor, and inventory match the latest equipment, or reconciliation gave up.
    [[nodiscard]] bool IsSettled(const RemoteState& a_remote);

    // The resolved shout of the latest equipment, or its stand-in; null for none or
    // while the latest revision is unresolved.
    [[nodiscard]] RE::TESShout* GetShout(const RemoteState& a_remote);
    // A shout outside an equipment, such as a shared enemy's, or its stand-in; null when
    // a_reference is empty.
    [[nodiscard]] RE::TESShout* ResolveShoutOrStandIn(const Multiplayer::FormReference& a_reference);

    [[nodiscard]] bool IsReadyForWeaponDraw(const RemoteState& a_remote);
}
