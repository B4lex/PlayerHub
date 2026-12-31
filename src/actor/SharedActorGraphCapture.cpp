#include "actor/SharedActorGraphCapture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>
#include <mutex>
#include <utility>

namespace SharedActorGraphCapture
{
    namespace
    {
        // Two seconds of 64 actors at the busiest enemy's rate seen (14/s), so only a stalled game
        // thread fills it.
        constexpr std::size_t kMaximumQueued = 2048;

        struct Queue
        {
            std::vector<Captured> events;
            std::size_t dropped{ 0 };
        };

        // The engine notifies AI graph input on its worker threads; the flag keeps the hook off the
        // lock while nothing is shared.
        std::atomic_bool s_active{ false };
        std::mutex s_lock;
        // Of every kind, sorted by holder.
        std::vector<Watched> s_watched;
        std::array<Queue, std::to_underlying(Multiplayer::kLastRosterKind) + 1> s_queues;

        Queue& GetQueue(Multiplayer::RosterKind a_kind)
        {
            return s_queues[std::to_underlying(a_kind)];
        }

        template <class Fill>
        void Enqueue(const RE::IAnimationGraphManagerHolder* a_holder, const Fill& a_fill)
        {
            if (!s_active.load(std::memory_order_acquire))
            {
                return;
            }
            const std::scoped_lock lock{ s_lock };
            const auto watched = std::ranges::lower_bound(s_watched, a_holder, {}, &Watched::holder);
            if (watched == s_watched.end() || watched->holder != a_holder)
            {
                return;
            }
            auto& queue = GetQueue(watched->kind);
            if (queue.events.size() >= kMaximumQueued)
            {
                ++queue.dropped;
                return;
            }
            a_fill(queue.events.emplace_back(Captured{ .id = watched->id }));
        }
    }

    const RE::IAnimationGraphManagerHolder* GetHolder(const RE::Actor& a_actor)
    {
        return static_cast<const RE::IAnimationGraphManagerHolder*>(std::addressof(a_actor));
    }

    void SetWatched(Multiplayer::RosterKind a_kind, std::vector<Watched> a_watched)
    {
        const std::scoped_lock lock{ s_lock };
        if (a_watched.empty())
        {
            GetQueue(a_kind) = {};
        }
        std::erase_if(s_watched, [a_kind](const Watched& a_old) { return a_old.kind == a_kind; });
        for (auto& watched : a_watched)
        {
            watched.kind = a_kind;
            s_watched.push_back(watched);
        }
        std::ranges::sort(s_watched, {}, &Watched::holder);
        s_active.store(!s_watched.empty(), std::memory_order_release);
    }

    void Observe(const RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName)
    {
        Enqueue(a_holder, [&](Captured& a_captured) { a_captured.event = a_eventName; });
    }

    void ObserveShot(const RE::IAnimationGraphManagerHolder* a_holder, const Multiplayer::Shot& a_shot)
    {
        Enqueue(a_holder, [&](Captured& a_captured) { a_captured.shot = a_shot; });
    }

    std::size_t Drain(Multiplayer::RosterKind a_kind, std::vector<Captured>& a_events)
    {
        const std::scoped_lock lock{ s_lock };
        auto& queue = GetQueue(a_kind);
        a_events.insert(
            a_events.end(), std::make_move_iterator(queue.events.begin()), std::make_move_iterator(queue.events.end()));
        queue.events.clear();
        return std::exchange(queue.dropped, 0);
    }
}
