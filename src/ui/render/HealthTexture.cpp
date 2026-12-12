#include "ui/render/HealthTexture.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace UI::HealthTexture
{
    namespace
    {
        // Texels in one period, which a bar's length spans.
        constexpr int kPeriod = 384;
        // Two periods, and a column past them for linear filtering at the last one.
        constexpr int kWidth = 2 * kPeriod + 1;
        constexpr int kBandHeight = 24;
        // Rows between the bands, so linear filtering at one band's edge does not reach the next.
        constexpr int kBandGap = 2;
        constexpr int kFillTop = 0;
        constexpr int kWispsTop = kBandHeight + kBandGap;
        constexpr int kGrainTop = 2 * (kBandHeight + kBandGap);
        constexpr int kHeight = kGrainTop + kBandHeight;
        // Noise cells in one period. The noise repeats with the period only while every scale
        // applied to x below keeps this a whole number of cells.
        constexpr int kCellsAcross = 10;

        struct Color
        {
            float r{ 0.0F };
            float g{ 0.0F };
            float b{ 0.0F };
        };

        struct Stop
        {
            float at{ 0.0F };
            Color color;
        };

        // Red to a light bright red, by heat.
        constexpr std::array kHeatRamp{
            Stop{ 0.0F, { 0.50F, 0.09F, 0.09F } },
            Stop{ 0.5F, { 0.76F, 0.16F, 0.14F } },
            Stop{ 1.0F, { 0.92F, 0.27F, 0.21F } },
        };
        constexpr Color kSpecularColor{ 1.0F, 0.80F, 0.76F };
        constexpr Color kWispColor{ 1.0F, 0.66F, 0.56F };
        constexpr float kWispAlpha = 0.45F;
        constexpr Color kEmberColor{ 1.0F, 0.78F, 0.38F };
        constexpr int kEmbers = 22;

        ImTextureData s_texture;
        bool s_loaded{ false };

        float Hash(int a_x, int a_y, std::uint32_t a_seed)
        {
            auto hash = static_cast<std::uint32_t>(a_x) * 374761393U + static_cast<std::uint32_t>(a_y) * 668265263U
                + a_seed * 2246822519U;
            hash = (hash ^ (hash >> 13)) * 1274126177U;
            hash ^= hash >> 16;
            return static_cast<float>(hash & 0xFFFFFFU) / static_cast<float>(0xFFFFFFU);
        }

        float Smooth(float a_t)
        {
            return a_t * a_t * (3.0F - 2.0F * a_t);
        }

        float SmoothStep(float a_from, float a_to, float a_value)
        {
            return Smooth(std::clamp((a_value - a_from) / (a_to - a_from), 0.0F, 1.0F));
        }

        // Repeats every a_period cells along x.
        float ValueNoise(float a_x, float a_y, int a_period, std::uint32_t a_seed)
        {
            const auto x = static_cast<int>(std::floor(a_x));
            const auto y = static_cast<int>(std::floor(a_y));
            const auto fx = Smooth(a_x - static_cast<float>(x));
            const auto fy = Smooth(a_y - static_cast<float>(y));
            const auto wrap = [a_period](int a_cell) { return ((a_cell % a_period) + a_period) % a_period; };
            const auto left = wrap(x);
            const auto right = wrap(x + 1);
            const auto top = std::lerp(Hash(left, y, a_seed), Hash(right, y, a_seed), fx);
            const auto bottom = std::lerp(Hash(left, y + 1, a_seed), Hash(right, y + 1, a_seed), fx);
            return std::lerp(top, bottom, fy);
        }

        // 0..1, most often near 0.5; repeats every a_period cells along x.
        float FractalNoise(float a_x, float a_y, int a_period, std::uint32_t a_seed, int a_octaves = 3)
        {
            float sum = 0.0F;
            float amplitude = 0.5F;
            float total = 0.0F;
            for (int octave = 0; octave < a_octaves; ++octave)
            {
                sum += amplitude * ValueNoise(a_x, a_y, a_period, a_seed + static_cast<std::uint32_t>(octave) * 101U);
                total += amplitude;
                a_x *= 2.0F;
                a_y *= 2.0F;
                a_period *= 2;
                amplitude *= 0.5F;
            }
            return sum / total;
        }

        Color Mix(const Color& a_from, const Color& a_to, float a_t)
        {
            return Color{ std::lerp(a_from.r, a_to.r, a_t), std::lerp(a_from.g, a_to.g, a_t),
                std::lerp(a_from.b, a_to.b, a_t) };
        }

        Color Ramp(float a_heat)
        {
            if (a_heat <= kHeatRamp.front().at)
            {
                return kHeatRamp.front().color;
            }
            for (std::size_t index = 1; index < kHeatRamp.size(); ++index)
            {
                const auto& next = kHeatRamp[index];
                if (a_heat <= next.at)
                {
                    const auto& last = kHeatRamp[index - 1];
                    return Mix(last.color, next.color, (a_heat - last.at) / (next.at - last.at));
                }
            }
            return kHeatRamp.back().color;
        }

        // Noise cells from the band's left edge.
        float CellsAt(int a_x)
        {
            return (static_cast<float>(a_x) + 0.5F) / kPeriod * kCellsAcross;
        }

        // Soft marbling from domain-warped noise. The warp's half scale keeps a whole number of
        // cells in a period.
        float Marble(float a_x, float a_y)
        {
            constexpr int kWarpPeriod = kCellsAcross / 2;
            const auto warpX = FractalNoise(a_x * 0.5F, a_y * 1.5F, kWarpPeriod, 11U);
            const auto warpY = FractalNoise(a_x * 0.5F + 3.0F, a_y * 1.5F, kWarpPeriod, 23U);
            return FractalNoise(a_x + 2.0F * warpX, a_y * 2.0F + 2.0F * warpY, kCellsAcross, 37U);
        }

        void Write(int a_x, int a_y, const Color& a_color, float a_alpha = 1.0F)
        {
            auto* const pixel = static_cast<unsigned char*>(s_texture.GetPixelsAt(a_x, a_y));
            const auto channel = [](float a_value) {
                return static_cast<unsigned char>(std::lround(std::clamp(a_value, 0.0F, 1.0F) * 255.0F));
            };
            pixel[0] = channel(a_color.r);
            pixel[1] = channel(a_color.g);
            pixel[2] = channel(a_color.b);
            pixel[3] = channel(a_alpha);
        }

        float Along(int a_y)
        {
            return (static_cast<float>(a_y) + 0.5F) / kBandHeight;
        }

        // Lit like a rounded tube: brightest along the middle, darker at the edges, with a faint
        // highlight under the top edge.
        void BuildFill()
        {
            for (int y = 0; y < kBandHeight; ++y)
            {
                const auto v = Along(y);
                const auto edge = 1.0F - std::abs(2.0F * v - 1.0F);
                const auto core = std::exp(-std::pow((v - 0.5F) / 0.25F, 2.0F));
                const auto shade = 0.62F + 0.38F * std::sqrt(edge);
                const auto specular = 0.1F * std::exp(-std::pow((v - 0.2F) / 0.08F, 2.0F));
                for (int x = 0; x < kWidth; ++x)
                {
                    const auto heat
                        = 0.3F + 0.35F * SmoothStep(0.3F, 0.7F, Marble(CellsAt(x), v * 2.0F)) + 0.35F * core;
                    const auto color = Ramp(heat);
                    Write(x, kFillTop + y,
                        Color{ color.r * shade + specular * kSpecularColor.r,
                            color.g * shade + specular * kSpecularColor.g,
                            color.b * shade + specular * kSpecularColor.b });
                }
            }
        }

        // Thin streaks along the bar, strongest near the middle and gone at the edges, and
        // embers scattered through them. Each ember is stamped once per period, from one before
        // the band, so the band repeats as the fill's does.
        void BuildWisps()
        {
            struct Texel
            {
                Color color;
                float alpha{ 0.0F };
            };
            std::vector<Texel> texels(static_cast<std::size_t>(kWidth) * kBandHeight);
            const auto at
                = [&](int a_x, int a_y) -> Texel& { return texels[static_cast<std::size_t>(a_y) * kWidth + a_x]; };
            constexpr int kWispPeriod = kCellsAcross / 2;
            for (int y = 0; y < kBandHeight; ++y)
            {
                const auto v = Along(y);
                const auto edge = 1.0F - std::abs(2.0F * v - 1.0F);
                for (int x = 0; x < kWidth; ++x)
                {
                    const auto cells = CellsAt(x);
                    const auto warp = FractalNoise(cells * 0.5F, v * 2.0F, kWispPeriod, 61U);
                    const auto streak = FractalNoise(cells * 0.5F + 1.5F * warp, v * 7.0F, kWispPeriod, 53U);
                    const auto strength = SmoothStep(0.52F, 0.74F, streak) * SmoothStep(0.0F, 0.6F, edge);
                    at(x, y) = Texel{ kWispColor, kWispAlpha * strength };
                }
            }
            for (int ember = 0; ember < kEmbers; ++ember)
            {
                const auto centerY = (0.25F + 0.5F * Hash(ember, 1, 71U)) * kBandHeight;
                const auto radius = 0.6F + 0.5F * Hash(ember, 2, 71U + static_cast<std::uint32_t>(ember));
                const auto strength = 0.45F + 0.55F * Hash(ember, 3, 71U);
                const auto reach = static_cast<int>(std::ceil(radius * 3.0F));
                for (auto copy = -1; copy <= kWidth / kPeriod; ++copy)
                {
                    const auto centerX = Hash(ember, 0, 71U) * kPeriod + static_cast<float>(copy * kPeriod);
                    for (auto y = static_cast<int>(centerY) - reach; y <= static_cast<int>(centerY) + reach; ++y)
                    {
                        for (auto x = static_cast<int>(centerX) - reach; x <= static_cast<int>(centerX) + reach; ++x)
                        {
                            if (y < 0 || y >= kBandHeight || x < 0 || x >= kWidth)
                            {
                                continue;
                            }
                            const auto dx = static_cast<float>(x) + 0.5F - centerX;
                            const auto dy = static_cast<float>(y) + 0.5F - centerY;
                            const auto glow
                                = (std::min)(1.0F, strength * std::exp(-(dx * dx + dy * dy) / (radius * radius)));
                            // The ember over the wisp, as alpha blending would lay it.
                            auto& texel = at(x, y);
                            const auto alpha = glow + texel.alpha * (1.0F - glow);
                            if (alpha > 0.0F)
                            {
                                texel.color = Mix(texel.color, kEmberColor, glow / alpha);
                                texel.alpha = alpha;
                            }
                        }
                    }
                }
            }
            for (int y = 0; y < kBandHeight; ++y)
            {
                for (int x = 0; x < kWidth; ++x)
                {
                    Write(x, kWispsTop + y, at(x, y).color, at(x, y).alpha);
                }
            }
        }

        // The fill's marbling in gray, shaded as the fill.
        void BuildGrain()
        {
            for (int y = 0; y < kBandHeight; ++y)
            {
                const auto v = Along(y);
                const auto edge = 1.0F - std::abs(2.0F * v - 1.0F);
                const auto shade = 0.62F + 0.38F * std::sqrt(edge);
                const auto specular = 0.08F * std::exp(-std::pow((v - 0.2F) / 0.08F, 2.0F));
                for (int x = 0; x < kWidth; ++x)
                {
                    const auto gray
                        = (0.9F + 0.1F * SmoothStep(0.3F, 0.7F, Marble(CellsAt(x), v * 2.0F))) * shade + specular;
                    Write(x, kGrainTop + y, Color{ gray, gray, gray });
                }
            }
        }

        Band MakeBand(int a_top)
        {
            constexpr auto kTexelV = 0.5F / kHeight;
            return Band{ .uStart = 0.5F / kWidth,
                .uPeriod = static_cast<float>(kPeriod) / kWidth,
                .vTop = static_cast<float>(a_top) / kHeight + kTexelV,
                .vBottom = static_cast<float>(a_top + kBandHeight) / kHeight - kTexelV };
        }
    }

    void Load()
    {
        if (s_loaded)
        {
            return;
        }
        s_texture.Create(ImTextureFormat_RGBA32, kWidth, kHeight);
        BuildFill();
        BuildWisps();
        BuildGrain();
        ImGui::RegisterUserTexture(&s_texture);
        s_loaded = true;
    }

    std::optional<Bands> Get()
    {
        if (!s_loaded)
        {
            return std::nullopt;
        }
        return Bands{ .texture = s_texture.GetTexRef(),
            .fill = MakeBand(kFillTop),
            .wisps = MakeBand(kWispsTop),
            .grain = MakeBand(kGrainTop) };
    }
}
