#pragma once

#include "protocol/ChatMessage.h"
#include "ui/Window.h"

#include <memory>
#include <optional>

namespace UI
{
    [[nodiscard]] std::unique_ptr<Window> CreatePartyPanel();

    // Frames the panel, in front of the other windows and with its buttons, in this
    // frame's draw. Windows registered before the panel call it.
    void FramePartyPanel(bool a_closeMenu);

    // A member picked for a whisper in the panel's last draw.
    [[nodiscard]] std::optional<Multiplayer::PlayerIdentity> TakePartyPanelWhisper();
    // Whether the leader pressed Preferences in the panel's last draw.
    [[nodiscard]] bool TakePartyPreferencesRequest();

    // As of the panel's last draw.
    [[nodiscard]] bool IsPartyMenuOpen();
    [[nodiscard]] bool IsPartyPanelHovered();
}
