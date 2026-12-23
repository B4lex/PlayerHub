#pragma once

#include <RE/Skyrim.h>

#include <array>
#include <cstddef>
#include <cstdint>

// Actor::UseSkill (vfunc 0xF7), the engine's skill XP, as detours of its virtual calls see it.
namespace SkillUse
{
    // call [rax+7B8h]
    inline constexpr std::array<std::uint8_t, 6> kCall{ 0xFF, 0x90, 0xB8, 0x07, 0x00, 0x00 };

    // The call a detour replaced, with its arguments.
    inline void CallOriginal(
        RE::Actor* a_actor, RE::ActorValue a_skill, float a_points, RE::TESForm* a_advance, std::uint32_t a_arg5)
    {
        using func_t = void(RE::Actor*, RE::ActorValue, float, RE::TESForm*, std::uint32_t);
        constexpr std::size_t kUseSkill = 0xF7;
        const auto* vtable = *reinterpret_cast<func_t* const* const*>(a_actor);
        vtable[kUseSkill](a_actor, a_skill, a_points, a_advance, a_arg5);
    }
}
