#include "actor/MechanismCapture.h"
#include "actor/EnemyRules.h"
#include "runtime/Profiling.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>

namespace MechanismCapture
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using Mechanisms::Kind;

        // How long after an activation the objects it activates in turn count as the player's side's:
        // links have delays, and scripts wait for an animation first.
        constexpr auto kMarkTime = std::chrono::seconds{ 12 };
        constexpr std::size_t kMaximumMarks = 64;
        constexpr std::size_t kMaximumActivations = 64;

        struct Mark
        {
            RE::FormID object{ 0 };
            // Members replay the object's activation, so what it activates moves there by itself.
            bool replayed{ false };
            Clock::time_point time{};
        };

        PROFILE_HOOK_COUNTER(s_activationProfile, "mechanism activations");

        std::atomic_bool s_watching{ false };
        std::mutex s_lock;
        std::vector<Mark> s_marks;
        std::vector<Activation> s_activations;

        // Under s_lock.
        Mark* FindMark(RE::FormID a_object, Clock::time_point a_now)
        {
            const auto found = std::ranges::find_if(s_marks,
                [&](const Mark& a_mark) { return a_mark.object == a_object && a_now - a_mark.time <= kMarkTime; });
            return found != s_marks.end() ? std::addressof(*found) : nullptr;
        }

        // Under s_lock.
        void SetMark(RE::FormID a_object, bool a_replayed, Clock::time_point a_now)
        {
            std::erase_if(s_marks,
                [&](const Mark& a_mark) { return a_mark.object == a_object || a_now - a_mark.time > kMarkTime; });
            if (s_marks.size() >= kMaximumMarks)
            {
                s_marks.erase(s_marks.begin());
            }
            s_marks.push_back(Mark{ .object = a_object, .replayed = a_replayed, .time = a_now });
        }

        bool CanUse(const RE::TESObjectREFR& a_object)
        {
            const auto* base = a_object.GetBaseObject();
            return base
                && (base->Is(RE::FormType::Door) || base->Is(RE::FormType::Activator)
                    || base->Is(RE::FormType::Furniture));
        }

        void OnActivation(RE::TESObjectREFR& a_object, const RE::TESObjectREFR& a_source)
        {
            const auto now = Clock::now();
            const auto id = a_object.GetFormID();
            const bool direct = EnemyRules::IsPlayerSide(&a_source);
            bool sourceReplayed = false;
            if (!direct)
            {
                const std::scoped_lock lock{ s_lock };
                auto* source = FindMark(a_source.GetFormID(), now);
                if (!source)
                {
                    return;
                }
                // A script that activates its own object once it is ready.
                if (&a_object == &a_source)
                {
                    source->time = now;
                    return;
                }
                sourceReplayed = source->replayed;
            }
            // Each member walks through its own trigger boxes.
            else if (a_object.extraList.HasType(RE::ExtraDataType::kPrimitive))
            {
                return;
            }

            const auto kind = Mechanisms::Classify(a_object);
            const bool canReplay = kind == Kind::kTrigger || kind == Kind::kPositioned;
            Activation activation{ .object = id,
                .kind = kind,
                .direct = direct,
                .replayed = canReplay && !sourceReplayed,
                // The event comes before the activation changes anything.
                .before = Mechanisms::Read(a_object, kind) };
            const auto proxy = canReplay ? Mechanisms::GetProxyActivator(a_object) : 0;

            const std::scoped_lock lock{ s_lock };
            // A door moves for every member through its state, which activates what it is linked to.
            SetMark(id, sourceReplayed || canReplay || kind == Kind::kDoor, now);
            if (proxy != 0)
            {
                SetMark(proxy, true, now);
            }
            if (kind != Kind::kOther && s_activations.size() < kMaximumActivations)
            {
                s_activations.push_back(std::move(activation));
            }
        }

        // Skyrim activates on a worker thread.
        class ActivateEventSink final : public RE::BSTEventSink<RE::TESActivateEvent>
        {
        public:
            static ActivateEventSink* GetSingleton()
            {
                static ActivateEventSink singleton;
                return std::addressof(singleton);
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESActivateEvent* a_event, RE::BSTEventSource<RE::TESActivateEvent>*) override
            {
                PROFILE_HOOK(s_activationProfile);
                if (!s_watching.load(std::memory_order_acquire) || Mechanisms::IsMoving() || !a_event
                    || !a_event->objectActivated || !a_event->actionRef || !CanUse(*a_event->objectActivated))
                {
                    return RE::BSEventNotifyControl::kContinue;
                }
                OnActivation(*a_event->objectActivated, *a_event->actionRef);
                return RE::BSEventNotifyControl::kContinue;
            }

        private:
            ActivateEventSink() = default;
        };
    }

    void RegisterEventSink()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }
        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Unable to register the mechanism activation event sink");
            return;
        }
        eventSources->AddEventSink(ActivateEventSink::GetSingleton());
        registered = true;
    }

    void SetWatching(bool a_watching)
    {
        if (s_watching.exchange(a_watching, std::memory_order_acq_rel) == a_watching || a_watching)
        {
            return;
        }
        const std::scoped_lock lock{ s_lock };
        s_marks.clear();
        s_activations.clear();
    }

    void Take(std::vector<Activation>& a_activations)
    {
        a_activations.clear();
        const std::scoped_lock lock{ s_lock };
        a_activations.swap(s_activations);
    }
}
