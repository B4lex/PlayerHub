#pragma once

#include "sync/party/PartySync.h"
#include "text/Text.h"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <utility>

namespace UI
{
    class PartyPreferences
    {
    public:
        void Open();
        void Close();
        [[nodiscard]] bool IsOpen() const { return open; }
        [[nodiscard]] bool IsHovered() const;
        [[nodiscard]] bool TakeFocusRequest() { return std::exchange(focusRequested, false); }

        // Closes the window once the local player no longer leads a party.
        void Refresh();

        [[nodiscard]] static ImVec2 GetSize();

        // Draws the contents into the current window.
        void Draw();

    private:
        // A label with a hint, and the cursor left for a control of a_width at the right edge.
        static void BeginRow(Text::ID a_label, const char* a_hint, float a_width);
        // A row with a switch.
        [[nodiscard]] static bool DrawSwitch(Text::ID a_label, Text::ID a_hint, const char* a_id, bool& a_on);
        void DrawFriendlyFire();
        void DrawSharedTime();
        void DrawSharedWeather();
        void DrawSharedEnemies();
        void DrawEnemyHealth();

        bool open{ false };
        bool focusRequested{ false };

        PartySync::View view;
        std::uint64_t revision{ 0 };
        // Shown until the party's state answers it.
        std::optional<bool> requestedFriendlyFire;
        std::optional<bool> requestedSharedTime;
        std::optional<bool> requestedSharedWeather;
        std::optional<bool> requestedSharedEnemies;
        std::optional<std::uint8_t> requestedEnemyHealth;
        // Under the mouse, sent once on release; a new view does not take it back.
        std::optional<std::uint8_t> draggedEnemyHealth;

        ImVec2 shownMin;
        ImVec2 shownMax;
    };
}
