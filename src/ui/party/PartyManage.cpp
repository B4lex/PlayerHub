#include "ui/party/PartyManage.h"
#include "sync/party/PartySync.h"
#include "text/Text.h"
#include "ui/party/PartyPanel.h"

#include <cmath>

namespace UI
{
    namespace
    {
        constexpr float kPanelGapFonts = 0.35F;

        constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings
            | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize
            | ImGuiWindowFlags_NoFocusOnAppearing;
    }

    bool PartyManage::IsHovered() const
    {
        return shown
            && (ImGui::IsMouseHoveringRect(shownMin, shownMax, false)
                || (menuOpen && ImGui::IsMouseHoveringRect(menuMin, menuMax, false)));
    }

    void PartyManage::Hide()
    {
        shown = false;
        menuOpen = false;
    }

    void PartyManage::Draw(bool a_closeMenu)
    {
        const auto origin = GetPartyPanelOrigin();
        if (!origin)
        {
            Hide();
            return;
        }
        // The button's edge lines up with the panel's rows.
        ImGui::SetNextWindowPos(
            ImVec2{ origin->x, origin->y - std::floor(kPanelGapFonts * ImGui::GetFontSize()) }, ImGuiCond_Always,
            ImVec2{ 0.0F, 1.0F });
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0.0F, 0.0F });
        const bool visible = ImGui::Begin("##PartyManage", nullptr, kWindowFlags);
        ImGui::PopStyleVar();
        shown = visible;
        menuOpen = false;
        if (visible)
        {
            if (ImGui::Button(Text::GetCString(Text::ID::kPartyManage)))
            {
                ImGui::OpenPopup("##PartyManageMenu");
            }
            shownMin = ImGui::GetItemRectMin();
            shownMax = ImGui::GetItemRectMax();
            ImGui::SetNextWindowPos(ImVec2{ shownMin.x, shownMax.y }, ImGuiCond_Appearing);
            menuOpen = ImGui::BeginPopup("##PartyManageMenu");
            if (menuOpen)
            {
                if (a_closeMenu)
                {
                    ImGui::CloseCurrentPopup();
                }
                if (ImGui::MenuItem(Text::GetCString(Text::ID::kPartyLeave)))
                {
                    PartySync::Leave();
                }
                menuMin = ImGui::GetWindowPos();
                const auto size = ImGui::GetWindowSize();
                menuMax = ImVec2{ menuMin.x + size.x, menuMin.y + size.y };
                ImGui::EndPopup();
            }
        }
        ImGui::End();
    }
}
