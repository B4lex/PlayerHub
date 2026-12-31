#pragma once

#include <imgui.h>

#include <optional>

struct ImGuiWindow;

namespace UI::Backdrop
{
    // The game's finished frame, blurred, stretched over the display.
    struct Blur
    {
        ImTextureRef texture;
        ImU32 tint{ IM_COL32_WHITE };
        ImVec2 uvOrigin;
        ImVec2 uvPerPixel;

        [[nodiscard]] ImVec2 ToUV(const ImVec2& a_position) const
        {
            return ImVec2{ uvOrigin.x + a_position.x * uvPerPixel.x, uvOrigin.y + a_position.y * uvPerPixel.y };
        }
    };

    // Covers the display behind every overlay window with the game's finished frame, blurred and
    // darkened, or only darkened while the blur is unavailable. Once per frame at most, and before
    // the windows over it, whose blur it darkens too.
    void Draw(float a_alpha);

    // Blurs the frame at most once per frame; empty while the blur is unavailable.
    [[nodiscard]] std::optional<Blur> GetBlur();

    void DrawBlur(ImDrawList& a_list, const ImVec2& a_min, const ImVec2& a_max, float a_rounding, float a_alpha);

    // After ImGui::Render and WindowFade::Apply: puts the blurred frame under each translucent
    // popup and tooltip.
    void BlurPopups(ImDrawData& a_drawData);

    // The blurred frame under one window, valid until the next call here or to BlurPopups. Null
    // when the window is not a translucent popup or tooltip, or while the blur is unavailable.
    [[nodiscard]] ImDrawList* BlurPopup(const ImGuiWindow& a_window, float a_alpha);

    // Before ImGui::NewFrame: frees the textures when nothing used the blur last frame.
    void Update();
}
