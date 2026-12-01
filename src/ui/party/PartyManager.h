#pragma once

#include "sync/party/PartySync.h"

#include <imgui.h>

#include <cstdint>
#include <optional>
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
        void DrawFriendlyFire();

        bool open{ false };
        bool focusRequested{ false };

        PartySync::View view;
        std::uint64_t revision{ 0 };
        // Shown until the party's state answers it.
        std::optional<bool> requestedFriendlyFire;

        ImVec2 shownMin;
        ImVec2 shownMax;
    };
}
