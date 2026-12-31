#pragma once

#include <imgui.h>

struct ImGuiWindow;

namespace UI::WindowFade
{
    // After ImGui::Render and before anything else reads the draw data: fades in the windows that
    // appeared, and adds what each closed window last drew, fading out.
    void Apply(ImDrawData& a_drawData);

    // As of the last Apply.
    [[nodiscard]] float GetAlpha(const ImGuiWindow& a_window);

    // Before the window's Begin, when it is about to jump: what it last drew fades out where it
    // was, and the window fades in where it goes.
    void Detach(const char* a_name);
}
