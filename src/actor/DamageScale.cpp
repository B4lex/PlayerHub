#include "actor/DamageScale.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <vector>

namespace DamageScale
{
    namespace
    {
        constexpr std::string_view kPlugin = "Skyrim.esm";
        // The bandit melee templates, which own their stats (no stats template flag).
        constexpr std::array<RE::FormID, 6> kReferenceNPCs{ 0x00039CFD, 0x0001BCD9, 0x0001BCDA, 0x0001E60D,
            0x0001E610, 0x0001E611 };
        constexpr RE::FormID kFallbackRace = 0x00013746; // NordRace
        constexpr float kMinimumHealth = 1.0F;

        struct Tier
        {
            float level{ 0.0F };
            float health{ 0.0F };
        };

        // Written once on the game thread before s_ready; read-only afterwards.
        std::vector<Tier> s_tiers;
        float s_fallbackBase = 50.0F;
        float s_fallbackPerLevel = 10.0F;
        std::atomic_bool s_ready{ false };

        float ReadGameSetting(const char* a_name, float a_default)
        {
            auto* settings = RE::GameSettingCollection::GetSingleton();
            const auto* setting = settings ? settings->GetSetting(a_name) : nullptr;
            return setting ? setting->GetFloat() : a_default;
        }

        void ReadFallback(RE::TESDataHandler& a_data)
        {
            s_fallbackPerLevel = ReadGameSetting("fNPCHealthLevelBonus", s_fallbackPerLevel);
            if (const auto* race = a_data.LookupForm<RE::TESRace>(kFallbackRace, kPlugin))
            {
                s_fallbackBase = race->data.startingHealth;
            }
        }
    }

    void Initialize()
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data || s_ready.load(std::memory_order_acquire))
        {
            return;
        }
        for (const auto id : kReferenceNPCs)
        {
            const auto* npc = data->LookupForm<RE::TESNPC>(id, kPlugin);
            const auto health = npc ? npc->playerSkills.health : 0;
            if (!npc || health == 0)
            {
                logs::warn("Damage yardstick skipped reference NPC {:08X}: found={} health={}", id, npc != nullptr,
                    health);
                continue;
            }
            const auto level = npc->GetLevel();
            s_tiers.push_back(Tier{ .level = static_cast<float>(level), .health = static_cast<float>(health) });
            logs::debug("Damage yardstick tier: npc={:08X} level={} health={}", id, level, health);
        }
        std::ranges::sort(s_tiers, {}, &Tier::level);
        const auto repeated = std::ranges::unique(s_tiers, {}, &Tier::level);
        s_tiers.erase(repeated.begin(), repeated.end());
        if (s_tiers.size() < 2)
        {
            s_tiers.clear();
            ReadFallback(*data);
            logs::warn("Damage yardstick fell back to the Nord auto-calc: base={:.1f} perLevel={:.2f}",
                s_fallbackBase, s_fallbackPerLevel);
        }
        s_ready.store(true, std::memory_order_release);
    }

    float GetReferenceHealth(std::uint16_t a_level)
    {
        const auto level = static_cast<float>((std::max)(a_level, std::uint16_t{ 1 }));
        if (!s_ready.load(std::memory_order_acquire) || s_tiers.empty())
        {
            return (std::max)(kMinimumHealth, s_fallbackBase + (level - 1.0F) * s_fallbackPerLevel);
        }
        const auto& first = s_tiers.front();
        if (level <= first.level)
        {
            return (std::max)(kMinimumHealth, first.health);
        }
        // Past the last tier, the last tier's slope continues.
        std::size_t upper = 1;
        while (upper + 1 < s_tiers.size() && s_tiers[upper].level < level)
        {
            ++upper;
        }
        const auto& a = s_tiers[upper - 1];
        const auto& b = s_tiers[upper];
        const auto slope = (b.health - a.health) / (b.level - a.level);
        return (std::max)(kMinimumHealth, a.health + (level - a.level) * slope);
    }

    float GetBaseHit(std::uint16_t a_level)
    {
        constexpr float kReferenceHealthShare = 0.1F;
        return GetReferenceHealth(a_level) * kReferenceHealthShare;
    }
}
