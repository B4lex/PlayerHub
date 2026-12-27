#include "actor/ProjectileAim.h"
#include "actor/ActorRegistry.h"
#include "actor/GameplayPolicy.h"
#include "actor/RemoteActor.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>
#include <type_traits>

namespace ProjectileAim
{
    namespace
    {
        // A stand-in fires its source's spell late: a charge that began late still has to finish, and its
        // release clip to reach the fire, after the source has ended the cast.
        constexpr float kPointHoldSeconds = 2.0F;
        // Nearer to its hand, the point says nothing about a direction.
        constexpr float kMinimumDistance = 32.0F;

        // A projectile flies along its rotation's Y axis (ID 70232 reads its angles from it).
        RE::NiMatrix3 RotationOf(const Angles& a_angles)
        {
            const auto forward = DirectionOf(a_angles);
            const RE::NiPoint3 right{ std::cos(a_angles.heading), -std::sin(a_angles.heading), 0.0F };
            const auto up = right.Cross(forward);
            RE::NiMatrix3 rotation;
            rotation.entry[0][0] = right.x;
            rotation.entry[1][0] = right.y;
            rotation.entry[2][0] = right.z;
            rotation.entry[0][1] = forward.x;
            rotation.entry[1][1] = forward.y;
            rotation.entry[2][1] = forward.z;
            rotation.entry[0][2] = up.x;
            rotation.entry[1][2] = up.y;
            rotation.entry[2][2] = up.z;
            return rotation;
        }

        // Any other delivery lands on its caster, a target, or a place, wherever its projectile points.
        bool IsAimed(const RE::MagicItem* a_spell, const ActorRegistry::AimTarget& a_target)
        {
            return a_target.shoutsOnly ? GameplayPolicy::IsShoutSpell(a_spell)
                                       : a_spell && a_spell->GetDelivery() == RE::MagicSystem::Delivery::kAimed;
        }

        std::optional<ActorRegistry::AimTarget> FindTarget(const RE::Projectile& a_projectile)
        {
            const auto& data = a_projectile.GetProjectileRuntimeData();
            const auto target = data.spell ? ActorRegistry::GetAimTarget(data.shooter) : std::nullopt;
            return target && IsAimed(data.spell, *target) ? target : std::nullopt;
        }

        // Whether the head reaches the target: dragonbehavior.hkx sets the angle for each of its states and
        // turns the head back once a target is beyond it, where flames at it would leave through the neck.
        bool IsInReach(RE::Actor& a_actor, const RE::NiPoint3& a_target)
        {
            constexpr float kDefaultMaxAngle = 80.0F;
            float maxAngle = 0.0F;
            if (!a_actor.GetGraphVariableFloat("LookAtHeadingMaxAngle", maxAngle) || maxAngle <= 0.0F)
            {
                maxAngle = kDefaultMaxAngle;
            }
            auto* caster = a_actor.GetMagicCaster(RE::MagicSystem::CastingSource::kOther);
            const auto* mouth = caster ? caster->GetMagicNode() : nullptr;
            auto toTarget = a_target - (mouth ? mouth->world.translate : a_actor.GetLookingAtLocation());
            if (toTarget.Unitize() == 0.0F)
            {
                return false;
            }
            const auto body = DirectionOf({ .heading = a_actor.GetAngleZ(), .pitch = a_actor.GetAngleX() });
            const float angle = std::acos(std::clamp(body.Dot(toTarget), -1.0F, 1.0F));
            return angle <= maxAngle * std::numbers::pi_v<float> / 180.0F;
        }

