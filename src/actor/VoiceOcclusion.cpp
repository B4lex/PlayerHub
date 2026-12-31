#include "actor/VoiceOcclusion.h"
#include "actor/WorldRay.h"
#include "runtime/GameThread.h"

namespace VoiceOcclusion
{
    namespace
    {
        bool Blocks(RE::COL_LAYER a_layer)
        {
            switch (a_layer)
            {
                case RE::COL_LAYER::kStatic:
                case RE::COL_LAYER::kAnimStatic:
                case RE::COL_LAYER::kTerrain:
                case RE::COL_LAYER::kGround:
                case RE::COL_LAYER::kProps:
                    return true;
                default:
                    return false;
            }
        }
    }

    bool IsBlocked(RE::TESObjectCELL& a_cell, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
    {
        if (!GameThread::Require("VoiceOcclusion::IsBlocked"))
        {
            return false;
        }
        auto* world = a_cell.GetbhkWorld();
        return world && WorldRay::Cast(*world, a_from, a_to, Blocks);
    }
}
