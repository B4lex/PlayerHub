#include "ui/party/PartyManager.h"
#include "text/Text.h"
#include "ui/Fonts.h"
#include "ui/widgets/Controls.h"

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
        static_cast<void>(PartySync::CopyView(revision, view));
        if (!view.localLeader)
        {
            Close();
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
        ImGui::SetCursorPos(ImVec2{ right - ImGui::GetFrameHeight(), top });
        if (Controls::IconButton("##PartyManagerClose", Controls::Icon::kClose))
        {
            Close();
        }
    }
}
