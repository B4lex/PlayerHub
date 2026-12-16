#include "actor/AnimationFirewall.h"
#include "actor/ActorConstants.h"
#include "actor/ActorRegistry.h"
#include "actor/AnimationEvents.h"
#include "actor/EnemyGraphCapture.h"
#include "actor/RemoteActor.h"
#include "runtime/Profiling.h"
#include "text/ASCIICase.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>

namespace AnimationFirewall
{
    namespace
    {
        using ActorConstants::ShouldLogOccurrence;
        using AnimationEvents::IsCastAnimationEvent;
        using AnimationEvents::IsCombatStanceEvent;
        using AnimationEvents::IsVoiceAnimationEvent;
        using AnimationEvents::IsWeaponTransitionEndEvent;
        using AnimationEvents::IsWeaponTransitionTraceEvent;

        // Graph event names are case-insensitive, and the string pool keeps the first
        // spelling it saw: the WerewolfSheathe idle sends weapUnequip, Dawnguard's
        // vampire lord sheathe WeapUnEquip.
        constexpr bool IsClientManagedAnimationEvent(std::string_view a_eventName) noexcept
        {
            for (const std::string_view name :
                { "SwimStart", "swimStop", "WeapEquip", "WeapUnequip", "Equip", "Unequip",
                    // Equipping over a drawn weapon plays this quick equip, whose weaponDraw
                    // annotation moves the new weapon from its sheath node into the hand.
                    "WeapOutRightReplaceForceEquip", "WeapOutLeftReplaceForceEquip",
                    // Drawing spell hands, and equipping a spell or weapon over them.
                    "Magic_Equip", "MagicForceEquip", "MagicForceEquipRight", "MagicForceEquipLeft",
                    "MagicWeap_ForceEquip",
                    // ActionForceEquip emptying the left hand beside a weapon or unarmed
                    // right hand, or beside a spell (the LeftH2HEquip and
                    // LeftMagicForceUnequip idles).
                    "WeapSoloEquip", "Magic_Solo_Equip",
                    // Raises and lowers the left arm for a carried torch.
                    "torchEquip", "torchUnequip" })
            {
                if (ASCIICase::Equals(a_eventName, name))
                {
                    return true;
                }
            }
            return false;
        }

        // Locomotion requests Skyrim's own movement logic may send a remote mount.
        constexpr bool IsMountGaitEvent(std::string_view a_eventName) noexcept
        {
            using ASCIICase::Equals;
            return Equals(a_eventName, "moveStart") || Equals(a_eventName, "moveStop")
                || Equals(a_eventName, "SprintStart") || Equals(a_eventName, "SprintStop")
                || Equals(a_eventName, "moveForward") || Equals(a_eventName, "moveBackward")
                || Equals(a_eventName, "BrakeStart") || Equals(a_eventName, "BrakeStop")
                || Equals(a_eventName, "turnLeft") || Equals(a_eventName, "turnRight")
                || Equals(a_eventName, "turnStop") || ASCIICase::StartsWith(a_eventName, "cannedTurn");
        }

        // Flight requests, the events of Skyrim.esm's dragon flight idles (FlyStartTakeOff,
        // FlyStartCruise, HoverStart, FlyStopDefault, and their variants), which the local AI
        // may send a remote flying mount.
        constexpr bool IsFlightEvent(std::string_view a_eventName) noexcept
        {
            using ASCIICase::StartsWith;
            return StartsWith(a_eventName, "TakeOff") || StartsWith(a_eventName, "FlyStart")
                || StartsWith(a_eventName, "FlyStop") || StartsWith(a_eventName, "HoverStart")
                || StartsWith(a_eventName, "HoverStop") || ASCIICase::Equals(a_eventName, "HoverToCruise");
        }

        static_assert(IsFlightEvent("FlyStopDefault"));
        static_assert(IsFlightEvent("takeOff_Vertical"));
        static_assert(!IsFlightEvent("FlightCruising"));

        static_assert(IsMountGaitEvent("MoveStop"));
        static_assert(IsMountGaitEvent("cannedTurnLeft90"));
        static_assert(!IsMountGaitEvent("HorseEnter"));

