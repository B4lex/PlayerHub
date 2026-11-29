#include "ui/party/PartyManage.h"
#include "sync/party/PartySync.h"
#include "text/Text.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace UI::PartyManage
{
    namespace
    {
        float GetButtonWidth(const char* a_label)
        {
            return ImGui::CalcTextSize(a_label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0F;
        }
    }

    bool Draw(bool a_localLeader, float a_width)
    {
        const auto* const manage = Text::GetCString(Text::ID::kPartyManage);
        const auto* const leave = Text::GetCString(a_localLeader ? Text::ID::kPartyDisband : Text::ID::kPartyLeave);
        auto width = GetButtonWidth(leave);
        if (a_localLeader)
        {
            width += GetButtonWidth(manage) + ImGui::GetStyle().ItemSpacing.x;
        }
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0F, std::floor((a_width - width) * 0.5F)));
        bool managed = false;
        if (a_localLeader)
        {
            managed = ImGui::Button(manage);
            ImGui::SameLine();
        }
        if (ImGui::Button(leave))
        {
            PartySync::Leave();
        }
        return managed;
    }
}
