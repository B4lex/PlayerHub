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
#include "ui/party/PartyManage.h"
#include "ui/party/PartyPosition.h"
#include "ui/party/RacePortrait.h"
#include "ui/render/HealthTexture.h"
#include "ui/widgets/Controls.h"
#include "ui/widgets/RoleBadge.h"
#include "ui/widgets/TextShadow.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace UI
{
    namespace
    {
        constexpr float kBarWidthFonts = 13.0F;
        constexpr float kBarHeightFonts = 1.0F;
        // How far each end runs across, per height; 0 squares the ends.
        constexpr float kBarSlantHeights = 0.0F;
        constexpr float kBarBorderFonts = 0.06F;
        constexpr float kBarGapFonts = 0.06F;
        // The light line on the fill's leading edge.
        constexpr float kEdgeLineFonts = 0.06F;
        constexpr float kHealthTextFonts = 0.8F;
        constexpr float kLevelTextFonts = 0.7F;
        constexpr float kLineGapFonts = 0.2F;
        constexpr float kRowGapFonts = 0.35F;
        constexpr float kGlyphGapFonts = 0.3F;
        constexpr float kRemoveGlyphFonts = 0.5F;
        // How far the race portrait reaches above the name line and below the bar, which it
        // spans, so that the bar's end lies under its edge; and its gap to the name line.
        constexpr float kPortraitOverhangFonts = 0.25F;
        constexpr float kPortraitGapFonts = 0.25F;
        constexpr ImVec4 kEdgeLineColor{ 1.0F, 0.66F, 0.58F, 0.8F };
        // In track lengths per second: the marbling drifts, and the wisps over it flow faster.
        constexpr double kFillFlowPeriodsPerSecond = 0.012;
        constexpr double kWispFlowPeriodsPerSecond = 0.042;
        // Multiplies HealthTexture's grain.
        constexpr ImVec4 kTrailTint{ 1.0F, 0.60F, 0.52F, 0.7F };
        constexpr ImVec4 kBarBackColor{ 0.03F, 0.02F, 0.02F, 0.7F };
        constexpr float kBarBorderAlpha = 0.9F;
        constexpr ImVec4 kHealthTextColor{ 0.97F, 0.96F, 0.93F, 1.0F };
        // After a drop, the lost health stays shown this long, then drains.
        constexpr float kTrailHoldSeconds = 0.5F;
        // Shares per second per share left to drain, but at least kTrailDrainMinimum.
        constexpr float kTrailDrainRate = 3.0F;
        constexpr float kTrailDrainMinimum = 0.25F;
        constexpr ImVec4 kStateColor{ 0.60F, 0.60F, 0.60F, 1.0F };
        constexpr ImVec4 kNameColor{ 1.0F, 1.0F, 1.0F, 1.0F };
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

        // A parallelogram whose ends lean right: the bottom edge starts at left, the top edge
        // ends at right, and each end runs slant across.
        struct Slanted
        {
            float left{ 0.0F };
            float top{ 0.0F };
            float right{ 0.0F };
            float bottom{ 0.0F };
            float slant{ 0.0F };

            [[nodiscard]] float GetLength() const { return right - slant - left; }

            // How far along the length a_point lies, 0 on the left end.
            [[nodiscard]] float Along(const ImVec2& a_point) const
            {
                return a_point.x - left - slant * (bottom - a_point.y) / (bottom - top);
            }

            // From a_from to a_to along the length, with the same ends.
            [[nodiscard]] Slanted Part(float a_from, float a_to) const
            {
                return Slanted{ left + a_from, top, left + slant + a_to, bottom, slant };
            }

            // From a_from to a_to down from the top.
            [[nodiscard]] Slanted Band(float a_from, float a_to) const
            {
                const auto height = bottom - top;
                return Slanted{ left + slant * (1.0F - a_to / height), top + a_from, right - slant * a_from / height,
                    top + a_to, slant * (a_to - a_from) / height };
            }

            // Moved in by a_distance on every side, the angled ends too.
            [[nodiscard]] Slanted Inset(float a_distance) const
            {
                const auto height = bottom - top;
                const auto across = a_distance * (slant / height + std::hypot(slant, height) / height);
                return Slanted{ left + across, top + a_distance, right - across, bottom - a_distance,
                    slant * (height - 2.0F * a_distance) / height };
            }

            void Path(ImDrawList* a_drawList) const
            {
                a_drawList->PathLineTo(ImVec2{ left + slant, top });
                a_drawList->PathLineTo(ImVec2{ right, top });
                a_drawList->PathLineTo(ImVec2{ right - slant, bottom });
                a_drawList->PathLineTo(ImVec2{ left, bottom });
            }
        };

        ImU32 Cover(ImVec4 a_color, float a_coverage)
        {
            a_color.w *= a_coverage;
            return ImGui::GetColorU32(a_color);
        }

        // Fills a_shape antialiased and hands each new vertex to a_shade with the share of
        // coverage its color had, 0 on the fringe's outer edge.
        template <class Shade>
        void FillShaded(ImDrawList* a_drawList, const Slanted& a_shape, Shade&& a_shade)
        {
            if (!(a_shape.bottom - a_shape.top > 0.0F) || !(a_shape.right - a_shape.left > 0.0F))
            {
                return;
            }
            const auto first = a_drawList->VtxBuffer.Size;
            a_shape.Path(a_drawList);
            a_drawList->PathFillConvex(IM_COL32_WHITE);
            for (auto index = first; index < a_drawList->VtxBuffer.Size; ++index)
            {
                auto& vertex = a_drawList->VtxBuffer[index];
                a_shade(vertex, static_cast<float>((vertex.col >> IM_COL32_A_SHIFT) & 0xFFU) / 255.0F);
            }
        }

        void Fill(ImDrawList* a_drawList, const Slanted& a_shape, const ImVec4& a_color)
        {
            FillShaded(a_drawList, a_shape,
                [&](ImDrawVert& a_vertex, float a_coverage) { a_vertex.col = Cover(a_color, a_coverage); });
        }

        // One period of a texture band laid over a_track, whose length and height it spans, from
        // a_offset (0..1) into the band; shown in a_shape and tinted by a_tint. The band does not
        // stretch with the part of the track shown.
        void FillTextured(ImDrawList* a_drawList, const Slanted& a_shape, const Slanted& a_track,
            const ImTextureRef& a_texture, const HealthTexture::Band& a_band, float a_offset, const ImVec4& a_tint)
        {
            const auto length = a_track.GetLength();
            const auto height = a_track.bottom - a_track.top;
            if (!(length > 0.0F) || !(height > 0.0F))
            {
                return;
            }
            a_drawList->PushTexture(a_texture);
            FillShaded(a_drawList, a_shape, [&](ImDrawVert& a_vertex, float a_coverage) {
                const auto u = std::clamp(a_track.Along(a_vertex.pos) / length, 0.0F, 1.0F);
                const auto v = std::clamp((a_vertex.pos.y - a_track.top) / height, 0.0F, 1.0F);
                a_vertex.uv
                    = ImVec2{ a_band.uStart + (a_offset + u) * a_band.uPeriod, ImLerp(a_band.vTop, a_band.vBottom, v) };
                a_vertex.col = Cover(a_tint, a_coverage);
            });
            a_drawList->PopTexture();
        }

        // Points over the member's maximum, or a percentage while the maximum is unknown, at
        // least 1 while any health is left.
        void FormatHealth(std::span<char> a_text, float a_health, std::uint32_t a_maximum)
        {
            const auto scale = a_maximum > 0 ? static_cast<double>(a_maximum) : 100.0;
            auto value
                = static_cast<std::uint32_t>(std::lround(std::clamp(static_cast<double>(a_health), 0.0, 1.0) * scale));
            if (a_health > 0.0F)
            {
                value = (std::max)(value, 1U);
            }
            if (a_maximum > 0)
            {
                std::snprintf(a_text.data(), a_text.size(), "%u / %u", value, a_maximum);
            }
            else
            {
                std::snprintf(a_text.data(), a_text.size(), "%u%%", value);
            }
        }

        struct BarHealth
        {
            float share{ 1.0F };
            // At least share: what the bar still shows of a drop.
            float trail{ 1.0F };
            std::uint32_t maximum{ 0 };
            // 0..1, so that members' bars do not flow in step.
            float phase{ 0.0F };
        };

        // How far into a period a layer flowing at a_periodsPerSecond has moved since the
        // overlay started, from a_phase. Toward the bar's right end, so the offset falls.
        float FlowOffset(double a_periodsPerSecond, float a_phase)
        {
            const auto moved = std::fmod(ImGui::GetTime() * a_periodsPerSecond + a_phase, 1.0);
            return static_cast<float>(1.0 - moved);
        }

        float FindPhase(Multiplayer::SessionID a_session)
        {
            constexpr std::uint64_t kSteps = 997;
            return static_cast<float>(a_session % kSteps) / static_cast<float>(kSteps);
        }

        struct Trail
        {
            Multiplayer::SessionID session{ 0 };
            float health{ 1.0F };
            float shown{ 1.0F };
            float holdSeconds{ 0.0F };
            bool online{ false };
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
                UpdateTrails(FrameTime::Clamp(ImGui::GetIO().DeltaTime));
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
                    labelHovered
                        |= DrawMember(member, index < roleMarks.size() ? roleMarks[index] : ChatRoster::RoleMark{},
                            index < trails.size() ? trails[index].shown : member.health, a_interactive, a_removable);
                    ImGui::PopID();
                }
                ImGui::PopStyleVar();
                return labelHovered;
            }

            static bool DrawMember(const PartySync::Member& a_member, const ChatRoster::RoleMark& a_mark, float a_trail,
                bool a_interactive, bool a_removable)
            {
                const auto fontSize = ImGui::GetFontSize();
                const bool online = a_member.IsOnline();
                const bool down = online && !(a_member.health > 0.0F);
                const ImVec2 size{ std::round(kBarWidthFonts * fontSize),
                    (std::max)(2.0F, std::round(kBarHeightFonts * fontSize)) };
                // The portrait spans the name line and the bar under it; the bar starts under
                // the portrait's edge and its text centers on the part outside it.
                const auto origin = ImGui::GetCursorScreenPos();
                const auto overhang = std::round(kPortraitOverhangFonts * fontSize);
                const auto lineTop = origin.y + overhang;
                const auto barTop = lineTop + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
                const auto radius = (barTop + size.y + overhang - origin.y) * 0.5F;
                const ImVec2 center{ origin.x + radius, origin.y + radius };
                const auto edgeAt = [&](float a_y) {
                    const auto across = a_y - center.y;
                    return center.x + std::sqrt((std::max)(0.0F, radius * radius - across * across));
                };
                const ImVec2 barMin{ std::floor(edgeAt(barTop + size.y)) - 1.0F, barTop };
                ImGui::SetCursorScreenPos(
                    ImVec2{ origin.x + 2.0F * radius + std::round(kPortraitGapFonts * fontSize), lineTop });
                ImRect stateIcon;
                ImRect label;
                ImRect name;
                float lineEnd = 0.0F;
                TextShadow::Draw([&] {
                    if ((!online || down)
                        && DrawGlyph(online ? kDownGlyph : kOfflineGlyph, ImGui::GetColorU32(kStateColor)))
                    {
                        stateIcon = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    }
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
                    name = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    if (a_member.level != 0)
                    {
                        DrawLevel(a_member.level, name.Min.y, nameAscent);
                    }
                    ImGui::EndGroup();
                    label = ImRect{ ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
                    lineEnd = label.Max.x;
                    ImGui::PopStyleColor();
                });
                const bool labelHovered = a_interactive && HandleLabelInput(a_member, label, name);
                if (a_interactive && IsHovered(stateIcon))
                {
                    ImGui::SetTooltip(
                        "%s", Text::GetCString(online ? Text::ID::kPartyMemberDown : Text::ID::kPlayersOffline));
                }

                if (a_removable)
                {
                    DrawRemoveButton(a_member, ImVec2{ barMin.x + size.x, label.Min.y }, lineEnd, label.GetHeight());
                }
                ImGui::SetCursorScreenPos(barMin);
                DrawBar(barMin, size,
                    online ? std::optional{ BarHealth{ a_member.health, a_trail, a_member.maximumHealth,
                                 FindPhase(a_member.player.session) } }
                           : std::nullopt,
                    edgeAt(barTop + size.y * 0.5F));
                RacePortrait::Draw(center, radius, a_member.race, !online);
                ImGui::SetCursorScreenPos(origin);
                ImGui::Dummy(ImVec2{ barMin.x + size.x - origin.x, 2.0F * radius });
                return labelHovered;
            }

            // After the name, on its baseline, since the name's face and size differ.
            static void DrawLevel(std::uint16_t a_level, float a_nameTop, float a_nameAscent)
            {
                static std::string text;
                Text::FormatTo(text, Text::ID::kPlayerMenuLevel, a_level);
                ImGui::SameLine();
                ImGui::PushFont(nullptr, ImGui::GetFontSize() * kLevelTextFonts);
                const auto min = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImGui::CalcTextSize(text.c_str()));
                ImGui::GetWindowDrawList()->AddText(
                    ImVec2{ min.x, a_nameTop + std::round(a_nameAscent - ImGui::GetFontBaked()->Ascent) },
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), text.c_str());
                ImGui::PopFont();
            }

            // A frame of a_size around a track with a gap inside it; the fill and the trail
            // behind it lie in the track, the health's text centered over its part right of
            // a_textLeft.
            static void DrawBar(const ImVec2& a_min, const ImVec2& a_size, const std::optional<BarHealth>& a_health,
                float a_textLeft)
            {
                ImGui::Dummy(a_size);
                const auto fontSize = ImGui::GetFontSize();
                const auto border = (std::max)(1.0F, std::round(kBarBorderFonts * fontSize));
                const auto gap = (std::max)(1.0F, std::round(kBarGapFonts * fontSize));
                auto* const drawList = ImGui::GetWindowDrawList();
                const Slanted outer{ a_min.x, a_min.y, a_min.x + a_size.x, a_min.y + a_size.y,
                    std::round(kBarSlantHeights * a_size.y) };
                auto frameColor = Theme::GetFrameColor();
                frameColor.w *= kBarBorderAlpha;
                // The stroke runs along the middle of its width.
                outer.Inset(border * 0.5F).Path(drawList);
                drawList->PathStroke(ImGui::GetColorU32(frameColor), ImDrawFlags_Closed, border);
                Fill(drawList, outer.Inset(border), kBarBackColor);
                if (!a_health)
                {
                    return;
                }
                const auto track = outer.Inset(border + gap);
                const auto length = track.GetLength();
                const auto fill = length * std::clamp(a_health->share, 0.0F, 1.0F);
                const auto trail = length * std::clamp(a_health->trail, 0.0F, 1.0F);
                const auto texture = HealthTexture::Get();
                if (!texture)
                {
                    return;
                }
                if (trail > fill)
                {
                    FillTextured(
                        drawList, track.Part(fill, trail), track, texture->texture, texture->grain, 0.0F, kTrailTint);
                }
                if (fill > 0.0F)
                {
                    const auto shown = track.Part(0.0F, fill);
                    FillTextured(drawList, shown, track, texture->texture, texture->fill,
                        FlowOffset(kFillFlowPeriodsPerSecond, a_health->phase), Theme::Tint(1.0F));
                    FillTextured(drawList, shown, track, texture->texture, texture->wisps,
                        FlowOffset(kWispFlowPeriodsPerSecond, a_health->phase), Theme::Tint(1.0F));
                    if (fill < length)
                    {
                        const auto line = (std::min)(fill, (std::max)(1.0F, std::round(kEdgeLineFonts * fontSize)));
                        Fill(drawList, track.Part(fill - line, fill), kEdgeLineColor);
                    }
                }
                const ImVec2 textCenter{ ((std::max)(a_textLeft, track.left) + track.right) * 0.5F,
                    (track.top + track.bottom) * 0.5F };
                DrawHealthText(textCenter, a_health->share, a_health->maximum);
            }

            static void DrawHealthText(const ImVec2& a_center, float a_health, std::uint32_t a_maximum)
            {
                std::array<char, 32> text{};
                FormatHealth(text, a_health, a_maximum);
                const Fonts::SizeScope size{ std::round(kHealthTextFonts * ImGui::GetFontSize()) };
                const auto fontSize = ImGui::GetFontSize();
                const auto extent = ImGui::CalcTextSize(text.data());
                const ImVec2 position{ std::round(a_center.x - extent.x * 0.5F),
                    std::round(a_center.y - extent.y * 0.5F) };
                auto* const drawList = ImGui::GetWindowDrawList();
                for (const auto& offset : TextShadow::GetOffsetsFonts())
                {
                    const auto first = drawList->VtxBuffer.Size;
                    drawList->AddText(position, IM_COL32_WHITE, text.data());
                    TextShadow::Darken(first, ImVec2{ offset.x * fontSize, offset.y * fontSize });
                }
                drawList->AddText(position, ImGui::GetColorU32(kHealthTextColor), text.data());
            }

            // Follows each member's health: a drop holds the lost part for kTrailHoldSeconds, then
            // drains it; a rise shows at once. Kept by session, in view.members' order.
            void UpdateTrails(float a_delta)
            {
                nextTrails.clear();
                for (const auto& member : view.members)
                {
                    Trail trail{ .session = member.player.session,
                        .health = member.health,
                        .shown = member.health,
                        .online = member.IsOnline() };
                    const auto last = std::ranges::find(trails, trail.session, &Trail::session);
                    if (trail.online && last != trails.end() && last->online)
                    {
                        trail.shown = last->shown;
                        if (trail.health < last->health)
                        {
                            trail.holdSeconds = kTrailHoldSeconds;
                        }
                        else if (last->holdSeconds > 0.0F)
                        {
                            trail.holdSeconds = (std::max)(0.0F, last->holdSeconds - a_delta);
                        }
                        else
                        {
                            const auto left = trail.shown - trail.health;
                            trail.shown -= (std::max)(kTrailDrainMinimum, left * kTrailDrainRate) * a_delta;
                        }
                        if (!(trail.shown > trail.health))
                        {
                            trail.shown = trail.health;
                            trail.holdSeconds = 0.0F;
                        }
                    }
                    nextTrails.push_back(trail);
                }
                std::swap(trails, nextTrails);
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
            // Parallel to view.members after UpdateTrails; nextTrails is its reused buffer.
            std::vector<Trail> trails;
            std::vector<Trail> nextTrails;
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