        static_assert(IsClientManagedAnimationEvent("swimStop"));
        static_assert(IsClientManagedAnimationEvent("SwimStart"));
        static_assert(IsClientManagedAnimationEvent("WeapEquip"));
        static_assert(IsClientManagedAnimationEvent("WeapUnequip"));
        static_assert(IsClientManagedAnimationEvent("WeapUnEquip"));
        static_assert(IsClientManagedAnimationEvent("weapUnequip"));
        static_assert(!IsClientManagedAnimationEvent("AttackStart"));

        PROFILE_HOOK_COUNTER(s_graphOutputProfile, "graph output events");

        class GraphOutputEventSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
        {
        public:
            static GraphOutputEventSink* GetSingleton()
            {
                static GraphOutputEventSink singleton;
                return std::addressof(singleton);
            }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
            {
                PROFILE_HOOK(s_graphOutputProfile);
                const auto* eventName = a_event ? a_event->tag.c_str() : nullptr;
                if (!a_event || !a_event->holder || !eventName)
                {
                    return RE::BSEventNotifyControl::kContinue;
                }
                ActorRegistry::ObserveFurnitureExitGraphOutput(a_event->holder, eventName);
                const std::string_view eventView{ eventName };
                const bool isJumpLandEnd = eventView == "JumpLandEnd";
                const bool isWeaponTransitionEnd
                    = IsWeaponTransitionEndEvent(eventView, true) || IsWeaponTransitionEndEvent(eventView, false);
                const bool shouldTraceWeaponEvent = IsWeaponTransitionTraceEvent(eventView);
                const bool isBashExit = ASCIICase::Equals(eventView, "bashExit");
                const bool isArrowRelease = ASCIICase::Equals(eventView, "arrowRelease");
                if (!isJumpLandEnd && !isWeaponTransitionEnd && !shouldTraceWeaponEvent && !isBashExit
                    && !isArrowRelease)
                {
                    return RE::BSEventNotifyControl::kContinue;
                }

                const auto observation = ActorRegistry::ObserveGraphOutputEvent(
                    a_event->holder, eventView, isJumpLandEnd, shouldTraceWeaponEvent);
                const auto actorHandle = observation.actorHandle;
                const auto landingCompletionCount = observation.landingCompletionCount;
                const auto weaponCompletionCount = observation.weaponCompletionCount;
                const auto traceWeaponEvent = observation.traceWeaponEvent;
                const auto expectedWeaponDrawn = observation.expectedWeaponDrawn;

                if (landingCompletionCount != 0)
                {
                    logs::debug("Observed actor landing completion marker: actor={:08X} count={}", actorHandle,
                        landingCompletionCount);
                }
                if (traceWeaponEvent)
                {
                    logs::debug(
                        "Observed actor weapon-transition graph event: actor={:08X} expectedWeaponDrawn={} event={}",
                        actorHandle, expectedWeaponDrawn, eventName);
                }
                if (observation.bashExitCount != 0)
                {
                    logs::debug("Observed actor bash exit marker: actor={:08X} count={}", actorHandle,
                        observation.bashExitCount);
                }
                if (weaponCompletionCount != 0)
                {
                    logs::debug("Observed actor weapon transition completion marker: actor={:08X} event={} count={}",
                        actorHandle, eventName, weaponCompletionCount);
                }
                return RE::BSEventNotifyControl::kContinue;
            }

        private:
            GraphOutputEventSink() = default;
        };

        PROFILE_HOOK_COUNTER(s_graphInputProfile, "graph input");
        PROFILE_HOOK_COUNTER(s_directionChannelProfile, "Direction channel");
        PROFILE_HOOK_COUNTER(s_speedChannelProfile, "Speed channel");
        PROFILE_HOOK_COUNTER(s_turnDeltaChannelProfile, "TurnDelta channel");
        PROFILE_HOOK_COUNTER(s_flightChannelProfile, "flight channels");
        PROFILE_HOOK_COUNTER(s_weaponSpeedChannelProfile, "weapon speed channels");
        PROFILE_HOOK_COUNTER(s_speedSamplerProfile, "speed sampler");

