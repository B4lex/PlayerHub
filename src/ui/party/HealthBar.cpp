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
        // The track's corner radius, at most half its height.
        constexpr float kCornerShare = 0.5F;
        // A soft shadow dropped below the track.
        constexpr float kDropOffsetFonts = 0.14F;
        constexpr float kDropSigmaFonts = 0.25F;
        // The light line on the fill's leading edge.
        constexpr float kEdgeFonts = 0.07F;
        // Per track height: the specular line's top and thickness, which the rim light along the
        // bottom shares, and how far from each end the ends darken and the lines taper, at least
        // kEndShadeFonts.
        constexpr float kBandTopShare = 0.15F;
        constexpr float kBandShare = 0.14F;
        constexpr float kEndShadeShare = 0.9F;
        constexpr float kEndShadeFonts = 0.21F;
        // The grain's rows, whose streaks run about four rows long.
        constexpr float kGrainCellFonts = 0.07F;
        // As the shader's, for the plain bar drawn while it is unavailable.
        constexpr ImU32 kFallbackFill = IM_COL32(158, 33, 26, 255);
        constexpr ImU32 kFallbackTrail = IM_COL32(184, 149, 79, 242);
        constexpr ImU32 kFallbackBack = IM_COL32(10, 2, 2, 236);

        // uv is the position in pixels from the track's top left corner, so a pixel's centre lies
        // half a pixel inside its edges and Cover gives its exact share of a span; the rounded track's
        // coverage comes from its signed distance, which is exact along its straight edges. Layers are
        // composited premultiplied, back to front: the shadow, the
        // dark back, the trail, the fill, grain in overlay blend over both, the leading edge line,
        // the inner shadow at the top and bottom, the shaded ends, then the specular line with its
        // glow, a faint glass line over the whole track and the rim light, which taper over the
        // ends and, except the glass line, stop where the fill does.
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
    float share;
    float trail;
    float edge;
    float band;
    float bandTop;
    float endShade;
    float dropOffset;
    float dropSigma;
    float grainCell;
    float seed;
    float radius;
};

static const float3 kFill = float3(158.0, 33.0, 26.0) / 255.0;
static const float3 kBack = float3(10.0, 2.0, 2.0) / 255.0;
static const float3 kTrail = float3(184.0, 149.0, 79.0) / 255.0;
static const float3 kGlow = float3(255.0, 236.0, 226.0) / 255.0;
static const float3 kSpecular = float3(255.0, 240.0, 232.0) / 255.0;
static const float3 kRim = float3(255.0, 170.0, 150.0) / 255.0;
static const float kDropAlpha = 0.1;
static const float kBackAlpha = 0.925;
static const float kTrailAlpha = 0.95;
static const float kGrainAlpha = 0.12;
static const float kTopShade = 0.45;
static const float kBottomShade = 0.3825;
static const float kShadeReach = 0.38;
static const float kEndAlpha = 0.5;
static const float kGlowAlpha = 0.1;
static const float kSpecularAlpha = 0.125;
static const float kGlassAlpha = 0.05;
static const float kRimAlpha = 0.245;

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

// Within 0.0002 of erf.
float Erf(float x)
{
    float square = x * x;
    return sign(x) * sqrt(1.0 - exp(-square * (1.2732395 + 0.147 * square) / (1.0 + 0.147 * square)));
}

