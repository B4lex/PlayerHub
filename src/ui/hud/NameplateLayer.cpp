#include "ui/hud/NameplateLayer.h"
#include "config/PluginConfig.h"
#include "runtime/GameSession.h"
#include "runtime/Profiling.h"
#include "sync/nameplates/NameplateSync.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/Theme.h"
#include "ui/hud/GameView.h"
#include "ui/widgets/RoleBadge.h"

#include <imgui.h>

#include <RE/Skyrim.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace UI
{
    namespace
    {
        // World units above the head node's origin, at the node's scale.
        constexpr float kHeadClearance = 20.0F;
        constexpr float kNearFontScale = 1.2F;
        constexpr float kFarFontScale = 0.8F;
        constexpr float kDistanceFadeFraction = 0.15F;
        constexpr float kOutlineAlpha = 0.8F;
        constexpr float kMinimumDepth = 1e-5F;
        // The speaking glyph's size against the name's height, and its gap to the name in its own sizes.
        constexpr float kSpeakingScale = 0.6F;
        constexpr float kSpeakingGap = 0.4F;
        // U+E00C of the logo font.
        constexpr const char* kSpeakerGlyph = "\xEE\x80\x8C";
        // The marker's gaps in font sizes: to the name above it, whose descenders reach below its line,
        // and between its diamond and its distance.
        constexpr float kMarkerGap = 0.15F;
        constexpr float kDiamondGap = 0.3F;
        // U+E032 of the logo font.
        constexpr const char* kDiamondGlyph = "\xEE\x80\xB2";
        constexpr std::array<ImVec2, 4> kOutlineOffsets{ { { -1.0F, -1.0F }, { 1.0F, -1.0F }, { -1.0F, 1.0F },
            { 1.0F, 1.0F } } };

        std::optional<ImVec2> Project(RE::NiCamera& a_camera, const RE::NiPoint3& a_point, const ImVec2& a_display)
        {
            // NiCamera::WorldPtToScreenPt3 divides by the depth's absolute value, so it also places points
            // behind the camera on screen; its sign is tested here first.
            const auto& matrix = a_camera.GetRuntimeData().worldToCam;
            const auto depth = matrix[3][0] * a_point.x + matrix[3][1] * a_point.y + matrix[3][2] * a_point.z
                             + matrix[3][3];
            float x = 0.0F;
            float y = 0.0F;
            float z = 0.0F;
            if (depth <= kMinimumDepth || !a_camera.WorldPtToScreenPt3(a_point, x, y, z, kMinimumDepth))
            {
                return std::nullopt;
            }
            return ImVec2{ x * a_display.x, (1.0F - y) * a_display.y };
        }

        void DrawOutlined(ImDrawList& a_list, ImFont* a_font, float a_size, const ImVec2& a_position, float a_outline,
            ImU32 a_color, ImU32 a_shadow, std::string_view a_text)
        {
            const auto* const text = a_text.data();
            const auto* const textEnd = text + a_text.size();
            for (const auto& offset : kOutlineOffsets)
            {
                a_list.AddText(a_font, a_size,
                    ImVec2{ a_position.x + offset.x * a_outline, a_position.y + offset.y * a_outline }, a_shadow, text,
                    textEnd);
            }
            a_list.AddText(a_font, a_size, a_position, a_color, text, textEnd);
        }

        // The line under the name of a party member that is out of sight or range: a diamond and the distance.
        struct Marker
        {
            std::string distance;
            // From the top of the marker, the gap to the name included.
            float textTop{ 0.0F };
            float textLeft{ 0.0F };
            // The diamond stands as tall as the digits beside it.
            float diamondTop{ 0.0F };
            float diamondSize{ 0.0F };
            ImVec2 size;
        };

        Marker MeasureMarker(ImFont* a_font, float a_fontSize, std::uint32_t a_meters)
        {
            Marker marker{ .distance = Text::Format(Text::ID::kNameplateMeters, a_meters),
                .textTop = std::round(a_fontSize * kMarkerGap) };
            const auto textSize = a_font->CalcTextSizeA(a_fontSize, FLT_MAX, 0.0F, marker.distance.data(),
                marker.distance.data() + marker.distance.size());
            if (Fonts::GetLogo())
            {
                const auto* const digit = a_font->GetFontBaked(a_fontSize)->FindGlyphNoFallback('0');
                marker.diamondSize = std::round(digit ? digit->Y1 - digit->Y0 : textSize.y);
                marker.diamondTop = marker.textTop + std::round(digit ? digit->Y0 : 0.0F);
                marker.textLeft = marker.diamondSize + std::round(a_fontSize * kDiamondGap);
            }
            marker.size = ImVec2{ marker.textLeft + textSize.x, marker.textTop + textSize.y };
            return marker;
        }

        void DrawMarker(ImDrawList& a_list, ImFont* a_font, float a_fontSize, const Marker& a_marker,
            const ImVec2& a_min, float a_outline, float a_alpha)
        {
            const auto shadow = ImGui::GetColorU32(ImVec4{ 0.0F, 0.0F, 0.0F, kOutlineAlpha * a_alpha });
            if (auto* const glyphFont = Fonts::GetLogo())
            {
                const auto accent = Theme::GetAccent();
                DrawOutlined(a_list, glyphFont, a_marker.diamondSize,
                    ImVec2{ a_min.x, a_min.y + a_marker.diamondTop }, a_outline,
                    ImGui::GetColorU32(ImVec4{ accent.x, accent.y, accent.z, a_alpha }), shadow, kDiamondGlyph);
            }
            DrawOutlined(a_list, a_font, a_fontSize,
                ImVec2{ a_min.x + a_marker.textLeft, a_min.y + a_marker.textTop }, a_outline,
                ImGui::GetColorU32(Theme::Tint(a_alpha)), shadow, a_marker.distance);
        }

        class NameplateLayer final : public Window
        {
        public:
            void Draw(const WindowInput&) override
            {
                if (!GameSession::IsInGame() || !Config::Get()->ui.nameplates)
                {
                    return;
                }
                const auto plates = NameplateSync::GetPlates();
                if (plates.empty() || !IsGameViewShown())
                {
                    return;
                }
                auto* camera = RE::Main::WorldRootCamera();
                if (!camera)
                {
                    return;
                }
                PROFILE_SCOPE("Nameplates");
                DrawPlates(*camera, plates);
            }

        private:
            static void DrawPlates(RE::NiCamera& a_camera, std::span<const NameplateSync::Plate> a_plates)
            {
                const auto& display = ImGui::GetIO().DisplaySize;
                auto* font = Fonts::GetHeading();
                if (!font)
                {
                    font = ImGui::GetFont();
                }
                const auto baseSize = ImGui::GetFontSize();
                const auto outline = (std::max)(1.0F, std::floor(baseSize / 16.0F));
                const auto accent = Theme::GetAccent();
                auto* const glyphFont = Fonts::GetLogo();
                // Under every window and the trade window's backdrop, which hides them.
                auto* drawList = ImGui::GetBackgroundDrawList();

                for (const auto& plate : a_plates)
                {
                    const auto& world = plate.head->world;
                    auto anchor = world.translate;
                    anchor.z += kHeadClearance * world.scale;
                    const auto point = Project(a_camera, anchor, display);
                    const auto nearness = 1.0F - std::clamp(plate.distanceFraction, 0.0F, 1.0F);
                    // A party member's plate goes on beyond the range with the marker.
                    const auto rangeFade
                        = plate.isPartyMember ? 1.0F : std::clamp(nearness / kDistanceFadeFraction, 0.0F, 1.0F);
                    const auto alpha = plate.alpha * rangeFade;
                    if (!point || alpha <= 0.0F)
                    {
                        continue;
                    }

                    const auto size = std::round(baseSize * std::lerp(kFarFontScale, kNearFontScale, nearness));
                    const auto* const text = plate.label.data();
                    const auto* const textEnd = text + plate.label.size();
                    const auto textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0F, text, textEnd);
                    // The role's mark and the name are centered as one.
                    const auto markSize = plate.role ? RoleBadge::GetMarkSize(size) : 0.0F;
                    const auto markSpace = plate.role ? markSize + RoleBadge::GetMarkGap(size) : 0.0F;
                    const auto marker = plate.markerAlpha > 0.0F ? MeasureMarker(font, size, plate.distanceMeters)
                                                                 : Marker{};
                    // The marker moves the name up as it appears between it and the head.
                    const ImVec2 left{ std::round(point->x - (markSpace + textSize.x) * 0.5F),
                        std::round(point->y - marker.size.y * plate.markerAlpha - textSize.y) };
                    const ImVec2 origin{ left.x + markSpace, left.y };
                    const auto halfWidth = (std::max)(markSpace + textSize.x, marker.size.x) * 0.5F;
                    if (point->x - halfWidth > display.x || left.y > display.y || point->x + halfWidth < 0.0F
                        || left.y + textSize.y + marker.size.y < 0.0F)
                    {
                        continue;
                    }

                    const auto shadow = ImGui::GetColorU32(ImVec4{ 0.0F, 0.0F, 0.0F, kOutlineAlpha * alpha });
                    if (plate.role)
                    {
                        const ImVec2 markMin{ left.x, std::round(left.y + (textSize.y - markSize) * 0.5F) };
                        drawList->AddRectFilled(ImVec2{ markMin.x - outline, markMin.y - outline },
                            ImVec2{ markMin.x + markSize + outline, markMin.y + markSize + outline }, shadow,
                            RoleBadge::GetMarkRounding(markSize) + outline);
                        RoleBadge::DrawMark(*drawList, markMin, markSize, plate.role, alpha);
                    }
                    const auto color = ImGui::GetColorU32(
                        plate.isPartyMember ? ImVec4{ accent.x, accent.y, accent.z, alpha } : Theme::Tint(alpha));
                    DrawOutlined(*drawList, font, size, origin, outline, color, shadow, plate.label);
                    if (plate.markerAlpha > 0.0F)
                    {
                        DrawMarker(*drawList, font, size, marker,
                            ImVec2{ std::round(point->x - marker.size.x * 0.5F), left.y + textSize.y }, outline,
                            alpha * plate.markerAlpha);
                    }
                    if (plate.isSpeaking && glyphFont)
                    {
                        const auto glyph = std::round(textSize.y * kSpeakingScale);
                        const ImVec2 glyphMin{ left.x - glyph * (1.0F + kSpeakingGap),
                            std::round(origin.y + (textSize.y - glyph) * 0.5F) };
                        drawList->AddText(glyphFont, glyph, ImVec2{ glyphMin.x + outline, glyphMin.y + outline }, shadow,
                            kSpeakerGlyph);
                        drawList->AddText(glyphFont, glyph, glyphMin, color, kSpeakerGlyph);
                    }
                }
            }
        };
    }

    std::unique_ptr<Window> CreateNameplateLayer()
    {
        return std::make_unique<NameplateLayer>();
    }
}
