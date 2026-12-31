#include "ui/render/WindowFade.h"
#include "ui/Fade.h"
#include "ui/render/Backdrop.h"
#include "ui/render/GPU.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <ranges>
#include <utility>
#include <vector>

namespace UI::WindowFade
{
    namespace
    {
        using TextureView = REX::W32::ID3D11ShaderResourceView;

        struct ShownWindow
        {
            // Dear ImGui keeps every window it created.
            ImGuiWindow* window{ nullptr };
            Fade fade;
        };

        struct ClosedWindow
        {
            // Those displayed below it last. Dear ImGui's own order no longer tells: closing a
            // window focuses the one under it, which brings that one to the front.
            std::vector<ImGuiWindow*> below;
            Fade fade;
            // What `colors` were drawn at.
            float drawnAlpha{ 1.0F };
            std::vector<std::unique_ptr<ImDrawList>> lists;
            // Of every vertex of the lists, so repeated fading adds up no rounding.
            std::vector<ImU32> colors;
        };

        // Both in display order, s_shown as of the last frame.
        std::vector<ShownWindow> s_shown;
        std::vector<ShownWindow> s_nextShown;
        std::vector<ClosedWindow> s_closed;
        // The textures of the last frame's draw data that their owners may free as soon as the
        // window that drew them closes, which is found only in the next frame.
        std::vector<GPU::ComPtr<TextureView>> s_textures;
        std::vector<GPU::ComPtr<TextureView>> s_nextTextures;

        bool IsDisplayed(const ImGuiWindow& a_window)
        {
            return a_window.Active && !a_window.Hidden;
        }

        // The window a popup was opened from; null for any other window.
        ImGuiWindow* GetPopupParent(const ImGuiWindow& a_window)
        {
            return (a_window.Flags & ImGuiWindowFlags_Popup) != 0 && a_window.ParentWindow
                ? a_window.ParentWindow->RootWindow
                : nullptr;
        }

        // The place after a displayed window's last list.
        int FindEnd(const ImGuiWindow& a_window, const ImVector<ImDrawList*>& a_lists)
        {
            auto end = a_lists.find_index(a_window.DrawList) + 1;
            for (const auto* child : a_window.DC.ChildWindows)
            {
                if (IsDisplayed(*child))
                {
                    end = (std::max)(end, FindEnd(*child, a_lists));
                }
            }
            return end;
        }

        // Closing a popup focuses its parent, which brings the parent to the front in the same
        // frame, while the popup is still drawn.
        void KeepOverParent(const ImGuiWindow& a_popup, ImVector<ImDrawList*>& a_lists)
        {
            const auto* parent = GetPopupParent(a_popup);
            const auto first = parent ? a_lists.find_index(a_popup.DrawList) : -1;
            if (first < 0)
            {
                return;
            }
            const auto end = FindEnd(a_popup, a_lists);
            if (const auto parentEnd = FindEnd(*parent, a_lists); end < parentEnd)
            {
                std::rotate(a_lists.begin() + first, a_lists.begin() + end, a_lists.begin() + parentEnd);
            }
        }

        ImU32 ScaleAlpha(ImU32 a_color, float a_scale)
        {
            const auto alpha = static_cast<float>((a_color >> IM_COL32_A_SHIFT) & 0xFF) * a_scale;
            return (a_color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha + 0.5F) << IM_COL32_A_SHIFT);
        }

        void ScaleWindow(const ImGuiWindow& a_window, float a_alpha)
        {
            for (auto& vertex : a_window.DrawList->VtxBuffer)
            {
                vertex.col = ScaleAlpha(vertex.col, a_alpha);
            }
            for (const auto* child : a_window.DC.ChildWindows)
            {
                if (IsDisplayed(*child))
                {
                    ScaleWindow(*child, a_alpha);
                }
            }
        }

        void TakeList(ImDrawList& a_source, ClosedWindow& a_closed)
        {
            if (a_source.VtxBuffer.Size == 0)
            {
                return;
            }
            // Without the shared data, or Dear ImGui would change the list when the font atlas grows.
            auto& list = *a_closed.lists.emplace_back(std::make_unique<ImDrawList>(nullptr));
            list.CmdBuffer.swap(a_source.CmdBuffer);
            list.IdxBuffer.swap(a_source.IdxBuffer);
            list.VtxBuffer.swap(a_source.VtxBuffer);
            // The commands' callback data points into it.
            list._CallbacksDataBuf.swap(a_source._CallbacksDataBuf);
            list.Flags = a_source.Flags;
            for (const auto& vertex : list.VtxBuffer)
            {
                a_closed.colors.push_back(vertex.col);
            }
        }

        // Until its next Begin, a window keeps the draw list and children it had when it was
        // last drawn.
        void TakeWindow(const ImGuiWindow& a_window, ClosedWindow& a_closed)
        {
            TakeList(*a_window.DrawList, a_closed);
            for (const auto* child : a_window.DC.ChildWindows)
            {
                if (child->WasActive && !child->Hidden)
                {
                    TakeWindow(*child, a_closed);
                }
            }
        }

