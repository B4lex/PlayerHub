#include "actor/GraphProbe.h"

#ifndef NDEBUG
#include "actor/BehaviorGraphLayout.h"
#include "actor/GraphVocabulary.h"

#include <algorithm>
#include <bit>
#include <format>
#include <iterator>

namespace GraphProbe
{
    namespace
    {
        using namespace BehaviorGraphLayout;
        using GraphVocabulary::kVanillaEventCount;

        template <class Visitor>
        bool ForEachActiveNode(const RE::hkbBehaviorGraph& a_behavior, Visitor&& a_visitor)
        {
            if (!a_behavior.activeNodes)
            {
                return false;
            }
            for (const auto& nodeInfo : *a_behavior.activeNodes)
            {
                if (auto* node = nodeInfo.nodeClone ? nodeInfo.nodeClone : nodeInfo.nodeTemplate)
                {
                    a_visitor(*node);
                }
            }
            return true;
        }

        void AppendClip(std::string& a_out, const RE::hkbNode& a_node)
        {
            if (const auto* clip = skyrim_cast<const RE::hkbClipGenerator*>(&a_node))
            {
                std::format_to(
                    std::back_inserter(a_out), "{}{}", a_out.empty() ? "" : " ", GetName(clip->animationName));
            }
        }
    }

    std::string DescribeActiveClips(RE::Actor& a_actor)
    {
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!a_actor.GetAnimationGraphManager(manager) || !manager)
        {
            return "graph=unavailable";
        }

        RE::BSSpinLockGuard lock{ manager->GetRuntimeData().updateLock };
        const auto* behavior = GetActiveBehavior(*manager);
        if (!behavior)
        {
            return "graph=unavailable";
        }

        std::string clips;
        if (!ForEachActiveNode(*behavior, [&](const RE::hkbNode& a_node) { AppendClip(clips, a_node); }))
        {
            return std::format("graph={} clips=unavailable", manager->GetRuntimeData().activeGraph);
        }
        return std::format("graph={} clips=[{}]", manager->GetRuntimeData().activeGraph, clips);
    }

    bool ReadTrace(RE::Actor& a_actor, TraceSample& a_sample)
    {
        a_sample.machines.clear();
        a_sample.variables.clear();
        a_sample.moddedEventNames.clear();

        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!a_actor.GetAnimationGraphManager(manager) || !manager)
        {
            a_sample.graph = nullptr;
            return false;
        }

        RE::BSSpinLockGuard lock{ manager->GetRuntimeData().updateLock };
        const auto* behavior = GetActiveBehavior(*manager);
        const auto* data = behavior ? behavior->data.get() : nullptr;
        const auto* strings = data ? data->stringData.get() : nullptr;
        const auto* valueSet = behavior ? behavior->variableValueSet.get() : nullptr;
        if (!strings || !valueSet || !behavior->activeNodes)
        {
            a_sample.graph = nullptr;
            return false;
        }

        const auto activeGraph = manager->GetRuntimeData().activeGraph;
        if (a_sample.graph != behavior || a_sample.activeGraph != activeGraph)
        {
            a_sample.graph = behavior;
            a_sample.activeGraph = activeGraph;
            a_sample.vanillaPrefix = GraphVocabulary::HasVanillaPrefix(*strings);
            if (a_sample.vanillaPrefix)
            {
                for (auto index = kVanillaEventCount; index < strings->eventNames.size(); ++index)
                {
                    a_sample.moddedEventNames.emplace_back(GetName(strings->eventNames[index]));
                }
            }
        }

        ForEachActiveNode(*behavior, [&](const RE::hkbNode& a_node) {
            if (const auto* machine = skyrim_cast<const RE::hkbStateMachine*>(&a_node))
            {
                a_sample.machines.push_back({ .machine = machine,
                    .stateID = machine->currentStateID,
                    .name = GetName(machine->name),
                    .stateName = GetCurrentStateName(*machine) });
            }
        });

        const auto& words = valueSet->m_wordVariableValues;
        const auto count = (std::min)({ words.size(), data->variableInfos.size(), strings->variableNames.size() });
        for (std::int32_t index = 0; index < count; ++index)
        {
            a_sample.variables.push_back({ .name = GetName(strings->variableNames[index]),
                .type = data->variableInfos[index].m_type.get(),
                .word = std::bit_cast<std::uint32_t>(words[index]) });
        }
        return true;
    }
}
#endif
