#pragma once

#include "protocol/MovementState.h"

#include <RE/Skyrim.h>

#include <optional>

struct RemoteActor;

namespace ActorMovement
{
    struct GroundOffset
    {
        float offset{ 0.0F };
        float target{ 0.0F };
        float probeElapsed{ 0.0F };
        float groundedElapsed{ 0.0F };
        RE::NiPoint3 probePosition{};
        bool probed{ false };
        bool hit{ false };
        float loggedTarget{ 0.0F };
        // The last target a center ray or a miss gave, and how long edge rings have given
        // it since.
        float plainTarget{ 0.0F };
        bool edgeRun{ false };
        float edgeRunElapsed{ 0.0F };
        // Set when a posed hold ends, until the next probe.
        bool afterPose{ false };
    };

    struct State
    {
        RE::NiPoint3 targetPosition{};
        RE::NiPoint3 checkpointPosition{};
        float targetHeading{ 0.0F };
        float targetHeadingRate{ 0.0F };
        float targetPitch{ 0.0F };
        float translationSpeed{ 550.0F };
        float animationSpeed{ 550.0F };
        float groundSpeed{ 550.0F };
        float animationDirection{ 0.0F };
        float stoppingDistance{ 1.0F };
        bool sourceSwimming{ false };
        bool sourceGrounded{ false };
        bool sourcePosed{ false };
        // The skeleton pose's weight on the actor, which places it exactly while above 0.
        float poseWeight{ 0.0F };
        GroundOffset ground;
        std::optional<RE::NiPoint3> landingPosition;
        float landingApproachElapsed{ 0.0F };
        bool landingApproachEnded{ false };
    };

    enum class TranslationMode
    {
        kStanding,
        kMoving,
        kAirborne,
        kAttack,
        // At the interpolated network transform, under a skeleton pose sampled with it.
        kPosed
    };

    void BeginPass();

    // a_posed: the checkpoint carries a skeleton pose, which holds the ground offset.
    void SetTargetMovement(RemoteActor& a_remote, const RE::NiPoint3& a_checkpointPosition, float a_speed,
        bool a_swimming, bool a_grounded, bool a_posed);
    void SetPoseWeight(RemoteActor& a_remote, float a_weight);

    void SetAnimationSample(RemoteActor& a_remote, float a_speed, float a_direction);

    void SetTargetTransform(RemoteActor& a_remote, const RE::NiPoint3& a_targetPosition, float a_targetHeading,
        float a_headingRate, float a_targetPitch, float a_pathSpeed);

    [[nodiscard]] RE::NiPoint3 GetPlacementTarget(const RemoteActor& a_remote);
    // Where the actor's source stands: its position without the height its local ground adds.
    [[nodiscard]] RE::NiPoint3 GetSourcePosition(const RE::Actor& a_actor, const RemoteActor& a_remote);

    [[nodiscard]] bool ShouldDeferLanding(RemoteActor& a_remote, bool a_landingPending, float a_deltaTime);

    void ApplyTranslation(RE::Actor& a_actor, RemoteActor& a_remote, float a_deltaTime, TranslationMode a_mode);

    // Skyrim's movement update derives the pitch from the ground, and the
    // per-frame 3D update builds the body's rotation from it.
    // A flying actor is pitched whatever its controller's flags.
    void ApplyPitch(RE::Actor& a_actor, const RemoteActor& a_remote, float a_deltaTime, bool a_flying);

    // For a stand-in of a flying race: in flight its body takes the target pitch, and on the ground
    // it levels out while data.angle.x, which aims its breath, takes it.
    void ApplyFlyerPitch(RE::Actor& a_actor, const RemoteActor& a_remote, float a_deltaTime, bool a_airborne);
}
