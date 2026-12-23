#include "actor/DetectionPresentation.h"
#include "actor/ActorRegistry.h"
#include "protocol/MovementState.h"
#include "runtime/Profiling.h"

#include <atomic>
#include <cstdint>

namespace DetectionPresentation
{
    namespace
    {
        PROFILE_HOOK_COUNTER(s_movementProfile, "detection movement");

        // Detection asks about every nearby remote actor on each of its updates.
        constexpr bool ShouldLogAnswer(std::uint32_t a_count) noexcept
        {
            return a_count <= 8 || a_count % 2000 == 0;
        }

        enum class Query : std::uint8_t
        {
            kMoving,
            kRunning,
            kSneaking
        };

        constexpr const char* GetQueryName(Query a_query)
        {
            switch (a_query)
            {
                case Query::kMoving:
                    return "moving";
                case Query::kRunning:
                    return "running";
                case Query::kSneaking:
                    return "sneaking";
            }
            return "unknown";
        }

        bool Answer(Query a_query, Multiplayer::MovementState a_state)
        {
            using Multiplayer::MovementState;
            switch (a_query)
            {
                case Query::kMoving:
                    return Multiplayer::IsMoving(a_state);
                case Query::kRunning:
                    return a_state == MovementState::kRunning || a_state == MovementState::kSprinting
                        || a_state == MovementState::kSneakingRunning;
                case Query::kSneaking:
                    return Multiplayer::IsSneaking(a_state);
            }
            return false;
        }

        // A network-placed remote actor is moved by its transform, so its movement
        // controller reports it standing, and its ActorState never sneaks.
        template <Query Kind>
        struct MovementQueryHook
        {
            static bool Thunk(RE::Actor* a_actor)
            {
                PROFILE_HOOK(s_movementProfile);
                const auto state = ActorRegistry::GetMovementState(a_actor);
                if (!state)
                {
                    return _original(a_actor);
                }
                const bool answer = Answer(Kind, *state);
                static std::atomic_uint32_t count{ 0 };
                if (const auto occurrence = ++count; ShouldLogAnswer(occurrence))
                {
                    logs::debug(
                        "Detection hears remote actor movement: actor={:08X} query={} state={} answer={} "
                        "engine={} count={}",
                        a_actor->GetFormID(), GetQueryName(Kind), Multiplayer::GetMovementStateName(*state), answer,
                        _original(a_actor), occurrence);
                }
                return answer;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    // The detection calculation (ID 37774, SE 36758) of an owner's detection of its target
    // reads the target's Actor::IsMoving (ID 37953), Actor::IsRunning (ID 37234), and its
    // sneak check (ID 24917, SE 19632) once each, before the sneak formula (ID 26365) turns
    // them into movement noise; the first call to the sneak check passes the target, a later
    // one the owner. All three ask the actor's movement controller or ActorState.
    void InstallHooks()
    {
        using CodeDetour::WriteCalleeDetour;
        const REL::ID detection(RELOCATION_ID(36758, 37774));
        MovementQueryHook<Query::kMoving>::_original
            = WriteCalleeDetour(detection, REL::ID(RELOCATION_ID(36928, 37953)),
                reinterpret_cast<std::uintptr_t>(&MovementQueryHook<Query::kMoving>::Thunk), "detection IsMoving");
        MovementQueryHook<Query::kRunning>::_original
            = WriteCalleeDetour(detection, REL::ID(RELOCATION_ID(36252, 37234)),
                reinterpret_cast<std::uintptr_t>(&MovementQueryHook<Query::kRunning>::Thunk), "detection IsRunning");
        MovementQueryHook<Query::kSneaking>::_original
            = WriteCalleeDetour(detection, REL::ID(RELOCATION_ID(19632, 24917)),
                reinterpret_cast<std::uintptr_t>(&MovementQueryHook<Query::kSneaking>::Thunk), "detection sneaking");
        logs::debug("Remote actor detection hooks: moving={} running={} sneaking={}",
            MovementQueryHook<Query::kMoving>::_original.address() != 0,
            MovementQueryHook<Query::kRunning>::_original.address() != 0,
            MovementQueryHook<Query::kSneaking>::_original.address() != 0);
    }
}