        void Close(std::vector<ShownWindow>::const_iterator a_shown)
        {
            auto* const window = a_shown->window;
            // A window hidden for a pass has already begun again.
            if (window->Active)
            {
                return;
            }
            const auto alpha = a_shown->fade.Get();
            ClosedWindow closed{ .fade = Fade{ alpha }, .drawnAlpha = alpha };
            if (auto* blur = Backdrop::BlurPopup(*window, alpha))
            {
                TakeList(*blur, closed);
            }
            TakeWindow(*window, closed);
            if (closed.lists.empty())
            {
                return;
            }
            for (auto below = s_shown.cbegin(); below != a_shown; ++below)
            {
                closed.below.push_back(below->window);
            }
            for (auto* parent = GetPopupParent(*window); parent; parent = GetPopupParent(*parent))
            {
                closed.below.push_back(parent);
            }
            const auto over = std::ranges::find_if(s_closed,
                [window](const ClosedWindow& a_other) { return std::ranges::contains(a_other.below, window); });
            s_closed.insert(over, std::move(closed));
        }

        // Dear ImGui destroys an atlas texture the frame after it replaced it.
        bool HasCurrentAtlas(const ClosedWindow& a_closed)
        {
            const auto* current = ImGui::GetIO().Fonts->TexData;
            return std::ranges::all_of(a_closed.lists, [current](const auto& a_list) {
                return std::all_of(
                    a_list->CmdBuffer.begin(), a_list->CmdBuffer.end(), [current](const ImDrawCmd& a_command) {
                        return !a_command.TexRef._TexData || a_command.TexRef._TexData == current;
                    });
            });
        }

        void AddClosed(const ClosedWindow& a_closed, ImDrawData& a_drawData)
        {
            auto& lists = a_drawData.CmdLists;
            auto place = lists.find_index(ImGui::GetBackgroundDrawList()) + 1;
            for (const auto* window : a_closed.below)
            {
                if (IsDisplayed(*window))
                {
                    place = (std::max)(place, FindEnd(*window, lists));
                }
            }
            const auto scale = a_closed.fade.Get() / a_closed.drawnAlpha;
            const auto* color = a_closed.colors.data();
            for (const auto& list : a_closed.lists)
            {
                for (auto& vertex : list->VtxBuffer)
                {
                    vertex.col = ScaleAlpha(*color++, scale);
                }
                lists.insert(lists.begin() + place++, list.get());
                a_drawData.TotalVtxCount += list->VtxBuffer.Size;
                a_drawData.TotalIdxCount += list->IdxBuffer.Size;
            }
        }

        void HoldTextures(const ImDrawData& a_drawData)
        {
            for (const auto* list : a_drawData.CmdLists)
            {
                for (const auto& command : list->CmdBuffer)
                {
                    const auto& texture = command.TexRef;
                    if (texture._TexData || texture._TexID == ImTextureID_Invalid)
                    {
                        continue;
                    }
                    auto* view = reinterpret_cast<TextureView*>(static_cast<std::uintptr_t>(texture._TexID));
                    if (!std::ranges::contains(s_nextTextures, view, &GPU::ComPtr<TextureView>::Get))
                    {
                        s_nextTextures.emplace_back(view);
                    }
                }
            }
            s_textures.swap(s_nextTextures);
            s_nextTextures.clear();
        }
    }

    void Apply(ImDrawData& a_drawData)
    {
        for (auto shown = s_shown.cbegin(); shown != s_shown.cend(); ++shown)
        {
            if (!IsDisplayed(*shown->window))
            {
                Close(shown);
            }
        }

        s_nextShown.clear();
        // Dear ImGui draws every tooltip over the other windows, whatever their order.
        for (const auto tooltip : { ImGuiWindowFlags_None, ImGuiWindowFlags_Tooltip })
        {
            for (auto* const window : ImGui::GetCurrentContext()->Windows)
            {
                // A child is drawn and faded with its parent.
                if (!IsDisplayed(*window) || (window->Flags & ImGuiWindowFlags_ChildWindow) != 0
                    || (window->Flags & ImGuiWindowFlags_Tooltip) != tooltip)
                {
                    continue;
                }
                KeepOverParent(*window, a_drawData.CmdLists);
                const auto last = std::ranges::find(s_shown, window, &ShownWindow::window);
                auto& shown = s_nextShown.emplace_back(last != s_shown.end() ? *last : ShownWindow{ .window = window });
                if (shown.fade.Get() < 1.0F && shown.fade.Advance(true) < 1.0F)
                {
                    ScaleWindow(*window, shown.fade.Get());
                }
            }
        }
        s_shown.swap(s_nextShown);

        for (auto& closed : s_closed)
        {
            closed.fade.Advance(false);
        }
        std::erase_if(s_closed,
            [](const ClosedWindow& a_closed) { return a_closed.fade.Get() <= 0.0F || !HasCurrentAtlas(a_closed); });
        // From the top, so that of two in the same place the lower one goes under the other.
        for (const auto& closed : s_closed | std::views::reverse)
        {
            AddClosed(closed, a_drawData);
        }
        HoldTextures(a_drawData);
    }

    float GetAlpha(const ImGuiWindow& a_window)
    {
        const auto shown = std::ranges::find(s_shown, &a_window, &ShownWindow::window);
        return shown != s_shown.end() ? shown->fade.Get() : 1.0F;
    }

    void Detach(const char* a_name)
    {
        const auto shown = std::ranges::find(s_shown, ImGui::FindWindowByName(a_name), &ShownWindow::window);
        if (shown == s_shown.end() || shown->window->Active)
        {
            return;
        }
        Close(shown);
        s_shown.erase(shown);
    }
}
