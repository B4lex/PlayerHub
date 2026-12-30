#pragma once

#include "protocol/EffectState.h"
#include "protocol/EquipmentState.h"
#include "protocol/FlyState.h"
#include "protocol/FormReference.h"
#include "protocol/Session.h"
#include "protocol/Shot.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Multiplayer
{
    // The owner's reference FormID: an identifier only, unique for an epoch.
    using SharedActorID = std::uint32_t;
    // One audience of an owner's roster, as the server numbers it over all rosters; 0 for none.
    using RosterEpoch = std::uint32_t;

    // Which of a party member's own actors a roster holds: the enemies a leader shares, or any
    // member's companions, its summons and followers.
    enum class RosterKind : std::uint8_t
    {
        kEnemies,
        kCompanions
    };

    inline constexpr auto kLastRosterKind = RosterKind::kCompanions;

    // For logs.
    [[nodiscard]] constexpr const char* GetRosterKindName(RosterKind a_kind) noexcept
    {
        return a_kind == RosterKind::kCompanions ? "companions" : "enemies";
    }

    // The server's validate.MaximumSharedActors and the nanopb max_count of SharedActorStates.actors.
    inline constexpr std::size_t kMaximumSharedActors = 64;
    // The server's validate.MaximumCompanions.
    inline constexpr std::size_t kMaximumCompanions = 16;
    // Per actor and SharedActorActions message; the nanopb max_count and max_size of
    // SharedActorGraphEvents.events.
    inline constexpr std::size_t kMaximumSharedActorGraphEvents = 16;
    // Per actor and SharedActorActions message; the nanopb max_count of SharedActorGraphEvents.shots.
    inline constexpr std::size_t kMaximumSharedActorShots = 4;
    inline constexpr std::size_t kMaximumSharedActorGraphEventBytes = 96;
    // Health travels in per mille of the maximum.
    inline constexpr std::uint16_t kMaximumSharedActorHealth = 1000;
    inline constexpr float kMinimumSharedActorScale = 0.01F;
    inline constexpr float kMaximumSharedActorScale = 10.0F;

    namespace SharedActorFlags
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
        // In furniture until its exit ends, while SharedActorInfo::furniture is already empty.
        inline constexpr std::uint32_t kInFurniture = 1U << 14;
        // Swings and projectiles pass through it (Actor::IsGhost).
        inline constexpr std::uint32_t kGhost = 1U << 15;
        // A flying race's fly state, and its wing state while it cruises or acts in flight.
        inline constexpr std::uint32_t kFlyStateShift = 16;
        inline constexpr std::uint32_t kFlyStateMask = 0x7U << kFlyStateShift;
        inline constexpr std::uint32_t kWingStateShift = 19;
        inline constexpr std::uint32_t kWingStateMask = 0x3U << kWingStateShift;
        inline constexpr std::uint32_t kKnown = (1U << 21) - 1;
        // How the actor's body is held, which a graph blends into over time.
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

    // One actor of a roster: its identity and look.
    struct SharedActorInfo
    {
        RosterEpoch epoch{ 0 };
        SharedActorID id{ 0 };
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
        // A spell conjured it: it comes and goes through a portal.
        bool summoned{ false };
    };

    struct SharedActorRemove
    {
        RosterEpoch epoch{ 0 };
        SharedActorID id{ 0 };
    };

    // A party member, or with companion set that companion of the member's; empty for neither.
    struct PartyActor
    {
        SessionID session{ 0 };
        SharedActorID companion{ 0 };

        [[nodiscard]] constexpr bool IsEmpty() const noexcept { return session == 0; }
        [[nodiscard]] constexpr bool operator==(const PartyActor&) const noexcept = default;
    };

    [[nodiscard]] constexpr bool IsValidPartyActor(const PartyActor& a_actor) noexcept
    {
        return a_actor.session != 0 || a_actor.companion == 0;
    }

    struct SharedActorState
    {
        SharedActorID id{ 0 };
        // Game units and radians; quantized as a checkpoint's.
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
        float heading{ 0.0F };
        // Per mille of the maximum.
        std::uint16_t health{ kMaximumSharedActorHealth };
        std::uint32_t flags{ 0 };
        // The shout it shouts; set exactly with SharedActorFlags::kShouting.
        FormReference shout;
        // A flying race's data.angle.x: its body's pitch in flight, its aim on the ground.
        float pitch{ 0.0F };
        // Whom a flying race's head follows; empty for none and for anyone outside the party.
        PartyActor lookTarget;
        // Its graph's Speed and Direction, quantized as a checkpoint's: how its legs move, which its
        // positions do not tell while a clip moves it.
        float speed{ 0.0F };
        float direction{ 0.0F };
    };

    // The states of the actors due since the previous batch.
    struct SharedActorStates
    {
        RosterEpoch epoch{ 0 };
        // As a checkpoint's sample time.
        std::uint32_t sampleTime{ 0 };
        // The owner's game is paused in a menu.
        bool paused{ false };
        std::vector<SharedActorState> actors;
    };

    // The graph input events one actor's graph accepted, in order, and the shots it fired, in order; at
    // least one of either.
    struct SharedActorGraphEvents
    {
        SharedActorID id{ 0 };
        std::vector<std::string> events;
        std::vector<Shot> shots;
    };

    // Graph events accepted, and shots fired, up to sampleTime.
    struct SharedActorActions
    {
        RosterEpoch epoch{ 0 };
        // As a checkpoint's sample time.
        std::uint32_t sampleTime{ 0 };
        std::vector<SharedActorGraphEvents> actors;
    };

    // To an owner: the epoch of its roster's audience, 0 while no member is near it.
    struct SharedActorAudience
    {
        RosterEpoch epoch{ 0 };
        RosterKind kind{ RosterKind::kEnemies };
    };

    // To a member: whether it receives the owner's roster of the kind, and by which epoch; 0 when it no
    // longer does.
    struct SharedActorScope
    {
        SessionID owner{ 0 };
        RosterEpoch epoch{ 0 };
        RosterKind kind{ RosterKind::kEnemies };
    };

    using SharedActorEvent = std::variant<SharedActorAudience, SharedActorScope, SharedActorInfo, SharedActorRemove,
        SharedActorStates, SharedActorActions>;

    // Printable ASCII, as vanilla behaviors name events with spaces and dots.
    [[nodiscard]] constexpr bool IsValidSharedActorGraphEvent(std::string_view a_event) noexcept
    {
        if (a_event.empty() || a_event.size() > kMaximumSharedActorGraphEventBytes)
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

    static_assert(IsValidSharedActorGraphEvent("AggroWarning State_to_1HM Readied State"));
    static_assert(!IsValidSharedActorGraphEvent("attack\nStart"));

    [[nodiscard]] inline bool IsValidSharedActorInfo(const SharedActorInfo& a_info)
    {
        const auto& equipment = a_info.equipment;
        return a_info.epoch != 0 && a_info.id != 0 && IsValidFormReference(a_info.reference, true)
            && IsValidFormReference(a_info.furniture, true) && IsValidFormReference(a_info.base, false)
            && IsValidFormReference(a_info.race, false) && std::isfinite(a_info.scale)
            && a_info.scale >= kMinimumSharedActorScale && a_info.scale <= kMaximumSharedActorScale
            && equipment.revision != 0 && equipment.defaultOutfit.armor.empty() && equipment.defaultOutfit.hands.empty()
            && equipment.defaultOutfit.ammo.IsEmpty() && !equipment.beastRightHand && !equipment.beastLeftHand
            && equipment.beastArmor.empty() && equipment.shout.IsEmpty() && IsValidActiveEffects(a_info.effects);
    }

    // Each actor at most once; the batch's own order is kept.
    [[nodiscard]] inline bool HasUniqueActors(const std::vector<SharedActorState>& a_states)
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
