#pragma once

#include "network/ServerClient.h"
#include "protocol/ChatMessage.h"
#include "protocol/FormReference.h"
#include "protocol/PartyState.h"
#include "sync/party/PartyTeleport.h"

#include <RE/Skyrim.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace PartySync
{
    // The server's default party.invite_seconds.
    inline constexpr float kInviteSeconds = 30.0F;

    struct Member
    {
        // playerID is 0 while the member is disconnected.
        Multiplayer::PlayerIdentity player;
        // 0..1 of the member's maximum health.
        float health{ 1.0F };
        // Whole points; 0 until the member sends it.
        std::uint32_t maximumHealth{ 0 };
        // 0 until the member sends its appearance.
        std::uint16_t level{ 0 };
        // Empty until the member sends its appearance.
        Multiplayer::FormReference race;
        // Where the member is; empty when the location is not in the local load order, unset when
        // the member is out of the world or disconnected.
        std::optional<std::string> location;
        bool leader{ false };
        bool local{ false };

        [[nodiscard]] bool IsOnline() const noexcept { return player.playerID != 0; }
    };

    struct Invitation
    {
        Multiplayer::PartyInviteID id{ 0 };
        Multiplayer::PlayerIdentity sender;
        std::uint32_t secondsLeft{ 0 };
    };

    struct View
    {
        // In joining order, the leader first; empty outside a party.
        std::vector<Member> members;
        bool localLeader{ false };
        // Another player's invitation waiting for the local player's answer.
        std::optional<Invitation> invitation;
        // The players the local player's invitations wait for.
        std::vector<Multiplayer::PlayerIdentity> invited;
        Multiplayer::FriendlyFire friendlyFire{ Multiplayer::FriendlyFire::kUnavailable };
        bool sharedTime{ false };
        bool sharedWeather{ false };
        bool sharedEnemies{ false };
        // Extra health of the leader's enemies for each other connected member, in percent.
        std::uint8_t enemyHealth{ 0 };
        bool sharedMechanisms{ false };
        // What keeps the local player from teleporting to any member.
        PartyTeleport::Block teleportBlock{ PartyTeleport::Block::kNone };

        [[nodiscard]] bool IsMember(Multiplayer::SessionID a_session) const;
        [[nodiscard]] bool IsInvited(Multiplayer::PeerSlot a_player) const;
        [[nodiscard]] bool IsFull() const;
    };

    // Overlay thread.
    void Invite(const Multiplayer::PlayerIdentity& a_player);
    void AnswerInvitation(bool a_accept);
    void Withdraw(Multiplayer::PeerSlot a_player);
    void Leave();
    void Kick(const Multiplayer::PlayerIdentity& a_player);
    void Teleport(const Multiplayer::PlayerIdentity& a_member);
    // Only the leader's reaches the party; the server ignores a member's.
    void SetFriendlyFire(bool a_on);
    void SetSharedTime(bool a_on);
    void SetSharedWeather(bool a_on);
    void SetSharedEnemies(bool a_on);
    void SetEnemyHealth(std::uint8_t a_percent);
    void SetSharedMechanisms(bool a_on);
    [[nodiscard]] bool CopyView(std::uint64_t& a_revision, View& a_view);
    [[nodiscard]] bool IsInParty();
    // Any thread: whether another player's invitation waits for the local player's answer.
    [[nodiscard]] bool HasInvitation();

    // Game thread.
    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes);
    // The party as the server last sent it; an ID of 0 outside one.
    [[nodiscard]] const Multiplayer::PartyState& GetParty();
    [[nodiscard]] bool IsMember(Multiplayer::PeerSlot a_player);
    // The latest environment the leader sent since the last call.
    [[nodiscard]] std::optional<Multiplayer::PartyEnvironment> TakeLeaderEnvironment();
    // kPostLoadGame: protects a member loaded in bleedout before the engine's first actor update.
    void OnGameLoaded();
    // Runs every pass, without a player too, as in the main menu.
    void Sync(RE::PlayerCharacter* a_player, float a_delta);
}
