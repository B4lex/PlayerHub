#include "ui/party/HealthBar.h"
#include "ui/render/GPU.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <string_view>

namespace UI::HealthBar
{
    namespace
    {
        constexpr float kFrameFonts = 0.05F;
        constexpr float kOutlineFonts = 0.06F;
        // The light line on the fill's leading edge.
        constexpr float kEdgeFonts = 0.07F;
        // How far behind the leading edge the fill lights up.
        constexpr float kEdgeLightFonts = 1.5F;
        // The edge's line and light fade out over the fill's last stretch before full health, where
        // there is no edge to mark.
        constexpr float kEdgeFadeFonts = 0.5F;
        // Per track height: the specular line's top and thickness, which the rim light along the
        // bottom shares.
        constexpr float kBandTopShare = 0.15F;
        constexpr float kBandShare = 0.14F;
        // The grain's rows, whose streaks run about four rows long.
        constexpr float kGrainCellFonts = 0.07F;
        // Opaque, since the outline is drawn as a rectangle under all of it.
        constexpr ImU32 kFrameColor = IM_COL32(33, 33, 33, 255);
        constexpr ImU32 kOutlineColor = IM_COL32(66, 66, 66, 126);
        // For the plain track drawn while the shader is unavailable.
        constexpr ImU32 kFallbackBack = IM_COL32(7, 7, 7, 255);
        constexpr ImU32 kFallbackTrail = IM_COL32(239, 194, 103, 255);
        constexpr ImU32 kFallbackFill = IM_COL32(128, 36, 29, 255);

        // The track inside the frame. uv is the position in pixels from its top left corner, so a
        // pixel's centre lies half a pixel inside its edges and Cover gives its exact share of a
        // span. Layers from back to front: the empty track, the trail, the fill, grain in overlay
        // blend over both, then on the fill the specular line with its glow, the rim light, and the
        // leading edge line.
        constexpr std::string_view kSource = R"(
struct Fragment
{
    float4 position : SV_POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

cbuffer Bar : register(b0)
{
    float2 size;
    float fill;
    float trail;
    float edge;
    float edgeLight;
    float edgeStrength;
    float band;
    float bandTop;
    float grainCell;
    float seed;
};

static const float3 kDarkFill = float3(44.0, 9.0, 8.0) / 255.0;
static const float3 kBrightFill = float3(125.0, 40.0, 32.0) / 255.0;
static const float3 kBack = float3(7.0, 7.0, 7.0) / 255.0;
static const float3 kTrail = float3(239.0, 194.0, 103.0) / 255.0;
static const float3 kWhite = float3(1.0, 1.0, 1.0);
static const float kGrainAlpha = 0.16;
static const float kEdgeLightGain = 0.55;
static const float kTopAlpha = 0.24;
static const float kGlowAlpha = 0.16;
static const float kSpecularAlpha = 0.28;
static const float kRimAlpha = 0.32;
static const float kLineAlpha = 0.45;

float Hash(int2 cell)
{
    uint hash = uint(cell.x) * 374761393u + uint(cell.y) * 668265263u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    hash ^= hash >> 16;
    return float(hash & 0xFFFFFFu) / 16777215.0;
}

// The share of the pixel centred on p that from..to covers.
float Cover(float p, float from, float to)
{
    return saturate(min(p + 0.5, to) - max(p - 0.5, from));
}

// 0..1 in horizontal streaks: value noise along each row, a level per row, and fine speckle.
float Grain(float2 position)
{
    float2 cell = position / grainCell;
    int row = int(floor(cell.y));
    int offset = int(seed * 4093.0);
    float along = cell.x * 0.25;
    float left = floor(along);
    float t = along - left;
    t = t * t * (3.0 - 2.0 * t);
    int column = int(left) + offset;
    float streak = lerp(Hash(int2(column, row)), Hash(int2(column + 1, row)), t);
    float level = Hash(int2(offset, row + 65536));
    float speck = Hash(int2(int(floor(cell.x)) + offset, row - 65536));
    return saturate((streak - 0.5) * 1.2 + 0.35 + 0.3 * level + (speck - 0.5) * 0.25);
}

float3 Overlay(float3 base, float blend)
{
    return base < 0.5 ? 2.0 * base * blend : 1.0 - 2.0 * (1.0 - base) * (1.0 - blend);
}

// A lighter shade of the same red: a highlight blended toward white turns the dark end pink.
float3 Lighten(float3 tint)
{
    return min(tint * 1.8 + 0.035, 1.0);
}

float4 Bar(Fragment input) : SV_Target
{
    float2 p = input.uv;
    float t = p.y / size.y;
    float onFill = Cover(p.x, 0.0, fill);

    // Across the whole track, so a health always ends in the same color; then lit up toward the
    // leading edge.
    float3 tint = lerp(kDarkFill, kBrightFill, p.x / size.x);
    float glow = saturate(1.0 - (fill - p.x) / edgeLight);
    tint *= 1.0 + kEdgeLightGain * edgeStrength * glow * glow;
    float3 light = Lighten(tint);
    float3 lit = t < 0.45 ? lerp(lerp(tint, light, kTopAlpha), tint, t / 0.45)
                          : lerp(tint, tint * 0.7, (t - 0.45) / 0.55);
    float3 color = lerp(kBack, kTrail * lerp(1.0, 0.65, t), Cover(p.x, fill, trail));
    color = lerp(color, lit, onFill);
    color = lerp(color, Overlay(color, Grain(p)), kGrainAlpha * Cover(p.x, 0.0, trail));

    color = lerp(color, light, kGlowAlpha * onFill * Cover(p.y, bandTop - band, bandTop + 2.0 * band));
    color = lerp(color, light, kSpecularAlpha * onFill * Cover(p.y, bandTop, bandTop + band));
    color = lerp(color, light, kRimAlpha * onFill * Cover(p.y, size.y - band, size.y));
    float3 edgeLine = lerp(min(tint * 1.8, 1.0), kWhite, kLineAlpha);
    color = lerp(color, edgeLine, edgeStrength * Cover(p.x, fill - edge, fill));
    return float4(color, input.color.a);
}
)";

