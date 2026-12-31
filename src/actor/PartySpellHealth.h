#pragma once

#include "runtime/CodeDetour.h"

#include <cstddef>

// The local player's health under a party member's native spells and shouts: their
// effects land, and the health they would take is cut, since the member's synced
// spell hit carries it. The same hook cuts every change a harmful effect that
// HarmPresentation attached would make to a stand-in.
namespace PartySpellHealth
{
    // One entry detour with a 6-byte prologue.
    inline constexpr std::size_t kTrampolineSize = CodeDetour::EntryDetourTrampolineSize(6);

    void InstallHooks();
    [[nodiscard]] bool IsInstalled();
}
