#include "actor/AimCapture.h"
#include "actor/ProjectileAim.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace AimCapture
{
    namespace
    {
        // Beyond the range of the vanilla sprays and beams, and of a bolt anyone sees strike.
        constexpr float kMaximumRange = 4096.0F;
        constexpr float kDegrees = std::numbers::pi_v<float> / 180.0F;

        template <class Collection>
        float ReadDegrees(const char* a_name, float a_default)
        {
            auto* settings = Collection::GetSingleton();
            const auto* setting = settings ? settings->GetSetting(a_name) : nullptr;
            const bool found = setting && setting->GetType() == RE::Setting::Type::kFloat;
            return (found ? setting->GetFloat() : a_default) * kDegrees;
        }

        // Skyrim turns the player's projectile from its view toward a target by at most limit, after raising
        // it by tilt.
        struct AutoAim
        {
            float tilt;
            float limit;
        };

        const AutoAim& GetAutoAim(bool a_firstPerson)
        {
            static const AutoAim first{ ReadDegrees<RE::INISettingCollection>("f1PArrowTiltUpAngle:Combat", 2.0F),
                ReadDegrees<RE::GameSettingCollection>("fAutoAimMaxDegrees", 1.2F) };
            static const AutoAim third{ ReadDegrees<RE::INISettingCollection>("f3PArrowTiltUpAngle:Combat", 2.5F),
                ReadDegrees<RE::GameSettingCollection>("fAutoAimMaxDegrees3rdPerson", 1.5F) };
            return a_firstPerson ? first : third;
        }

        // The spell launch (ID 34450, SE 33670) starts at the caster's node. Its vfunc 0x117 (ID 40687, SE
        // 39601) moves that by the player's position while the first-person skeleton stands at the world's origin.
        std::optional<RE::NiPoint3> GetOrigin(RE::PlayerCharacter& a_player, RE::ActorMagicCaster& a_caster)
        {
            const auto* node = a_caster.GetMagicNode();
            if (!node)
            {
                return std::nullopt;
            }
            auto origin = node->world.translate;
            if (!a_player.Is3rdPersonVisible())
            {
                const auto* root = a_player.Get3D(true);
                if (root && root->world.translate == RE::NiPoint3{})
                {
                    origin += a_player.GetPosition();
                }
            }
            return origin;
        }

        // What Skyrim auto-aims at: the middle of the hostile actor nearest the crosshair, unless the crosshair
        // is on it, and what the crosshair is on, which it keeps in third person only (ID 41246).
        std::optional<RE::NiPoint3> FindAutoAimTarget(RE::PlayerCharacter& a_player)
        {
            if (!a_player.GetPlayerFlags().overAutoAimTarget)
            {
                const auto actor = a_player.GetInfoRuntimeData().autoAimActor.get();
                if (const auto* root = actor ? actor->Get3D() : nullptr)
                {
                    return root->worldBound.center;
                }
            }
            const auto& crosshair = a_player.GetPlayerRuntimeData().bulletAutoAim;
            return crosshair == RE::NiPoint3{} ? std::nullopt : std::optional{ crosshair };
        }

        // Mirrors the projectile initialization's aim for the player (ID 44200, SE 43009, calling ID 41248,
        // SE 40245), which has no counterpart to call without a projectile.
        ProjectileAim::Angles GetLaunchAngles(
            RE::PlayerCharacter& a_player, const RE::NiPoint3& a_origin, bool a_autoAimed)
        {
            const ProjectileAim::Angles view{ .heading = a_player.GetAngleZ(), .pitch = a_player.GetAngleX() };
            const auto target = a_autoAimed ? FindAutoAimTarget(a_player) : std::nullopt;
            if (!target)
            {
                return view;
            }
            const auto* camera = RE::PlayerCamera::GetSingleton();
            const auto& autoAim = GetAutoAim(camera && camera->IsInFirstPerson());
            const auto wanted = ProjectileAim::AnglesOf(*target - a_origin);
            const float raised = view.pitch - autoAim.tilt;
            const float turn = std::remainder(wanted.heading - view.heading, 2.0F * std::numbers::pi_v<float>);
            return { .heading = view.heading + std::clamp(turn, -autoAim.limit, autoAim.limit),
                .pitch = raised + std::clamp(wanted.pitch - raised, -autoAim.limit, autoAim.limit) };
        }

        // A sustained cast's projectile and a flame follow the view in every update (IDs 43749 and 43894),
        // whatever angle they left at.
        bool IsAutoAimed(const RE::MagicItem& a_spell)
        {
            const auto* effect = a_spell.GetAVEffect();
            const auto* projectile = effect ? effect->data.projectileBase : nullptr;
            return a_spell.GetCastingType() != RE::MagicSystem::CastingType::kConcentration
                && !(projectile && projectile->data.types.any(RE::BGSProjectileData::Type::kFlamethrower));
        }

        // The layer and the player's own group, which the ray passes, as in Skyrim's crosshair pick (ID 41246).
        RE::NiPoint3 CastRay(RE::PlayerCharacter& a_player, const RE::NiPoint3& a_from, const RE::NiPoint3& a_direction)
        {
            const auto to = a_from + a_direction * kMaximumRange;
            const auto* cell = a_player.GetParentCell();
            auto* world = cell ? cell->GetbhkWorld() : nullptr;
            if (!world)
            {
                return to;
            }
            constexpr std::uint32_t kGroupMask = 0xFFFF0000;
            RE::CFilter filter{};
            a_player.GetCollisionFilterInfo(filter);
            const float scale = RE::bhkWorld::GetWorldScale();
            RE::bhkPickData pick{};
            pick.rayInput.from = RE::hkVector4(a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0F);
            pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0F);
            pick.rayInput.filterInfo.filter = filter.filter & kGroupMask;
            pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLineOfSight);
            world->PickObject(pick);
            return pick.rayOutput.HasHit() ? a_from + (to - a_from) * pick.rayOutput.hitFraction : to;
        }
    }

    std::optional<RE::NiPoint3> FindStrikePoint(RE::PlayerCharacter& a_player, RE::MagicSystem::CastingSource a_source)
    {
        PROFILE_FUNCTION();
        if (!GameThread::Require("AimCapture::FindStrikePoint"))
        {
            return std::nullopt;
        }
        auto* caster = static_cast<RE::ActorMagicCaster*>(a_player.GetMagicCaster(a_source));
        const auto* spell = caster ? caster->currentSpell : nullptr;
        if (!spell || spell->GetDelivery() != RE::MagicSystem::Delivery::kAimed)
        {
            return std::nullopt;
        }
        const auto origin = GetOrigin(a_player, *caster);
        if (!origin)
        {
            return std::nullopt;
        }
        const auto angles = GetLaunchAngles(a_player, *origin, IsAutoAimed(*spell));
        return CastRay(a_player, *origin, ProjectileAim::DirectionOf(angles));
    }
}
