#include "actor/WorldRay.h"

namespace WorldRay
{
    namespace
    {
        // In Skyrim.esm's COLL records only L_CHARCONTROLLER collides with L_STAIRHELPER, the
        // ramps characters walk on over stairs; the pick layers pass through them.
        constexpr auto kRayLayer = RE::COL_LAYER::kCharController;

        // bhkWorld::PickObject (vfunc 0x33, ID 77860) resets this collector's hit, casts
        // through hkpWorld::castRay with a collector (ID 61400), and copies rayHit into the
        // pick's output once rootCollidable is set. A rejected hit leaves
        // earlyOutHitFraction alone, so the ray continues through water and characters.
        class LayerHitCollector final : public RE::hkpClosestRayHitCollector
        {
        public:
            explicit LayerHitCollector(LayerTest* a_accepts)
                : _accepts(a_accepts)
            {
            }

            void AddRayHit(const RE::hkpCdBody& a_body, const RE::hkpShapeRayCastCollectorOutput& a_hitInfo) override
            {
                if (a_hitInfo.hitFraction >= earlyOutHitFraction)
                {
                    return;
                }
                const RE::hkpCdBody* root = &a_body;
                while (root->parent)
                {
                    root = root->parent;
                }
                const auto* collidable = static_cast<const RE::hkpCollidable*>(root);
                if (!_accepts(collidable->GetCollisionLayer()))
                {
                    return;
                }
                rayHit.normal = a_hitInfo.normal;
                rayHit.hitFraction = a_hitInfo.hitFraction;
                rayHit.extraInfo = a_hitInfo.extraInfo;
                rayHit.shapeKey = a_hitInfo.shapeKey;
                rayHit.rootCollidable = collidable;
                earlyOutHitFraction = a_hitInfo.hitFraction;
            }

        private:
            LayerTest* _accepts;
        };
    }

    RE::bhkPickData MakePick(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
    {
        const float scale = RE::bhkWorld::GetWorldScale();
        RE::bhkPickData pick{};
        pick.rayInput.from = RE::hkVector4(a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0F);
        pick.rayInput.to = RE::hkVector4(a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.0F);
        return pick;
    }

    std::optional<float> Cast(
        RE::bhkWorld& a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, LayerTest* a_accepts)
    {
        auto pick = MakePick(a_from, a_to);
        pick.rayInput.filterInfo.SetCollisionLayer(kRayLayer);
        LayerHitCollector collector{ a_accepts };
        pick.closestRayHitCollector = &collector;
        a_world.PickObject(pick);
        if (!collector.rayHit.HasHit())
        {
            return std::nullopt;
        }
        return collector.rayHit.hitFraction;
    }
}
