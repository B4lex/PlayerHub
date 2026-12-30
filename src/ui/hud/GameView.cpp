#include "ui/hud/GameView.h"

#include <RE/Skyrim.h>

namespace UI
{
    namespace
    {
        [[nodiscard]] bool HidesGameView(const RE::IMenu& a_menu)
        {
            return a_menu.menuFlags.any(
                RE::IMenu::Flag::kPausesGame, RE::IMenu::Flag::kUsesMenuContext, RE::IMenu::Flag::kUsesCursor);
        }

        [[nodiscard]] bool IsHidingMenuOpen(RE::UI& a_ui)
        {
            for (const auto& menu : a_ui.menuStack)
            {
                if (menu && HidesGameView(*menu))
                {
                    return true;
                }
            }
            return false;
        }
    }

    bool IsGameViewShown()
    {
        auto* ui = RE::UI::GetSingleton();
        return ui && ui->IsShowingMenus() && !ui->GameIsPaused() && !IsHidingMenuOpen(*ui)
            && !ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) && !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
    }
}
