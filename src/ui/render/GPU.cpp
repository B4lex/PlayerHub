#include "ui/render/GPU.h"

#include <REX/W32/D3DCOMPILER.h>

#include <array>
#include <cstring>
#include <string>
#include <utility>

namespace UI::GPU
{
    namespace
    {
        constexpr std::string_view kVertexSource = R"(
struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};
)";

        // One triangle covering the viewport, from SV_VertexID alone, so no input layout is bound.
        constexpr std::string_view kFullScreenSource = R"(
Vertex FullScreen(uint id : SV_VertexID)
{
    Vertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}
)";

        // Fragment is what Dear ImGui's vertex shader puts out.
        constexpr std::string_view kShadedSource = R"(
struct Fragment
{
    float4 position : SV_POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

float Hash(int2 cell)
{
    uint hash = uint(cell.x) * 374761393u + uint(cell.y) * 668265263u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    hash ^= hash >> 16;
    return float(hash & 0xFFFFFFu) / 16777215.0;
}
)";

        // D3DCOMPILE_OPTIMIZATION_LEVEL3, a macro once <d3dcompiler.h> is included.
        constexpr std::uint32_t kOptimizationLevel3 = 1U << 15;

        struct SharedState
        {
            bool created{ false };
            bool failed{ false };
            bool shaderFailed{ false };
            ComPtr<REX::W32::ID3D11VertexShader> vertexShader;
            ComPtr<REX::W32::ID3D11SamplerState> sampler;
            ComPtr<REX::W32::ID3D11RasterizerState> rasterizer;
            ComPtr<REX::W32::ID3D11DepthStencilState> depthState;
            ComPtr<REX::W32::ID3D11BlendState> opaque;
            // An opaque image in a fading window: the blend factor is its share.
            ComPtr<REX::W32::ID3D11BlendState> fadedOpaque;
            ComPtr<REX::W32::ID3D11BlendState> premultiplied;
        };

        SharedState shared;

        // AddShaded's draw, copied into the draw list's callback data.
        struct ShadedDraw
        {
            REX::W32::ID3D11PixelShader* shader{ nullptr };
            std::uint32_t size{ 0 };
            std::array<std::byte, kShadedConstantBytes> constants{};
        };

        struct ShadedState
        {
            bool failed{ false };
            ComPtr<REX::W32::ID3D11Buffer> constants;
            // What b0 held before a shaded draw: Dear ImGui's backend neither uses nor restores
            // the pixel shader's constant buffers, and the engine tracks what it bound.
            bool bound{ false };
            ComPtr<REX::W32::ID3D11Buffer> saved;
        };

        ShadedState shaded;

        ComPtr<REX::W32::ID3DBlob> Compile(std::string_view a_source, const char* a_entryPoint, const char* a_target)
        {
            std::string source{ kVertexSource };
            source += a_source;
            ComPtr<REX::W32::ID3DBlob> code;
            ComPtr<REX::W32::ID3DBlob> errors;
            if (REX::W32::D3DCompile(source.data(), source.size(), a_entryPoint, nullptr, nullptr, a_entryPoint,
                    a_target, kOptimizationLevel3, 0, code.GetAddressOf(), errors.GetAddressOf())
                < 0)
            {
                const std::string_view message = errors.Get()
                    ? std::string_view{ static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize() }
                    : std::string_view{ "no compiler output" };
                logs::warn("UI overlay: shader {} did not compile: {}", a_entryPoint, message);
                return {};
            }
            return code;
        }

        REX::W32::D3D11_RENDER_TARGET_BLEND_DESC MakeBlend(
            bool a_enable, REX::W32::D3D11_BLEND a_source, REX::W32::D3D11_BLEND a_destination)
        {
            return REX::W32::D3D11_RENDER_TARGET_BLEND_DESC{ .blendEnable = a_enable,
                .srcBlend = a_source,
                .destBlend = a_destination,
                .blendOp = REX::W32::D3D11_BLEND_OP_ADD,
                .srcBlendAlpha = REX::W32::D3D11_BLEND_ONE,
                .destBlendAlpha = a_destination,
                .blendOpAlpha = REX::W32::D3D11_BLEND_OP_ADD,
                .renderTargetWriteMask = REX::W32::D3D11_COLOR_WRITE_ENABLE_ALL };
        }

        bool CreateStates(REX::W32::ID3D11Device& a_device)
        {
            if (shared.created || shared.failed)
            {
                return shared.created;
            }
            const REX::W32::D3D11_SAMPLER_DESC sampler{ .filter = REX::W32::D3D11_FILTER_MIN_MAG_MIP_LINEAR,
                .addressU = REX::W32::D3D11_TEXTURE_ADDRESS_CLAMP,
                .addressV = REX::W32::D3D11_TEXTURE_ADDRESS_CLAMP,
                .addressW = REX::W32::D3D11_TEXTURE_ADDRESS_CLAMP,
                .mipLODBias = 0.0F,
                .maxAnisotropy = 1,
                .comparisonFunc = REX::W32::D3D11_COMPARISON_ALWAYS,
                .borderColor = { 0.0F, 0.0F, 0.0F, 0.0F },
                .minLOD = 0.0F,
                .maxLOD = 0.0F };
            const REX::W32::D3D11_RASTERIZER_DESC rasterizer{ .fillMode = REX::W32::D3D11_FILL_SOLID,
                .cullMode = REX::W32::D3D11_CULL_NONE,
                .frontCounterClockwise = false,
                .depthBias = 0,
                .depthBiasClamp = 0.0F,
                .slopeScaledDepthBias = 0.0F,
                .depthClipEnable = true,
                .scissorEnable = false,
                .multisampleEnable = false,
                .antialiasedLineEnable = false };
            REX::W32::D3D11_DEPTH_STENCIL_DESC depth{};
            depth.depthEnable = false;
            depth.depthWriteMask = REX::W32::D3D11_DEPTH_WRITE_MASK_ZERO;
            depth.depthFunc = REX::W32::D3D11_COMPARISON_ALWAYS;
            depth.stencilEnable = false;
            REX::W32::D3D11_BLEND_DESC opaque{};
            opaque.renderTarget[0] = MakeBlend(false, REX::W32::D3D11_BLEND_ONE, REX::W32::D3D11_BLEND_ZERO);
            REX::W32::D3D11_BLEND_DESC fadedOpaque{};
            fadedOpaque.renderTarget[0]
                = MakeBlend(true, REX::W32::D3D11_BLEND_BLEND_FACTOR, REX::W32::D3D11_BLEND_INV_BLEND_FACTOR);
            REX::W32::D3D11_BLEND_DESC premultiplied{};
            premultiplied.renderTarget[0]
                = MakeBlend(true, REX::W32::D3D11_BLEND_BLEND_FACTOR, REX::W32::D3D11_BLEND_INV_SRC_ALPHA);
            if (a_device.CreateSamplerState(&sampler, shared.sampler.GetAddressOf()) < 0
                || a_device.CreateRasterizerState(&rasterizer, shared.rasterizer.GetAddressOf()) < 0
                || a_device.CreateDepthStencilState(&depth, shared.depthState.GetAddressOf()) < 0
                || a_device.CreateBlendState(&opaque, shared.opaque.GetAddressOf()) < 0
                || a_device.CreateBlendState(&fadedOpaque, shared.fadedOpaque.GetAddressOf()) < 0
                || a_device.CreateBlendState(&premultiplied, shared.premultiplied.GetAddressOf()) < 0)
            {
                logs::warn("UI overlay: pipeline states could not be created; images and passes are unavailable");
                shared = SharedState{ .failed = true };
                return false;
            }
            shared.created = true;
            return true;
        }

        bool CreateVertexShader(REX::W32::ID3D11Device& a_device)
        {
            if (shared.vertexShader.Get() || shared.shaderFailed)
            {
                return shared.vertexShader.Get() != nullptr;
            }
            const auto code = Compile(kFullScreenSource, "FullScreen", "vs_4_0");
            if (!code.Get()
                || a_device.CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                       shared.vertexShader.GetAddressOf())
                    < 0)
            {
                logs::warn("UI overlay: the full-screen vertex shader could not be created; passes are unavailable");
                shared.vertexShader = nullptr;
                shared.shaderFailed = true;
                return false;
            }
            return true;
        }

        template <class T>
        void Release(T*& a_object)
        {
            if (a_object)
            {
                a_object->Release();
                a_object = nullptr;
            }
        }

        // Run inside ImGui_ImplDX11_RenderDrawData, on the device context the overlay shares
        // with the renderer.
        void SetBlend(REX::W32::ID3D11BlendState* a_state, float a_factor)
        {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            auto* context = renderer ? renderer->GetRuntimeData().context : nullptr;
            if (context && a_state)
            {
                const float factors[4]{ a_factor, a_factor, a_factor, a_factor };
                context->OMSetBlendState(a_state, factors, 0xFFFFFFFF);
            }
        }

        // The image is the command after its callback. A window's fade changes only its vertices.
        float GetImageAlpha(const ImDrawList& a_drawList, const ImDrawCmd& a_callback)
        {
            const auto* image = &a_callback + 1;
            if (image >= a_drawList.CmdBuffer.end() || image->UserCallback || image->ElemCount == 0)
            {
                return 1.0F;
            }
            const auto vertex = image->VtxOffset + a_drawList.IdxBuffer[static_cast<int>(image->IdxOffset)];
            const auto color = a_drawList.VtxBuffer[static_cast<int>(vertex)].col;
            return static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0F;
        }

        void SetOpaqueBlend(const ImDrawList* a_drawList, const ImDrawCmd* a_command)
        {
            const auto alpha = GetImageAlpha(*a_drawList, *a_command);
            SetBlend(alpha < 1.0F ? shared.fadedOpaque.Get() : shared.opaque.Get(), alpha);
        }

        // The shader already scales the image's alpha by the vertices', but not its color.
        void SetPremultipliedBlend(const ImDrawList* a_drawList, const ImDrawCmd* a_command)
        {
            SetBlend(shared.premultiplied.Get(), GetImageAlpha(*a_drawList, *a_command));
        }

        bool CreateShadedConstants(REX::W32::ID3D11Device& a_device)
        {
            if (shaded.constants.Get() || shaded.failed)
            {
                return shaded.constants.Get() != nullptr;
            }
            const REX::W32::D3D11_BUFFER_DESC description{ .byteWidth = kShadedConstantBytes,
                .usage = REX::W32::D3D11_USAGE_DYNAMIC,
                .bindFlags = REX::W32::D3D11_BIND_CONSTANT_BUFFER,
                .cpuAccessFlags = REX::W32::D3D11_CPU_ACCESS_WRITE,
                .miscFlags = 0,
                .structureByteStride = 0 };
            if (a_device.CreateBuffer(&description, nullptr, shaded.constants.GetAddressOf()) < 0)
            {
                logs::warn("UI overlay: the shaded draws' constant buffer could not be created; they are unavailable");
                shaded.constants = nullptr;
                shaded.failed = true;
                return false;
            }
            return true;
        }

        // Run inside ImGui_ImplDX11_RenderDrawData, as SetBlend. The draw list's copy of the data
        // need not be aligned for ShadedDraw.
        void SetShaded(const ImDrawList*, const ImDrawCmd* a_command)
        {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            auto* context = renderer ? renderer->GetRuntimeData().context : nullptr;
            if (!context || !a_command->UserCallbackData)
            {
                return;
            }
            ShadedDraw draw;
            std::memcpy(&draw, a_command->UserCallbackData, sizeof(draw));
            REX::W32::D3D11_MAPPED_SUBRESOURCE mapped{};
            if (context->Map(shaded.constants.Get(), 0, REX::W32::D3D11_MAP_WRITE_DISCARD, 0, &mapped) < 0)
            {
                return;
            }
            std::memcpy(mapped.data, draw.constants.data(), draw.size);
            context->Unmap(shaded.constants.Get(), 0);
            shaded.saved = nullptr;
            context->PSGetConstantBuffers(0, 1, shaded.saved.GetAddressOf());
            shaded.bound = true;
            context->PSSetConstantBuffers(0, 1, shaded.constants.GetAddressOf());
            context->PSSetShader(draw.shader, nullptr, 0);
        }

        // Dear ImGui's reset after it puts its own pixel shader back.
        void RestoreShaded(const ImDrawList*, const ImDrawCmd*)
        {
            if (!std::exchange(shaded.bound, false))
            {
                return;
            }
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            if (auto* context = renderer ? renderer->GetRuntimeData().context : nullptr)
            {
                context->PSSetConstantBuffers(0, 1, shaded.saved.GetAddressOf());
            }
            shaded.saved = nullptr;
        }
    }

    REX::W32::ID3D11Device* GetDevice()
    {
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        return renderer ? renderer->GetRuntimeData().forwarder : nullptr;
    }

    REX::W32::ID3D11RenderTargetView* GetFrameTarget()
    {
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        if (!renderer)
        {
            return nullptr;
        }
        auto& data = renderer->GetRuntimeData();
        if (auto* target = data.renderTargets[RE::RENDER_TARGETS::kFRAMEBUFFER].RTV)
        {
            return target;
        }
        return data.renderWindows[0].renderView;
    }

    std::optional<Frame> GetFrame()
    {
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        if (!renderer)
        {
            return std::nullopt;
        }
        auto& data = renderer->GetRuntimeData();
        auto* target = GetFrameTarget();
        if (!data.forwarder || !data.context || !target)
        {
            return std::nullopt;
        }
        ComPtr<REX::W32::ID3D11Resource> resource;
        target->GetResource(resource.GetAddressOf());
        ComPtr<REX::W32::ID3D11Texture2D> texture;
        if (!resource.Get()
            || resource->QueryInterface(
                   REX::W32::IID_ID3D11Texture2D, reinterpret_cast<void**>(texture.GetAddressOf()))
                < 0
            || !texture.Get())
        {
            return std::nullopt;
        }
        ComPtr<REX::W32::ID3D11Resource> backBuffer;
        if (auto* swapChainView = data.renderWindows[0].renderView)
        {
            swapChainView->GetResource(backBuffer.GetAddressOf());
        }
        Frame frame{
            .device = *data.forwarder, .context = *data.context, .target = *target, .texture = texture
        };
        texture->GetDesc(&frame.description);
        frame.uiLayer = resource.Get() != backBuffer.Get();
        if (!frame.uiLayer)
        {
            frame.scene = texture;
        }
        else if (backBuffer.Get())
        {
            backBuffer->QueryInterface(
                REX::W32::IID_ID3D11Texture2D, reinterpret_cast<void**>(frame.scene.GetAddressOf()));
        }
        if (frame.scene.Get())
        {
            frame.scene->GetDesc(&frame.sceneDescription);
        }
        // Community Shaders' frame generation proxy hands out a texture shared with D3D12, which
        // holds this frame's scene. A real swap chain's buffer under its HDR output is written
        // only at Present.
        constexpr std::uint32_t kInterop =
            REX::W32::D3D11_RESOURCE_MISC_SHARED | REX::W32::D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        if (frame.uiLayer && (frame.sceneDescription.miscFlags & kInterop) != kInterop)
        {
            frame.scene = nullptr;
        }
        return frame;
    }

    bool EnsureRenderTarget(REX::W32::ID3D11Device& a_device, RenderTarget& a_target, std::uint32_t a_width,
        std::uint32_t a_height, REX::W32::DXGI_FORMAT a_format)
    {
        if (a_target.texture.Get() && a_target.width == a_width && a_target.height == a_height
            && a_target.format == a_format)
        {
            return true;
        }
        a_target = {};
        REX::W32::D3D11_TEXTURE2D_DESC description{};
        description.width = a_width;
        description.height = a_height;
        description.mipLevels = 1;
        description.arraySize = 1;
        description.format = a_format;
        description.sampleDesc.count = 1;
        description.usage = REX::W32::D3D11_USAGE_DEFAULT;
        description.bindFlags = REX::W32::D3D11_BIND_SHADER_RESOURCE | REX::W32::D3D11_BIND_RENDER_TARGET;
        if (a_device.CreateTexture2D(&description, nullptr, a_target.texture.GetAddressOf()) < 0
            || a_device.CreateShaderResourceView(a_target.texture.Get(), nullptr, a_target.view.GetAddressOf()) < 0
            || a_device.CreateRenderTargetView(a_target.texture.Get(), nullptr, a_target.target.GetAddressOf()) < 0)
        {
            a_target = {};
            return false;
        }
        a_target.width = a_width;
        a_target.height = a_height;
        a_target.format = a_format;
        return true;
    }

    ComPtr<REX::W32::ID3D11PixelShader> CompilePixelShader(
        REX::W32::ID3D11Device& a_device, std::string_view a_source, const char* a_entryPoint)
    {
        ComPtr<REX::W32::ID3D11PixelShader> shader;
        const auto code = Compile(a_source, a_entryPoint, "ps_4_0");
        if (code.Get()
            && a_device.CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                   shader.GetAddressOf())
                < 0)
        {
            logs::warn("UI overlay: shader {} could not be created", a_entryPoint);
            shader = nullptr;
        }
        return shader;
    }

    REX::W32::ID3D11PixelShader* ShadedShader::Get()
    {
        if (shader.Get() || failed)
        {
            return shader.Get();
        }
        auto* device = GetDevice();
        if (!device)
        {
            return nullptr;
        }
        std::string whole{ kShadedSource };
        whole += source;
        shader = CompilePixelShader(*device, whole, entryPoint);
        failed = !shader.Get();
        return shader.Get();
    }

    PassScope::PassScope(const Frame& a_frame)
        : context(a_frame.context)
    {
        context.IAGetInputLayout(&inputLayout);
        context.IAGetPrimitiveTopology(&topology);
        context.VSGetShader(&vertexShader, nullptr, nullptr);
        context.HSGetShader(&hullShader, nullptr, nullptr);
        context.DSGetShader(&domainShader, nullptr, nullptr);
        context.GSGetShader(&geometryShader, nullptr, nullptr);
        context.PSGetShader(&pixelShader, nullptr, nullptr);
        context.PSGetShaderResources(0, kSourceSlots, sources);
        context.PSGetSamplers(0, 1, &sampler);
        context.RSGetState(&rasterizer);
        context.RSGetViewports(&viewportCount, viewports);
        context.OMGetRenderTargets(1, &target, &depthStencil);
        context.OMGetBlendState(&blend, blendFactor, &sampleMask);
        context.OMGetDepthStencilState(&depthState, &stencilRef);

        ready = CreateStates(a_frame.device) && CreateVertexShader(a_frame.device);
        if (!ready)
        {
            return;
        }
        context.IASetInputLayout(nullptr);
        context.IASetPrimitiveTopology(REX::W32::D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context.VSSetShader(shared.vertexShader.Get(), nullptr, 0);
        context.HSSetShader(nullptr, nullptr, 0);
        context.DSSetShader(nullptr, nullptr, 0);
        context.GSSetShader(nullptr, nullptr, 0);
        auto* passSampler = shared.sampler.Get();
        context.PSSetSamplers(0, 1, &passSampler);
        context.RSSetState(shared.rasterizer.Get());
        context.OMSetBlendState(shared.opaque.Get(), nullptr, 0xFFFFFFFF);
        context.OMSetDepthStencilState(shared.depthState.Get(), 0);
    }

    PassScope::~PassScope()
    {
        // A pass's target must leave the shader slots before it can be bound as a source again.
        REX::W32::ID3D11ShaderResourceView* const none[kSourceSlots]{};
        context.PSSetShaderResources(0, kSourceSlots, none);
        context.OMSetRenderTargets(1, &target, depthStencil);
        context.IASetInputLayout(inputLayout);
        context.IASetPrimitiveTopology(topology);
        context.VSSetShader(vertexShader, nullptr, 0);
        context.HSSetShader(hullShader, nullptr, 0);
        context.DSSetShader(domainShader, nullptr, 0);
        context.GSSetShader(geometryShader, nullptr, 0);
        context.PSSetShader(pixelShader, nullptr, 0);
        context.PSSetShaderResources(0, kSourceSlots, sources);
        context.PSSetSamplers(0, 1, &sampler);
        context.RSSetState(rasterizer);
        context.RSSetViewports(viewportCount, viewports);
        context.OMSetBlendState(blend, blendFactor, sampleMask);
        context.OMSetDepthStencilState(depthState, stencilRef);

        Release(inputLayout);
        Release(vertexShader);
        Release(hullShader);
        Release(domainShader);
        Release(geometryShader);
        Release(pixelShader);
        for (auto*& source : sources)
        {
            Release(source);
        }
        Release(sampler);
        Release(rasterizer);
        Release(target);
        Release(depthStencil);
        Release(blend);
        Release(depthState);
    }

    void PassScope::Draw(REX::W32::ID3D11PixelShader& a_shader,
        std::span<REX::W32::ID3D11ShaderResourceView* const> a_sources, RenderTarget& a_target, std::uint32_t a_width,
        std::uint32_t a_height)
    {
        if (!ready || a_sources.size() > kSourceSlots || !a_target.target.Get())
        {
            return;
        }
        REX::W32::ID3D11ShaderResourceView* const none[kSourceSlots]{};
        context.PSSetShaderResources(0, kSourceSlots, none);
        auto* passTarget = a_target.target.Get();
        context.OMSetRenderTargets(1, &passTarget, nullptr);
        context.PSSetShaderResources(0, static_cast<std::uint32_t>(a_sources.size()), a_sources.data());
        context.PSSetShader(&a_shader, nullptr, 0);
        const REX::W32::D3D11_VIEWPORT viewport{ .topLeftX = 0.0F,
            .topLeftY = 0.0F,
            .width = static_cast<float>(a_width),
            .height = static_cast<float>(a_height),
            .minDepth = 0.0F,
            .maxDepth = 1.0F };
        context.RSSetViewports(1, &viewport);
        context.Draw(3, 0);
    }

    bool AddImage(ImDrawList& a_drawList, REX::W32::ID3D11ShaderResourceView& a_view, const ImVec2& a_min,
        const ImVec2& a_max, const ImVec2& a_uvMin, const ImVec2& a_uvMax, Blend a_blend)
    {
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        auto* device = renderer ? renderer->GetRuntimeData().forwarder : nullptr;
        if (!device || !CreateStates(*device))
        {
            return false;
        }
        const auto texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(&a_view));
        a_drawList.AddCallback(a_blend == Blend::kOpaque ? SetOpaqueBlend : SetPremultipliedBlend, nullptr);
        a_drawList.AddImage(ImTextureRef{ texture }, a_min, a_max, a_uvMin, a_uvMax);
        a_drawList.AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        return true;
    }

    bool AddShaded(ImDrawList& a_drawList, REX::W32::ID3D11PixelShader& a_shader,
        std::span<const std::byte> a_constants, const ImVec2& a_min, const ImVec2& a_max, const ImVec2& a_uvMin,
        const ImVec2& a_uvMax, ImU32 a_color)
    {
        auto* device = GetDevice();
        if (a_constants.size() > kShadedConstantBytes || !device || !CreateShadedConstants(*device))
        {
            return false;
        }
        ShadedDraw draw{ .shader = &a_shader, .size = static_cast<std::uint32_t>(a_constants.size()) };
        std::memcpy(draw.constants.data(), a_constants.data(), a_constants.size());
        // Each callback ends its draw command, so the rectangle is a command of its own.
        a_drawList.AddCallback(SetShaded, &draw, sizeof(draw));
        a_drawList.PrimReserve(6, 4);
        a_drawList.PrimRectUV(a_min, a_max, a_uvMin, a_uvMax, a_color);
        a_drawList.AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        a_drawList.AddCallback(RestoreShaded, nullptr);
        return true;
    }
}