// Inside the track (negative) or outside it, in pixels.
float TrackDistance(float2 p)
{
    float2 half = size * 0.5;
    float2 q = abs(p - half) - half + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// from..to blurred by a Gaussian of dropSigma, at p.
float Blurred(float p, float from, float to)
{
    float scale = 0.70710678 / dropSigma;
    return 0.5 * (Erf((to - p) * scale) - Erf((from - p) * scale));
}

void Over(inout float4 color, float3 layer, float alpha)
{
    color = float4(layer * alpha, alpha) + color * (1.0 - alpha);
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

float3 Overlay(float3 base, float3 blend)
{
    return base < 0.5 ? 2.0 * base * blend : 1.0 - 2.0 * (1.0 - base) * (1.0 - blend);
}

float4 Bar(Fragment input) : SV_Target
{
    float2 p = input.uv;
    float width = size.x;
    float height = size.y;
    float4 color = 0.0;

    Over(color, (float3)0.0, kDropAlpha * Blurred(p.x, 0.0, width) * Blurred(p.y, dropOffset, dropOffset + height));
    float inside = saturate(0.5 - TrackDistance(p));

    if (inside > 0.0)
    {
        float t = saturate(p.y / height);
        float fillEnd = share * width;
        float trailEnd = max(trail, share) * width;
        float onFill = Cover(p.x, 0.0, fillEnd) * inside;

        Over(color, kBack, kBackAlpha * inside);
        Over(color, kTrail * lerp(1.0, 0.65, t), kTrailAlpha * Cover(p.x, fillEnd, trailEnd) * inside);
        float3 fill = t < 0.45 ? lerp(lerp(kFill, (float3)1.0, 0.15), kFill, t / 0.45)
                               : lerp(kFill, kFill * 0.7, (t - 0.45) / 0.55);
        Over(color, fill, onFill);

        float lit = Cover(p.x, 0.0, trailEnd) * inside;
        if (lit > 0.0)
        {
            float3 base = color.rgb / color.a;
            color.rgb = lerp(base, Overlay(base, Grain(p)), kGrainAlpha * lit) * color.a;
        }
        if (share > 0.0 && share < 1.0)
        {
            Over(color, lerp(kFill, (float3)1.0, 0.6), Cover(p.x, fillEnd - edge, fillEnd) * inside);
        }

        float shade = t < kShadeReach ? kTopShade * (1.0 - t / kShadeReach)
            : t > 1.0 - kShadeReach ? kBottomShade * (t - (1.0 - kShadeReach)) / kShadeReach
                                    : 0.0;
        Over(color, (float3)0.0, shade * inside);
        float taper = saturate(min(p.x, width - p.x) / endShade);
        Over(color, (float3)0.0, kEndAlpha * (1.0 - taper) * inside);

        float lines = taper * onFill;
        Over(color, kGlow, kGlowAlpha * lines * Cover(p.y, bandTop - band, bandTop + 2.0 * band));
        Over(color, kSpecular, kSpecularAlpha * lines * Cover(p.y, bandTop, bandTop + band));
        Over(color, (float3)1.0, kGlassAlpha * taper * inside * Cover(p.y, bandTop, bandTop + band));
        Over(color, kRim, kRimAlpha * lines * Cover(p.y, height - band, height));
    }

    float3 straight = color.a > 0.0 ? color.rgb / color.a : (float3)0.0;
    return float4(straight, color.a * input.color.a);
}
)";

        // As the shader's cbuffer.
        struct Constants
        {
            float width{ 0.0F };
            float height{ 0.0F };
            float share{ 0.0F };
            float trail{ 0.0F };
            float edge{ 0.0F };
            float band{ 0.0F };
            float bandTop{ 0.0F };
            float endShade{ 0.0F };
            float dropOffset{ 0.0F };
            float dropSigma{ 0.0F };
            float grainCell{ 0.0F };
            float seed{ 0.0F };
            float radius{ 0.0F };
            float padding[3]{};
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

        // A part rounds only the track's corners it reaches.
        void DrawPlain(ImDrawList& a_drawList, const ImVec2& a_min, const ImVec2& a_max, float a_radius,
            float a_share, float a_trail)
        {
            const auto width = a_max.x - a_min.x;
            const auto right = [](float a_end) {
                return a_end >= 1.0F ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
            };
            a_drawList.AddRectFilled(a_min, a_max, kFallbackBack, a_radius);
            if (a_trail > a_share)
            {
                a_drawList.AddRectFilled(ImVec2{ a_min.x + a_share * width, a_min.y },
                    ImVec2{ a_min.x + a_trail * width, a_max.y }, kFallbackTrail, a_radius,
                    a_share > 0.0F ? right(a_trail) : right(a_trail) | ImDrawFlags_RoundCornersLeft);
            }
            if (a_share > 0.0F)
            {
                a_drawList.AddRectFilled(a_min, ImVec2{ a_min.x + a_share * width, a_max.y }, kFallbackFill, a_radius,
                    right(a_share) | ImDrawFlags_RoundCornersLeft);
            }
        }
    }

    void Draw(const ImVec2& a_min, const ImVec2& a_size, const std::optional<Health>& a_health, float a_seed)
    {
        if (!(a_size.x > 0.0F) || !(a_size.y > 0.0F))
        {
            return;
        }
        auto* const drawList = ImGui::GetWindowDrawList();
        const auto fontSize = ImGui::GetFontSize();
        const ImVec2 min{ std::round(a_min.x), std::round(a_min.y) };
        const ImVec2 max{ min.x + a_size.x, min.y + a_size.y };
        const auto share = a_health ? std::clamp(a_health->share, 0.0F, 1.0F) : 0.0F;
        const auto trail = a_health ? std::clamp(a_health->trail, share, 1.0F) : share;
        const auto radius = (std::min)(kCornerShare * a_size.y, a_size.y * 0.5F);
        auto* shader = GetShader();
        if (!shader)
        {
            DrawPlain(*drawList, min, max, radius, share, trail);
            return;
        }
        const Constants constants{ .width = a_size.x,
            .height = a_size.y,
            .share = share,
            .trail = trail,
            .edge = (std::max)(1.0F, std::round(kEdgeFonts * fontSize)),
            .band = (std::max)(1.0F, std::round(kBandShare * a_size.y)),
            .bandTop = std::round(kBandTopShare * a_size.y),
            .endShade = (std::max)(kEndShadeShare * a_size.y, kEndShadeFonts * fontSize),
            .dropOffset = kDropOffsetFonts * fontSize,
            .dropSigma = (std::max)(0.5F, kDropSigmaFonts * fontSize),
            .grainCell = (std::max)(1.0F, kGrainCellFonts * fontSize),
            .seed = a_seed,
            .radius = radius };
        // Whole pixels, so uv lands on the pixels' centres; three sigmas hold all of the shadow
        // that shows.
        const auto blur = 3.0F * constants.dropSigma;
        const auto side = std::ceil(blur);
        const ImVec2 uvMin{ -side, -std::ceil((std::max)(0.0F, blur - constants.dropOffset)) };
        const ImVec2 uvMax{ a_size.x + side, a_size.y + std::ceil(constants.dropOffset + blur) };
        if (!GPU::AddShaded(*drawList, *shader, std::as_bytes(std::span{ &constants, 1 }),
                ImVec2{ min.x + uvMin.x, min.y + uvMin.y }, ImVec2{ min.x + uvMax.x, min.y + uvMax.y }, uvMin, uvMax,
                IM_COL32_WHITE))
        {
            DrawPlain(*drawList, min, max, radius, share, trail);
        }
    }
}
