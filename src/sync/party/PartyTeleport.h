#pragma once

#include "protocol/ChatMessage.h"
#include "protocol/PartyState.h"
#include "text/Text.h"

#include <RE/Skyrim.h>

#include <cstdint>

// The local player's teleport to a distant party member.
namespace PartyTeleport
{
    // What keeps the local player from teleporting.
    enum class Block : std::uint8_t
    {
        kNone,
        kDown,
        kCombat,
        kMounted,
        kControls
    };

    // Any thread: tells the player about a_block, which is not kNone.
    [[nodiscard]] Text::ID GetBlockText(Block a_block);

    // Game thread.
    [[nodiscard]] Block FindBlock(const RE::PlayerCharacter& a_player);
    // Asks the server where a_member stands; dropped while an earlier request waits for its answer.
    void Request(const RE::PlayerCharacter& a_player, const Multiplayer::PlayerIdentity& a_member);
    void OnDestination(Multiplayer::PartyDestination&& a_destination);
    // The party or the connection ended, or the player was moved by something else.
    void Forget();
    // Every pass with a player.
    void Sync(RE::PlayerCharacter& a_player, float a_seconds);
}
