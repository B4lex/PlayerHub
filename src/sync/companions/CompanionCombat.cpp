#include "sync/companions/CompanionCombat.h"
#include "actor/ActorRegistry.h"
#include "runtime/FrameTime.h"
#include "sync/enemies/EnemyMirror.h"

#include <RE/Skyrim.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace CompanionCombat
{
    namespace
    {
        constexpr float kUpdateIntervalSeconds = 1.0F;
        // Most of an exterior cell: a companion joins the fight around it, not one across the map.
        constexpr float kJoinDistance = 3000.0F;

        float s_elapsed = kUpdateIntervalSeconds;
        std::vector<RE::ActorHandle> s_engaged;

        bool MayFight(RE::Actor& a_actor)
        {
            const auto* actorState = a_actor.AsActorState();
            return !a_actor.IsDead() && a_actor.Is3DLoaded() && actorState && !actorState->IsBleedingOut();
        }

        // The stand-in never leaves combat by itself, so a companion would follow one whose enemy lost
        // interest for as long as the enemy lives.
        void LeaveCombat(RE::Actor& a_companion)
        {
            const auto target = a_companion.GetActorRuntimeData().currentCombatTarget.get();
            if (!target || !ActorRegistry::IsEnemy(target.get())
                || std::ranges::contains(s_engaged, target->GetHandle()))
            {
                return;
            }
            a_companion.StopCombat();
            logs::debug("Companion left combat with a stand-in no longer fighting: companion={:08X} standIn={:08X}",
                a_companion.GetFormID(), target->GetFormID());
        }

        void JoinCombat(RE::Actor& a_companion)
        {
            RE::NiPointer<RE::Actor> nearest;
            float nearestSquared = kJoinDistance * kJoinDistance;
            for (const auto& handle : s_engaged)
            {
                auto standIn = handle.get();
                const float squared = standIn ? a_companion.GetPosition().GetSquaredDistance(standIn->GetPosition())
                                              : (std::numeric_limits<float>::max)();
                if (squared < nearestSquared)
                {
                    nearestSquared = squared;
                    nearest = std::move(standIn);
                }
            }
            if (nearest)
            {
                // CombatIsolation lets it through and logs it.
                (void)a_companion.StartCombat(nearest.get());
            }
        }
    }

    void Update(std::span<const SharedActorPublisher::Tracked> a_companions, float a_delta)
    {
        s_elapsed += FrameTime::Clamp(a_delta);
        if (s_elapsed < kUpdateIntervalSeconds)
        {
            return;
        }
        s_elapsed = 0.0F;
        if (a_companions.empty())
        {
            return;
        }
        s_engaged.clear();
        EnemyMirror::AppendEngaged(s_engaged);
        for (const auto& tracked : a_companions)
        {
            const auto companion = tracked.handle.get();
            if (!companion || !MayFight(*companion))
            {
                continue;
            }
            if (companion->IsInCombat())
            {
                LeaveCombat(*companion);
            }
            else if (!s_engaged.empty())
            {
                JoinCombat(*companion);
            }
        }
    }
}
