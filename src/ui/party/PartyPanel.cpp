#include "ui/party/PartyPanel.h"
#include "runtime/FrameTime.h"
#include "runtime/GameSession.h"
#include "sync/chat/ChatRoster.h"
#include "sync/party/PartySync.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/MenuFrame.h"
#include "ui/Theme.h"
#include "ui/chat/ChatPlayerMenu.h"
#include "ui/hud/GameView.h"
#include "ui/party/HealthBar.h"
#include "ui/party/PartyButtons.h"
#include "ui/party/PartyPosition.h"
#include "ui/party/PartyShadow.h"
#include "ui/party/PortalButton.h"
#include "ui/party/RacePortrait.h"
#include "ui/widgets/Controls.h"
#include "ui/widgets/LocationLabel.h"
#include "ui/widgets/RoleBadge.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace UI
{
    namespace
    {
        constexpr float kBarWidthFonts = 13.0F;
        // With the bar's frame.
        constexpr float kBarHeightFonts = 0.7F;
        constexpr float kLevelTextFonts = 0.85F;
        constexpr float kLocationTextFonts = 0.85F;
        // The portal button's radius; the location's pin is centered where the button stands.
        constexpr float kPortalRadiusFonts = 0.5F;
        // From the button to the location's name, which does not move when the button takes the pin's place.
        constexpr float kPortalGapFonts = 0.25F;
        constexpr float kLevelArrowFonts = 0.8F;
        constexpr float kLevelArrowGapFonts = 0.18F;
        // Between the name line and the bar or location under it; the portrait grows with it.
        constexpr float kLineGapFonts = 0.4F;
        constexpr float kItemGapFonts = 0.2F;
        constexpr float kRowGapFonts = 0.35F;
        constexpr float kGlyphGapFonts = 0.3F;
        constexpr float kRemoveGlyphFonts = 0.5F;
        // How far the race portrait reaches above the name line and below the bar, which it
        // spans; and its gap to the name line and the bar.
        constexpr float kPortraitOverhangFonts = 0.4F;
        constexpr float kPortraitGapFonts = 0.0F;
        // The shadow behind the rows fades out at this share of the bar's length.
        constexpr float kShadowBarShare = 1.1F;
        // After a drop, the lost health stays shown this long, then drains.
        constexpr float kTrailHoldSeconds = 0.6F;
        // Shares per second per share left to drain, but at least kTrailDrainMinimum.
        constexpr float kTrailDrainRate = 1.05F;
        constexpr float kTrailDrainMinimum = 0.0875F;
        // A rise fills most of the bar's gap within a fifth of a second: shares per second per share
        // left to fill, but at least kRiseMinimum.
        constexpr float kRiseRate = 12.0F;
        constexpr float kRiseMinimum = 0.15F;
        // How often the panel copies the players nearby: the other members show their location, and no
        // one teleports to these.
        constexpr float kNearbySeconds = 0.5F;
        constexpr ImVec4 kNameColor{ 1.0F, 1.0F, 1.0F, 1.0F };
        constexpr ImVec4 kLocationColor{ 1.0F, 1.0F, 1.0F, 0.8F };
        // U+E021 of the logo font.
        constexpr const char* kLeaderGlyph = "\xEE\x80\xA1";
        // U+E02F of the logo font.
        constexpr const char* kArrowGlyph = "\xEE\x80\xAF";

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
        bool s_preferencesRequested{ false };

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

        // 0..1, so that members' bars do not show the same grain.
        float FindSeed(Multiplayer::SessionID a_session)
        {
            constexpr std::uint64_t kSteps = 997;
            return static_cast<float>(a_session % kSteps) / static_cast<float>(kSteps);
        }

        struct ShownHealth
        {
            Multiplayer::SessionID session{ 0 };
            float health{ 1.0F };
            // Empty while disconnected.
            HealthBar::Health bar;
            float holdSeconds{ 0.0F };
            bool online{ false };
            // False while the health is the server's stand-in for one the member has not sent yet.
            bool known{ false };
        };

        class PartyPanel final : public Window
        {
        public:
            void Draw(const WindowInput&) override
            {
                const bool changed = PartySync::CopyView(revision, view);
                const auto closeMenu = std::exchange(s_frameRequest, std::nullopt);
                s_framedRect.reset();
                s_whisper.reset();
                s_preferencesRequested = false;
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
                    nearbySeconds = 0.0F;
                    wasFramed = false;
                    return;
                }
                const auto delta = FrameTime::Clamp(ImGui::GetIO().DeltaTime);
                UpdateShownHealth(delta);
                FindNearby(delta);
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
                // Two windows, so that one fades out as the other fades in.
                const bool visible = framed
                    ? ImGui::Begin("##PartyPanelFramed", nullptr, kWindowFlags)
                    : ImGui::Begin("##PartyPanel", nullptr, kWindowFlags | ImGuiWindowFlags_NoInputs);
                ImGui::PopStyleVar();
                auto* const window = ImGui::GetCurrentWindow();
                // An appearing window still has the size of when it was last shown.
                if (!ImGui::IsWindowAppearing())
                {
                    size = window->Size;
                }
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
                else if (ImGui::IsWindowAppearing())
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
                    // The frame's background takes the shadow's place behind the rows.
                    const bool labelHovered = DrawMembers(framed);
                    if (framed)
                    {
                        DrawMemberMenu(*closeMenu);
                        // The buttons sit as far below the rows as the frame's bottom edge below them.
                        ImGui::SetCursorPosY(
                            ImGui::GetCursorPosY() + (std::max)(0.0F, padding.y - style.ItemSpacing.y));
                        // This pass's rows, not the window's auto-fitted size, which lags a pass behind.
                        s_preferencesRequested = PartyButtons::Draw(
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

            void FindNearby(float a_delta)
            {
                nearbySeconds -= a_delta;
                if (nearbySeconds <= 0.0F)
                {
                    nearbySeconds = kNearbySeconds;
                    nearby.clear();
                    ChatRoster::CopyNearbyPlayers(nearby);
                }
            }

            // Whether a member's label is under the cursor, framed.
            bool DrawMembers(bool a_framed)
            {
                const auto fontSize = ImGui::GetFontSize();
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                    ImVec2{ ImGui::GetStyle().ItemSpacing.x, (std::max)(1.0F, std::floor(kItemGapFonts * fontSize)) });
                bool first = true;
                bool labelHovered = false;
                // The shadow lies under every row and takes their places, so the rows draw over it
                // in the upper channel first.
                auto* const drawList = ImGui::GetWindowDrawList();
                splitter.Split(drawList, 2);
                splitter.SetCurrentChannel(drawList, 1);
                portraitCenters.clear();
                float portraitRadius = 0.0F;
                float shadowRight = 0.0F;
                for (std::size_t index = 0; index < view.members.size(); ++index)
                {
                    const auto& member = view.members[index];
                    if (member.local)
                    {
                        continue;
                    }
                    if (!first)
                    {
                        ImGui::Dummy(ImVec2{ 0.0F, std::floor(kRowGapFonts * fontSize) });
                    }
                    ImGui::PushID(static_cast<int>(index));
                    const bool distant
                        = member.IsOnline() && !std::ranges::contains(nearby, member.player.playerID);
                    const RowControls controls{ .interactive = a_framed && !position.IsHeld(),
                        .removable = a_framed && view.localLeader,
                        .teleportable = a_framed && distant,
                        .teleportBlock = view.teleportBlock };
                    const auto row = DrawMember(member,
                        index < roleMarks.size() ? roleMarks[index] : ChatRoster::RoleMark{},
                        shownHealth[index].bar, distant, controls);
                    labelHovered |= row.labelHovered;
                    portraitCenters.push_back(row.portraitCenter);
                    portraitRadius = row.portraitRadius;
                    shadowRight = row.shadowRight;
                    ImGui::PopID();
                    first = false;
                }
                ImGui::PopStyleVar();
                splitter.SetCurrentChannel(drawList, 0);
                if (!a_framed)
                {
                    PartyShadow::Draw(portraitCenters, portraitRadius, shadowRight);
                }
                splitter.Merge(drawList);
                return labelHovered;
            }

            struct RowControls
            {
                // The label takes clicks and the portrait explains its state.
                bool interactive{ false };
                bool removable{ false };
                bool teleportable{ false };
                PartyTeleport::Block teleportBlock{ PartyTeleport::Block::kNone };
            };

            struct DrawnRow
            {
                // Whether the member's label is under the cursor, with RowControls::interactive.
                bool labelHovered{ false };
                ImVec2 portraitCenter;
                float portraitRadius{ 0.0F };
                // Where the shadow behind the row fades out.
                float shadowRight{ 0.0F };
            };

            // A distant member's location stands where the health bar of the others does.
            static DrawnRow DrawMember(const PartySync::Member& a_member, const ChatRoster::RoleMark& a_mark,
                const HealthBar::Health& a_health, bool a_distant, const RowControls& a_controls)
            {
                const auto fontSize = ImGui::GetFontSize();
                const bool online = a_member.IsOnline();
                const bool down = online && !(a_member.health > 0.0F);
                const ImVec2 size{ std::round(kBarWidthFonts * fontSize),
                    (std::max)(2.0F, std::round(kBarHeightFonts * fontSize)) };
                // The portrait spans the name line and the bar under it, which both start after it.
                const auto origin = ImGui::GetCursorScreenPos();
                const auto overhang = std::round(kPortraitOverhangFonts * fontSize);
                const auto lineTop = origin.y + overhang;
                const auto barTop = lineTop + ImGui::GetTextLineHeight() + std::round(kLineGapFonts * fontSize);
                const auto radius = (barTop + size.y + overhang - origin.y) * 0.5F;
                const ImVec2 center{ origin.x + radius, origin.y + radius };
                const ImVec2 barMin{ std::round(origin.x + 2.0F * radius + kPortraitGapFonts * fontSize), barTop };
                ImGui::SetCursorScreenPos(ImVec2{ barMin.x, lineTop });
                // Offline or down, the portrait holds the state's mark and its tooltip.
                const ImRect stateIcon = online && !down
                    ? ImRect{}
                    : ImRect{ center.x - radius, center.y - radius, center.x + radius, center.y + radius };
                if (a_member.leader)
                {
                    DrawGlyph(kLeaderGlyph, ImGui::GetColorU32(Theme::GetAccent()));
                }
                ImGui::BeginGroup();
                if (a_mark)
                {
                    RoleBadge::Mark(a_mark);
                    ImGui::SameLine(0.0F, RoleBadge::GetMarkGap(fontSize));
                }
                ImGui::PushStyleColor(ImGuiCol_Text, kNameColor);
                ImGui::PushFont(Fonts::GetHeading(), 0.0F);
                ImGui::TextUnformatted(a_member.player.name.c_str());
                const auto nameAscent = ImGui::GetFontBaked()->Ascent;
                ImGui::PopFont();
                const ImRect name{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                ImGui::EndGroup();
                const ImRect label{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                auto lineEnd = label.Max.x;
                ImGui::PopStyleColor();
                if (a_member.level != 0)
                {
                    lineEnd = DrawLevel(a_member.level, barMin.x + size.x,
                        lineEnd + ImGui::GetStyle().ItemSpacing.x, name.Min.y, nameAscent);
                }
                const bool labelHovered = a_controls.interactive && HandleLabelInput(a_member, label, name);

                auto rowEnd = (std::max)(barMin.x + size.x, lineEnd);
                if (a_controls.removable)
                {
                    rowEnd = (std::max)(rowEnd, DrawRemoveButton(a_member, barMin, size, label.GetHeight()));
                }
                if (a_distant)
                {
                    DrawLocation(a_member, barMin, size, a_controls);
                }
                else
                {
                    HealthBar::Draw(barMin, size, a_health, FindSeed(a_member.player.session));
                }
                using enum RacePortrait::State;
                RacePortrait::Draw(center, radius, a_member.race, !online ? kOffline : down ? kDown : kOnline);
                if (a_controls.interactive && IsHovered(stateIcon))
                {
                    ImGui::SetTooltip(
                        "%s", Text::GetCString(online ? Text::ID::kPartyMemberDown : Text::ID::kPlayersOffline));
                }
                ImGui::SetCursorScreenPos(origin);
                ImGui::Dummy(ImVec2{ rowEnd - origin.x, 2.0F * radius });
                return DrawnRow{ .labelHovered = labelHovered,
                    .portraitCenter = center,
                    .portraitRadius = radius,
                    .shadowRight = barMin.x + size.x * kShadowBarShare };
            }

            // One line centered on the bar's place, no longer than the bar: the pin, or the portal
            // button for a member to teleport to, on the baseline of the name, which shows in full
            // under the cursor when cut.
            static void DrawLocation(const PartySync::Member& a_member, const ImVec2& a_barMin,
                const ImVec2& a_barSize, const RowControls& a_controls)
            {
                const auto* const text = LocationLabel::GetText(a_member.location);
                const auto fontSize = ImGui::GetFontSize();
                const auto radius = std::round(kPortalRadiusFonts * fontSize);
                const auto nameOffset = 2.0F * radius + std::round(kPortalGapFonts * fontSize);
                const auto iconCenter = a_barMin.x + radius;
                const auto barMiddle = std::round(a_barMin.y + a_barSize.y * 0.5F);
                ImGui::PushFont(nullptr, Fonts::GetBaseSize() * kLocationTextFonts);
                const auto lineTop = std::round(barMiddle - LocationLabel::GetMiddle());
                const auto baseline = lineTop + LocationLabel::GetBaseline();
                if (!a_controls.teleportable)
                {
                    LocationLabel::DrawPin(
                        ImVec2{ std::round(iconCenter - LocationLabel::GetPinWidth() * 0.5F), lineTop });
                }
                ImGui::SetCursorScreenPos(ImVec2{ a_barMin.x + nameOffset, lineTop });
                const bool cut = LocationLabel::DrawName(text, kLocationColor, a_barSize.x - nameOffset);
                const ImRect name{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                ImGui::PopFont();
                if (cut && a_controls.interactive && IsHovered(name))
                {
                    ImGui::SetTooltip("%s", text);
                }
                // After PopFont, so its tooltip keeps the panel's text size.
                if (a_controls.teleportable
                    && PortalButton::Draw(iconCenter, baseline, radius, a_controls.teleportBlock))
                {
                    PartySync::Teleport(a_member.player);
                }
            }

            // The arrow and the number end at a_right unless that would start them before a_left;
            // the number on the name's baseline, since the name's face and size differ, and the arrow
            // centered on its digits. Without the logo font, the number alone. Returns their end.
            static float DrawLevel(
                std::uint16_t a_level, float a_right, float a_left, float a_nameTop, float a_nameAscent)
            {
                std::array<char, 8> text{};
                std::to_chars(text.data(), text.data() + text.size() - 1, a_level);
                const auto fontSize = ImGui::GetFontSize();
                auto* const arrowFont = Fonts::GetLogo();
                const auto arrowSize = std::round(kLevelArrowFonts * fontSize);
                const auto arrowWidth =
                    arrowFont ? std::round(arrowFont->CalcTextSizeA(arrowSize, FLT_MAX, 0.0F, kArrowGlyph).x) : 0.0F;
                const auto arrowGap = arrowFont ? std::round(kLevelArrowGapFonts * fontSize) : 0.0F;
                ImGui::PushFont(nullptr, Fonts::GetBaseSize() * kLevelTextFonts);
                const auto textSize = ImGui::CalcTextSize(text.data());
                const auto width = arrowWidth + arrowGap + std::round(textSize.x);
                const auto x = std::round((std::max)(a_right - width, a_left));
                const auto textTop = a_nameTop + std::round(a_nameAscent - ImGui::GetFontBaked()->Ascent);
                const auto* const digit = ImGui::GetFontBaked()->FindGlyphNoFallback('0');
                const auto digitsMiddle =
                    textTop + (digit ? (digit->Y0 + digit->Y1) * 0.5F : ImGui::GetFontSize() * 0.5F);
                ImGui::SetCursorScreenPos(ImVec2{ x, a_nameTop });
                ImGui::Dummy(ImVec2{ width, textSize.y });
                auto* const drawList = ImGui::GetWindowDrawList();
                if (arrowFont)
                {
                    // The logo font's em spans the arrow's height from the top of the line.
                    drawList->AddText(arrowFont, arrowSize, ImVec2{ x, std::round(digitsMiddle - arrowSize * 0.5F) },
                        ImGui::GetColorU32(Theme::GetAccent()), kArrowGlyph);
                }
                drawList->AddText(ImVec2{ x + arrowWidth + arrowGap, textTop }, ImGui::GetColorU32(kNameColor),
                    text.data());
                ImGui::PopFont();
                return x + width;
            }

            // Follows each member's health: a rise fills the bar over a moment; a drop shows at once
            // and holds the lost part for kTrailHoldSeconds, then drains it.
            void UpdateShownHealth(float a_delta)
            {
                nextShownHealth.clear();
                for (const auto& member : view.members)
                {
                    ShownHealth shown{ .session = member.player.session,
                        .health = member.health,
                        .online = member.IsOnline(),
                        .known = member.maximumHealth != 0 };
                    if (shown.online)
                    {
                        shown.bar = HealthBar::Health{ .share = member.health, .trail = member.health };
                    }
                    const auto last = std::ranges::find(shownHealth, shown.session, &ShownHealth::session);
                    if (shown.online && last != shownHealth.end() && last->online && last->known)
                    {
                        auto& bar = shown.bar;
                        if (const auto left = shown.health - last->bar.share; left > 0.0F)
                        {
                            bar.share = (std::min)(shown.health,
                                last->bar.share + (std::max)(kRiseMinimum, left * kRiseRate) * a_delta);
                        }
                        bar.trail = last->bar.trail;
                        if (shown.health < last->health)
                        {
                            shown.holdSeconds = kTrailHoldSeconds;
                        }
                        else if (last->holdSeconds > 0.0F)
                        {
                            shown.holdSeconds = (std::max)(0.0F, last->holdSeconds - a_delta);
                        }
                        else
                        {
                            const auto left = bar.trail - bar.share;
                            bar.trail -= (std::max)(kTrailDrainMinimum, left * kTrailDrainRate) * a_delta;
                        }
                        if (!(bar.trail > bar.share))
                        {
                            bar.trail = bar.share;
                            shown.holdSeconds = 0.0F;
                        }
                    }
                    nextShownHealth.push_back(shown);
                }
                std::swap(shownHealth, nextShownHealth);
            }

            // As a sender's name in the chat's lines: a click whispers a connected member, and a
            // right click opens the member's player menu, offline too.
            // Whether the label is hovered.
            static bool HandleLabelInput(
                const PartySync::Member& a_member, const ImRect& a_label, const ImRect& a_name)
            {
                if (!IsHovered(a_label))
                {
                    return false;
                }
                if (a_member.IsOnline())
                {
                    ImGui::GetWindowDrawList()->AddRectFilled(
                        ImVec2{ a_name.Min.x, a_name.Max.y - 1.0F }, a_name.Max, ImGui::GetColorU32(kNameColor));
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

            // A square of the name line's height after the bar's end, centered on the bar, so that
            // it never takes the name line's place from the level. Returns its end.
            static float DrawRemoveButton(
                const PartySync::Member& a_member, const ImVec2& a_barMin, const ImVec2& a_barSize, float a_size)
            {
                const ImVec2 min{ a_barMin.x + a_barSize.x + ImGui::GetStyle().ItemSpacing.x / 2,
                    std::round(a_barMin.y + (a_barSize.y - a_size) * 0.5F) };
                ImGui::SetCursorScreenPos(min);
                constexpr Controls::IconStyle kStyle{ .glyphFonts = kRemoveGlyphFonts,
                    .hoveredColor = &Theme::kNegative };
                if (Controls::IconButton("##Remove", Controls::Icon::kClose, a_size, kStyle))
                {
                    PartySync::Kick(a_member.player);
                }
                ImGui::SetItemTooltip("%s", Text::GetCString(Text::ID::kPartyRemoveMember));
                return min.x + a_size;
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
            // Parallel to view.members after UpdateShownHealth; nextShownHealth is its reused buffer.
            std::vector<ShownHealth> shownHealth;
            std::vector<ShownHealth> nextShownHealth;
            // Slots, copied every kNearbySeconds.
            std::vector<Multiplayer::PeerSlot> nearby;
            float nearbySeconds{ 0.0F };
            // DrawMembers' reused buffers.
            ImDrawListSplitter splitter;
            std::vector<ImVec2> portraitCenters;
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

    bool TakePartyPreferencesRequest()
    {
        return std::exchange(s_preferencesRequested, false);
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