        // The rotation of a flame or a beam (ID 44212, SE 43021) as its update (IDs 43894 and 43749, SE
        // 42727 and 42586) takes it: its fire node's. Both follow their caster's aim in every update, not
        // the angles they left at. A flame's first update casts the rays that alone decide whom it strikes
        // along the rotation (ID 43895, SE 42728): one down the middle and three on the rim of its cone,
        // none between. Skyrim's own branch for a target leads a moving one by the flame's speed, which
        // those rays do not have.
        template <class T>
        struct RotationHook
        {
            static void Thunk(RE::Projectile* a_projectile, RE::NiMatrix3* a_rotation, RE::NiNode* a_fireNode)
            {
                _original(a_projectile, a_rotation, a_fireNode);
                if (const auto target = FindTarget(*a_projectile))
                {
                    const auto toTarget
                        = target->position - (a_fireNode ? a_fireNode->world.translate : a_projectile->GetPosition());
                    if (toTarget.Length() >= kMinimumDistance)
                    {
                        *a_rotation = RotationOf(AnglesOf(toTarget));
                    }
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // ShouldUseDesiredTarget (flame ID 43905, SE 42738; beam ID 43759, SE 42596). The updates ask it
        // whether the rotation above also holds for a shooter whose race lacks kSpellsAlignWithMagicNode, as
        // a human's does and a dragon replacer's may. Otherwise they read the shooter's graph aim. The
        // flame's asks again whether to keep a flame past its life, which a steered one must not be.
        template <class T>
        struct TargetHook
        {
            static constexpr float kFlameLifeSeconds = 1.0F;

            static bool Thunk(T* a_projectile)
            {
                if (_original(a_projectile))
                {
                    return true;
                }
                if constexpr (std::is_same_v<T, RE::FlameProjectile>)
                {
                    if (a_projectile->GetFlameRuntimeData().expirationTimer > kFlameLifeSeconds)
                    {
                        return false;
                    }
                }
                return FindTarget(*a_projectile).has_value();
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        template <class T>
        bool InstallRotation(REL::ID a_update, REL::VariantID a_vtable, std::string_view a_name)
        {
            const auto rotation = CodeDetour::WriteCalleeDetour(a_update, REL::ID(RELOCATION_ID(43021, 44212)),
                reinterpret_cast<std::uintptr_t>(&RotationHook<T>::Thunk), a_name);
            if (rotation == 0)
            {
                // Without the rotation, the target hook would hold the projectile to its fire node.
                return false;
            }
            RotationHook<T>::_original = rotation;
            REL::Relocation<std::uintptr_t> vtable{ a_vtable };
            TargetHook<T>::_original = vtable.write_vfunc(0xC1, TargetHook<T>::Thunk);
            return true;
        }
    }

    Angles AnglesOf(const RE::NiPoint3& a_direction)
    {
        return { .heading = std::atan2(a_direction.x, a_direction.y),
            .pitch = std::atan2(-a_direction.z, std::hypot(a_direction.x, a_direction.y)) };
    }

    RE::NiPoint3 DirectionOf(const Angles& a_angles)
    {
        const float level = std::cos(a_angles.pitch);
        return { std::sin(a_angles.heading) * level, std::cos(a_angles.heading) * level, -std::sin(a_angles.pitch) };
    }

    void InstallHooks()
    {
        const bool flame = InstallRotation<RE::FlameProjectile>(
            REL::ID(RELOCATION_ID(42727, 43894)), RE::VTABLE_FlameProjectile[0], "flame rotation");
        const bool beam = InstallRotation<RE::BeamProjectile>(
            REL::ID(RELOCATION_ID(42586, 43749)), RE::VTABLE_BeamProjectile[0], "beam rotation");
        logs::debug("Projectile aim hooks: flame={} beam={}", flame, beam);
    }

    void SetPoint(RemoteActor& a_remote, const std::optional<RE::NiPoint3>& a_point, float a_delta)
    {
        if (!GameThread::Require("ProjectileAim::SetPoint"))
        {
            return;
        }
        auto& state = a_remote.aim;
        if (a_point)
        {
            state = { .point = a_point };
        }
        else if (state.point)
        {
            state.heldSeconds += FrameTime::Clamp(a_delta);
            if (state.heldSeconds >= kPointHoldSeconds)
            {
                state = {};
            }
        }
        ActorRegistry::SetAimTarget(a_remote,
            state.point ? std::optional{ ActorRegistry::AimTarget{ .position = *state.point } } : std::nullopt);
    }

    void SetBreathTarget(const RemoteActor& a_remote, RE::Actor& a_actor, const RE::TESObjectREFR* a_target)
    {
        if (!GameThread::Require("ProjectileAim::SetBreathTarget"))
        {
            return;
        }
        std::optional<ActorRegistry::AimTarget> aimed;
        if (a_target)
        {
            // The middle of its body, which holds while it sneaks.
            constexpr float kAimHeight = 0.5F;
            ActorRegistry::AimTarget target{ .position = a_target->GetPosition(), .shoutsOnly = true };
            target.position.z += a_target->GetHeight() * kAimHeight;
            a_target->GetLinearVelocity(target.velocity);
            // A jump or a fall ends sooner than a ball flies.
            target.velocity.z = 0.0F;
            if (IsInReach(a_actor, target.position))
            {
                aimed = target;
            }
        }
        ActorRegistry::SetAimTarget(a_remote, aimed);
    }

    std::optional<Angles> AimLaunch(
        const RE::Actor* a_shooter, const RE::MagicItem* a_spell, const RE::NiPoint3& a_origin)
    {
        const auto target = a_spell ? ActorRegistry::GetAimTarget(a_shooter) : std::nullopt;
        if (!target || !IsAimed(a_spell, *target))
        {
            return std::nullopt;
        }
        auto toTarget = target->position - a_origin;
        const float distance = toTarget.Length();
        if (distance < kMinimumDistance)
        {
            return std::nullopt;
        }
        const auto* effect = a_spell->GetAVEffect();
        const auto* projectile = effect ? effect->data.projectileBase : nullptr;
        // A flame strikes at once; anything else is led as a dragon in combat leads it.
        if (projectile && projectile->data.types.none(RE::BGSProjectileData::Type::kFlamethrower)
            && projectile->data.speed > 0.0F)
        {
            toTarget += target->velocity * (distance / projectile->data.speed);
        }
        return AnglesOf(toTarget);
    }
}