        // As the shader's cbuffer; lengths in pixels.
        struct Constants
        {
            float width{ 0.0F };
            float height{ 0.0F };
            float fill{ 0.0F };
            float trail{ 0.0F };
            float edge{ 0.0F };
            float edgeLight{ 0.0F };
            float edgeStrength{ 0.0F };
            float band{ 0.0F };
            float bandTop{ 0.0F };
            float grainCell{ 0.0F };
            float seed{ 0.0F };
            float padding{ 0.0F };
        };
        static_assert(sizeof(Constants) % 16 == 0 && sizeof(Constants) <= GPU::kShadedConstantBytes);

        GPU::ComPtr<REX::W32::ID3D11PixelShader> s_shader;
        bool s_failed{ false };

        // Null until the renderer is up, and for good once the shader failed, which
        // CompilePixelShader logs.
        REX::W32::ID3D11PixelShader* GetShader()
        {
            if (s_shader.Get() || s_failed)
            {
                return s_shader.Get();
            }
            auto* device = GPU::GetDevice();
            if (!device)
            {
                return nullptr;
            }
            s_shader = GPU::CompilePixelShader(*device, kSource, "Bar");
            s_failed = !s_shader.Get();
            return s_shader.Get();
        }

        float ToPixels(float a_fonts)
        {
            return (std::max)(1.0F, std::round(a_fonts * ImGui::GetFontSize()));
        }

        // At least a pixel for any health, so that only a member without health shows an empty bar.
        float FindLength(float a_share, float a_width)
        {
            return a_share > 0.0F ? (std::max)(1.0F, a_share * a_width) : 0.0F;
        }

        void DrawPlain(
            ImDrawList& a_drawList, const ImVec2& a_min, const ImVec2& a_max, float a_fill, float a_trail)
        {
            a_drawList.AddRectFilled(a_min, a_max, kFallbackBack);
            a_drawList.AddRectFilled(a_min, ImVec2{ a_min.x + a_trail, a_max.y }, kFallbackTrail);
            a_drawList.AddRectFilled(a_min, ImVec2{ a_min.x + a_fill, a_max.y }, kFallbackFill);
        }
    }

    void Draw(const ImVec2& a_min, const ImVec2& a_size, const Health& a_health, float a_seed)
    {
        const auto fontSize = ImGui::GetFontSize();
        const auto frame = ToPixels(kFrameFonts);
        const ImVec2 track{ a_size.x - 2.0F * frame, a_size.y - 2.0F * frame };
        if (!(track.x > 0.0F) || !(track.y > 0.0F))
        {
            return;
        }
        auto* const drawList = ImGui::GetWindowDrawList();
        const auto outline = ToPixels(kOutlineFonts);
        const ImVec2 min{ std::round(a_min.x), std::round(a_min.y) };
        const ImVec2 max{ min.x + a_size.x, min.y + a_size.y };
        drawList->AddRectFilled(ImVec2{ min.x - outline, min.y - outline },
            ImVec2{ max.x + outline, max.y + outline }, kOutlineColor);
        drawList->AddRectFilled(min, max, kFrameColor);

        const auto share = std::clamp(a_health.share, 0.0F, 1.0F);
        const auto fill = FindLength(share, track.x);
        const auto trail = FindLength(std::clamp(a_health.trail, share, 1.0F), track.x);
        const ImVec2 trackMin{ min.x + frame, min.y + frame };
        const ImVec2 trackMax{ max.x - frame, max.y - frame };
        const Constants constants{ .width = track.x,
            .height = track.y,
            .fill = fill,
            .trail = trail,
            .edge = ToPixels(kEdgeFonts),
            .edgeLight = kEdgeLightFonts * fontSize,
            .edgeStrength = std::clamp((track.x - fill) / (kEdgeFadeFonts * fontSize), 0.0F, 1.0F),
            .band = (std::max)(1.0F, std::round(kBandShare * track.y)),
            .bandTop = std::round(kBandTopShare * track.y),
            .grainCell = (std::max)(1.0F, kGrainCellFonts * fontSize),
            .seed = a_seed };
        auto* shader = GetShader();
        if (!shader
            || !GPU::AddShaded(*drawList, *shader, std::as_bytes(std::span{ &constants, 1 }), trackMin, trackMax,
                ImVec2{}, track, IM_COL32_WHITE))
        {
            DrawPlain(*drawList, trackMin, trackMax, fill, trail);
        }
    }
}