        struct GraphInputHook
        {
            static bool Thunk(RE::IAnimationGraphManagerHolder* a_holder, const RE::BSFixedString& a_eventName)
            {
                PROFILE_HOOK(s_graphInputProfile);
                std::uint32_t actorHandle = 0;
                std::uint32_t blockedEventCount = 0;
                bool firewallEnabled = false;
                bool allowClientManagedEvent = false;
                bool allowNativeGraphEvent = false;
                bool allowCastEvent = false;
                bool isSwimStartEvent = false;
                bool isSwimStopEvent = false;
                bool blockMountGaitEvent = false;
                const auto* eventName = a_eventName.c_str();
                const auto registration = ActorRegistry::FindGraphInput(a_holder);
                if (registration)
                {
                    firewallEnabled = registration->animationFirewallEnabled;
                    actorHandle = registration->actorHandle;
                    const std::string_view eventView = eventName ? std::string_view{ eventName } : std::string_view{};
                    // Weapon draw/sheathe requests can reach this hook from an
                    // animation worker after the authoritative request was queued.
                    allowClientManagedEvent = IsClientManagedAnimationEvent(eventView)
                        || (registration->creature && IsCombatStanceEvent(eventView));
                    allowNativeGraphEvent
                        = registration->furnitureAnimationOwned || registration->dead || registration->mounted;
                    allowCastEvent = (registration->castAnimationOwned && IsCastAnimationEvent(eventView))
                        || (registration->voiceAnimationOwned && IsVoiceAnimationEvent(eventView));
                    // A seated rider's riding graph follows its mount.
                    blockMountGaitEvent = (registration->gaitDriven && !registration->mounted
                                              && IsMountGaitEvent(eventView))
                        || (registration->flightDriven && IsFlightEvent(eventView));
                    isSwimStartEvent = ASCIICase::Equals(eventView, "SwimStart");
                    isSwimStopEvent = ASCIICase::Equals(eventView, "swimStop");
                }

                // Filtering graph construction and do-nothing package setup events can
                // leave a newly spawned actor in its default pose. Furniture event
                // names vary by furniture record and are generated locally by Skyrim.
                if (!blockMountGaitEvent
                    && (!firewallEnabled || allowClientManagedEvent || allowNativeGraphEvent || allowCastEvent))
                {
                    const bool accepted = PROFILE_HOOK_ORIGINAL(_original(a_holder, a_eventName));
                    if (!registration && accepted)
                    {
                        EnemyGraphCapture::Observe(a_holder, a_eventName);
                    }
                    if (firewallEnabled && (isSwimStartEvent || isSwimStopEvent))
                    {
                        if (accepted)
                        {
                            ActorRegistry::RecordSwimTransition(a_holder, isSwimStartEvent);
                        }
                        logs::debug("Observed actor swim transition: actor={:08X} event={} accepted={}", actorHandle,
                            eventName, accepted);
                    }
                    return accepted;
                }

                blockedEventCount = ActorRegistry::RecordBlockedGraphEvent(a_holder, eventName);

                if (blockedEventCount != 0 && ShouldLogOccurrence(blockedEventCount))
                {
                    logs::debug("Blocked local actor animation event: actor={:08X} event={} count={}", actorHandle,
                        a_eventName.c_str(), blockedEventCount);
                }

                return false;
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // BSTAnimationGraphDataChannel<Actor, float, Channel>: BSAnimationGraphChannel::value
        // at 0x18, which vfunc 1 rewrites on every poll, and the Actor at 0x28. The
        // channel's own state sits between them (1.7.104 disassembly, IDs 42767, 42768,
        // 42773, 42777): 0x20 keeps the last polled value, and the Speed channel keeps
        // the actor's scale at 0x24, set on reset with a 1.0 fallback, and divides
        // every speed by it. Overwriting either would outlive the override, so only the
        // graph value is replaced.
        constexpr std::ptrdiff_t kChannelGraphValueOffset = 0x18;
        constexpr std::ptrdiff_t kChannelActorOffset = 0x28;

        const RE::Actor* GetChannelActor(const RE::BSAnimationGraphChannel* a_channel)
        {
            const RE::Actor* actor = nullptr;
            std::memcpy(&actor, reinterpret_cast<const std::byte*>(a_channel) + kChannelActorOffset, sizeof(actor));
            return actor;
        }

        void OverrideChannelValue(RE::BSAnimationGraphChannel* a_channel, float a_value)
        {
            std::memcpy(reinterpret_cast<std::byte*>(a_channel) + kChannelGraphValueOffset, &a_value, sizeof(float));
        }

        // Skyrim copies Actor-derived values into graph variables through channels
        // polled during each animation update, after main-loop graph writes. The
        // Direction channel reads the remote actor's own movement request, which is always
        // forward, so replace its polled value with the network direction.
        struct DirectionChannelHook
        {
            static void Thunk(RE::BSAnimationGraphChannel* a_channel, bool a_arg)
            {
                _original(a_channel, a_arg);
                PROFILE_HOOK(s_directionChannelProfile);
                if (!a_channel)
                {
                    return;
                }

                if (const auto direction = ActorRegistry::GetAuthoritativeDirection(GetChannelActor(a_channel)))
                {
                    OverrideChannelValue(a_channel, *direction);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The Speed channel reads the speed Skyrim's movement update measures. A
        // network-placed actor skips that update, and a rider is carried by its
        // mount, so their locomotion would play at a stale speed or standing still.
        struct SpeedChannelHook
        {
            static void Thunk(RE::BSAnimationGraphChannel* a_channel, bool a_arg)
            {
                _original(a_channel, a_arg);
                PROFILE_HOOK(s_speedChannelProfile);
                if (!a_channel)
                {
                    return;
                }

                if (const auto speed = ActorRegistry::GetAuthoritativeSpeed(GetChannelActor(a_channel)))
                {
                    OverrideChannelValue(a_channel, *speed);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The TurnDelta channel follows the local AI's turn request, which the network
        // heading never satisfies. It sets the speed of the turn-in-place blends and
        // first-person rotation, and a flying dragon's banking.
        struct TurnDeltaChannelHook
        {
            static void Thunk(RE::BSAnimationGraphChannel* a_channel, bool a_arg)
            {
                _original(a_channel, a_arg);
                PROFILE_HOOK(s_turnDeltaChannelProfile);
                if (!a_channel)
                {
                    return;
                }
                const auto* actor = GetChannelActor(a_channel);
                if (const auto flight = ActorRegistry::GetFlightChannels(actor))
                {
                    OverrideChannelValue(a_channel, flight->turnDelta);
                }
                else if (ActorRegistry::IsRegistered(actor))
                {
                    OverrideChannelValue(a_channel, 0.0F);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        // The TargetSpeed and PitchDelta channels read the AI process's flight request
        // (IDs 42769 and 42775, through IDs 37959 and 37963; PitchDelta is converted to
        // degrees), which a remote flying mount never makes. Their layout is the weapon
        // speed channels': the value at 0x18 and the Actor at 0x20, rewritten on every
        // poll (1.7.104 disassembly, built in ID 37984).
        constexpr std::ptrdiff_t kFlightChannelActorOffset = 0x20;

        template <float ActorRegistry::FlightChannels::* Field>
        struct FlightChannelHook
        {
            static void Thunk(RE::BSAnimationGraphChannel* a_channel, bool a_arg)
            {
                _original(a_channel, a_arg);
                PROFILE_HOOK(s_flightChannelProfile);
                if (!a_channel)
                {
                    return;
                }
                const RE::Actor* actor = nullptr;
                std::memcpy(
                    &actor, reinterpret_cast<const std::byte*>(a_channel) + kFlightChannelActorOffset, sizeof(actor));
                if (const auto flight = ActorRegistry::GetFlightChannels(actor))
                {
                    OverrideChannelValue(a_channel, (*flight).*Field);
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        using TargetSpeedChannelHook = FlightChannelHook<&ActorRegistry::FlightChannels::targetSpeed>;
        using PitchDeltaChannelHook = FlightChannelHook<&ActorRegistry::FlightChannels::pitchDelta>;

        // The weapon speed channels feed weaponSpeedMult and leftWeaponSpeedMult,
        // which scale the playback of the vanilla attack clips (hkbClipGenerator
        // playbackSpeed bindings in the behavior files). Unlike the Speed and
        // Direction channels they keep no cached value: the Actor is at 0x20, and
        // vfunc 1 rewrites the value at 0x18 from the actor on every poll (1.7.104
        // disassembly), so scaling it there cannot compound.
        constexpr std::ptrdiff_t kWeaponSpeedChannelActorOffset = 0x20;

        template <class Tag>
        struct WeaponSpeedChannelHook
        {
            static void Thunk(RE::BSAnimationGraphChannel* a_channel, bool a_arg)
            {
                _original(a_channel, a_arg);
                PROFILE_HOOK(s_weaponSpeedChannelProfile);
                if (!a_channel)
                {
                    return;
                }

                auto* bytes = reinterpret_cast<std::byte*>(a_channel);
                const RE::Actor* actor = nullptr;
                std::memcpy(&actor, bytes + kWeaponSpeedChannelActorOffset, sizeof(actor));
                if (const auto scale = ActorRegistry::GetAttackSpeedScale(actor))
                {
                    float value = 0.0F;
                    std::memcpy(&value, bytes + kChannelGraphValueOffset, sizeof(value));
                    value *= *scale;
                    std::memcpy(bytes + kChannelGraphValueOffset, &value, sizeof(value));
                }
            }

            static inline REL::Relocation<decltype(Thunk)> _original;
        };

        struct RightWeaponSpeedTag;
        struct LeftWeaponSpeedTag;

        // BSSpeedSamplerModifier::Update (vfunc 5, ID 63306) writes speedOut at 0x5C from
        // state, direction, and goalSpeed at 0x50, 0x54, and 0x58, through Skyrim's global
        // speed sampler or as a copy of goalSpeed. The vanilla horse behaviors bind goalSpeed
        // to Speed and speedOut to HorseSpeedSampled, which their locomotion blends read. A
        // graph builds its hkbContext from its BShkbAnimationGraph::characterInstance at
        // 0xC0 (IDs 63562, 63563), and the graph keeps its Actor at 0x210 (1.7.104
        // disassembly).
        constexpr std::ptrdiff_t kSpeedSamplerGoalSpeedOffset = 0x58;
        constexpr std::ptrdiff_t kGraphCharacterOffset = 0xC0;
        constexpr std::ptrdiff_t kGraphActorOffset = 0x210;
        constexpr float kSpeedSamplerTolerance = 1.0F;

        // A mount's or rider's graph Speed reads 0 several times a second while it runs, and
        // a graph update that samples the zero snaps the run blend toward the slow walk.
        // What writes it is not known, so the sampler takes the gait speed itself.
        struct SpeedSamplerHook
        {
            static void Thunk(std::byte* a_modifier, const RE::hkbContext& a_context, float a_timestep)
            {
                if (a_modifier && a_context.character)
                {
                    PROFILE_HOOK(s_speedSamplerProfile);
                    const auto* graph = reinterpret_cast<const std::byte*>(a_context.character) - kGraphCharacterOffset;
                    const RE::Actor* actor = nullptr;
                    std::memcpy(&actor, graph + kGraphActorOffset, sizeof(actor));
                    if (const auto speed = ActorRegistry::GetGaitSpeed(actor))
                    {
                        float goalSpeed = 0.0F;
                        std::memcpy(&goalSpeed, a_modifier + kSpeedSamplerGoalSpeedOffset, sizeof(goalSpeed));
                        if (std::abs(goalSpeed - *speed) > kSpeedSamplerTolerance)
                        {
                            std::memcpy(a_modifier + kSpeedSamplerGoalSpeedOffset, &*speed, sizeof(float));
                            const auto corrections = s_corrections.fetch_add(1, std::memory_order_relaxed) + 1;
                            if (ShouldLogOccurrence(corrections))
                            {
                                logs::debug(
                                    "Corrected remote gait speed sampler goal: actor={:08X} goalSpeed={:.1f} "
                                    "speed={:.1f} count={}",
                                    actor->GetFormID(), goalSpeed, *speed, corrections);
                            }
                        }
                    }
                }
                _original(a_modifier, a_context, a_timestep);
            }

            static inline std::atomic<std::uint32_t> s_corrections{ 0 };
            static inline REL::Relocation<decltype(Thunk)> _original;
        };
    }

    void InstallHooks()
    {
        // NPC references are Character instances. Their first four vtables belong
        // to TESObjectREFR's four polymorphic bases. Index 3 is the
        // IAnimationGraphManagerHolder subobject, whose vfunc 1 is
        // NotifyAnimationGraph.
        REL::Relocation<std::uintptr_t> characterAnimationGraphVTable{ RE::VTABLE_Character[3] };
        GraphInputHook::_original = characterAnimationGraphVTable.write_vfunc(0x1, GraphInputHook::Thunk);
        REL::Relocation<std::uintptr_t> directionChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorDirectionChannel_[0]
        };
        DirectionChannelHook::_original = directionChannelVTable.write_vfunc(0x1, DirectionChannelHook::Thunk);
        REL::Relocation<std::uintptr_t> speedChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorSpeedChannel_[0]
        };
        SpeedChannelHook::_original = speedChannelVTable.write_vfunc(0x1, SpeedChannelHook::Thunk);
        REL::Relocation<std::uintptr_t> turnDeltaChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorTurnDeltaChannel_[0]
        };
        TurnDeltaChannelHook::_original = turnDeltaChannelVTable.write_vfunc(0x1, TurnDeltaChannelHook::Thunk);
        REL::Relocation<std::uintptr_t> targetSpeedChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorTargetSpeedChannel_[0]
        };
        TargetSpeedChannelHook::_original = targetSpeedChannelVTable.write_vfunc(0x1, TargetSpeedChannelHook::Thunk);
        REL::Relocation<std::uintptr_t> pitchDeltaChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorPitchDeltaChannel_[0]
        };
        PitchDeltaChannelHook::_original = pitchDeltaChannelVTable.write_vfunc(0x1, PitchDeltaChannelHook::Thunk);
        REL::Relocation<std::uintptr_t> weaponSpeedChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorWeaponSpeedChannel_[0]
        };
        WeaponSpeedChannelHook<RightWeaponSpeedTag>::_original
            = weaponSpeedChannelVTable.write_vfunc(0x1, WeaponSpeedChannelHook<RightWeaponSpeedTag>::Thunk);
        REL::Relocation<std::uintptr_t> leftWeaponSpeedChannelVTable{
            RE::VTABLE_BSTAnimationGraphDataChannel_Actor_float_ActorLeftWeaponSpeedChannel_[0]
        };
        WeaponSpeedChannelHook<LeftWeaponSpeedTag>::_original
            = leftWeaponSpeedChannelVTable.write_vfunc(0x1, WeaponSpeedChannelHook<LeftWeaponSpeedTag>::Thunk);
        REL::Relocation<std::uintptr_t> speedSamplerVTable{ RE::VTABLE_BSSpeedSamplerModifier[0] };
        SpeedSamplerHook::_original = speedSamplerVTable.write_vfunc(0x5, SpeedSamplerHook::Thunk);
    }

    void Enable(RemoteActor& a_remote)
    {
        const bool activated = ActorRegistry::EnableAnimationFirewall(a_remote);

        if (activated)
        {
            logs::debug("Activated actor animation firewall: actor={:08X}", a_remote.handle.native_handle());
        }
    }

    void Disable(RemoteActor& a_remote)
    {
        ActorRegistry::DisableAnimationFirewall(a_remote);
    }

    bool RegisterGraphOutputEventSink(RE::BSAnimationGraphManager& a_graphManager)
    {
        if (a_graphManager.graphs.empty() || !a_graphManager.graphs.front())
        {
            return false;
        }

        // Animation annotations are emitted by the graph's event source. They do
        // not pass through IAnimationGraphManagerHolder::NotifyAnimationGraph,
        // which is the input path filtered by GraphInputHook.
        a_graphManager.graphs.front()->GetEventSource<RE::BSAnimationGraphEvent>()->AddEventSink(
            GraphOutputEventSink::GetSingleton());
        return true;
    }

    bool NotifyNetworkAnimationGraph(RE::Actor& a_actor, const RE::BSFixedString& a_eventName)
    {
        // Calling the saved vfunc directly skips the filter at the public dispatch point,
        // where local game and mod events arrive.
        auto* holder = static_cast<RE::IAnimationGraphManagerHolder*>(std::addressof(a_actor));
        return GraphInputHook::_original(holder, a_eventName);
    }

    bool ForceDefaultGraphState(RE::Actor& a_actor)
    {
        PROFILE_FUNCTION();
        static const RE::BSFixedString defaultStateEvent{ "IdleForceDefaultState" };
        static const RE::BSFixedString torchEquipEvent{ "torchEquip" };
        const bool defaultStateAccepted = NotifyNetworkAnimationGraph(a_actor, defaultStateEvent);
        const auto* leftHand = a_actor.GetEquippedObject(true);
        const auto* light = leftHand ? leftHand->As<RE::TESObjectLIGH>() : nullptr;
        if (defaultStateAccepted && light && light->CanBeCarried())
        {
            const bool torchAccepted = NotifyNetworkAnimationGraph(a_actor, torchEquipEvent);
            logs::debug("Raised carried torch after graph default reset: actor={:08X} torch={:08X} accepted={}",
                a_actor.GetHandle().native_handle(), light->GetFormID(), torchAccepted);
        }
        return defaultStateAccepted;
    }
}
