#pragma once

#include "protocol/PartyState.h"

#include <RE/Skyrim.h>

#include <optional>

namespace SkyControl
{
    // Game thread.
    // 0 to below Multiplayer::kHoursPerDay; empty without a calendar.
    [[nodiscard]] std::optional<float> ReadHour();
    // A negative a_hours must not pass midnight.
    void MoveClock(float a_hours);

    [[nodiscard]] RE::TESWeather* GetCurrentWeather();
    [[nodiscard]] Multiplayer::WeatherClass Classify(const RE::TESWeather* a_weather);
    // The current climate's most likely weather of a_class; null without one.
    [[nodiscard]] RE::TESWeather* FindClimateWeather(Multiplayer::WeatherClass a_class);

    // Holds a_weather as the sky's override weather. False while an override this plugin did not
    // set, such as a quest script's, holds the sky.
    bool HoldWeather(RE::TESWeather* a_weather);
    // Lets the sky's own weather return, when the override is still the one HoldWeather set.
    void ReleaseWeather();

    // Remembers a held override in the SKSE co-save, so a save loaded outside the shared weather
    // gets its own weather back.
    void RegisterSerialization();
    // kNewGame and kPreLoadGame: the loaded sky replaces the held override.
    void ForgetHeldWeather();
    // kPostLoadGame.
    void OnGameLoaded();
}
