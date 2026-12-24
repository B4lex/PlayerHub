#include "actor/HeadTracking.h"
#include "runtime/GameThread.h"

namespace HeadTracking
{
    RE::NiPointer<RE::TESObjectREFR> ReadTarget(const RE::Actor& a_actor)
    {
        const auto* process = a_actor.GetActorRuntimeData().currentProcess;
        return process ? process->GetHeadtrackTarget().get() : nullptr;
    }

    // Actor::ProcessTracking (vfunc 0x122, ID 38009), run with every animation update of a living actor,
    // writes the look-at position of the highest target set to the graph's TargetLocation and raises
    // bHeadTracking, for a race with kUsesHeadTrackAnims. Only a combat controller's update (IDs 38565
    // and 38566) sets or clears the combat target.
    void SetTarget(RE::Actor& a_actor, RE::TESObjectREFR* a_target)
    {
        constexpr auto kCombat = RE::HighProcessData::HEAD_TRACK_TYPES::kCombat;
        auto* high = GameThread::Require("SetHeadTrackingTarget") ? a_actor.GetHighProcess() : nullptr;
        if (!high)
        {
            return;
        }
        if (!a_target)
        {
            if (high->headTracked[kCombat])
            {
                high->ClearHeadtrackTarget(kCombat, false);
            }
            return;
        }
        // Skyrim drops a target that lost its 3D (ID 39478), so it is compared rather than set once.
        if (!high->headTracked[kCombat] || high->headTrackTarget[kCombat] != a_target->GetHandle())
        {
            high->SetHeadtrackTarget(kCombat, a_target);
        }
    }
}
