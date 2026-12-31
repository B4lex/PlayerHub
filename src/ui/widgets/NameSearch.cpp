#include "ui/widgets/NameSearch.h"
#include "sync/chat/ChatRoster.h"
#include "ui/chat/ChatStyle.h"
#include "ui/widgets/Controls.h"

#include <imgui.h>

namespace UI
{
    bool NameSearch::Draw(const char* a_id)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ChatStyle::GetChipPadding());
        const bool changed = Controls::SearchField(a_id, text);
        ImGui::PopStyleVar();
        if (changed)
        {
            folded = ChatRoster::FoldName(text.data());
        }
        return changed;
    }

    void NameSearch::Clear()
    {
        text[0] = '\0';
        folded.clear();
    }
}
