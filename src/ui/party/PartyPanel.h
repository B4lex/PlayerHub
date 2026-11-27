#pragma once

#include "ui/Window.h"

#include <imgui.h>

#include <memory>
#include <optional>

namespace UI
{
    [[nodiscard]] std::unique_ptr<Window> CreatePartyPanel();

    // The screen position of the panel's first row in this frame's draw, while the panel
    // shows. Windows registered after the panel read it.
    [[nodiscard]] std::optional<ImVec2> GetPartyPanelOrigin();
}
