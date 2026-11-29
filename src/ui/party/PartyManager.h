#pragma once

#include "sync/party/PartySync.h"

#include <imgui.h>

#include <cstdint>
#include <utility>

namespace UI
{
    class PartyManager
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
        bool open{ false };
        bool focusRequested{ false };

        PartySync::View view;
        std::uint64_t revision{ 0 };

        ImVec2 shownMin;
        ImVec2 shownMax;
    };
}
