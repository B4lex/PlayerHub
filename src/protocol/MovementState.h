#pragma once

#include <cmath>
#include <cstdint>

namespace Multiplayer
{
    enum class MovementState : std::uint8_t
    {
        kIdle,
        kWalking,
        kRunning,
        kSprinting,
        kSneakingIdle,
        kSneakingWalking,
        kSneakingRunning
    };

    [[nodiscard]] constexpr bool IsMoving(MovementState a_state) noexcept
    {
        return a_state != MovementState::kIdle && a_state != MovementState::kSneakingIdle;
    }

    [[nodiscard]] constexpr bool IsSneaking(MovementState a_state) noexcept
    {
        return a_state == MovementState::kSneakingIdle || a_state == MovementState::kSneakingWalking
            || a_state == MovementState::kSneakingRunning;
    }

    [[nodiscard]] constexpr bool IsSprinting(MovementState a_state) noexcept
    {
        return a_state == MovementState::kSprinting;
    }

    struct AnimationState
    {
        MovementState movementState{ MovementState::kIdle };
        bool jumping{ false };
        bool weaponDrawn{ false };

        constexpr bool operator==(const AnimationState&) const noexcept = default;
    };

    struct HandPresentation
    {
        bool bowDrawn{ false };
        bool castingLeft{ false };
        bool castingRight{ false };
        bool castReleasedLeft{ false };
        bool castReleasedRight{ false };
        bool dualCasting{ false };
        bool blocking{ false };
        // The session whose actor a casting hand's Target Actor spell targets; 0 for none.
        std::uint64_t castTarget{ 0 };

        [[nodiscard]] constexpr bool IsCasting(bool a_leftHand) const noexcept
        {
            return a_leftHand ? castingLeft : castingRight;
        }

        [[nodiscard]] constexpr bool IsCastReleased(bool a_leftHand) const noexcept
        {
            return a_leftHand ? castReleasedLeft : castReleasedRight;
        }

        constexpr bool operator==(const HandPresentation&) const noexcept = default;
    };

    struct VoicePresentation
    {
        static constexpr std::uint8_t kMaximumWords = 3;

        bool shouting{ false };
        bool released{ false };
        // A released shout whose fire fails on the source, as a shout whose spells count
        // as powers once they were used today.
        bool failed{ false };
        // The shout's words, 1 to kMaximumWords while shouting, else 0.
        std::uint8_t words{ 0 };

        constexpr bool operator==(const VoicePresentation&) const noexcept = default;
    };

    // Movement direction relative to the body facing, in the behavior graph's
    // `Direction` units: 0 forward, 0.25 right, 0.5 backward, 0.75 left.
    [[nodiscard]] inline float NormalizeMovementDirection(float a_direction) noexcept
    {
        if (!std::isfinite(a_direction))
        {
            return 0.0F;
        }
        float direction = a_direction - std::floor(a_direction);
        return direction >= 1.0F ? 0.0F : direction;
    }

    // Skyrim cross-blends a Direction change of at least this much instead of sweeping through the
    // clips between.
    inline constexpr float kDirectionCrossBlendThreshold = 0.125F;

    // Between two samples of a moving actor. A change that is cross-blended stays at the first until the
    // second is reached, so it steps.
    [[nodiscard]] inline float InterpolateMovementDirection(float a_from, float a_to, float a_fraction) noexcept
    {
        const float change = std::remainder(a_to - a_from, 1.0F);
        if (std::abs(change) >= kDirectionCrossBlendThreshold)
        {
            return a_from;
        }
        return NormalizeMovementDirection(a_from + change * a_fraction);
    }

    // Skyrim moves an actor's graph from standing into locomotion and back as its Speed crosses this
    // (ID 42767).
    inline constexpr float kMinimumMovingGraphSpeed = 5.0F;

    [[nodiscard]] constexpr const char* GetMovementStateName(MovementState a_state) noexcept
    {
        switch (a_state)
        {
            case MovementState::kIdle:
                return "idle";
            case MovementState::kWalking:
                return "walking";
            case MovementState::kRunning:
                return "running";
            case MovementState::kSprinting:
                return "sprinting";
            case MovementState::kSneakingIdle:
                return "sneakingIdle";
            case MovementState::kSneakingWalking:
                return "sneakingWalking";
            case MovementState::kSneakingRunning:
                return "sneakingRunning";
        }

        return "unknown";
    }
}
