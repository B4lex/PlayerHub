#include "actor/BreathAim.h"
#include "actor/ActorRegistry.h"
#include "actor/GameplayPolicy.h"
#include "actor/RemoteActor.h"
#include "runtime/GameThread.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace BreathAim
{
    namespace
    {
        Angles AnglesOf(const RE::NiPoint3& a_direction)
        {
            return { .heading = std::atan2(a_direction.x, a_direction.y),
                .pitch = std::atan2(-a_direction.z, std::hypot(a_direction.x, a_direction.y)) };
        }

        RE::NiPoint3 DirectionOf(const Angles& a_angles)
        {
            const float level = std::cos(a_angles.pitch);
            return { std::sin(a_angles.heading) * level, std::cos(a_angles.heading) * level,
                -std::sin(a_angles.pitch) };
        }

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

        std::optional<ActorRegistry::BreathTarget> FindTarget(const RE::Projectile& a_flame)
        {
            const auto& data = a_flame.GetProjectileRuntimeData();
            return GameplayPolicy::IsShoutSpell(data.spell) ? ActorRegistry::GetBreathTarget(data.shooter)
                                                            : std::nullopt;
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

        // The rotation of a flame (ID 44212, SE 43021) as its update (ID 43894, SE 42727) takes it: its fire
        // node's. The first update casts the rays that alone decide whom the flame strikes along it (ID
        // 43895, SE 42728): one down the middle and three on the rim of its cone, none between. Skyrim's own
        // branch for a target leads a moving one by the flame's speed, which those rays do not have.
        struct FlameRotationHook
        {
            static void Thunk(RE::Projectile* a_flame, RE::NiMatrix3* a_rotation, RE::NiNode* a_fireNode)
            {
                _original(a_flame, a_rotation, a_fireNode);
                if (const auto target = FindTarget(*a_flame))
                {
                    const auto origin = a_fireNode ? a_fireNode->world.translate : a_flame->GetPosition();
                    *a_rotation = RotationOf(AnglesOf(target->position - origin));
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // FlameProjectile::ShouldUseDesiredTarget (ID 43905, SE 42738). The update asks it whether the
        // rotation above also holds for a shooter whose race lacks kSpellsAlignWithMagicNode, as a dragon
        // replacer's may, and again whether to keep a flame past its life, which a steered one must not be.
        struct FlameTargetHook
        {
            static constexpr float kFlameLifeSeconds = 1.0F;

            static bool Thunk(RE::FlameProjectile* a_flame)
            {
                return _original(a_flame)
                    || (a_flame->GetFlameRuntimeData().expirationTimer <= kFlameLifeSeconds
                        && FindTarget(*a_flame).has_value());
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        const auto rotation
            = CodeDetour::WriteCalleeDetour(REL::ID(RELOCATION_ID(42727, 43894)), REL::ID(RELOCATION_ID(43021, 44212)),
                reinterpret_cast<std::uintptr_t>(&FlameRotationHook::Thunk), "flame rotation");
        FlameRotationHook::_original = rotation;
        // Without the rotation, this would hold a flame to its fire node on a race that aims it otherwise.
        if (rotation != 0)
        {
            REL::Relocation<std::uintptr_t> flameVTable{ RE::VTABLE_FlameProjectile[0] };
            FlameTargetHook::_original = flameVTable.write_vfunc(0xC1, FlameTargetHook::Thunk);
        }
        logs::debug("Breath aim hooks: flameRotation={} flameTarget={}", rotation != 0,
            FlameTargetHook::_original.address() != 0);
    }

    void SetTarget(const RemoteActor& a_remote, RE::Actor& a_actor, const RE::TESObjectREFR* a_target)
    {
        if (!GameThread::Require("BreathAim::SetTarget"))
        {
            return;
        }
        std::optional<ActorRegistry::BreathTarget> aimed;
        if (a_target)
        {
            // The middle of its body, which holds while it sneaks.
            constexpr float kAimHeight = 0.5F;
            ActorRegistry::BreathTarget target{ .position = a_target->GetPosition() };
            target.position.z += a_target->GetHeight() * kAimHeight;
            a_target->GetLinearVelocity(target.velocity);
            // A jump or a fall ends sooner than a ball flies.
            target.velocity.z = 0.0F;
            if (IsInReach(a_actor, target.position))
            {
                aimed = target;
            }
        }
        ActorRegistry::SetBreathTarget(a_remote, aimed);
    }

    std::optional<Angles> AimLaunch(
        const RE::Actor* a_shooter, const RE::MagicItem* a_spell, const RE::NiPoint3& a_origin)
    {
        const auto target
            = GameplayPolicy::IsShoutSpell(a_spell) ? ActorRegistry::GetBreathTarget(a_shooter) : std::nullopt;
        if (!target)
        {
            return std::nullopt;
        }
        auto aimed = target->position - a_origin;
        const auto* effect = a_spell->GetAVEffect();
        const auto* projectile = effect ? effect->data.projectileBase : nullptr;
        // A flame strikes at once; anything else is led as a dragon in combat leads it.
        if (projectile && projectile->data.types.none(RE::BGSProjectileData::Type::kFlamethrower)
            && projectile->data.speed > 0.0F)
        {
            aimed += target->velocity * (aimed.Length() / projectile->data.speed);
        }
        return AnglesOf(aimed);
    }
}
