#pragma once

#include "protocol/ChatMessage.h"
#include "sync/chat/ChatRoster.h"
#include "sync/chat/ChatSync.h"
#include "ui/Window.h"
#include "ui/chat/ChatPlayerMenu.h"

#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace UI
{
    class ChatHistory
    {
    public:
        void Collect(double a_now, bool a_open);

        void SetShown(Multiplayer::ChatChannel a_channel, bool a_shown);
        void ScrollToLatest() { scrollToLatest = true; }

        [[nodiscard]] static float GetLinePitch();

        void DrawFilters();

        std::optional<Multiplayer::PlayerIdentity> DrawLines(
            const WindowInput& a_input, ImVec2 a_size, bool a_closeMenu, bool a_wheelElsewhere, bool a_pageKeys);
        [[nodiscard]] bool IsMenuOpen() const { return menuOpen; }

        float FindRecent(double a_now);
        void DrawRecent(double a_now) const;

    private:
        struct Line
        {
            Multiplayer::ChatChannel channel{ Multiplayer::ChatChannel::kGlobal };
            std::string label;
            // Where in the label the role's mark goes: before the player's name.
            std::size_t markOffset{ 0 };
            std::string text;
            std::vector<ChatRoster::Mention> mentions;
            Multiplayer::PlayerIdentity player;
            // Of the label's player when the line arrived.
            Multiplayer::RoleID role{ 0 };
            ChatRoster::RoleMark roleMark;
            Multiplayer::SessionID sender{ 0 };
            bool muted{ false };
            double receivedAt{ 0.0 };
        };

        static constexpr std::size_t kMaximumRecentLines = 6;

        [[nodiscard]] bool Shows(Multiplayer::ChatChannel a_channel) const;
        [[nodiscard]] bool Shows(const Line& a_line) const;
        void Evict(Multiplayer::ChatChannel a_channel);

        std::deque<Line> lines;
        std::array<std::size_t, Multiplayer::kChatChannelCount> counts{};
        std::vector<ChatSync::ChatLine> incoming;

        std::array<bool, Multiplayer::kChatChannelCount> shown{ true, true, true, true };
        std::array<bool, Multiplayer::kChatChannelCount> unread{};

        std::uint64_t filtersRevision{ 0 };
        std::uint64_t rosterRevision{ 0 };

        bool scrollToLatest{ false };
        bool arrived{ false };
        ImVec2 shownSize;
        float shownWidth{ 0.0F };
        bool following{ true };
        // Dear ImGui would also count how far from their place the lines were drawn.
        float rewrappedHeight{ -1.0F };

        ChatPlayerMenu playerMenu;
        bool menuOpen{ false };

        std::array<const Line*, kMaximumRecentLines> recent{};
        std::size_t recentCount{ 0 };
    };
}
