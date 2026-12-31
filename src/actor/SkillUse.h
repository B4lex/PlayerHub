#pragma once

#include <array>
#include <cstdint>

// The virtual calls of Actor::UseSkill (vfunc 0xF7), the engine's skill XP, that detours replace.
namespace SkillUse
{
    // call [rax+7B8h]
    inline constexpr std::array<std::uint8_t, 6> kCall{ 0xFF, 0x90, 0xB8, 0x07, 0x00, 0x00 };
}
