#include "actor/EnemyGraphCapture.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
#include <utility>

namespace EnemyGraphCapture
{
    namespace
    {
        // Two seconds of 64 enemies at the step 0 capture's highest rate per enemy (14/s), so only a
        // stalled game thread fills it.
        constexpr std::size_t kMaximumQueued = 2048;

        // The engine notifies AI graph input on its worker threads; the flag keeps the hook off the
        // lock while nothing is shared.
        std::atomic_bool s_active{ false };
        std::mutex s_lock;
        // Sorted by holder.
        std::vector<Watched> s_watched;
        std::vector<Captured> s_queue;
        std::size_t s_dropped{ 0 };
    }

    const RE::IAnimationGraphManagerHolder* GetHolder(const RE::Actor& a_actor)
    {
        return static_cast<const RE::IAnimationGraphManagerHolder*>(std::addressof(a_actor));
    }

    void SetWatched(std::vector<Watched> a_watched)
    {
        std::ranges::sort(a_watched, {}, &Watched::holder);
        const bool active = !a_watched.empty();
        const std::scoped_lock lock{ s_lock };
        s_watched = std::move(a_watched);
        if (!active)
        {
            s_queue.clear();
            s_dropped = 0;
        }
        s_active.store(active, std::memory_order_release);
    }

    void Observe(const RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName)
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
        if (s_queue.size() >= kMaximumQueued)
        {
            ++s_dropped;
            return;
        }
        s_queue.push_back({ .id = watched->id, .event = a_eventName });
    }

    std::size_t Drain(std::vector<Captured>& a_events)
    {
        const std::scoped_lock lock{ s_lock };
        a_events.insert(
            a_events.end(), std::make_move_iterator(s_queue.begin()), std::make_move_iterator(s_queue.end()));
        s_queue.clear();
        return std::exchange(s_dropped, 0);
    }
}
