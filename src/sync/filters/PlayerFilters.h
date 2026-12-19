#pragma once

#include "network/PlayerFilterStore.h"
#include "protocol/ChatMessage.h"
#include "protocol/Session.h"

#include <cstdint>
#include <vector>

namespace PlayerFilters
{
    using Entry = Network::PlayerFilterStore::Entry;
    using Network::PlayerFilterStore::kDefaultVolume;
    using Network::PlayerFilterStore::kMaximumVolume;

    [[nodiscard]] bool IsFriend(Multiplayer::SessionID a_session);
    [[nodiscard]] bool IsMuted(Multiplayer::SessionID a_session);
    [[nodiscard]] bool IsVanished(Multiplayer::SessionID a_session);
    // In percent, kDefaultVolume unless set.
    [[nodiscard]] std::uint8_t GetVolume(Multiplayer::SessionID a_session);

    void SetFriend(const Multiplayer::PlayerIdentity& a_player, bool a_friend);
    void SetMuted(const Multiplayer::PlayerIdentity& a_player, bool a_muted);
    void SetVanished(const Multiplayer::PlayerIdentity& a_player, bool a_vanished);
    // Applies at once. Without a_save the change waits in memory for SaveVolume or the next saved
    // change, so a slider being dragged does not write the file every frame.
    void SetVolume(const Multiplayer::PlayerIdentity& a_player, std::uint8_t a_volume, bool a_save);
    void SaveVolume();

    // Changes with the friend, mute, and vanish flags; GetVolumeRevision with the volumes.
    [[nodiscard]] std::uint64_t GetRevision();
    [[nodiscard]] std::uint64_t GetVolumeRevision();

    void Copy(std::vector<Entry>& a_entries);

    void CollectArrivedFriends(std::vector<Multiplayer::PlayerIdentity>& a_friends);
}
