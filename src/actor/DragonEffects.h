#pragma once

#include <cstdint>
#include <string_view>

struct RemoteActor;

// The sounds and dust of a dragon stand-in's takeoffs, landings, tail and wing strikes, and flybys,
// which its detached dragonActorScript would play on its graph's events.
namespace DragonEffects
{
    // The bit of a graph event the script answers with one of these effects, or 0. Any thread.
    [[nodiscard]] std::uint32_t GetEventBit(std::string_view a_eventName) noexcept;

    // Game thread, every pass: plays the effects of the events its graph sent since the last one, or
    // drops them for a hidden stand-in or one whose enemy lacks the script.
    void Play(const RemoteActor& a_remote, bool a_plays);
}
