#include "ui/party/PartyShadow.h"
#include "ui/Theme.h"
#include "ui/render/GPU.h"

#include <algorithm>
#include <span>
#include <string_view>

namespace UI::PartyShadow
{
    namespace
    {
        // Per portrait radius: dark out to kSolidShare, then a smoothstep out to kSoftShare.
        constexpr float kSolidShare = 0.8F;
        constexpr float kSoftShare = 1.3F;
        // Between a shape per row (0) and one column with straight sides (1): the gaps between the
        // rows fill, with a slight waist left.
        constexpr float kJoin = 0.0F;
        // How far apart, per radius, two rows' distances blend instead of the nearer one taking
        // over; a sharp switch halfway between rows shows as a light seam along the gap.
        constexpr float kRowBlendShare = 1.0F;
        // How far the noise pushes the shape's samples, per radius, and the size of its largest
        // cells.
        constexpr float kWarpShare = 0.5F;
        constexpr float kNoiseCellFonts = 0.8F;
        // How fast the noise rises, in its largest cells.
        constexpr double kRiseCellsPerSecond = 0.15;
        // At its darkest, per the background opacity.
        constexpr float kAlpha = 0.8F;

        // uv is the position in pixels from the first row's portrait centre. The fractal's octaves
        // step a little off 2, with an offset, so their lattices do not line up, and the second
        // push reads the noise elsewhere so the two do not move together, and rises faster, so the
        // smoke changes shape instead of sliding up as one picture.
        constexpr std::string_view kSource = R"(
struct Fragment
{
    float4 position : SV_POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

cbuffer Smoke : register(b0)
{
    float radius;
    float right;
    float pitch;
    float last;
    float noiseCell;
    float warpReach;
    float join;
    float rowBlend;
    float solidShare;
    float softShare;
    float rise;
};

float Hash(int2 cell)
{
    uint hash = uint(cell.x) * 374761393u + uint(cell.y) * 668265263u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    hash ^= hash >> 16;
    return float(hash & 0xFFFFFFu) / 16777215.0;
}

float ValueNoise(float2 position)
{
    float2 cell = floor(position);
    float2 along = position - cell;
    along = along * along * (3.0 - 2.0 * along);
    int2 corner = int2(cell);
    float top = lerp(Hash(corner), Hash(corner + int2(1, 0)), along.x);
    float bottom = lerp(Hash(corner + int2(0, 1)), Hash(corner + int2(1, 1)), along.x);
    return lerp(top, bottom, along.y);
}

// 0..1, most often near 0.5.
float FractalNoise(float2 position)
{
    float sum = 0.0;
    float total = 0.0;
    float amplitude = 0.5;
    [unroll] for (int octave = 0; octave < 4; ++octave)
    {
        sum += amplitude * ValueNoise(position);
        total += amplitude;
        position = position * 2.03 + float2(17.1, 9.7);
        amplitude *= 0.5;
    }
    return sum / total;
}

float Profile(float distance)
{
    return 1.0 - smoothstep(solidShare * radius, softShare * radius, distance);
}

float SmoothMin(float a, float b)
{
    float overlap = max(rowBlend - abs(a - b), 0.0) / rowBlend;
    return min(a, b) - overlap * overlap * rowBlend * 0.25;
}

// How far y lies from the rows: join of the way from the nearest portrait centre's distance,
// blended with its neighbours', to the distance from the segment through all of them.
float FindRowDistance(float y)
{
    float nearest = abs(y);
    if (pitch > 0.0)
    {
        float lastRow = round(last / pitch);
        float row = clamp(round(y / pitch), 0.0, lastRow);
        nearest = abs(y - row * pitch);
        if (row > 0.0)
        {
            nearest = SmoothMin(nearest, abs(y - (row - 1.0) * pitch));
        }
        if (row < lastRow)
        {
            nearest = SmoothMin(nearest, abs(y - (row + 1.0) * pitch));
        }
        nearest = max(nearest, 0.0);
    }
    return lerp(nearest, max(max(0.0, -y), y - last), join);
}

// The circles' profile around the portraits' column, and from the column to right a band with the
// same profile across, fading out linearly from the solid part's edge. The larger of the two, so
// neither darkens the other.
float FindCoverage(float2 position)
{
    float across = FindRowDistance(position.y);
    float circle = Profile(length(float2(position.x, across)));
    float inner = solidShare * radius;
    if (position.x < 0.0 || position.x > right || right <= inner)
    {
        return circle;
    }
    float fade = 1.0 - saturate((position.x - inner) / (right - inner));
    return max(circle, fade * Profile(across));
}

// Domain-warped noise moves where each pixel samples the shape, which billows its outline like smoke.
float4 Smoke(Fragment input) : SV_Target
{
    float2 cell = input.uv / noiseCell;
    float2 push = float2(FractalNoise(cell + float2(0.0, rise)),
        FractalNoise(cell + float2(5.2, 1.3 + 1.6 * rise))) - 0.5;
    float coverage = FindCoverage(input.uv + 2.0 * warpReach * push);
    return float4(input.color.rgb, input.color.a * coverage);
}
)";

        // As the shader's cbuffer.
        struct Constants
        {
            float radius{ 0.0F };
            float right{ 0.0F };
            float pitch{ 0.0F };
            float last{ 0.0F };
            float noiseCell{ 0.0F };
            float warpReach{ 0.0F };
            float join{ kJoin };
            float rowBlend{ 0.0F };
            float solidShare{ kSolidShare };
            float softShare{ kSoftShare };
            float rise{ 0.0F };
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
            s_shader = GPU::CompilePixelShader(*device, kSource, "Smoke");
            s_failed = !s_shader.Get();
            return s_shader.Get();
        }
    }

    void Draw(std::span<const ImVec2> a_centers, float a_radius, float a_right)
    {
        auto* shader = a_centers.empty() || !(a_radius > 0.0F) ? nullptr : GetShader();
        if (!shader)
        {
            return;
        }
        const auto first = a_centers.front();
        const auto last = a_centers.back().y - first.y;
        const auto rows = a_centers.size();
        const Constants constants{ .radius = a_radius,
            .right = a_right - first.x,
            .pitch = rows > 1 ? last / static_cast<float>(rows - 1) : 0.0F,
            .last = last,
            .noiseCell = kNoiseCellFonts * ImGui::GetFontSize(),
            .warpReach = kWarpShare * a_radius,
            .rowBlend = kRowBlendShare * a_radius,
            .rise = static_cast<float>(ImGui::GetTime() * kRiseCellsPerSecond) };
        // The farthest the shape reaches, with the farthest the noise can push a sample.
        const auto margin = kSoftShare * a_radius + constants.warpReach;
        const ImVec2 uvMin{ -margin, -margin };
        const ImVec2 uvMax{ (std::max)(constants.right, kSoftShare * a_radius) + constants.warpReach, last + margin };
        auto* const drawList = ImGui::GetWindowDrawList();
        // The smoke reaches past the panel window's clip, which ends near the rows.
        drawList->PushClipRectFullScreen();
        GPU::AddShaded(*drawList, *shader, std::as_bytes(std::span{ &constants, 1 }),
            ImVec2{ first.x + uvMin.x, first.y + uvMin.y }, ImVec2{ first.x + uvMax.x, first.y + uvMax.y }, uvMin,
            uvMax, ImGui::GetColorU32(ImVec4{ 0.0F, 0.0F, 0.0F, kAlpha * Theme::GetBackgroundOpacity() }));
        drawList->PopClipRect();
    }
}
