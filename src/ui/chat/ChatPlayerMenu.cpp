#include "ui/chat/ChatPlayerMenu.h"
#include "sync/chat/ChatRoster.h"
#include "sync/chat/PlayerDetails.h"
#include "sync/filters/PlayerFilters.h"
#include "sync/party/PartySync.h"
#include "sync/trade/TradeSync.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"
#include "ui/chat/ChatStyle.h"
#include "ui/widgets/Controls.h"
#include "ui/widgets/LocationLabel.h"
#include "ui/widgets/RoleBadge.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <utility>

namespace UI
{
    namespace
    {
        using Text::ID;

        constexpr float kDetailsWaitSeconds = 2.0F;
        constexpr float kMaximumFrameSeconds = 0.1F;
        constexpr float kSecondaryTextScale = 0.85F;
        constexpr int kVolumeStep = 5;
        constexpr float kVolumeSliderFonts = 10.0F;
        // U+E030 of the logo font.
        constexpr const char* kSubmenuGlyph = "\xEE\x80\xB0";
        // Where Dear ImGui centers a submenu's triangle, back from the menu's right edge.
        constexpr float kSubmenuMarkInsetFonts = 0.4F;
        // The chevron's em against the digits' height.
        constexpr float kSubmenuMarkScale = 0.9F;

        std::string FormatLevel(const PlayerDetails::Details& a_details)
        {
            return a_details.level != 0 ? Text::Format(ID::kPlayerMenuLevel, a_details.level) : std::string{};
        }

        std::string FormatLocation(const PlayerDetails::Details& a_details)
        {
            if (!a_details.answered)
            {
                return {};
            }
            return LocationLabel::GetText(a_details.location);
        }

        // A submenu item with the logo font's chevron in place of Dear ImGui's triangle.
        bool BeginSubmenu(const char* a_label)
        {
            auto* const iconFont = Fonts::GetLogo();
            if (!iconFont)
            {
                return ImGui::BeginMenu(a_label);
            }
            auto* const drawList = ImGui::GetWindowDrawList();
            const auto min = ImGui::GetCursorScreenPos();
            const auto right = min.x + ImGui::GetContentRegionAvail().x;
            const auto color = ImGui::GetColorU32(ImGuiCol_Text);
            const auto digit = ChatStyle::FindDigitRows();
            const auto inset = kSubmenuMarkInsetFonts * ImGui::GetFontSize();
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
            const bool open = ImGui::BeginMenu(a_label);
            ImGui::PopStyleColor();
            drawList->AddText(min, color, a_label);
            const auto markSize = std::round(digit.height * kSubmenuMarkScale);
            const auto width = iconFont->CalcTextSizeA(markSize, FLT_MAX, 0.0F, kSubmenuGlyph).x;
            const ImVec2 markPos{ std::round(right - inset - width * 0.5F),
                std::round(min.y + (ImGui::GetFontSize() - markSize) * 0.5F) };
            drawList->AddText(iconFont, markSize, markPos, color, kSubmenuGlyph);
            return open;
        }
    }

    void ChatPlayerMenu::Open(const Multiplayer::PlayerIdentity& a_player)
    {
        PlayerFilters::SaveVolume();
        player = a_player;
        const auto listed = ChatRoster::Find(player.playerID);
        role = ChatRoster::FindRole(listed && listed->session == player.session ? listed->role : player.role);
        const auto known = PlayerDetails::FindKnown(player.session);
        level = known ? FormatLevel(*known) : std::string{};
        location = known ? FormatLocation(*known) : std::string{};
        inTradeRange = false;
        waited = 0.0F;
        pending = player.playerID != 0;
        if (pending)
        {
            PlayerDetails::Request(player.playerID, player.session);
        }
    }

