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
            requestedSharedWeatherTime.reset();
        }
        if (!view.localLeader)
        {
            Close();
        }
    }

    bool PartyManager::DrawSwitch(Text::ID a_label, Text::ID a_hint, const char* a_id, bool& a_on)
    {
        const auto& style = ImGui::GetStyle();
        ImGui::Dummy(ImVec2{ 0.0F, style.ItemSpacing.y });
        const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        const auto* hint = Text::GetCString(a_hint);
        ImGui::TextUnformatted(Text::GetCString(a_label));
        ImGui::SetItemTooltip("%s", hint);
        ImGui::SameLine();
        ImGui::SetCursorPosX(right - Controls::GetToggleWidth());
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

    void PartyManager::DrawSharedWeatherTime()
    {
        bool on = requestedSharedWeatherTime.value_or(view.sharedWeatherTime);
        if (DrawSwitch(Text::ID::kPartySharedWeatherTime, Text::ID::kPartySharedWeatherTimeHint,
                "##PartySharedWeatherTime", on))
        {
            requestedSharedWeatherTime = on;
            PartySync::SetSharedWeatherTime(on);
        }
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
        DrawSharedWeatherTime();
    }
}
