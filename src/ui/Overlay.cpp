#include "ui/Overlay.h"
#include "config/PluginConfig.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "text/Text.h"
#include "ui/Cursor.h"
#include "ui/Fonts.h"
#include "ui/InputLanguage.h"
#include "ui/MenuFrame.h"
#include "ui/WindowManager.h"
#include "ui/chat/ChatWindow.h"
#include "ui/chat/WorldPlayerMenu.h"
#include "ui/hud/DisplayNameHint.h"
#include "ui/hud/NameplateLayer.h"
#include "ui/hud/NoticeStack.h"
#include "ui/hud/StatusPanel.h"
#include "ui/hud/TimeBreakdownPanel.h"
#include "ui/hud/VoiceIndicator.h"
#include "ui/preview/ItemPreview.h"
#include "ui/render/Backdrop.h"
#include "ui/render/GPU.h"
#include "ui/render/WindowFade.h"
#include "ui/settings/SettingsWindow.h"
#include "ui/party/PartyPanel.h"
#include "ui/party/PartyPrompt.h"
#include "ui/trade/TradePrompt.h"
#include "ui/trade/TradeWindow.h"

#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace UI::Overlay
{
    namespace
    {
        constexpr float kReferenceScreenHeight = 1080.0F;
        constexpr float kMinimumScale = 0.5F;
        constexpr float kBaseFontSize = 16.0F;

        bool initialized = false;
        bool initializationFailed = false;
        ImGuiStyle baseStyle;
        float appliedScale = 0.0F;
        std::optional<std::uint64_t> appliedLanguageRevision;

        // Empty draw data still costs the DX11 backend's buffer maps and state
        // backup, and the output merger swap around it.
        bool HasWork(const ImDrawData& a_drawData)
        {
            if (a_drawData.TotalVtxCount > 0)
            {
                return true;
            }
            return a_drawData.Textures
                && std::ranges::any_of(*a_drawData.Textures,
                    [](const ImTextureData* a_texture) {
                        return a_texture->Status == ImTextureStatus_WantCreate
                            || a_texture->Status == ImTextureStatus_WantUpdates
                            || a_texture->Status == ImTextureStatus_WantDestroy;
                    });
        }

        void ApplyLanguage()
        {
            const auto revision = Config::GetRevision();
            if (revision == appliedLanguageRevision)
            {
                return;
            }
            appliedLanguageRevision = revision;
            Text::Select(Config::Get()->ui.language);
        }

        bool Initialize(RE::BSGraphics::RendererData& a_data)
        {
            const auto& window = a_data.renderWindows[0];
            if (!a_data.forwarder || !a_data.context || !window.hWnd)
            {
                return false;
            }

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();

            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            // Skyrim reads the mouse through DirectInput as relative motion.
            io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;

            // Before the fonts, whose order follows the language.
            Text::Initialize();
            ApplyLanguage();
            Fonts::Load(*io.Fonts, kBaseFontSize);
            MenuFrame::Load();

            ImGui::StyleColorsDark();
            auto& style = ImGui::GetStyle();
            style.FontSizeBase = kBaseFontSize;
            style.WindowRounding = 4.0F;
            style.WindowBorderSize = 0.0F;
            baseStyle = style;

            if (!ImGui_ImplWin32_Init(window.hWnd))
            {
                logs::error("UI overlay: ImGui Win32 backend initialization failed");
                ImGui::DestroyContext();
                initializationFailed = true;
                return false;
            }

            if (!ImGui_ImplDX11_Init(reinterpret_cast<::ID3D11Device*>(a_data.forwarder),
                    reinterpret_cast<::ID3D11DeviceContext*>(a_data.context)))
            {
                logs::error("UI overlay: ImGui DirectX 11 backend initialization failed");
                ImGui_ImplWin32_Shutdown();
                ImGui::DestroyContext();
                initializationFailed = true;
                return false;
            }

            initialized = true;
            logs::debug("UI overlay: initialized Dear ImGui {}", IMGUI_VERSION);
            return true;
        }

        void ApplyScale(float a_displayHeight)
        {
            const auto userScale = static_cast<float>(Config::Get()->ui.scale) * 0.01F;
            const auto scale = (std::max)(a_displayHeight / kReferenceScreenHeight, kMinimumScale) * userScale;
            if (scale == appliedScale)
            {
                return;
            }

            appliedScale = scale;
            auto& style = ImGui::GetStyle();
            style = baseStyle;
            style.ScaleAllSizes(scale);
            style.FontScaleMain = scale;
        }

        void DrawFrame()
        {
            if (initializationFailed)
            {
                return;
            }

            const auto renderer = RE::BSGraphics::Renderer::GetSingleton();
            if (!renderer)
            {
                return;
            }

            auto& data = renderer->GetRuntimeData();
            const auto& window = data.renderWindows[0];
            auto* const frameTarget = GPU::GetFrameTarget();
            if (!window.swapChain || !frameTarget || (!initialized && !Initialize(data)))
            {
                return;
            }

            REX::W32::DXGI_SWAP_CHAIN_DESC swapChainDesc{};
            if (window.swapChain->GetDesc(&swapChainDesc) < 0 || swapChainDesc.bufferDesc.width == 0
                || swapChainDesc.bufferDesc.height == 0)
            {
                return;
            }

            // Renders onto the finished frame, so it goes before the overlay draws.
            ItemPreview::Update();
            Backdrop::Update();

            float wheelSteps = 0.0F;
            {
                PROFILE_SCOPE("Overlay new frame");
                PLUGIN_TIME_STAGE("New frame");
                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                // The Win32 backend uses the client rectangle, which can differ from
                // the back buffer when Skyrim renders at another resolution.
                auto& io = ImGui::GetIO();
                io.DisplaySize = ImVec2{ static_cast<float>(swapChainDesc.bufferDesc.width),
                    static_cast<float>(swapChainDesc.bufferDesc.height) };
                ApplyScale(io.DisplaySize.y);
                Cursor::PlaceTooltips(ImGui::GetStyle());
                ApplyLanguage();
                Fonts::Update(*io.Fonts, kBaseFontSize);
                wheelSteps = InputCapture::ForwardToImGui();
                ImGui::NewFrame();
            }
            {
                PROFILE_SCOPE("Overlay windows");
                PLUGIN_TIME_STAGE("Windows");
                WindowManager::DrawAll(wheelSteps);
                Cursor::Draw();
                ImGui::Render();
                WindowFade::Apply(*ImGui::GetDrawData());
            }
            auto& drawData = *ImGui::GetDrawData();
            if (!HasWork(drawData))
            {
                return;
            }
            PROFILE_SCOPE("Overlay render");
            PLUGIN_TIME_STAGE("Render");
            Backdrop::BlurPopups(drawData);

            // The DX11 backend restores the pipeline state it changes, except the
            // output merger, so target the frame and restore it here.
            REX::W32::ID3D11RenderTargetView* previousTarget = nullptr;
            REX::W32::ID3D11DepthStencilView* previousDepthStencil = nullptr;
            data.context->OMGetRenderTargets(1, &previousTarget, &previousDepthStencil);

            data.context->OMSetRenderTargets(1, &frameTarget, nullptr);
            ImGui_ImplDX11_RenderDrawData(&drawData);
            data.context->OMSetRenderTargets(1, &previousTarget, previousDepthStencil);

            if (previousTarget)
            {
                previousTarget->Release();
            }
            if (previousDepthStencil)
            {
                previousDepthStencil->Release();
            }
        }

        struct RendererEndHook
        {
            // Replaces the timer call at the start of BSGraphics::Renderer::End.
            // The same function presents the swap chain afterwards (checked
            // against 1.7.104), so everything drawn here lands on top of the
            // finished frame.
            static void Thunk(std::uint32_t a_timer)
            {
                _original(a_timer);
                PLUGIN_TIME_SCOPE("Overlay");
                PROFILE_SCOPE("Overlay");
                PROFILE_ALLOCATIONS("overlay");
                DrawFrame();
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void Install()
    {
        if (REL::Module::IsVR())
        {
            logs::warn("UI overlay is not supported in Skyrim VR; renderer hook not installed");
            return;
        }

        WindowManager::Register(CreateNameplateLayer());
        WindowManager::Register(CreateStatusPanel());
#ifdef PLAYERHUB_TIME_BREAKDOWN
        // After the status panel, which it is placed below.
        WindowManager::Register(CreateTimeBreakdownPanel());
#endif
        WindowManager::Register(CreateNoticeStack());
        WindowManager::Register(CreateWorldPlayerMenu());
        WindowManager::Register(CreateTradePrompt());
        // After the trade prompt, which takes the shared answer keys first.
        WindowManager::Register(CreatePartyPrompt());
        WindowManager::Register(CreateDisplayNameHint());
        WindowManager::Register(CreateTradeWindow());
        // After the trade window, which places the chat's column in the frame it draws.
        WindowManager::Register(CreateChatWindow());
        // After the chat, which asks for the frame in the pass it draws.
        WindowManager::Register(CreatePartyPanel());
        // After the trade window, whose backdrop on the background draw list would cover it.
        WindowManager::Register(CreateVoiceIndicator());
        WindowManager::Register(CreateSettingsWindow());
        InputCapture::Install();
        InputLanguage::Install();

        REL::Relocation<std::uintptr_t> rendererEndTimerCall{ RELOCATION_ID(75461, 77246), 0x9 };
        RendererEndHook::_original
            = SKSE::GetTrampoline().write_call<5>(rendererEndTimerCall.address(), RendererEndHook::Thunk);

        logs::debug("Installed UI overlay renderer hook");
    }
}
