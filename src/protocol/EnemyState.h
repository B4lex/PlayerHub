#pragma once

#include "protocol/EffectState.h"
#include "protocol/EquipmentState.h"
#include "protocol/FlyState.h"
#include "protocol/FormReference.h"
#include "protocol/Session.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Multiplayer
{
    // The leader's reference FormID: an identifier only, unique for an epoch.
    using EnemyID = std::uint32_t;
    // One audience of a leader's enemies, as the server numbers it; 0 for none.
    using EnemyEpoch = std::uint32_t;

    // The server's validate.MaximumEnemies and the nanopb max_count of EnemyStates.enemies.
    inline constexpr std::size_t kMaximumEnemies = 64;
    // Per enemy and EnemyActions message; the nanopb max_count and max_size of EnemyGraphEvents.events.
    inline constexpr std::size_t kMaximumEnemyGraphEvents = 16;
    inline constexpr std::size_t kMaximumEnemyGraphEventBytes = 96;
    // Health travels in per mille of the maximum.
    inline constexpr std::uint16_t kMaximumEnemyHealth = 1000;
    inline constexpr float kMinimumEnemyScale = 0.01F;
    inline constexpr float kMaximumEnemyScale = 10.0F;

    namespace EnemyFlags
    {
        inline constexpr std::uint32_t kDead = 1U << 0;
        inline constexpr std::uint32_t kWeaponDrawn = 1U << 1;
        inline constexpr std::uint32_t kInCombat = 1U << 2;
        inline constexpr std::uint32_t kSneaking = 1U << 3;
        inline constexpr std::uint32_t kCastingLeft = 1U << 4;
        inline constexpr std::uint32_t kCastingRight = 1U << 5;
        inline constexpr std::uint32_t kCastReleasedLeft = 1U << 6;
        inline constexpr std::uint32_t kCastReleasedRight = 1U << 7;
        inline constexpr std::uint32_t kDualCasting = 1U << 8;
        inline constexpr std::uint32_t kShouting = 1U << 9;
        inline constexpr std::uint32_t kShoutReleased = 1U << 10;
        inline constexpr std::uint32_t kShoutTwoWords = 1U << 11;
        inline constexpr std::uint32_t kShoutThreeWords = 1U << 12;
        inline constexpr std::uint32_t kShoutFailed = 1U << 13;
        // In furniture until its exit ends, while EnemyInfo::furniture is already empty.
        inline constexpr std::uint32_t kInFurniture = 1U << 14;
        // Swings and projectiles pass through it (Actor::IsGhost).
        inline constexpr std::uint32_t kGhost = 1U << 15;
        // A flying race's fly state, and its wing state while it cruises or acts in flight.
        inline constexpr std::uint32_t kFlyStateShift = 16;
        inline constexpr std::uint32_t kFlyStateMask = 0x7U << kFlyStateShift;
        inline constexpr std::uint32_t kWingStateShift = 19;
        inline constexpr std::uint32_t kWingStateMask = 0x3U << kWingStateShift;
        inline constexpr std::uint32_t kKnown = (1U << 21) - 1;
        // How the enemy's body is held, which a graph blends into over time.
        inline constexpr std::uint32_t kStance = kWeaponDrawn | kSneaking | kFlyStateMask | kWingStateMask;

        [[nodiscard]] constexpr std::uint32_t MakeFlight(FlyState a_flyState, WingState a_wingState) noexcept
        {
            return static_cast<std::uint32_t>(a_flyState) << kFlyStateShift
                | static_cast<std::uint32_t>(a_wingState) << kWingStateShift;
        }

        [[nodiscard]] constexpr FlyState GetFlyState(std::uint32_t a_flags) noexcept
        {
            return static_cast<FlyState>((a_flags & kFlyStateMask) >> kFlyStateShift);
        }

        [[nodiscard]] constexpr WingState GetWingState(std::uint32_t a_flags) noexcept
        {
            return static_cast<WingState>((a_flags & kWingStateMask) >> kWingStateShift);
        }

        [[nodiscard]] constexpr bool IsValidFlight(std::uint32_t a_flags) noexcept
        {
            const auto flyState = GetFlyState(a_flags);
            return flyState <= kMaximumFlyState
                && ((a_flags & kWingStateMask) == 0 || flyState == FlyState::kCruising
                    || flyState == FlyState::kAction);
        }

        [[nodiscard]] constexpr bool IsValid(std::uint32_t a_flags) noexcept
        {
            const auto needs = [a_flags](std::uint32_t a_flag, std::uint32_t a_needed) {
                return (a_flags & a_flag) == 0 || (a_flags & a_needed) != 0;
            };
            constexpr auto kWords = kShoutTwoWords | kShoutThreeWords;
            return (a_flags & ~kKnown) == 0 && needs(kCastReleasedLeft, kCastingLeft)
                && needs(kCastReleasedRight, kCastingRight) && needs(kDualCasting, kCastingLeft)
                && needs(kShoutReleased, kShouting) && needs(kWords, kShouting) && needs(kShoutFailed, kShoutReleased)
                && (a_flags & kWords) != kWords && IsValidFlight(a_flags);
        }

        // The words of a shout, 1 to 3 while shouting, else 0.
        [[nodiscard]] constexpr std::uint8_t GetShoutWords(std::uint32_t a_flags) noexcept
        {
            if ((a_flags & kShouting) == 0)
            {
                return 0;
            }
            return (a_flags & kShoutThreeWords) != 0 ? 3 : (a_flags & kShoutTwoWords) != 0 ? 2 : 1;
        }

        [[nodiscard]] constexpr std::uint32_t MakeShoutWords(std::uint8_t a_words) noexcept
        {
            return a_words >= 3 ? kShoutThreeWords : a_words == 2 ? kShoutTwoWords : 0;
        }

        static_assert(IsValid(kCastingLeft | kCastReleasedLeft | kDualCasting));
        static_assert(!IsValid(kCastReleasedRight | kCastingLeft));
        static_assert(!IsValid(kDualCasting));
        static_assert(IsValid(kShouting | kShoutReleased | kShoutThreeWords | kShoutFailed));
        static_assert(!IsValid(kShoutReleased));
        static_assert(!IsValid(kShoutTwoWords));
        static_assert(!IsValid(kShouting | kShoutFailed));
        static_assert(!IsValid(kShouting | kShoutTwoWords | kShoutThreeWords));
        static_assert(IsValid(kInFurniture | kGhost));
        static_assert(!IsValid(1U << 21) && !IsValid(kFlyStateMask));
        static_assert(IsValid(MakeFlight(FlyState::kAction, WingState::kFeathering)));
        static_assert(!IsValid(MakeFlight(FlyState::kHovering, WingState::kFlapping)));
        static_assert(GetShoutWords(kShouting | MakeShoutWords(2)) == 2 && GetShoutWords(MakeShoutWords(3)) == 0);
    }

    // One of the leader's enemies: its identity and look.
    struct EnemyInfo
    {
        EnemyEpoch epoch{ 0 };
        EnemyID id{ 0 };
        // Empty for a reference created at run time.
        FormReference reference;
        // The actor base, or a leveled actor's pick from its leveled list.
        FormReference base;
        FormReference race;
        bool female{ false };
        std::uint16_t level{ 0 };
        float scale{ 1.0F };
        // Without a default outfit, a vampire lord's items, or a shout.
        PlayerEquipment equipment;
        // Its effects that show on it, as a player's.
        std::vector<ActiveEffect> effects;
        // The placed furniture it sits or lies in; empty for none, from its stand-up or wake on.
        FormReference furniture;
        // Its race flies: a dragon.
        bool flies{ false };
        // Its dragonActorScript is bound: it plays the script's effects, and its corpse burns for its
        // soul. A leveled dragon has it from its own base, not from the pick that base names.
        bool dragonScript{ false };
    };

    struct EnemyRemove
    {
        EnemyEpoch epoch{ 0 };
        EnemyID id{ 0 };
    };

    struct EnemyState
    {
        EnemyID id{ 0 };
        // Game units and radians; quantized as a checkpoint's.
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
        float heading{ 0.0F };
        // Per mille of the maximum.
        std::uint16_t health{ kMaximumEnemyHealth };
        std::uint32_t flags{ 0 };
        // The shout it shouts; set exactly with EnemyFlags::kShouting.
        FormReference shout;
        // A flying race's data.angle.x: its body's pitch in flight, its aim on the ground.
        float pitch{ 0.0F };
    };

    // The states of the enemies due since the previous batch.
    struct EnemyStates
    {
        EnemyEpoch epoch{ 0 };
        // As a checkpoint's sample time.
        std::uint32_t sampleTime{ 0 };
        // The leader's game is paused in a menu.
        bool paused{ false };
        std::vector<EnemyState> enemies;
    };

    // The graph input events one enemy's graph accepted, in order.
    struct EnemyGraphEvents
    {
        EnemyID id{ 0 };
        std::vector<std::string> events;
    };

    // Graph events accepted up to sampleTime.
    struct EnemyActions
    {
        EnemyEpoch epoch{ 0 };
        // As a checkpoint's sample time.
        std::uint32_t sampleTime{ 0 };
        std::vector<EnemyGraphEvents> enemies;
    };

    // To the leader: its audience's epoch, 0 when no member is near it.
    struct EnemyAudience
    {
        EnemyEpoch epoch{ 0 };
    };

    // To a member: the leader whose enemies it receives and their epoch; leader 0 when none.
    struct EnemyScope
    {
        SessionID leader{ 0 };
        EnemyEpoch epoch{ 0 };
    };

    using EnemyEvent = std::variant<EnemyAudience, EnemyScope, EnemyInfo, EnemyRemove, EnemyStates, EnemyActions>;

    // Printable ASCII, as vanilla behaviors name events with spaces and dots.
    [[nodiscard]] constexpr bool IsValidEnemyGraphEvent(std::string_view a_event) noexcept
    {
        if (a_event.empty() || a_event.size() > kMaximumEnemyGraphEventBytes)
        {
            return false;
        }
        for (const char character : a_event)
        {
            if (character < 0x20 || character > 0x7E)
            {
                return false;
            }
        }
        return true;
    }

    static_assert(IsValidEnemyGraphEvent("AggroWarning State_to_1HM Readied State"));
    static_assert(!IsValidEnemyGraphEvent("attack\nStart"));

    [[nodiscard]] inline bool IsValidEnemyInfo(const EnemyInfo& a_info)
    {
        const auto& equipment = a_info.equipment;
        return a_info.epoch != 0 && a_info.id != 0 && IsValidFormReference(a_info.reference, true)
            && IsValidFormReference(a_info.furniture, true)
            && IsValidFormReference(a_info.base, false) && IsValidFormReference(a_info.race, false)
            && std::isfinite(a_info.scale) && a_info.scale >= kMinimumEnemyScale && a_info.scale <= kMaximumEnemyScale
            && equipment.revision != 0 && equipment.defaultOutfit.armor.empty() && equipment.defaultOutfit.hands.empty()
            && equipment.defaultOutfit.ammo.IsEmpty() && !equipment.beastRightHand && !equipment.beastLeftHand
            && equipment.beastArmor.empty() && equipment.shout.IsEmpty() && IsValidActiveEffects(a_info.effects);
    }

    // Each enemy at most once; the batch's own order is kept.
    [[nodiscard]] inline bool HasUniqueEnemies(const std::vector<EnemyState>& a_states)
    {
        for (std::size_t i = 0; i < a_states.size(); ++i)
        {
            if (a_states[i].id == 0)
            {
                return false;
            }
            for (std::size_t j = 0; j < i; ++j)
            {
                if (a_states[j].id == a_states[i].id)
                {
                    return false;
                }
            }
        }
        return true;
    }
}
