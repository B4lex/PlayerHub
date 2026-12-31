#include "actor/GroundProbe.h"
#include "actor/WorldRay.h"
#include "runtime/GameThread.h"

#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace GroundProbe
{
    namespace
    {
        constexpr float kSupportTolerance = 8.0F;
        constexpr float kSupportRadius = 24.0F;
        constexpr float kDiagonal = 0.70710678118654752440F;
        constexpr std::array<std::pair<float, float>, 8> kSupportDirections{ { { 1.0F, 0.0F }, { kDiagonal, kDiagonal },
            { 0.0F, 1.0F }, { -kDiagonal, kDiagonal }, { -1.0F, 0.0F }, { -kDiagonal, -kDiagonal }, { 0.0F, -1.0F },
            { kDiagonal, -kDiagonal } } };

        bool IsWalkable(RE::COL_LAYER a_layer)
        {
            switch (a_layer)
            {
                case RE::COL_LAYER::kStatic:
                case RE::COL_LAYER::kAnimStatic:
                case RE::COL_LAYER::kTransparent:
                case RE::COL_LAYER::kClutter:
                case RE::COL_LAYER::kTrees:
                case RE::COL_LAYER::kProps:
                case RE::COL_LAYER::kTerrain:
                case RE::COL_LAYER::kTrap:
                case RE::COL_LAYER::kGround:
                case RE::COL_LAYER::kDebrisLarge:
                case RE::COL_LAYER::kTransparentSmall:
                case RE::COL_LAYER::kInvisibleWall:
                case RE::COL_LAYER::kTransparentSmallAnim:
                case RE::COL_LAYER::kStairHelper:
                    return true;
                default:
                    return false;
            }
        }

        std::optional<Hit> CastRay(RE::bhkWorld& a_world, float a_x, float a_y, float a_top, float a_bottom)
        {
            const auto fraction = WorldRay::Cast(
                a_world, RE::NiPoint3{ a_x, a_y, a_top }, RE::NiPoint3{ a_x, a_y, a_bottom }, IsWalkable);
            return fraction ? std::optional{ Hit{ .z = a_top + (a_bottom - a_top) * *fraction } } : std::nullopt;
        }
    }

    Result FindSupport(RE::TESObjectCELL& a_cell, const RE::NiPoint3& a_position, float a_above, float a_below)
    {
        Result result;
        if (!GameThread::Require("FindSupport"))
        {
            return result;
        }
        auto* world = a_cell.GetbhkWorld();
        if (!world)
        {
            return result;
        }

        const float top = a_position.z + a_above;
        const float bottom = a_position.z - a_below;
        result.ground = CastRay(*world, a_position.x, a_position.y, top, bottom);
        ++result.rays;
        if (result.ground && result.ground->z >= a_position.z - kSupportTolerance)
        {
            return result;
        }

        // A character controller's capsule rests on an edge its center has passed, so a
        // ray through the center falls past a deck it stands on.
        float bestDistance
            = result.ground ? std::abs(result.ground->z - a_position.z) : std::numeric_limits<float>::infinity();
        for (const auto& [directionX, directionY] : kSupportDirections)
        {
            const auto hit = CastRay(*world, a_position.x + directionX * kSupportRadius,
                a_position.y + directionY * kSupportRadius, top, bottom);
            ++result.rays;
            if (hit && std::abs(hit->z - a_position.z) < bestDistance)
            {
                bestDistance = std::abs(hit->z - a_position.z);
                result.ground = hit;
                result.edge = true;
            }
        }
        return result;
    }

    bool IsClear(RE::TESObjectCELL& a_cell, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
    {
        if (!GameThread::Require("GroundProbe::IsClear"))
        {
            return false;
        }
        auto* world = a_cell.GetbhkWorld();
        return world && !WorldRay::Cast(*world, a_from, a_to, IsWalkable);
    }
}
