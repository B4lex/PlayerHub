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
        // A control's last change. Its value shows for the cooldown, since the party's state
        // answers later and a view for another reason may come first. A switch is disabled meanwhile.
        template <class T>
        struct Change
        {
            static constexpr double kCooldownSeconds = 3.0;

            T value{};
            double until{ 0.0 };

            void Start(T a_value)
            {
                value = a_value;
                until = ImGui::GetTime() + kCooldownSeconds;
            }
            [[nodiscard]] bool IsCoolingDown() const { return ImGui::GetTime() < until; }
            [[nodiscard]] T GetShown(T a_current) const { return IsCoolingDown() ? value : a_current; }
        };

        // A label with a hint, and the cursor left for a control of a_width at the right edge.
        static void BeginRow(Text::ID a_label, const char* a_hint, float a_width);
        // A row with a switch. Returns whether a click started a_change.
        [[nodiscard]] static bool DrawSwitch(
            Text::ID a_label, Text::ID a_hint, const char* a_id, bool a_current, Change<bool>& a_change);
        void DrawFriendlyFire();
        void DrawSharedTime();
        void DrawSharedWeather();
        void DrawSharedEnemies();
        void DrawEnemyHealth();
        void DrawSharedMechanisms();

        bool open{ false };
        bool focusRequested{ false };

        PartySync::View view;
        std::uint64_t revision{ 0 };
        Change<bool> friendlyFire;
        Change<bool> sharedTime;
        Change<bool> sharedWeather;
        Change<bool> sharedEnemies;
        Change<std::uint8_t> enemyHealth;
        Change<bool> sharedMechanisms;
        // Under the mouse, sent once on release; a new view does not take it back.
        std::optional<std::uint8_t> draggedEnemyHealth;

        ImVec2 shownMin;
        ImVec2 shownMax;
    };
}
