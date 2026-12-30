#pragma once

namespace GameSession
{
    void SetInGame(bool a_inGame);
    [[nodiscard]] bool IsInGame();
    [[nodiscard]] bool IsSaving();
}
