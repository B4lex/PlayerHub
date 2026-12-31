#include "sync/environment/SkyControl.h"
#include "runtime/GameThread.h"

#include <SKSE/SKSE.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace SkyControl
{
    namespace
    {
        constexpr std::uint32_t MakeTag(const char (&a_tag)[5])
        {
            return static_cast<std::uint32_t>(a_tag[0]) << 24 | static_cast<std::uint32_t>(a_tag[1]) << 16
                | static_cast<std::uint32_t>(a_tag[2]) << 8 | static_cast<std::uint32_t>(a_tag[3]);
        }

        constexpr std::uint32_t kSerializationID = MakeTag("PHUB");
        constexpr std::uint32_t kHeldWeatherRecord = MakeTag("WTHR");
        constexpr std::uint32_t kHeldWeatherVersion = 1;

        // Game thread, and the SKSE save callbacks, which run on it.
        RE::TESWeather* s_held = nullptr;
        // From the co-save of the game being loaded, until kPostLoadGame.
        RE::TESWeather* s_savedHeld = nullptr;

        RE::TESGlobal* GetHourGlobal()
        {
            auto* calendar = RE::Calendar::GetSingleton();
            return calendar ? calendar->gameHour : nullptr;
        }

        void OnSave(SKSE::SerializationInterface* a_interface)
        {
            if (!GameThread::IsAuthoritative())
            {
                logs::warn("Game saved off the main thread; the held party weather is not recorded");
                return;
            }
            auto* sky = RE::Sky::GetSingleton();
            if (!s_held || !sky || sky->overrideWeather != s_held)
            {
                return;
            }
            const auto formID = s_held->GetFormID();
            if (!a_interface->WriteRecord(kHeldWeatherRecord, kHeldWeatherVersion, formID))
            {
                logs::warn("Could not record the held party weather {:08X} in the co-save", formID);
            }
        }

        void OnLoad(SKSE::SerializationInterface* a_interface)
        {
            std::uint32_t type = 0;
            std::uint32_t version = 0;
            std::uint32_t length = 0;
            while (a_interface->GetNextRecordInfo(type, version, length))
            {
                if (type != kHeldWeatherRecord || version != kHeldWeatherVersion || length != sizeof(RE::FormID))
                {
                    continue;
                }
                RE::FormID saved = 0;
                RE::FormID resolved = 0;
                if (a_interface->ReadRecordData(saved) == sizeof(saved) && a_interface->ResolveFormID(saved, resolved))
                {
                    s_savedHeld = RE::TESForm::LookupByID<RE::TESWeather>(resolved);
                }
            }
        }

        void OnRevert(SKSE::SerializationInterface*)
        {
            s_savedHeld = nullptr;
        }
    }

    std::optional<float> ReadHour()
    {
        const auto* hour = GetHourGlobal();
        if (!hour || !std::isfinite(hour->value))
        {
            return std::nullopt;
        }
        // The global passes 24 until the calendar's next update rolls the date.
        const auto value = std::fmod(hour->value, Multiplayer::kHoursPerDay);
        return value < 0.0F || value >= Multiplayer::kHoursPerDay ? 0.0F : value;
    }

    void MoveClock(float a_hours)
    {
        auto* hour = GetHourGlobal();
        if (!hour || !std::isfinite(a_hours))
        {
            return;
        }
        // Calendar::Update (AE 36291) derives GameDaysPassed from GameHour every update and rolls
        // the day, month, and year once GameHour passes 24, so a forward move needs no date math.
        hour->value = (std::max)(hour->value + a_hours, 0.0F);
    }

    RE::TESWeather* GetCurrentWeather()
    {
        auto* sky = RE::Sky::GetSingleton();
        return sky ? sky->currentWeather : nullptr;
    }

    Multiplayer::WeatherClass Classify(const RE::TESWeather* a_weather)
    {
        using Flag = RE::TESWeather::WeatherDataFlag;
        if (!a_weather)
        {
            return Multiplayer::WeatherClass::kNone;
        }
        const auto& flags = a_weather->data.flags;
        if (flags.any(Flag::kPleasant))
        {
            return Multiplayer::WeatherClass::kPleasant;
        }
        if (flags.any(Flag::kCloudy))
        {
            return Multiplayer::WeatherClass::kCloudy;
        }
        if (flags.any(Flag::kRainy))
        {
            return Multiplayer::WeatherClass::kRainy;
        }
        if (flags.any(Flag::kSnow))
        {
            return Multiplayer::WeatherClass::kSnow;
        }
        return Multiplayer::WeatherClass::kNone;
    }

    RE::TESWeather* FindClimateWeather(Multiplayer::WeatherClass a_class)
    {
        auto* sky = RE::Sky::GetSingleton();
        if (a_class == Multiplayer::WeatherClass::kNone || !sky || !sky->currentClimate)
        {
            return nullptr;
        }
        RE::TESWeather* best = nullptr;
        std::uint32_t bestChance = 0;
        for (const auto* type : sky->currentClimate->weatherList)
        {
            if (type && type->weather && Classify(type->weather) == a_class && (!best || type->chance > bestChance))
            {
                best = type->weather;
                bestChance = type->chance;
            }
        }
        return best;
    }

    bool HoldWeather(RE::TESWeather* a_weather)
    {
        auto* sky = RE::Sky::GetSingleton();
        if (!sky || !a_weather)
        {
            return false;
        }
        if (sky->overrideWeather && sky->overrideWeather != s_held)
        {
            if (s_held)
            {
                logs::debug("Party weather {:08X} gave way to override {:08X}", s_held->GetFormID(),
                    sky->overrideWeather->GetFormID());
                s_held = nullptr;
            }
            return false;
        }
        if (sky->overrideWeather == a_weather)
        {
            return true;
        }
        // Sky::SetWeather with override only sets the override, which the sky's update moves to
        // over its usual transition; accelerate shortens it for the first one.
        const bool first = s_held == nullptr;
        sky->SetWeather(a_weather, true, first);
        s_held = a_weather;
        logs::debug("Holding party weather {:08X} ({})", a_weather->GetFormID(), first ? "accelerated" : "transition");
        return true;
    }

    void ReleaseWeather()
    {
        if (!s_held)
        {
            return;
        }
        auto* sky = RE::Sky::GetSingleton();
        if (sky && sky->overrideWeather == s_held)
        {
            sky->ReleaseWeatherOverride();
            logs::debug("Released party weather {:08X}", s_held->GetFormID());
        }
        s_held = nullptr;
    }

    void RegisterSerialization()
    {
        const auto* serialization = SKSE::GetSerializationInterface();
        if (!serialization)
        {
            logs::warn("SKSE serialization is unavailable; a save keeps a held party weather");
            return;
        }
        serialization->SetUniqueID(kSerializationID);
        serialization->SetSaveCallback(OnSave);
        serialization->SetLoadCallback(OnLoad);
        serialization->SetRevertCallback(OnRevert);
    }

    void ForgetHeldWeather()
    {
        s_held = nullptr;
    }

    void OnGameLoaded()
    {
        if (!GameThread::Require("SkyControl::OnGameLoaded"))
        {
            return;
        }
        auto* sky = RE::Sky::GetSingleton();
        if (s_savedHeld && sky && sky->overrideWeather == s_savedHeld)
        {
            s_held = s_savedHeld;
            logs::debug("Loaded game holds party weather {:08X}", s_held->GetFormID());
        }
        s_savedHeld = nullptr;
    }
}
