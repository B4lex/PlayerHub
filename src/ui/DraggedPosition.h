#pragma once

#include "config/PluginConfig.h"

#include <imgui.h>

namespace UI
{
    // The corner of a window the player drags, kept in two [UI] settings.
    class DraggedPosition
    {
    public:
        // Percents of the display's width from its left edge and of its height from its bottom edge.
        struct Settings
        {
            float Config::UISettings::* horizontal;
            float Config::UISettings::* vertical;
            float maximum;
        };

        explicit DraggedPosition(const Settings& a_settings)
            : settings(a_settings)
        {
        }

        [[nodiscard]] ImVec2 Get() const;

        [[nodiscard]] bool IsHeld() const { return held; }

        // Keeps the corner within the bounds, which are whole pixels.
        void Follow(const ImVec2& a_minimum, const ImVec2& a_maximum);

        // In the window, after its items.
        void Grab(const ImVec2& a_corner, ImGuiHoveredFlags a_hover);

        void Release();

        static void Store(Config::UISettings& a_ui, const Settings& a_settings, const ImVec2& a_corner);

    private:
        Settings settings;
        bool held{ false };
        bool moved{ false };
        ImVec2 origin;
        ImVec2 corner;
    };
}
