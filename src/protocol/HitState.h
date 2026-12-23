#pragma once

#include "protocol/SharedActorState.h"
#include "protocol/FormReference.h"
#include "protocol/ItemEffect.h"
#include "protocol/Session.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace Multiplayer
{
    // A hit's shares travel in fixed point: kHitShareScale is one reference health at the hit's
    // level, the shared enemy's on a hit on or by one and otherwise the target's. The ceilings are the server's validate.MaximumHit*.
    inline constexpr std::uint32_t kHitShareScale = 10000;
    inline constexpr float kMaximumHitShare = 10.0F;
    inline constexpr std::size_t kMaximumHitEffects = 4;
    inline constexpr float kMaximumHitEffectSeconds = 60.0F;
    inline constexpr std::uint32_t kHitStaggerScale = 1000;
    inline constexpr float kMaximumHitStagger = 10.0F;
    inline constexpr std::uint8_t kMaximumHitWeaponType = 9;
    // A weapon's enchantment and its poison.
    inline constexpr std::size_t kMaximumHitItems = 2;

    enum class HitKind : std::uint8_t
    {
        kMelee = 1,
        kBash,
        kArrow,
        // A spell, staff, or shout: effects only.
        kSpell,
        // A spell's or staff's health restored: kHealth effects only.
        kHeal
    };

    [[nodiscard]] constexpr const char* GetHitKindName(HitKind a_kind) noexcept
    {
        switch (a_kind)
        {
            case HitKind::kMelee:
                return "melee";
            case HitKind::kBash:
                return "bash";
            case HitKind::kArrow:
                return "arrow";
            case HitKind::kSpell:
                return "spell";
            case HitKind::kHeal:
                return "heal";
        }
        return "unknown";
    }

    namespace HitFlags
    {
        inline constexpr std::uint32_t kPowerAttack = 1U << 0;
        inline constexpr std::uint32_t kLeftHand = 1U << 1;
        inline constexpr std::uint32_t kTimedBash = 1U << 2;
        inline constexpr std::uint32_t kCritical = 1U << 3;
        inline constexpr std::uint32_t kSneak = 1U << 4;
        inline constexpr std::uint32_t kKnown = (1U << 5) - 1;
    }

    enum class HitEffectType : std::uint8_t
    {
        kFire = 1,
        kFrost,
        kShock,
        kPoison,
        kHealth
    };

    [[nodiscard]] constexpr const char* GetHitEffectTypeName(HitEffectType a_type) noexcept
    {
        switch (a_type)
        {
            case HitEffectType::kFire:
                return "fire";
            case HitEffectType::kFrost:
                return "frost";
            case HitEffectType::kShock:
                return "shock";
            case HitEffectType::kPoison:
                return "poison";
            case HitEffectType::kHealth:
                return "health";
        }
        return "unknown";
    }

    struct HitEffect
    {
        HitEffectType type{ HitEffectType::kHealth };
        // The share over the whole duration.
        float share{ 0.0F };
        float durationSeconds{ 0.0F };
    };

    // A weapon's enchantment or poison that landed with a melee hit or arrow.
    struct HitItem
    {
        bool poison{ false };
        // A plugin's item, or the effects of one a player made; never both.
        FormReference item;
        std::vector<ItemEffect> effects;
    };

    [[nodiscard]] inline bool IsValidHitItem(const HitItem& a_item)
    {
        return a_item.item.IsEmpty() != a_item.effects.empty() && IsValidFormReference(a_item.item, true)
            && AreValidItemEffects(a_item.effects);
    }

    struct Hit
    {
        std::uint32_t sequence{ 0 };
        // Sent: the target's session or its companion's owner's, 0 on an enemy. Received: the
        // sender's, the leader's for an enemy's hit.
        SessionID session{ 0 };
        // A member's or its companion's hit on its leader's shared enemy: sent with session 0, received
        // by the leader.
        SharedActorID targetEnemy{ 0 };
        // The leader's enemy that dealt the hit: sent by the leader, received by the member hit or
        // whose companion was hit.
        SharedActorID attackerEnemy{ 0 };
        // The companion of session that attackerEnemy hit, received by its owner.
        SharedActorID targetCompanion{ 0 };
        // The sender's companion that hit targetEnemy.
        SharedActorID attackerCompanion{ 0 };
        HitKind kind{ HitKind::kMelee };
        std::uint32_t flags{ 0 };
        // The share before the target's defense.
        float physical{ 0.0F };
        std::array<HitEffect, kMaximumHitEffects> effects{};
        std::uint8_t effectCount{ 0 };
        // The engine's stagger magnitude.
        float stagger{ 0.0F };
        std::optional<FormReference> weapon;
        std::uint8_t weaponType{ 0 };
        // A melee hit's or arrow's only.
        std::vector<HitItem> items;
        // Received only: the attacker's one-way latency and the server's wait.
        float ageSeconds{ 0.0F };
    };

    // For logs: each effect as type:share/seconds.
    [[nodiscard]] inline std::string DescribeHitEffects(const Hit& a_hit)
    {
        std::string text;
        for (std::uint8_t i = 0; i < a_hit.effectCount && i < kMaximumHitEffects; ++i)
        {
            const auto& effect = a_hit.effects[i];
            std::format_to(std::back_inserter(text), "{}{}:{:.4f}/{:.0f}s", text.empty() ? "" : ",",
                GetHitEffectTypeName(effect.type), effect.share, effect.durationSeconds);
        }
        return text.empty() ? std::string{ "none" } : text;
    }

    // For logs: each item as poison or enchantment, with its form or effect count.
    [[nodiscard]] inline std::string DescribeHitItems(const Hit& a_hit)
    {
        std::string text;
        for (const auto& item : a_hit.items)
        {
            std::format_to(std::back_inserter(text), "{}{}:", text.empty() ? "" : ",",
                item.poison ? "poison" : "enchantment");
            if (item.item.IsEmpty())
            {
                std::format_to(std::back_inserter(text), "{} effects", item.effects.size());
            }
            else
            {
                std::format_to(std::back_inserter(text), "{}|{:06X}", item.item.plugin, item.item.localFormID);
            }
        }
        return text.empty() ? std::string{ "none" } : text;
    }

    [[nodiscard]] inline std::uint32_t QuantizeHitShare(float a_share) noexcept
    {
        if (!std::isfinite(a_share))
        {
            return 0;
        }
        return static_cast<std::uint32_t>(
            std::lround(std::clamp(a_share, 0.0F, kMaximumHitShare) * static_cast<float>(kHitShareScale)));
    }

    [[nodiscard]] constexpr float DequantizeHitShare(std::uint32_t a_value) noexcept
    {
        return static_cast<float>(a_value) / static_cast<float>(kHitShareScale);
    }

    [[nodiscard]] inline std::uint32_t QuantizeHitStagger(float a_stagger) noexcept
    {
        if (!std::isfinite(a_stagger))
        {
            return 0;
        }
        return static_cast<std::uint32_t>(
            std::lround(std::clamp(a_stagger, 0.0F, kMaximumHitStagger) * static_cast<float>(kHitStaggerScale)));
    }

    [[nodiscard]] constexpr float DequantizeHitStagger(std::uint32_t a_value) noexcept
    {
        return static_cast<float>(a_value) / static_cast<float>(kHitStaggerScale);
    }
}
