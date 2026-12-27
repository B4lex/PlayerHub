#pragma once

#include "protocol/FlyState.h"
#include "protocol/FormReference.h"
#include "protocol/IdleEvent.h"
#include "protocol/MovementState.h"
#include "protocol/Offset.h"
#include "protocol/PeerSlot.h"
#include "protocol/Shapeshift.h"
#include "protocol/Shot.h"
#include "protocol/FacePose.h"
#include "protocol/SkeletonPose.h"

#include <cstdint>
#include <optional>

namespace Network
{
    // Skyrim clamps a controller's pitch well inside this bound.
    inline constexpr float kMaximumPitch = 1.57079632679489661923F;

    struct PlayerTransform
    {
        float x{ 0.0F };
        float y{ 0.0F };
        float z{ 0.0F };
        float heading{ 0.0F };
        // Skyrim eases a pitching race's controller toward the ground's slope and
        // keeps any other at zero.
        float pitch{ 0.0F };
        // The player's data.angle.x, positive looking down, which Skyrim aims the
        // player's bow and spells along.
        float lookPitch{ 0.0F };
        // Where the player's aimed spell or shout would strike, while it casts or shouts one.
        std::optional<Multiplayer::Offset> aim;
        float speed{ 0.0F };
        float direction{ 0.0F };
        Multiplayer::AnimationState animationState{};
        Multiplayer::HandPresentation handPresentation{};
        Multiplayer::VoicePresentation voice{};
        bool dead{ false };
        bool mounted{ false };
        // The mount's race flies; its fly state is Skyrim's for the mount.
        bool flyingMount{ false };
        Multiplayer::FlyState flyState{ Multiplayer::FlyState::kNone };
        Multiplayer::WingState wingState{ Multiplayer::WingState::kNone };
        bool swimming{ false };
        bool levitating{ false };
        bool mistForm{ false };
        bool bats{ false };
        bool grounded{ false };
        // One of these names the player's space: the interior cell, or the worldspace
        // outside. Both are empty in a space that cannot be referenced.
        Multiplayer::FormReference interiorCell;
        Multiplayer::FormReference worldspace;
        Multiplayer::FormReference location;
        Multiplayer::FormReference furniture;
        Multiplayer::Shapeshift shapeshift{ Multiplayer::Shapeshift::kNone };
        // The idle event that entered the idle the player is held in; null for none.
        Multiplayer::IdleEvent idle;
        std::uint64_t graphEpoch{ 1 };
        std::uint64_t sequence{ 0 };
        std::uint32_t sampleTime{ 0 };
        EncodedSkeletonPose skeleton;
        // Only with a skeleton pose.
        EncodedFacePose face;
    };

    enum class AttackAction : std::uint8_t
    {
        kNormal,
        kLeft,
        kDual,
        kBash
    };

    [[nodiscard]] constexpr const char* GetAttackActionName(AttackAction a_action) noexcept
    {
        switch (a_action)
        {
            case AttackAction::kLeft:
                return "left";
            case AttackAction::kDual:
                return "dual";
            case AttackAction::kBash:
                return "bash";
            default:
                return "normal";
        }
    }

    enum class PowerAttackDirection : std::uint8_t
    {
        kStanding,
        kForward,
        kBackward,
        kLeft,
        kRight
    };

    [[nodiscard]] constexpr const char* GetPowerAttackDirectionName(PowerAttackDirection a_direction) noexcept
    {
        switch (a_direction)
        {
            case PowerAttackDirection::kForward:
                return "forward";
            case PowerAttackDirection::kBackward:
                return "backward";
            case PowerAttackDirection::kLeft:
                return "left";
            case PowerAttackDirection::kRight:
                return "right";
            default:
                return "standing";
        }
    }

    struct Attack
    {
        AttackAction action{ AttackAction::kNormal };
        bool power{ false };
        PowerAttackDirection direction{ PowerAttackDirection::kStanding };
    };

    struct AnimationAction
    {
        Multiplayer::PeerSlot playerID{ 0 };
        // A beast action, an idle event, a power, or a shot replaces the attack.
        Multiplayer::BeastAction beast{ Multiplayer::BeastAction::kNone };
        Multiplayer::IdleEvent idle;
        Multiplayer::FormReference power;
        std::optional<Multiplayer::Shot> shot;
        Attack attack{};
        std::uint64_t actionSequence{ 0 };
        std::uint64_t graphEpoch{ 0 };
        std::uint64_t checkpointSequence{ 0 };
    };
}
