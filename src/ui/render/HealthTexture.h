#pragma once

#include <imgui.h>

#include <optional>

namespace UI::HealthTexture
{
    // After the overlay's backends: builds the texture and registers it for the DX11 backend to upload.
    void Load();

    // A band of the texture that repeats along its width. A bar's length spans one period from
    // uStart + offset × uPeriod, for an offset in 0..1, which never reaches past the band: it
    // holds two periods, so a scrolling offset that wraps back to 0 shows the same texels.
    struct Band
    {
        float uStart{ 0.0F };
        float uPeriod{ 0.0F };
        // Inset by half a texel so linear filtering stays inside the band.
        float vTop{ 0.0F };
        float vBottom{ 0.0F };
    };

    struct Bands
    {
        ImTextureRef texture;
        // The health fill in its own colors.
        Band fill;
        // Light streaks with their strength in alpha, laid over the fill.
        Band wisps;
        // Gray grain, light around 1, for a fill tinted by its vertex color.
        Band grain;
    };

    // Empty before Load.
    [[nodiscard]] std::optional<Bands> Get();
}
