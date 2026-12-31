#include "ui/party/PartyPreferences.h"
#include "config/PluginConfig.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/widgets/Controls.h"

#include <cmath>
#include <format>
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
        static_cast<void>(PartySync::CopyView(revision, view));
        if (!view.localLeader)
        {
            Close();
        }
    }

    void PartyPreferences::BeginRow(Text::ID a_label, const char* a_hint, float a_width)
    {
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(Text::GetCString(a_label));
        ImGui::SetItemTooltip("%s", a_hint);
        ImGui::SameLine();
        ImGui::SetCursorPosX(right - a_width);
    }

    bool PartyPreferences::DrawSwitch(
        Text::ID a_label, Text::ID a_hint, const char* a_id, bool a_current, Change<bool>& a_change)
    {
        const auto* hint = Text::GetCString(a_hint);
        BeginRow(a_label, hint, Controls::GetToggleWidth());
        bool on = a_change.GetShown(a_current);
        ImGui::BeginDisabled(a_change.IsCoolingDown());
        const bool changed = Controls::Toggle(a_id, on);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", hint);
        if (changed)
        {
            a_change.Start(on);
        }
        return changed;
    }

    void PartyPreferences::DrawFriendlyFire()
    {
        if (view.friendlyFire == Multiplayer::FriendlyFire::kUnavailable)
        {
            return;
        }
        Controls::GroupHeading(Text::Get(Text::ID::kPartyGroupOther), true);
        if (DrawSwitch(Text::ID::kPartyFriendlyFire, Text::ID::kPartyFriendlyFireHint, "##PartyFriendlyFire",
                view.friendlyFire == Multiplayer::FriendlyFire::kOn, friendlyFire))
        {
            PartySync::SetFriendlyFire(friendlyFire.value);
            SavePreference(&Config::PartyPreferences::friendlyFire, friendlyFire.value);
        }
    }

    void PartyPreferences::DrawSharedTime()
    {
        if (DrawSwitch(Text::ID::kPartySyncTimeOfDay, Text::ID::kPartySyncTimeOfDayHint, "##PartySharedTime",
                view.sharedTime, sharedTime))
        {
            PartySync::SetSharedTime(sharedTime.value);
            SavePreference(&Config::PartyPreferences::sharedTime, sharedTime.value);
        }
    }

    void PartyPreferences::DrawSharedWeather()
    {
        if (DrawSwitch(Text::ID::kPartySyncWeather, Text::ID::kPartySyncWeatherHint, "##PartySharedWeather",
                view.sharedWeather, sharedWeather))
        {
            PartySync::SetSharedWeather(sharedWeather.value);
            SavePreference(&Config::PartyPreferences::sharedWeather, sharedWeather.value);
        }
    }

    void PartyPreferences::DrawSharedMechanisms()
    {
        if (DrawSwitch(Text::ID::kPartySyncDoors, Text::ID::kPartySyncDoorsHint, "##PartySharedMechanisms",
                view.sharedMechanisms, sharedMechanisms))
        {
            PartySync::SetSharedMechanisms(sharedMechanisms.value);
            SavePreference(&Config::PartyPreferences::sharedMechanisms, sharedMechanisms.value);
        }
    }

    void PartyPreferences::DrawSharedEnemies()
    {
        if (DrawSwitch(Text::ID::kPartySyncEnemies, Text::ID::kPartySyncEnemiesHint, "##PartySharedEnemies",
                view.sharedEnemies, sharedEnemies))
        {
            PartySync::SetSharedEnemies(sharedEnemies.value);
            SavePreference(&Config::PartyPreferences::sharedEnemies, sharedEnemies.value);
        }
    }

    void PartyPreferences::DrawEnemyHealth()
    {
        if (!sharedEnemies.GetShown(view.sharedEnemies))
        {
            draggedEnemyHealth.reset();
            return;
        }
        const auto* hint = Text::GetCString(Text::ID::kPartyEnemyHealthHint);
        const auto width = std::round(kSliderFonts * ImGui::GetFontSize());
        BeginRow(Text::ID::kPartyEnemyHealth, hint, width);
        ImGui::SetNextItemWidth(width);
        const auto current = enemyHealth.GetShown(view.enemyHealth);
        const int percent = draggedEnemyHealth.value_or(current);
        // Counts steps, since Dear ImGui draws a slider over percents at the mouse, before any rounding here.
        // Without typed input, which would take a step's number.
        int step = (percent + kEnemyHealthStep / 2) / kEnemyHealthStep;
        const auto label = std::format("+{}%%", percent);
        if (ImGui::SliderInt("##PartyEnemyHealth", &step, 0, Multiplayer::kMaximumEnemyHealth / kEnemyHealthStep,
                label.c_str(), ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput))
        {
            draggedEnemyHealth = static_cast<std::uint8_t>(step * kEnemyHealthStep);
        }
        ImGui::SetItemTooltip("%s", hint);
        if (draggedEnemyHealth && !ImGui::IsItemActive())
        {
            const auto released = *std::exchange(draggedEnemyHealth, std::nullopt);
            if (released != current)
            {
                enemyHealth.Start(released);
                PartySync::SetEnemyHealth(released);
                SavePreference<std::uint32_t>(&Config::PartyPreferences::enemyHealth, released);
            }
        }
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
        const auto titleHeight = ImGui::GetTextLineHeight();
        ImGui::PopFont();
        const auto titleBottom = ImGui::GetCursorPosY();
        // Centered on the title, whose height alone places the rule under them.
        ImGui::SetCursorPos(ImVec2{
            right - ImGui::GetFrameHeight(), top + std::floor((titleHeight - ImGui::GetFrameHeight()) * 0.5F) });
        if (Controls::IconButton("##PartyPreferencesClose", Controls::Icon::kClose))
        {
            Close();
        }
        ImGui::SetCursorPosY(titleBottom);
        Controls::Rule();
        Controls::GroupHeading(Text::Get(Text::ID::kPartyGroupEnemies), false);
        DrawSharedEnemies();
        DrawEnemyHealth();
        Controls::GroupHeading(Text::Get(Text::ID::kPartyGroupWorld), true);
        DrawSharedTime();
        DrawSharedWeather();
        DrawSharedMechanisms();
        DrawFriendlyFire();
    }
}
