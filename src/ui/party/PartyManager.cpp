#include "ui/party/PartyManager.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/widgets/Controls.h"

#include <algorithm>
#include <cmath>

namespace UI
{
    namespace
    {
        constexpr ImVec2 kSizeFonts{ 26.0F, 22.0F };
        constexpr float kTitleScale = 1.25F;
        constexpr float kSliderFonts = 7.0F;
        constexpr int kEnemyHealthStep = 5;
    }

    ImVec2 PartyManager::GetSize()
    {
        const auto fontSize = ImGui::GetFontSize();
        return ImVec2{ std::floor(kSizeFonts.x * fontSize), std::floor(kSizeFonts.y * fontSize) };
    }

    bool PartyManager::IsHovered() const
    {
        return open && ImGui::IsMouseHoveringRect(shownMin, shownMax, false);
    }

    void PartyManager::Open()
    {
        open = true;
        focusRequested = true;
    }

    void PartyManager::Close()
    {
        open = false;
        focusRequested = false;
        draggedEnemyHealth.reset();
    }

    void PartyManager::Refresh()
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

    void PartyManager::BeginRow(Text::ID a_label, const char* a_hint, float a_width)
    {
        ImGui::Dummy(ImVec2{ 0.0F, ImGui::GetStyle().ItemSpacing.y });
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(Text::GetCString(a_label));
        ImGui::SetItemTooltip("%s", a_hint);
        ImGui::SameLine();
        ImGui::SetCursorPosX(right - a_width);
    }

    bool PartyManager::DrawSwitch(Text::ID a_label, Text::ID a_hint, const char* a_id, bool& a_on)
    {
        const auto* hint = Text::GetCString(a_hint);
        BeginRow(a_label, hint, Controls::GetToggleWidth());
        const bool changed = Controls::Toggle(a_id, a_on);
        ImGui::SetItemTooltip("%s", hint);
        return changed;
    }

    void PartyManager::DrawFriendlyFire()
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
        }
    }

    void PartyManager::DrawSharedTime()
    {
        bool on = requestedSharedTime.value_or(view.sharedTime);
        if (DrawSwitch(Text::ID::kPartySyncTimeOfDay, Text::ID::kPartySyncTimeOfDayHint, "##PartySharedTime", on))
        {
            requestedSharedTime = on;
            PartySync::SetSharedTime(on);
        }
    }

    void PartyManager::DrawSharedWeather()
    {
        bool on = requestedSharedWeather.value_or(view.sharedWeather);
        if (DrawSwitch(Text::ID::kPartySyncWeather, Text::ID::kPartySyncWeatherHint, "##PartySharedWeather", on))
        {
            requestedSharedWeather = on;
            PartySync::SetSharedWeather(on);
        }
    }

    void PartyManager::DrawSharedEnemies()
    {
        bool on = requestedSharedEnemies.value_or(view.sharedEnemies);
        if (DrawSwitch(Text::ID::kPartySyncEnemies, Text::ID::kPartySyncEnemiesHint, "##PartySharedEnemies", on))
        {
            requestedSharedEnemies = on;
            PartySync::SetSharedEnemies(on);
        }
    }

    void PartyManager::DrawEnemyHealth()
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
        }
        ImGui::SetItemTooltip("%s", hint);
    }

    void PartyManager::Draw()
    {
        const auto& style = ImGui::GetStyle();
        shownMin = ImGui::GetWindowPos();
        const auto windowSize = ImGui::GetWindowSize();
        shownMax = ImVec2{ shownMin.x + windowSize.x, shownMin.y + windowSize.y };

        const auto top = ImGui::GetCursorPosY();
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::PushFont(Fonts::GetHeading(), style.FontSizeBase * kTitleScale);
        ImGui::TextUnformatted(Text::GetCString(Text::ID::kPartyManageTitle));
        ImGui::PopFont();
        const auto titleBottom = ImGui::GetCursorPosY();
        ImGui::SetCursorPos(ImVec2{ right - ImGui::GetFrameHeight(), top });
        if (Controls::IconButton("##PartyManagerClose", Controls::Icon::kClose))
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
