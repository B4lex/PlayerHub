#pragma once

namespace UI
{
    // The world is on screen with the HUD: no menu that pauses the game, takes input, or shows the cursor,
    // dialogue, or character creation.
    [[nodiscard]] bool IsGameViewShown();
}
