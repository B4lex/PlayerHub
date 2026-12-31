#pragma once

#include "protocol/ChatMessage.h"
#include "sync/party/PartySync.h"

#include <cstdint>
#include <optional>
#include <string>

namespace UI
{
    class ChatPlayerMenu
    {
    public:
        void Open(const Multiplayer::PlayerIdentity& a_player);

        [[nodiscard]] const Multiplayer::PlayerIdentity& GetPlayer() const { return player; }

        [[nodiscard]] bool Draw();

    private:
        void DrawHeading();
        void DrawTradeItems() const;
        void DrawPartyItems();
        void DrawFilterItems() const;
        void DrawManageItems() const;

        Multiplayer::PlayerIdentity player;
        PartySync::View party;
        std::uint64_t partyRevision{ 0 };
        std::optional<Multiplayer::Role> role;
        std::string level;
        std::string location;
        float waited{ 0.0F };
        bool pending{ false };
        bool inTradeRange{ false };
    };
}
