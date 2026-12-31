#pragma once

#include "runtime/CodeDetour.h"

#include <cstddef>

// Local detection hears a remote actor's movement and sneaking from its source.
namespace DetectionPresentation
{
    // Trampoline bytes InstallHooks needs: three call detours.
    inline constexpr std::size_t kTrampolineSize = 3 * CodeDetour::kCallDetourTrampolineSize;

    void InstallHooks();
}