    bool ChatPlayerMenu::Draw()
    {
        DrawHeading();
        // The style stack carries into the manage submenu's window, so its items round too.
        ImGui::PushStyleVar(ImGuiStyleVar_MenuItemRounding, ImGui::GetStyle().FrameRounding);
        // An offline player has no slot to whisper.
        const bool whisper = ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuWhisper), nullptr, false, player.playerID != 0);
        DrawTradeItems();
        DrawPartyItems();
        DrawFilterItems();
        ImGui::PopStyleVar();
        return whisper;
    }

    void ChatPlayerMenu::DrawHeading()
    {
        if (pending)
        {
            if (const auto found = PlayerDetails::Find(player.playerID))
            {
                // The empty answer given without a connection keeps the known details.
                if (found->answered)
                {
                    level = FormatLevel(*found);
                    location = FormatLocation(*found);
                }
                inTradeRange = found->inTradeRange;
                pending = false;
            }
            else
            {
                waited += (std::min)(ImGui::GetIO().DeltaTime, kMaximumFrameSeconds);
                pending = waited < kDetailsWaitSeconds;
            }
        }
        ImGui::PushFont(Fonts::GetHeading(), 0.0F);
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::GetAccent());
        ImGui::TextUnformatted(player.name.c_str());
        const auto nameTop = ImGui::GetItemRectMin().y;
        const auto nameAscent = ImGui::GetFontBaked()->Ascent;
        ImGui::PopStyleColor();
        ImGui::PopFont();
        if (!level.empty())
        {
            ImGui::SameLine();
            ImGui::PushFont(nullptr, Fonts::GetBaseSize() * kSecondaryTextScale);
            const auto min = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImGui::CalcTextSize(level.c_str()));
            // On the name's baseline, since the name's face and size differ.
            ImGui::GetWindowDrawList()->AddText(
                ImVec2{ min.x, nameTop + std::round(nameAscent - ImGui::GetFontBaked()->Ascent) },
                ImGui::GetColorU32(ImGuiCol_TextDisabled), level.c_str());
            ImGui::PopFont();
        }
        ImGui::PushFont(nullptr, Fonts::GetBaseSize() * kSecondaryTextScale);
        if (role)
        {
            RoleBadge::Name(*role);
        }
        if (!location.empty())
        {
            LocationLabel::Draw(location.c_str(), ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        else if (pending && level.empty())
        {
            // Holds the line's height until the details arrive, so the menu does not grow under the cursor.
            ImGui::Dummy(ImVec2{ 0.0F, ImGui::GetTextLineHeight() });
        }
        ImGui::PopFont();
        Controls::Rule();
    }

    void ChatPlayerMenu::DrawTradeItems() const
    {
        if (player.playerID == 0 || player.session == 0 || player.session == ChatRoster::GetLocalSession())
        {
            return;
        }
        if (TradeSync::GetInvitingPlayer() == player.playerID)
        {
            if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuAcceptTrade)))
            {
                TradeSync::AnswerInvitation(true);
            }
            if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuDeclineTrade)))
            {
                TradeSync::AnswerInvitation(false);
            }
            return;
        }
        const bool idle = TradeSync::GetPhase() == TradeSession::Phase::kIdle;
        if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuTrade), nullptr, false, idle && inTradeRange))
        {
            TradeSync::RequestTrade(player);
        }
        const auto tooltip = !idle ? ID::kPlayerMenuTradeBusy
            : inTradeRange         ? ID::kPlayerMenuTradeHint
            : pending              ? ID::kPlayerMenuTradeChecking
                                   : ID::kPlayerMenuTradeTooFar;
        ImGui::SetItemTooltip("%s", Text::GetCString(tooltip));
    }

    void ChatPlayerMenu::DrawPartyItems()
    {
        if (player.session == 0 || player.session == ChatRoster::GetLocalSession())
        {
            return;
        }
        static_cast<void>(PartySync::CopyView(partyRevision, party));
        if (party.invitation && player.playerID != 0 && party.invitation->sender.playerID == player.playerID)
        {
            if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuAcceptParty)))
            {
                PartySync::AnswerInvitation(true);
            }
            if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuDeclineParty)))
            {
                PartySync::AnswerInvitation(false);
            }
            return;
        }
        if (party.IsMember(player.session))
        {
            return;
        }
        if (party.IsInvited(player.playerID))
        {
            if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuWithdrawParty)))
            {
                PartySync::Withdraw(player.playerID);
            }
            return;
        }
        const bool full = party.IsFull();
        if (ImGui::MenuItem(Text::GetCString(ID::kPlayerMenuInviteParty), nullptr, false, player.playerID != 0 && !full))
        {
            PartySync::Invite(player);
        }
        ImGui::SetItemTooltip("%s", Text::GetCString(full ? ID::kPlayerMenuInvitePartyFull : ID::kPlayerMenuInvitePartyHint));
    }

    void ChatPlayerMenu::DrawFilterItems() const
    {
        if (player.session == 0 || player.session == ChatRoster::GetLocalSession())
        {
            return;
        }
        const bool friended = PlayerFilters::IsFriend(player.session);
        if (ImGui::MenuItem(Text::GetCString(friended ? ID::kPlayerMenuRemoveFriend : ID::kPlayerMenuAddFriend)))
        {
            PlayerFilters::SetFriend(player, !friended);
        }
        ImGui::SetItemTooltip(
            "%s", Text::GetCString(friended ? ID::kPlayerMenuRemoveFriendHint : ID::kPlayerMenuAddFriendHint));
        Controls::Rule();
        if (BeginSubmenu(Text::GetCString(ID::kPlayerMenuManage)))
        {
            DrawManageItems();
            ImGui::EndMenu();
        }
    }

    void ChatPlayerMenu::DrawManageItems() const
    {
        ImGui::TextUnformatted(Text::GetCString(ID::kPlayerMenuVoiceVolume));
        int volume = PlayerFilters::GetVolume(player.session);
        ImGui::SetNextItemWidth(std::round(kVolumeSliderFonts * ImGui::GetFontSize()));
        if (ImGui::SliderInt("##VoiceVolume", &volume, 0, PlayerFilters::kMaximumVolume, "%d%%",
                ImGuiSliderFlags_AlwaysClamp))
        {
            volume = std::clamp((volume + kVolumeStep / 2) / kVolumeStep * kVolumeStep, 0,
                static_cast<int>(PlayerFilters::kMaximumVolume));
            // Heard at once while dragging; saved once on release.
            PlayerFilters::SetVolume(player, static_cast<std::uint8_t>(volume), false);
        }
        if (ImGui::IsItemDeactivated())
        {
            PlayerFilters::SaveVolume();
        }
        ImGui::SetItemTooltip("%s", Text::GetCString(ID::kPlayerMenuVoiceVolumeHint));
        Controls::Rule();
        const bool muted = PlayerFilters::IsMuted(player.session);
        if (ImGui::MenuItem(Text::GetCString(muted ? ID::kPlayersUnmute : ID::kPlayerMenuMute)))
        {
            PlayerFilters::SetMuted(player, !muted);
        }
        ImGui::SetItemTooltip("%s", Text::GetCString(muted ? ID::kPlayerMenuUnmuteHint : ID::kPlayerMenuMuteHint));
        const bool vanished = PlayerFilters::IsVanished(player.session);
        if (ImGui::MenuItem(Text::GetCString(vanished ? ID::kPlayersUnvanish : ID::kPlayerMenuVanish)))
        {
            PlayerFilters::SetVanished(player, !vanished);
        }
        ImGui::SetItemTooltip(
            "%s", Text::GetCString(vanished ? ID::kPlayerMenuUnvanishHint : ID::kPlayerMenuVanishHint));
    }
}
