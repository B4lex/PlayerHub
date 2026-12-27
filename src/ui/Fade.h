#pragma once

#include "runtime/FrameTime.h"

#include <imgui.h>

#include <algorithm>

namespace UI
{
    // The opacity of something that fades in while it shows and out once it does not.
    class Fade
    {
    public:
        static constexpr float kSeconds = 0.15F;

        Fade() = default;
        explicit Fade(float a_alpha)
            : alpha(a_alpha)
        {
        }

        // Once per frame.
        float Advance(bool a_shown)
        {
            const auto step = FrameTime::Clamp(ImGui::GetIO().DeltaTime) / kSeconds;
            alpha = std::clamp(alpha + (a_shown ? step : -step), 0.0F, 1.0F);
            return alpha;
        }

        [[nodiscard]] float Get() const { return alpha; }

    private:
        float alpha{ 0.0F };
    };
}
