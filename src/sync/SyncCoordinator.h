#pragma once

#include <RE/Skyrim.h>

namespace SyncCoordinator
{
    void OnFrame(RE::PlayerCharacter* a_player, float a_delta);

    // A main-loop pass that does not advance the game: paused in a menu, or in the main menu.
    void OnPausedFrame();

    void OnGameSave();

    void QueueLocalFurnitureActivation(RE::FormID a_furnitureRefID, bool a_deferred);

    void QueueLocalActorActivation(RE::FormID a_actorID);
}
