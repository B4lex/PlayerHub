#include "ui/party/PartyPrompt.h"
#include "config/PluginConfig.h"
#include "sync/party/PartySync.h"
#include "sync/trade/TradeSync.h"
#include "text/Text.h"
#include "ui/MenuFrame.h"
#include "ui/Theme.h"
#include "ui/WindowManager.h"
#include "ui/widgets/PromptLine.h"

#include <imgui.h>

#include <atomic>
#include <cmath>
#include <cstdint>

namespace UI
{
    namespace
    {
        // The trade prompt shares the answer keys and the place under the compass, so an
        // invitation waits while a trade is under way.
        [[nodiscard]] bool IsShown()
        {
            return PartySync::HasInvitation() && TradeSync::GetPhase() == TradeSession::Phase::kIdle;
        }

        class PartyPrompt final : public Window
        {
        public:
            [[nodiscard]] bool IsFocusKey(std::uint32_t a_key) const override
            {
                const auto& controls = Config::Get()->controls;
                return IsShown() && (a_key == controls.acceptInvitationKey || a_key == controls.declineInvitationKey);
            }

            void OnFocusKey(std::uint32_t a_key) override { pressedKey.store(a_key, std::memory_order_release); }

            void Draw(const WindowInput& a_input) override
            {
                static_cast<void>(PartySync::CopyView(revision, view));
                if (a_input.focused)
                {
                    Answer();
                    WindowManager::ReleaseFocus(*this);
                }
                if (!view.invitation || TradeSync::GetPhase() != TradeSession::Phase::kIdle)
                {
                    return;
                }
                const Theme::Scope theme;
                if (MenuFrame::BeginPrompt("##PartyPrompt"))
                {
                    DrawContent();
                }
                ImGui::End();
            }

        private:
            void Answer()
            {
                const auto key = pressedKey.exchange(0, std::memory_order_acq_rel);
                // 0 also matches an unbound action.
                if (key == 0 || !view.invitation)
                {
                    return;
                }
                const auto& controls = Config::Get()->controls;
                if (key == controls.acceptInvitationKey)
                {
                    PartySync::AnswerInvitation(true);
                }
                else if (key == controls.declineInvitationKey)
                {
                    PartySync::AnswerInvitation(false);
                }
            }

            void DrawContent() const
            {
                using Text::ID;
                using Tone = PromptLine::Tone;
                const auto& controls = Config::Get()->controls;
                PromptLine message;
                PromptLine hints;
                message.AddMessage(Text::Get(ID::kPartyPromptInvited), view.invitation->sender.name);
                hints.AddKey(controls.acceptInvitationKey, Text::Get(ID::kPromptAccept));
                hints.AddKey(controls.declineInvitationKey, Text::Get(ID::kPromptDecline));
                // Short enough for the small-string buffer, so no allocation per frame.
                const auto seconds = Text::Format(ID::kPromptSeconds, view.invitation->secondsLeft);
                const auto longest = Text::Format(
                    ID::kPromptSeconds, static_cast<std::uint32_t>(std::ceil(PartySync::kInviteSeconds)));
                hints.Add(seconds, Tone::kDisabled, hints.IsEmpty() ? 0.0F : ImGui::GetStyle().ItemSpacing.x,
                    ImGui::CalcTextSize(longest.c_str()).x);
                DrawPromptLines(message, hints);
            }

            PartySync::View view;
            std::uint64_t revision{ 0 };
            std::atomic<std::uint32_t> pressedKey{ 0 };
        };
    }

    std::unique_ptr<Window> CreatePartyPrompt()
    {
        return std::make_unique<PartyPrompt>();
    }
}
