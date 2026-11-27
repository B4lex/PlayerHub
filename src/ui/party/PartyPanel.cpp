#include "ui/party/PartyPanel.h"
#include "runtime/GameSession.h"
#include "sync/party/PartySync.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"
#include "ui/hud/GameView.h"
#include "ui/widgets/TextShadow.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace UI
{
    namespace
    {
        constexpr float kMarginPixels = 12.0F;
        constexpr float kTopFraction = 0.3F;
        constexpr float kBarWidthFonts = 10.0F;
        constexpr float kBarHeightFonts = 0.3F;
        constexpr float kRowGapFonts = 0.35F;
        constexpr float kGlyphGapFonts = 0.3F;
        constexpr ImVec4 kHealthColor{ 0.80F, 0.16F, 0.12F, 1.0F };
        constexpr ImVec4 kBarBackColor{ 0.0F, 0.0F, 0.0F, 0.55F };
        constexpr ImVec4 kOfflineColor{ 0.60F, 0.60F, 0.60F, 1.0F };
        // U+E021 of the logo font.
        constexpr const char* kLeaderGlyph = "\xEE\x80\xA1";

        constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
            | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBackground;

        // Overlay thread only.
        std::optional<ImVec2> s_origin;

        class PartyPanel final : public Window
        {
        public:
            void Draw(const WindowInput&) override
            {
                static_cast<void>(PartySync::CopyView(revision, view));
                s_origin.reset();
                if (view.members.empty() || !GameSession::IsInGame() || !IsGameViewShown())
                {
                    return;
                }
                const auto& display = ImGui::GetIO().DisplaySize;
                ImGui::SetNextWindowPos(ImVec2{ kMarginPixels, std::round(display.y * kTopFraction) }, ImGuiCond_Always);
                ImGui::PushFont(Fonts::GetSystemBold(), 0.0F);
                if (ImGui::Begin("##PartyPanel", nullptr, kWindowFlags))
                {
                    s_origin = ImGui::GetCursorScreenPos();
                    const auto fontSize = ImGui::GetFontSize();
                    for (std::size_t i = 0; i < view.members.size(); ++i)
                    {
                        if (i > 0)
                        {
                            ImGui::Dummy(ImVec2{ 0.0F, std::floor(kRowGapFonts * fontSize) });
                        }
                        DrawMember(view.members[i]);
                    }
                }
                ImGui::End();
                ImGui::PopFont();
            }

        private:
            static void DrawMember(const PartySync::Member& a_member)
            {
                const auto fontSize = ImGui::GetFontSize();
                const bool online = a_member.IsOnline();
                TextShadow::Draw([&] {
                    if (a_member.leader)
                    {
                        DrawLeaderGlyph(online);
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text,
                        !online ? kOfflineColor : a_member.local ? Theme::GetAccent() : ImVec4{ 1.0F, 1.0F, 1.0F, 1.0F });
                    ImGui::TextUnformatted(a_member.player.name.c_str());
                    if (!online)
                    {
                        ImGui::SameLine();
                        ImGui::TextUnformatted(Text::GetCString(Text::ID::kPartyOffline));
                    }
                    ImGui::PopStyleColor();
                });

                const auto min = ImGui::GetCursorScreenPos();
                const ImVec2 size{ std::round(kBarWidthFonts * fontSize), (std::max)(2.0F, std::round(kBarHeightFonts * fontSize)) };
                ImGui::Dummy(size);
                auto* drawList = ImGui::GetWindowDrawList();
                const ImVec2 max{ min.x + size.x, min.y + size.y };
                drawList->AddRectFilled(min, max, ImGui::GetColorU32(kBarBackColor));
                if (online)
                {
                    const auto fill = std::round(size.x * std::clamp(a_member.health, 0.0F, 1.0F));
                    if (fill > 0.0F)
                    {
                        drawList->AddRectFilled(min, ImVec2{ min.x + fill, max.y }, ImGui::GetColorU32(kHealthColor));
                    }
                }
            }

            static void DrawLeaderGlyph(bool a_online)
            {
                auto* const font = Fonts::GetLogo();
                if (!font)
                {
                    return;
                }
                const auto fontSize = ImGui::GetFontSize();
                const auto width = std::round(font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, kLeaderGlyph).x);
                const auto min = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2{ width, ImGui::GetTextLineHeight() });
                ImGui::GetWindowDrawList()->AddText(font, fontSize, min,
                    ImGui::GetColorU32(a_online ? Theme::GetAccent() : kOfflineColor), kLeaderGlyph);
                ImGui::SameLine(0.0F, std::floor(kGlyphGapFonts * fontSize));
            }

            PartySync::View view;
            std::uint64_t revision{ 0 };
        };
    }

    std::unique_ptr<Window> CreatePartyPanel()
    {
        return std::make_unique<PartyPanel>();
    }

    std::optional<ImVec2> GetPartyPanelOrigin()
    {
        return s_origin;
    }
}
