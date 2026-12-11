#include "ui/party/PartyPanel.h"
#include "runtime/GameSession.h"
#include "sync/chat/ChatRoster.h"
#include "sync/party/PartySync.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/MenuFrame.h"
#include "ui/Theme.h"
#include "ui/chat/ChatPlayerMenu.h"
#include "ui/hud/GameView.h"
#include "ui/party/PartyManage.h"
#include "ui/party/PartyPosition.h"
#include "ui/widgets/Controls.h"
#include "ui/widgets/RoleBadge.h"
#include "ui/widgets/TextShadow.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace UI
{
    namespace
    {
        constexpr float kBarWidthFonts = 10.0F;
        constexpr float kBarHeightFonts = 0.4F;
        constexpr float kBarRoundingHeights = 0.5F;
        constexpr float kLineGapFonts = 0.2F;
        constexpr float kRowGapFonts = 0.35F;
        constexpr float kGlyphGapFonts = 0.3F;
        constexpr float kRemoveGlyphFonts = 0.5F;
        constexpr ImVec4 kHealthColor{ 0.9F, 0.16F, 0.12F, 0.55F };
        constexpr ImVec4 kBarBackColor{ 0.0F, 0.0F, 0.0F, 0.55F };
        constexpr ImVec4 kOfflineColor{ 0.60F, 0.60F, 0.60F, 1.0F };
        constexpr ImVec4 kOnlineColor{ 1.0F, 1.0F, 1.0F, 1.0F };
        constexpr float kOfflineMarkAlpha = 0.6F;
        // U+E021 to U+E023 of the logo font.
        constexpr const char* kLeaderGlyph = "\xEE\x80\xA1";
        constexpr const char* kOfflineGlyph = "\xEE\x80\xA2";
        constexpr const char* kDownGlyph = "\xEE\x80\xA3";

        constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings
            | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav
            | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBackground;

        // Overlay thread only.
        std::optional<bool> s_frameRequest;
        std::optional<ImRect> s_framedRect;
        ChatPlayerMenu s_memberMenu;
        bool s_memberMenuOpen{ false };
        // Set by a member's row, whose ID scope the popup's ID must not take.
        bool s_memberMenuRequested{ false };
        ImRect s_memberMenuRect;
        // Taken by the chat, which draws before the panel, in the next pass.
        std::optional<Multiplayer::PlayerIdentity> s_whisper;
        bool s_manageRequested{ false };

        // Popups are root windows that come to the front once, when they open, so they go back
        // in front of the panel in their stack order.
        void BringToFront(ImGuiWindow* a_window)
        {
            ImGui::BringWindowToDisplayFront(a_window);
            for (const auto& popup : ImGui::GetCurrentContext()->OpenPopupStack)
            {
                if (popup.Window && (popup.Window->Active || popup.Window->WasActive))
                {
                    ImGui::BringWindowToDisplayFront(popup.Window);
                }
            }
        }

        class PartyPanel final : public Window
        {
        public:
            void Draw(const WindowInput&) override
            {
                const bool changed = PartySync::CopyView(revision, view);
                const auto closeMenu = std::exchange(s_frameRequest, std::nullopt);
                s_framedRect.reset();
                s_whisper.reset();
                s_manageRequested = false;
                const bool shown = !view.members.empty() && GameSession::IsInGame() && IsGameViewShown();
                const bool framed = shown && closeMenu.has_value();
                if (!framed)
                {
                    s_memberMenuOpen = false;
                    s_memberMenuRequested = false;
                    position.Release();
                }
                if (!shown)
                {
                    wasFramed = false;
                    return;
                }
                if (const auto roster = ChatRoster::GetRevision(); changed || roster != rosterRevision)
                {
                    rosterRevision = roster;
                    FindRoleMarks();
                }

                const Theme::Scope theme;
                const auto& style = ImGui::GetStyle();
                const auto frame = MenuFrame::GetMetrics();
                const auto inset = std::floor((frame.inset + frame.corner) * 0.5F);
                const ImVec2 padding{ style.WindowPadding.x + inset, style.WindowPadding.y + inset };
                // The auto-fitted size of the last pass, which this one's contents keep unless they change.
                position.Follow(size);
                ImGui::SetNextWindowPos(position.Get(size), ImGuiCond_Always);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
                const bool visible = ImGui::Begin(
                    "##PartyPanel", nullptr, framed ? kWindowFlags : kWindowFlags | ImGuiWindowFlags_NoInputs);
                ImGui::PopStyleVar();
                auto* const window = ImGui::GetCurrentWindow();
                size = window->Size;
                if (framed)
                {
                    // An auto-resized window fits new contents only the next frame, so the frame
                    // that would not yet hold the buttons is not rendered.
                    if (!wasFramed)
                    {
                        window->Hidden = true;
                    }
                    BringToFront(window);
                }
                else if (wasFramed || ImGui::IsWindowAppearing())
                {
                    ImGui::BringWindowToDisplayBack(window);
                }
                wasFramed = framed;
                if (visible)
                {
                    if (framed)
                    {
                        MenuFrame::Draw(
                            ImGui::GetColorU32(Theme::GetFrameColor()), ImGui::GetColorU32(ImGuiCol_WindowBg));
                        s_framedRect = window->Rect();
                    }
                    const bool labelHovered = DrawMembers(framed && !position.IsHeld(), framed && view.localLeader);
                    if (framed)
                    {
                        DrawMemberMenu(*closeMenu);
                        // The buttons sit as far below the rows as the frame's bottom edge below them.
                        ImGui::SetCursorPosY(
                            ImGui::GetCursorPosY() + (std::max)(0.0F, padding.y - style.ItemSpacing.y));
                        // This pass's rows, not the window's auto-fitted size, which lags a pass behind.
                        s_manageRequested = PartyManage::Draw(
                            view.localLeader, window->DC.CursorMaxPos.x - window->DC.CursorStartPos.x);
                        // After every item, so Dear ImGui knows whether one is under the cursor.
                        // A name takes its click without being an item.
                        if (!labelHovered && !IsPartyMenuOpen())
                        {
                            position.Grab(window->Pos);
                        }
                    }
                }
                ImGui::End();
            }

        private:
            // The roster's role for a connected member, whose role may have changed since it
            // joined, else the one the party state carries.
            void FindRoleMarks()
            {
                roleMarks.clear();
                for (const auto& member : view.members)
                {
                    auto role = member.player.role;
                    if (member.IsOnline())
                    {
                        if (const auto listed = ChatRoster::Find(member.player.playerID);
                            listed && listed->session == member.player.session)
                        {
                            role = listed->role;
                        }
                    }
                    roleMarks.push_back(ChatRoster::FindRoleMark(role));
                }
            }

            // Whether a member's label is under the cursor, with a_interactive.
            bool DrawMembers(bool a_interactive, bool a_removable) const
            {
                const auto fontSize = ImGui::GetFontSize();
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                    ImVec2{ ImGui::GetStyle().ItemSpacing.x, (std::max)(1.0F, std::floor(kLineGapFonts * fontSize)) });
                bool first = true;
                bool labelHovered = false;
                for (std::size_t index = 0; index < view.members.size(); ++index)
                {
                    const auto& member = view.members[index];
                    if (member.local)
                    {
                        continue;
                    }
                    if (!std::exchange(first, false))
                    {
                        ImGui::Dummy(ImVec2{ 0.0F, std::floor(kRowGapFonts * fontSize) });
                    }
                    ImGui::PushID(static_cast<int>(index));
                    labelHovered |= DrawMember(member, index < roleMarks.size() ? roleMarks[index] : ChatRoster::RoleMark{},
                        a_interactive, a_removable);
                    ImGui::PopID();
                }
                ImGui::PopStyleVar();
                return labelHovered;
            }

            static bool DrawMember(const PartySync::Member& a_member, const ChatRoster::RoleMark& a_mark,
                bool a_interactive, bool a_removable)
            {
                const auto fontSize = ImGui::GetFontSize();
                const bool online = a_member.IsOnline();
                const bool down = online && !(a_member.health > 0.0F);
                const auto& nameColor = online ? kOnlineColor : kOfflineColor;
                const ImVec2 size{ std::round(kBarWidthFonts * fontSize),
                    (std::max)(2.0F, std::round(kBarHeightFonts * fontSize)) };
                ImRect stateIcon;
                ImRect label;
                ImRect name;
                float lineEnd = 0.0F;
                TextShadow::Draw([&] {
                    if ((!online || down)
                        && DrawGlyph(online ? kDownGlyph : kOfflineGlyph, ImGui::GetColorU32(kOfflineColor)))
                    {
                        stateIcon = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    }
                    if (a_member.leader)
                    {
                        DrawGlyph(kLeaderGlyph, ImGui::GetColorU32(online ? Theme::GetAccent() : kOfflineColor));
                    }
                    ImGui::BeginGroup();
                    if (a_mark)
                    {
                        RoleBadge::Mark(a_mark, online ? 1.0F : kOfflineMarkAlpha);
                        ImGui::SameLine(0.0F, RoleBadge::GetMarkGap(fontSize));
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text, nameColor);
                    ImGui::PushFont(Fonts::GetHeading(), 0.0F);
                    ImGui::TextUnformatted(a_member.player.name.c_str());
                    ImGui::PopFont();
                    name = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    ImGui::EndGroup();
                    label = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    lineEnd = label.Max.x;
                    ImGui::PopStyleColor();
                });
                const bool labelHovered = a_interactive && HandleLabelInput(a_member, label, name, nameColor);
                if (a_interactive && IsHovered(stateIcon))
                {
                    ImGui::SetTooltip(
                        "%s", Text::GetCString(online ? Text::ID::kPartyMemberDown : Text::ID::kPlayersOffline));
                }

                const auto min = ImGui::GetCursorScreenPos();
                if (a_removable)
                {
                    DrawRemoveButton(a_member, ImVec2{ min.x + size.x, label.Min.y }, lineEnd, label.GetHeight());
                    ImGui::SetCursorScreenPos(min);
                }
                ImGui::Dummy(size);
                auto* drawList = ImGui::GetWindowDrawList();
                const ImVec2 max{ min.x + size.x, min.y + size.y };
                const auto rounding = size.y * kBarRoundingHeights;
                drawList->AddRectFilled(min, max, ImGui::GetColorU32(kBarBackColor), rounding);
                if (online)
                {
                    const auto fill = std::round(size.x * std::clamp(a_member.health, 0.0F, 1.0F));
                    if (fill > 0.0F)
                    {
                        // Clipped rather than sized to the fill, so a partial bar keeps the
                        // track's rounded left end and a straight right edge.
                        drawList->PushClipRect(min, ImVec2{ min.x + fill, max.y }, true);
                        drawList->AddRectFilled(min, max, ImGui::GetColorU32(kHealthColor), rounding);
                        drawList->PopClipRect();
                    }
                }
                return labelHovered;
            }

            // As a sender's name in the chat's lines: a click whispers a connected member, and a
            // right click opens the member's player menu, offline too.
            // Whether the label is hovered.
            static bool HandleLabelInput(
                const PartySync::Member& a_member, const ImRect& a_label, const ImRect& a_name, const ImVec4& a_color)
            {
                if (!IsHovered(a_label))
                {
                    return false;
                }
                if (a_member.IsOnline())
                {
                    ImGui::GetWindowDrawList()->AddRectFilled(
                        ImVec2{ a_name.Min.x, a_name.Max.y - 1.0F }, a_name.Max, ImGui::GetColorU32(a_color));
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    {
                        s_whisper = a_member.player;
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
                {
                    s_memberMenu.Open(a_member.player);
                    s_memberMenuRequested = true;
                }
                return true;
            }

            // The chat's field is active while the player types, which would otherwise keep the
            // row from being hovered.
            static bool IsHovered(const ImRect& a_rect)
            {
                return a_rect.GetArea() > 0.0F && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
                    && ImGui::IsMouseHoveringRect(a_rect.Min, a_rect.Max);
            }

            // A square of the name line's height, at the bar's right end or after a longer line.
            static void DrawRemoveButton(
                const PartySync::Member& a_member, const ImVec2& a_barEnd, float a_lineEnd, float a_size)
            {
                const auto x = (std::max)(a_barEnd.x - a_size, a_lineEnd + ImGui::GetStyle().ItemSpacing.x);
                ImGui::SetCursorScreenPos(ImVec2{ x, a_barEnd.y });
                constexpr Controls::IconStyle kStyle{ .glyphFonts = kRemoveGlyphFonts,
                    .hoveredColor = &Theme::kNegative };
                if (Controls::IconButton("##Remove", Controls::Icon::kClose, a_size, kStyle))
                {
                    PartySync::Kick(a_member.player);
                }
                ImGui::SetItemTooltip("%s", Text::GetCString(Text::ID::kPartyRemoveMember));
            }

            static void DrawMemberMenu(bool a_closeMenu)
            {
                if (std::exchange(s_memberMenuRequested, false))
                {
                    ImGui::OpenPopup("##PartyMemberMenu");
                }
                s_memberMenuOpen = ImGui::BeginPopup("##PartyMemberMenu");
                if (!s_memberMenuOpen)
                {
                    return;
                }
                if (a_closeMenu)
                {
                    ImGui::CloseCurrentPopup();
                }
                if (s_memberMenu.Draw())
                {
                    s_whisper = s_memberMenu.GetPlayer();
                }
                s_memberMenuRect = ImGui::GetCurrentWindow()->Rect();
                ImGui::EndPopup();
            }

            // A logo font glyph as an item before the name, false without the font.
            static bool DrawGlyph(const char* a_glyph, ImU32 a_color)
            {
                auto* const font = Fonts::GetLogo();
                if (!font)
                {
                    return false;
                }
                const auto fontSize = ImGui::GetFontSize();
                const auto width = std::round(font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, a_glyph).x);
                const auto min = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2{ width, ImGui::GetTextLineHeight() });
                ImGui::GetWindowDrawList()->AddText(font, fontSize, min, a_color, a_glyph);
                ImGui::SameLine(0.0F, std::floor(kGlyphGapFonts * fontSize));
                return true;
            }

            PartySync::View view;
            std::uint64_t revision{ 0 };
            std::uint64_t rosterRevision{ 0 };
            // Parallel to view.members.
            std::vector<ChatRoster::RoleMark> roleMarks;
            PartyPosition position;
            ImVec2 size;
            bool wasFramed{ false };
        };
    }

    std::unique_ptr<Window> CreatePartyPanel()
    {
        return std::make_unique<PartyPanel>();
    }

    void FramePartyPanel(bool a_closeMenu)
    {
        s_frameRequest = a_closeMenu;
    }

    std::optional<Multiplayer::PlayerIdentity> TakePartyPanelWhisper()
    {
        return std::exchange(s_whisper, std::nullopt);
    }

    bool TakePartyManageRequest()
    {
        return std::exchange(s_manageRequested, false);
    }

    bool IsPartyMenuOpen()
    {
        return s_memberMenuOpen;
    }

    bool IsPartyPanelHovered()
    {
        return (s_framedRect && ImGui::IsMouseHoveringRect(s_framedRect->Min, s_framedRect->Max, false))
            || (s_memberMenuOpen && ImGui::IsMouseHoveringRect(s_memberMenuRect.Min, s_memberMenuRect.Max, false));
    }
}
