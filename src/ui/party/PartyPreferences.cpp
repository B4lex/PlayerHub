#include "ui/party/PartyPreferences.h"
#include "config/PluginConfig.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/widgets/Controls.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace UI
{
    namespace
    {
        constexpr ImVec2 kSizeFonts{ 26.0F, 22.0F };
        constexpr float kTitleScale = 1.25F;
        constexpr float kSliderFonts = 7.0F;
        constexpr int kEnemyHealthStep = Config::PartyPreferences::kEnemyHealthStep;

        template <class T>
        void SavePreference(T Config::PartyPreferences::* a_preference, T a_value)
        {
            const auto live = Config::Get();
            if (live->partyPreferences.*a_preference == a_value)
            {
                return;
            }
            auto config = *live;
            config.partyPreferences.*a_preference = a_value;
            // A failed save is logged there; the party still gets the setting.
            static_cast<void>(Config::Apply(std::move(config)));
        }
    }

    ImVec2 PartyPreferences::GetSize()
    {
        const auto fontSize = ImGui::GetFontSize();
        return ImVec2{ std::floor(kSizeFonts.x * fontSize), std::floor(kSizeFonts.y * fontSize) };
    }

    bool PartyPreferences::IsHovered() const
    {
        return open && ImGui::IsMouseHoveringRect(shownMin, shownMax, false);
    }

    void PartyPreferences::Open()
    {
        open = true;
        focusRequested = true;
    }

    void PartyPreferences::Close()
    {
        open = false;
        focusRequested = false;
        draggedEnemyHealth.reset();
    }

    void PartyPreferences::Refresh()
    {
        if (!open)
        {
            return;
        }
        if (PartySync::CopyView(revision, view))
        {
            requestedFriendlyFire.reset();
            requestedSharedTime.reset();
            requestedSharedWeather.reset();
            requestedSharedEnemies.reset();
            requestedEnemyHealth.reset();
        }
        if (!view.localLeader)
        {
            Close();
        }
    }

    void PartyPreferences::BeginRow(Text::ID a_label, const char* a_hint, float a_width)
    {
        ImGui::Dummy(ImVec2{ 0.0F, ImGui::GetStyle().ItemSpacing.y });
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(Text::GetCString(a_label));
        ImGui::SetItemTooltip("%s", a_hint);
        ImGui::SameLine();
        ImGui::SetCursorPosX(right - a_width);
    }

    bool PartyPreferences::DrawSwitch(Text::ID a_label, Text::ID a_hint, const char* a_id, bool& a_on)
    {
        const auto* hint = Text::GetCString(a_hint);
        BeginRow(a_label, hint, Controls::GetToggleWidth());
        const bool changed = Controls::Toggle(a_id, a_on);
        ImGui::SetItemTooltip("%s", hint);
        return changed;
    }

    void PartyPreferences::DrawFriendlyFire()
    {
        if (view.friendlyFire == Multiplayer::FriendlyFire::kUnavailable)
        {
            return;
        }
        bool on = requestedFriendlyFire.value_or(view.friendlyFire == Multiplayer::FriendlyFire::kOn);
        if (DrawSwitch(Text::ID::kPartyFriendlyFire, Text::ID::kPartyFriendlyFireHint, "##PartyFriendlyFire", on))
        {
            requestedFriendlyFire = on;
            PartySync::SetFriendlyFire(on);
            SavePreference(&Config::PartyPreferences::friendlyFire, on);
        }
    }

    void PartyPreferences::DrawSharedTime()
    {
        bool on = requestedSharedTime.value_or(view.sharedTime);
        if (DrawSwitch(Text::ID::kPartySyncTimeOfDay, Text::ID::kPartySyncTimeOfDayHint, "##PartySharedTime", on))
        {
            requestedSharedTime = on;
            PartySync::SetSharedTime(on);
            SavePreference(&Config::PartyPreferences::sharedTime, on);
        }
    }

    void PartyPreferences::DrawSharedWeather()
    {
        bool on = requestedSharedWeather.value_or(view.sharedWeather);
        if (DrawSwitch(Text::ID::kPartySyncWeather, Text::ID::kPartySyncWeatherHint, "##PartySharedWeather", on))
        {
            requestedSharedWeather = on;
            PartySync::SetSharedWeather(on);
            SavePreference(&Config::PartyPreferences::sharedWeather, on);
        }
    }

    void PartyPreferences::DrawSharedEnemies()
    {
        bool on = requestedSharedEnemies.value_or(view.sharedEnemies);
        if (DrawSwitch(Text::ID::kPartySyncEnemies, Text::ID::kPartySyncEnemiesHint, "##PartySharedEnemies", on))
        {
            requestedSharedEnemies = on;
            PartySync::SetSharedEnemies(on);
            SavePreference(&Config::PartyPreferences::sharedEnemies, on);
        }
    }

    void PartyPreferences::DrawEnemyHealth()
    {
        if (!requestedSharedEnemies.value_or(view.sharedEnemies))
        {
            draggedEnemyHealth.reset();
            return;
        }
        const auto* hint = Text::GetCString(Text::ID::kPartyEnemyHealthHint);
        const auto width = std::round(kSliderFonts * ImGui::GetFontSize());
        BeginRow(Text::ID::kPartyEnemyHealth, hint, width);
        ImGui::SetNextItemWidth(width);
        int percent = draggedEnemyHealth.value_or(requestedEnemyHealth.value_or(view.enemyHealth));
        if (ImGui::SliderInt("##PartyEnemyHealth", &percent, 0, Multiplayer::kMaximumEnemyHealth, "+%d%%",
                ImGuiSliderFlags_AlwaysClamp))
        {
            draggedEnemyHealth = static_cast<std::uint8_t>(
                (percent + kEnemyHealthStep / 2) / kEnemyHealthStep * kEnemyHealthStep);
        }
        // The server takes one change of the settings a second.
        if (draggedEnemyHealth && !ImGui::IsItemActive())
        {
            requestedEnemyHealth = std::exchange(draggedEnemyHealth, std::nullopt);
            PartySync::SetEnemyHealth(*requestedEnemyHealth);
            SavePreference<std::uint32_t>(&Config::PartyPreferences::enemyHealth, *requestedEnemyHealth);
        }
        ImGui::SetItemTooltip("%s", hint);
    }

    void PartyPreferences::Draw()
    {
        const auto& style = ImGui::GetStyle();
        shownMin = ImGui::GetWindowPos();
        const auto windowSize = ImGui::GetWindowSize();
        shownMax = ImVec2{ shownMin.x + windowSize.x, shownMin.y + windowSize.y };

        const auto top = ImGui::GetCursorPosY();
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::PushFont(Fonts::GetHeading(), style.FontSizeBase * kTitleScale);
        ImGui::TextUnformatted(Text::GetCString(Text::ID::kPartyPreferencesTitle));
        ImGui::PopFont();
        const auto titleBottom = ImGui::GetCursorPosY();
        ImGui::SetCursorPos(ImVec2{ right - ImGui::GetFrameHeight(), top });
        if (Controls::IconButton("##PartyPreferencesClose", Controls::Icon::kClose))
        {
            Close();
        }
        ImGui::SetCursorPosY((std::max)(titleBottom, ImGui::GetCursorPosY()));
        DrawFriendlyFire();
        DrawSharedTime();
        DrawSharedWeather();
        DrawSharedEnemies();
        DrawEnemyHealth();
    }
}
