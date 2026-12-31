#pragma once

#include "protocol/PeerSlot.h"
#include "sync/chat/ChatRoster.h"
#include "text/Text.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

struct PeerState;

namespace NameplateSync
{
    struct LabelRevision
    {
        std::uint64_t roster{ 0 };
        // A label without a name is localized.
        Text::Language language{ Text::Language::kEnglish };

        bool operator==(const LabelRevision&) const = default;
    };

    struct RemoteState
    {
        // Held so the root's address cannot be reused by another actor's 3D while it is compared.
        RE::NiPointer<RE::NiAVObject> root;
        RE::NiPointer<RE::NiAVObject> head;
        std::string label;
        ChatRoster::RoleMark role;
        std::optional<LabelRevision> labelRevision;
        bool inSight{ false };
        float sightCheckRemaining{ 0.0F };
        // Counts down since the actor was last in sight; a party member's plate has the marker at 0.
        float markerDelayRemaining{ 0.0F };
        float alpha{ 0.0F };
        float markerAlpha{ 0.0F };
    };

    struct Plate
    {
        // Both are owned by the peer's RemoteState and stay valid until the next pass.
        const RE::NiAVObject* head{ nullptr };
        std::string_view label;
        ChatRoster::RoleMark role;
        bool isPartyMember{ false };
        float alpha{ 0.0F };
        // The share of the plate's alpha that the distance under a party member's name has.
        float markerAlpha{ 0.0F };
        // Above 1 beyond the range, where only party members have a plate.
        float distanceFraction{ 0.0F };
        std::uint32_t distanceMeters{ 0 };
        bool isSpeaking{ false };
    };

    void Clear();

    void Update(std::unordered_map<Multiplayer::PeerSlot, PeerState>& a_peers, RE::PlayerCharacter& a_player,
        float a_delta);

    [[nodiscard]] std::span<const Plate> GetPlates();
}
