#include "actor/DestructionStages.h"
#include "actor/EnemyRules.h"
#include "actor/SpellIsolation.h"
#include "protocol/DestructionState.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <utility>

namespace RE
{
    // Sent by the destructible damage function (ID 14158 on 1.7.104) once per call that raises
    // the reference's stage, after it stores the new ExtraObjectHealth; a call that crosses
    // several stages sends one event. CommonLib only declares it.
    struct TESDestructionStageChangedEvent
    {
        NiPointer<TESObjectREFR> target; // 00
        std::uint32_t oldStage; // 08
        std::uint32_t newStage; // 0C
    };
    static_assert(sizeof(TESDestructionStageChangedEvent) == 0x10);
}

namespace DestructionStages
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        // How long after the local side's damage a stage change counts as its own. The stage
        // follows within the same hit, or from the task the destructible update queues.
        constexpr auto kDamageMarkTime = std::chrono::seconds{ 5 };
        constexpr std::size_t kMaximumMarks = 32;
        constexpr std::size_t kMaximumChanged = 64;
        // Damage calls of one Apply; each reaches the target unless a kCapDamage stage stops it.
        constexpr int kMaximumApplySteps = 16;

        struct Mark
        {
            RE::FormID object{ 0 };
            Clock::time_point time{};
        };

        struct Ignored
        {
            RE::FormID object{ 0 };
            RE::FormID actor{ 0 };
            double secondsLeft{ 0.0 };
        };

        std::atomic_bool s_watching{ false };
        std::mutex s_lock;
        std::vector<Mark> s_marks;
        std::vector<RE::FormID> s_changed;
        std::vector<Ignored> s_ignored;
        // Set while Apply damages an object: the stage event fires inside the engine call.
        thread_local bool t_applying = false;

        const RE::DestructibleObjectData* GetData(const RE::TESObjectREFR& a_object)
        {
            if (a_object.Is(RE::FormType::ActorCharacter))
            {
                return nullptr;
            }
            const auto* base = a_object.GetBaseObject();
            const auto* form = base ? base->GetDestructibleForm() : nullptr;
            return form ? form->data : nullptr;
        }

        // The engine's maximum for a reference that is not an actor; with 0 it takes no damage.
        std::optional<float> ReadMaximum(const RE::TESObjectREFR& a_object)
        {
            const auto* data = GetData(a_object);
            if (!data || data->health == 0)
            {
                return std::nullopt;
            }
            return static_cast<float>(data->health);
        }

        // Without ExtraObjectHealth the object was never damaged.
        float ReadCurrent(const RE::TESObjectREFR& a_object, float a_maximum)
        {
            const auto* health = a_object.extraList.GetByType<RE::ExtraObjectHealth>();
            return health ? health->health : a_maximum;
        }

        bool IsPlayerSideActor(const RE::Actor& a_actor)
        {
            return EnemyRules::IsPlayerSide(&a_actor);
        }

        void QueueChange(const RE::TESObjectREFR* a_object, std::uint32_t a_oldStage, std::uint32_t a_newStage)
        {
            if (!a_object || t_applying || a_newStage <= a_oldStage || !s_watching.load(std::memory_order_acquire)
                || a_object->Is(RE::FormType::ActorCharacter))
            {
                return;
            }
            const auto id = a_object->GetFormID();
            const auto now = Clock::now();
            const std::scoped_lock lock{ s_lock };
            const bool marked = std::ranges::any_of(s_marks,
                [&](const Mark& a_mark) { return a_mark.object == id && now - a_mark.time <= kDamageMarkTime; });
            if (!marked)
            {
                return;
            }
            logs::debug("Local side moved object {:08X} from destruction stage {} to {}", id, a_oldStage, a_newStage);
            if (s_changed.size() < kMaximumChanged && !std::ranges::contains(s_changed, id))
            {
                s_changed.push_back(id);
            }
        }

        // Both events may fire off the main-loop thread.
        class EventSink final : public RE::BSTEventSink<RE::TESHitEvent>,
                                public RE::BSTEventSink<RE::TESDestructionStageChangedEvent>
        {
        public:
            static EventSink* GetSingleton()
            {
                static EventSink singleton;
                return std::addressof(singleton);
            }

            // A melee hit on an object sends it before the object's damage, as do projectile
            // impacts and explosions.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
            {
                if (a_event)
                {
                    NoteDamage(a_event->target.get(), a_event->cause.get());
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::TESDestructionStageChangedEvent* a_event,
                RE::BSTEventSource<RE::TESDestructionStageChangedEvent>*) override
            {
                if (a_event)
                {
                    QueueChange(a_event->target.get(), a_event->oldStage, a_event->newStage);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
    }

    void RegisterEventSinks()
    {
        static bool registered = false;
        if (registered)
        {
            return;
        }
        auto* eventSources = RE::ScriptEventSourceHolder::GetSingleton();
        if (!eventSources)
        {
            logs::critical("Unable to register the destruction stage event sinks");
            return;
        }
        eventSources->AddEventSink<RE::TESHitEvent>(EventSink::GetSingleton());
        eventSources->AddEventSink<RE::TESDestructionStageChangedEvent>(EventSink::GetSingleton());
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
        s_changed.clear();
        s_ignored.clear();
    }

    void NoteDamage(const RE::TESObjectREFR* a_object, const RE::TESObjectREFR* a_cause)
    {
        if (!a_object || !s_watching.load(std::memory_order_acquire) || !ReadMaximum(*a_object)
            || !SpellIsolation::FindSourceActor(a_cause, IsPlayerSideActor))
        {
            return;
        }
        const auto id = a_object->GetFormID();
        const auto now = Clock::now();
        const std::scoped_lock lock{ s_lock };
        std::erase_if(
            s_marks, [&](const Mark& a_mark) { return a_mark.object == id || now - a_mark.time > kDamageMarkTime; });
        if (s_marks.size() >= kMaximumMarks)
        {
            s_marks.erase(s_marks.begin());
        }
        s_marks.push_back(Mark{ .object = id, .time = now });
    }

    void IgnoreDamage(const RE::TESObjectREFR& a_object, const RE::Actor& a_actor, double a_seconds)
    {
        const auto object = a_object.GetFormID();
        const auto actor = a_actor.GetFormID();
        const std::scoped_lock lock{ s_lock };
        const auto found = std::ranges::find_if(s_ignored,
            [&](const Ignored& a_ignored) { return a_ignored.object == object && a_ignored.actor == actor; });
        if (found != s_ignored.end())
        {
            found->secondsLeft = (std::max)(found->secondsLeft, a_seconds);
            return;
        }
        s_ignored.push_back(Ignored{ .object = object, .actor = actor, .secondsLeft = a_seconds });
    }

    void AdvanceIgnored(double a_seconds)
    {
        const std::scoped_lock lock{ s_lock };
        std::erase_if(s_ignored, [&](Ignored& a_ignored) {
            a_ignored.secondsLeft -= a_seconds;
            return a_ignored.secondsLeft <= 0.0;
        });
    }

    bool IsDamageIgnored(const RE::TESObjectREFR& a_object, const RE::Actor& a_actor)
    {
        const auto object = a_object.GetFormID();
        const auto actor = a_actor.GetFormID();
        const std::scoped_lock lock{ s_lock };
        return std::ranges::any_of(s_ignored,
            [&](const Ignored& a_ignored) { return a_ignored.object == object && a_ignored.actor == actor; });
    }

    void TakeChanged(std::vector<RE::FormID>& a_objects)
    {
        a_objects.clear();
        const std::scoped_lock lock{ s_lock };
        a_objects.swap(s_changed);
    }

    std::optional<std::uint16_t> ReadHealth(const RE::TESObjectREFR& a_object)
    {
        const auto maximum = ReadMaximum(a_object);
        if (!maximum)
        {
            return std::nullopt;
        }
        const float current = ReadCurrent(a_object, *maximum);
        const float share = std::clamp(current / *maximum, 0.0F, 1.0F);
        auto health = static_cast<std::uint16_t>(std::floor(share * Multiplayer::kMaximumObjectHealth));
        // Rounded down, so the receiver reaches every stage the object passed; 0 is kept for an
        // object with no health left, which only the last stage needs.
        if (health == 0 && current > 0.0F)
        {
            health = 1;
        }
        return health;
    }

    ApplyResult Apply(RE::TESObjectREFR& a_object, std::uint16_t a_health)
    {
        const auto maximum = ReadMaximum(a_object);
        if (!maximum)
        {
            return ApplyResult::kNotDestructible;
        }
        if (a_object.IsDisabled() || a_object.IsDeleted() || !a_object.Is3DLoaded())
        {
            return ApplyResult::kNotLoaded;
        }
        // The engine enters a stage when the rounded-up percent of the health left is at most the
        // stage's; half a per mille below the target keeps a stage the target sits on reached.
        const float target = a_health == 0
            ? 0.0F
            : (std::max)(0.0F, (static_cast<float>(a_health) - 0.5F) / Multiplayer::kMaximumObjectHealth * *maximum);
        float current = ReadCurrent(a_object, *maximum);
        if (current <= target)
        {
            return ApplyResult::kReached;
        }
        auto result = ApplyResult::kApplied;
        const bool applying = std::exchange(t_applying, true);
        for (int step = 0; step < kMaximumApplySteps; ++step)
        {
            // The engine clamps the health at 0, which only the whole of it reaches.
            const float damage = a_health == 0 ? current + 1.0F : current - target;
            // true skips the engine's refusals that a member's world already passed: a reference
            // flag (bit 23) and a next stage marked kIgnoreExternalDamage.
            a_object.DamageObject(damage, true);
            const float after = ReadCurrent(a_object, *maximum);
            if (after <= target)
            {
                break;
            }
            if (after >= current)
            {
                result = ApplyResult::kRefused;
                break;
            }
            // A stage with kCapDamage stops the health at its threshold.
            current = after;
        }
        t_applying = applying;
        return result;
    }

    const char* GetApplyResultName(ApplyResult a_result)
    {
        switch (a_result)
        {
            case ApplyResult::kApplied:
                return "applied";
            case ApplyResult::kReached:
                return "reached";
            case ApplyResult::kNotDestructible:
                return "not destructible";
            case ApplyResult::kNotLoaded:
                return "not loaded";
            case ApplyResult::kRefused:
                return "refused";
        }
        return "unknown";
    }
}
