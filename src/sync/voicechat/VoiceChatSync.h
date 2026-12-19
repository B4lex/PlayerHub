#pragma once

#include "protocol/PeerSlot.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct PeerState;

namespace VoiceChatSync
{
    struct FilterRevision
    {
        std::uint64_t roster{ 0 };
        std::uint64_t filters{ 0 };
        std::uint64_t volumes{ 0 };

        bool operator==(const FilterRevision&) const = default;
    };

    struct RemoteState
    {
        std::optional<FilterRevision> filterRevision;
        bool silenced{ false };
        // The player's volume setting as a linear factor.
        float volume{ 1.0F };
        bool occluded{ false };
        float occlusionCheckRemaining{ 0.0F };
        bool mouthOpen{ false };
    };

    struct LocalStatus
    {
        // The connection carries voice and voice is enabled.
        bool active{ false };
        bool microphoneOpen{ false };
        bool transmitting{ false };
        bool voiceActivation{ false };
        float inputLevel{ 0.0F };
        // The connection carries voice, but the relay does not answer its datagrams.
        bool relayUnreachable{ false };
    };

    // At plugin load: joins the audio engine and the voice transport.
    void Initialize();

    // Every main-loop frame, also while paused or in the main menu: devices follow the settings and
    // the connection, and the microphone key's state reaches the capture thread.
    void Maintain();

    // Each pass: whether the player may be heard, and the player's lip sync.
    void UpdateLocal(RE::PlayerCharacter* a_player, bool a_inWorld);

    // Each pass, after every peer is synced: where each speaker is heard, occlusion, peers' lip sync.
    // Nobody is heard in an unsynced cell.
    void UpdatePeers(std::unordered_map<Multiplayer::PeerSlot, PeerState>& a_peers, RE::PlayerCharacter& a_player,
        RE::TESObjectCELL& a_cell, bool a_cellUnsynced, float a_delta);

    // Whether a peer's voice plays this pass. Main-loop thread, like the overlay.
    [[nodiscard]] bool IsSpeaking(Multiplayer::PeerSlot a_playerID);

    // Whether the player's lip sync holds its mouth open.
    [[nodiscard]] bool IsLocalMouthOpen();

    [[nodiscard]] LocalStatus GetLocalStatus();

    void CopyDeviceNames(bool a_capture, std::vector<std::string>& a_names);
    void RefreshDevices();
}
