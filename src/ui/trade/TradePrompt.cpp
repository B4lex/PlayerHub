#include "ui/trade/TradePrompt.h"
#include "config/PluginConfig.h"
#include "sync/trade/TradeSync.h"
#include "text/Text.h"
#include "ui/MenuFrame.h"
#include "ui/Theme.h"
#include "ui/WindowManager.h"
#include "ui/widgets/PromptLine.h"

#include <imgui.h>

#include <atomic>
#include <cstdint>

namespace UI
{
    namespace
    {
        using Phase = TradeSession::Phase;

        class TradePrompt final : public Window
        {
        public:
            [[nodiscard]] bool IsFocusKey(std::uint32_t a_key) const override
            {
                const auto phase = TradeSync::GetPhase();
                const auto& controls = Config::Get()->controls;
                return (phase == Phase::kInvited && a_key == controls.acceptInvitationKey)
                    || ((phase == Phase::kInvited || phase == Phase::kInviting)
                        && a_key == controls.declineInvitationKey);
            }

            void OnFocusKey(std::uint32_t a_key) override { pressedKey.store(a_key, std::memory_order_release); }

            void Draw(const WindowInput& a_input) override
            {
                static_cast<void>(TradeSync::CopyView(revision, view));
                if (a_input.focused)
                {
                    Answer();
                    WindowManager::ReleaseFocus(*this);
                }
                if (view.phase != Phase::kRequesting && view.phase != Phase::kInviting && view.phase != Phase::kInvited)
                {
                    return;
                }
                DrawPrompt();
            }

        private:
            void Answer()
            {
                const auto key = pressedKey.exchange(0, std::memory_order_acq_rel);
                // 0 also matches an unbound action.
                if (key == 0)
                {
                    return;
                }
                const auto& controls = Config::Get()->controls;
                if (view.phase == Phase::kInvited && key == controls.acceptInvitationKey)
                {
                    TradeSync::AnswerInvitation(true);
                }
                else if (view.phase == Phase::kInvited && key == controls.declineInvitationKey)
                {
                    TradeSync::AnswerInvitation(false);
                }
                else if (view.phase == Phase::kInviting && key == controls.declineInvitationKey)
                {
                    TradeSync::Cancel(Multiplayer::TradeCloseReason::kCancelled);
                }
            }

            void DrawPrompt()
            {
                const Theme::Scope theme;
                if (MenuFrame::BeginPrompt("##TradePrompt"))
                {
                    DrawContent();
                }
                ImGui::End();
            }

            void DrawContent() const
            {
                using Text::ID;
                const auto& controls = Config::Get()->controls;
                PromptLine message;
                PromptLine hints;
                switch (view.phase)
                {
                    // Requesting looks like inviting so the prompt keeps its size when the server's
                    // answer arrives.
                    case Phase::kRequesting:
                    case Phase::kInviting:
                        message.AddMessage(Text::Get(ID::kTradePromptWaiting), view.peer.name);
                        hints.AddKey(controls.declineInvitationKey, Text::Get(ID::kTradePromptCancel));
                        break;
                    case Phase::kInvited:
                        message.AddMessage(Text::Get(ID::kTradePromptInvited), view.peer.name);
                        hints.AddKey(controls.acceptInvitationKey, Text::Get(ID::kPromptAccept));
                        hints.AddKey(controls.declineInvitationKey, Text::Get(ID::kPromptDecline));
                        break;
                    default:
                        return;
                }

                hints.AddCountdown(view.secondsLeft, TradeSession::kInviteSeconds);
                DrawPromptLines(message, hints);
            }

            TradeSync::View view;
            std::uint64_t revision{ 0 };
            std::atomic<std::uint32_t> pressedKey{ 0 };
        };
    }

    std::unique_ptr<Window> CreateTradePrompt()
    {
        return std::make_unique<TradePrompt>();
    }
}
