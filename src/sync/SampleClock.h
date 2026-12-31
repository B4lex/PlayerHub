#pragma once

#include "protocol/Quantization.h"

#include <chrono>
#include <cstdint>

namespace SampleClock
{
    // The time a sample is stamped with, in milliseconds modulo Network::kSampleTimeModulus.
    [[nodiscard]] inline std::uint32_t Now()
    {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch());
        return static_cast<std::uint32_t>(now.count() % Network::kSampleTimeModulus);
    }
}
