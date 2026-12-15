#include "ui/hud/GameView.h"

#include <RE/Skyrim.h>

#include <format>
#include <string>
#include <utility>

namespace UI
{
    namespace
    {
        [[nodiscard]] bool HidesGameView(const RE::IMenu& a_menu)
        {
            return a_menu.menuFlags.any(
                RE::IMenu::Flag::kPausesGame, RE::IMenu::Flag::kUsesMenuContext, RE::IMenu::Flag::kUsesCursor);
        }

        [[nodiscard]] std::string DescribeHidingMenus(RE::UI& a_ui)
        {
            std::string names;
            for (const auto& entry : a_ui.menuMap)
            {
                const auto& menu = entry.second.menu;
                if (menu && menu->OnStack() && HidesGameView(*menu))
                {
                    if (!names.empty())
                    {
                        names += ", ";
                    }
                    names += std::format("{} (flags {:#x})", entry.first.c_str(), menu->menuFlags.underlying());
                }
            }
            return names;
        }

        // Called only while the game is not paused, so the log names menus that hide
        // the HUD layers without pausing it.
        [[nodiscard]] bool IsHidingMenuOpen(RE::UI& a_ui)
        {
            bool hidden = false;
            for (const auto& menu : a_ui.menuStack)
            {
                if (menu && HidesGameView(*menu))
                {
                    hidden = true;
                    break;
                }
            }

            static bool s_wasHidden = false;
            if (const bool wasHidden = std::exchange(s_wasHidden, hidden); hidden && !wasHidden)
            {
                logs::debug("Game view hidden by unpaused menus: {}", DescribeHidingMenus(a_ui));
            }
            return hidden;
        }
    }

    bool IsGameViewShown()
    {
        auto* ui = RE::UI::GetSingleton();
        return ui && ui->IsShowingMenus() && !ui->GameIsPaused() && !IsHidingMenuOpen(*ui)
            && !ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) && !ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME);
    }
}
