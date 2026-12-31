#include "sync/mechanisms/MechanismSync.h"
#include "actor/MechanismCapture.h"
#include "actor/Mechanisms.h"
#include "forms/FormLookup.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace MechanismSync
{
    namespace
    {
        using Mechanisms::Kind;
        using Mechanisms::State;
        using Multiplayer::DoorState;
        using Multiplayer::MechanismState;
        using Multiplayer::SessionID;

        // How often watched, targeted, and handed over objects are looked at.
        constexpr double kCheckSeconds = 0.2;
        // A state held this long has settled in both worlds: the other one got the same activation a
        // moment later, and may run its scripts slower.
        constexpr double kSettleSeconds = 1.0;
        // MechanismCapture's marks last as long.
        constexpr double kWatchSeconds = 12.0;
        // An activation without an effect here, which may have had one for a member.
        constexpr double kUnchangedSeconds = 3.0;
        // A slow round trip: what a member sent this soon after a change here was sent without knowing
        // of it.
        constexpr double kRaceSeconds = 1.0;
        // The same for a door used by hand. Shorter than a door's swing, after which a member that saw
        // it may already have used it again.
        constexpr double kDoorRaceSeconds = 0.5;
        // Without a step that brings the object closer.
        constexpr double kTargetSeconds = 30.0;
        // A puzzle piece's script can move a gate as the piece turns, such as a pillar leaving the
        // solution. So objects that are right already are held this long after the last change.
        constexpr double kLinkedSeconds = 3.0;
        // More than the seven steps between any two of a puzzle dome's eight positions.
        constexpr int kMaximumMoves = 10;
        constexpr std::size_t kMaximumWatches = 64;
        constexpr std::size_t kMaximumTargets = 512;
        // How long an arrival outdoors may take to come into view of the leader, and an object of the
        // leader's to load and come to rest.
        constexpr double kArrivalSeconds = 10.0;
        // Below the server's rate with room for what the leader uses meanwhile.
        constexpr std::size_t kHandoversPerCheck = 6;
        constexpr std::size_t kHandoverLooksPerCheck = 64;
        constexpr std::size_t kMaximumReceived = 512;

        // The state an object is in and for how long.
        struct Observed
        {
            State state;
            double seconds{ 0.0 };

            void Update(State a_now, double a_elapsed)
            {
                const bool same = a_now.settled == state.settled && a_now.IsSamePosition(state);
                seconds = same ? seconds + a_elapsed : 0.0;
                state = std::move(a_now);
            }
        };

        // An object the local side moved, whose new state the members get.
        struct Watch
        {
            RE::FormID object{ 0 };
            Kind kind{ Kind::kOther };
            bool direct{ false };
            // The state the members know of, or had when they replayed the activation.
            State known;
            bool sent{ false };
            Observed observed;
            double elapsed{ 0.0 };
            double sinceSent{ 0.0 };

            // Something moves the object again, though its scripts may not have started to.
            void Restart()
            {
                observed.seconds = 0.0;
                elapsed = 0.0;
                sent = false;
            }
        };

        // An object moving to the state it has in a member's world.
        struct Target
        {
            RE::FormID object{ 0 };
            Kind kind{ Kind::kOther };
            MechanismState desired;
            Observed observed;
            // The state the last step started from.
            State before;
            double elapsed{ 0.0 };
            double sinceMove{ kSettleSeconds };
            int moves{ 0 };
            bool loaded{ false };
            bool reached{ false };
        };

        struct Handover
        {
            // 0 for all members.
            SessionID member{ 0 };
            RE::FormID object{ 0 };
            // Since it was queued, or once sent since then.
            double elapsed{ 0.0 };
        };

        struct Arrival
        {
            SessionID member{ 0 };
            double waited{ 0.0 };
        };

        struct Space
        {
            Multiplayer::FormReference interiorCell;
            Multiplayer::FormReference worldspace;

            [[nodiscard]] bool IsEmpty() const { return interiorCell.IsEmpty() && worldspace.IsEmpty(); }
            bool operator==(const Space&) const = default;
        };

        // Game thread only.
        std::vector<MechanismState> s_received;
        std::vector<MechanismCapture::Activation> s_activations;
        std::vector<Watch> s_watches;
        std::vector<Target> s_targets;
        std::deque<Handover> s_handovers;
        // Sent within kRaceSeconds.
        std::vector<Handover> s_handed;
        std::vector<Arrival> s_arrivals;
        // The leader's space, and the members seen in it with the leader.
        Space s_space;
        double s_sinceEntered{ 0.0 };
        std::vector<SessionID> s_present;
        double s_sinceCheck{ 0.0 };
        double s_sinceHandover{ 0.0 };
        // Since a target was set or a puzzle piece took a step.
        double s_sinceChange{ kLinkedSeconds };
        // Since a puzzle piece took a step or a member's use was replayed.
        double s_sinceMotion{ kLinkedSeconds };
        // Since the local side used something or a member's use was replayed, which moves linked objects
        // for as long as a watch lasts.
        double s_sinceUse{ kWatchSeconds };

        void ClearArrivals()
        {
            s_space = {};
            s_present.clear();
            s_arrivals.clear();
            s_handovers.clear();
            s_handed.clear();
        }

        void Clear()
        {
            s_watches.clear();
            s_targets.clear();
            s_sinceUse = kWatchSeconds;
            ClearArrivals();
        }

        void EraseTarget(RE::FormID a_object)
        {
            std::erase_if(s_targets, [&](const Target& a_target) { return a_target.object == a_object; });
        }

        State ToState(const MechanismState& a_state)
        {
            return State{ .door = a_state.door, .unlocked = a_state.unlocked, .scripts = a_state.scripts };
        }

        const char* GetDoorName(DoorState a_state)
        {
            switch (a_state)
            {
                case DoorState::kNone:
                    return "none";
                case DoorState::kClosed:
                    return "closed";
                case DoorState::kOpen:
                    return "open";
            }
            return "unknown";
        }

        std::string DescribeScripts(const std::vector<Multiplayer::MechanismScript>& a_scripts)
        {
            std::string text;
            for (const auto& script : a_scripts)
            {
                text += std::format("{}{}={}", text.empty() ? "" : ",", script.name, script.state);
            }
            return text;
        }

        void Send(const RE::TESObjectREFR& a_object, const State& a_state, bool a_activated, SessionID a_recipient)
        {
            auto reference = FormLookup::MakeFormReference(&a_object);
            if (!reference)
            {
                logs::debug("Kept mechanism {:08X} local: no form reference", a_object.GetFormID());
                return;
            }
            logs::debug("Sent mechanism: object={:08X} activated={} door={} unlocked={} scripts={} to={}",
                a_object.GetFormID(), a_activated, GetDoorName(a_state.door), a_state.unlocked,
                DescribeScripts(a_state.scripts), static_cast<unsigned long long>(a_recipient));
            Network::PublishMechanismState(MechanismState{ .recipient = a_recipient,
                .object = std::move(*reference),
                .activated = a_activated,
                .door = a_state.door,
                .unlocked = a_state.unlocked,
                .scripts = a_state.scripts });
        }

        RE::TESObjectREFR* FindObject(RE::FormID a_id)
        {
            return RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
        }

        void AddWatch(Watch a_watch)
        {
            if (s_watches.size() >= kMaximumWatches)
            {
                s_watches.erase(s_watches.begin());
            }
            s_watches.push_back(std::move(a_watch));
        }

        void StartWatch(MechanismCapture::Activation& a_activation)
        {
            const auto found = std::ranges::find(s_watches, a_activation.object, &Watch::object);
            if (found != s_watches.end())
            {
                found->direct = found->direct || a_activation.direct;
                found->Restart();
                return;
            }
            AddWatch(Watch{ .object = a_activation.object,
                .kind = a_activation.kind,
                .direct = a_activation.direct,
                .known = a_activation.before,
                .observed = Observed{ .state = std::move(a_activation.before) } });
        }

        void SendActivations()
        {
            MechanismCapture::Take(s_activations);
            for (auto& activation : s_activations)
            {
                const auto* object = FindObject(activation.object);
                if (!object)
                {
                    continue;
                }
                // The engine ignores the use of a moving door, and scripts that of a moving puzzle piece.
                // One that a used object activates may be at rest for the members, so it is watched.
                if (activation.direct && !activation.before.settled)
                {
                    continue;
                }
                s_sinceUse = 0.0;
                // The local side moves it from here on.
                EraseTarget(activation.object);
                if (activation.replayed)
                {
                    Send(*object, activation.before, true, 0);
                }
                switch (activation.kind)
                {
                    case Kind::kLoadDoor:
                        // Now, since the player leaves the door behind.
                        if (const auto state = Mechanisms::Read(*object, activation.kind); state.unlocked)
                        {
                            Send(*object, state, false, 0);
                        }
                        break;
                    case Kind::kDoor:
                    case Kind::kPositioned:
                    case Kind::kKeyhole:
                        StartWatch(activation);
                        break;
                    case Kind::kTrigger:
                    case Kind::kOther:
                        break;
                }
            }
        }

        // Whether the members get the state the object is in now.
        bool IsNews(const Watch& a_watch)
        {
            const auto& [state, seconds] = a_watch.observed;
            const bool changed = !state.IsSamePosition(a_watch.known);
            switch (a_watch.kind)
            {
                case Kind::kKeyhole:
                    return changed && Mechanisms::IsKeyholeOpen(state);
                case Kind::kDoor:
                    // The members have nothing else that moves a door used by hand, and one that did
                    // not move here, such as a locked one, is not theirs to close.
                    if (a_watch.direct)
                    {
                        return changed;
                    }
                    [[fallthrough]];
                case Kind::kPositioned:
                    // The members replay what moves it, so theirs gets there by itself first.
                    return state.settled && seconds >= kSettleSeconds
                        && (changed || (!a_watch.sent && a_watch.elapsed >= kUnchangedSeconds));
                default:
                    return false;
            }
        }

        void CheckWatches(double a_elapsed)
        {
            std::erase_if(s_watches, [&](Watch& a_watch) {
                a_watch.elapsed += a_elapsed;
                a_watch.sinceSent += a_elapsed;
                const auto* object = FindObject(a_watch.object);
                if (!object || !Mechanisms::IsLoaded(*object))
                {
                    return true;
                }
                const bool wasSettled = a_watch.observed.state.settled;
                a_watch.observed.Update(Mechanisms::Read(*object, a_watch.kind), a_elapsed);
                // The script took the claw. Whether it fits shows seconds later.
                if (a_watch.kind == Kind::kKeyhole && wasSettled && !a_watch.observed.state.settled)
                {
                    Send(*object, a_watch.known, true, 0);
                }
                if (IsNews(a_watch))
                {
                    Send(*object, a_watch.observed.state, a_watch.kind == Kind::kDoor && a_watch.direct, 0);
                    a_watch.known = a_watch.observed.state;
                    a_watch.sent = true;
                    a_watch.sinceSent = 0.0;
                }
                return a_watch.elapsed >= kWatchSeconds;
            });
        }

        // Whether the members are still to get the state the object settles in here, so what they sent
        // is older. A door used by hand may not have moved, and a keyhole not opened: nothing is sent
        // then.
        bool IsPending(const Watch& a_watch)
        {
            switch (a_watch.kind)
            {
                case Kind::kKeyhole:
                    return false;
                case Kind::kDoor:
                    return a_watch.direct ? a_watch.elapsed < kRaceSeconds : !a_watch.sent;
                default:
                    return !a_watch.sent;
            }
        }

        // Whether the state a member sent is older than what happened here, or both moved the object at
        // once: then the lower session keeps its state, and the other takes it.
        bool LosesRace(RE::FormID a_object, Kind a_kind, const MechanismState& a_state)
        {
            const bool byHand = a_state.activated;
            const auto watch = std::ranges::find(s_watches, a_object, &Watch::object);
            if (watch == s_watches.end())
            {
                const auto handed = std::ranges::find_if(s_handed, [&](const Handover& a_handover) {
                    return a_handover.object == a_object
                        && (a_handover.member == 0 || a_handover.member == a_state.session);
                });
                if (handed == s_handed.end() || byHand || ChatRoster::GetLocalSession() > a_state.session)
                {
                    return false;
                }
                AddWatch(Watch{ .object = a_object, .kind = a_kind, .known = ToState(a_state) });
                return true;
            }
            const bool outdated = !byHand && IsPending(*watch);
            const bool wins = watch->sent && watch->sinceSent < (byHand ? kDoorRaceSeconds : kRaceSeconds)
                && ChatRoster::GetLocalSession() < a_state.session;
            if (outdated || wins)
            {
                // The member may have taken the state sent before or kept its own, so it gets this one
                // again once it has settled.
                watch->known = ToState(a_state);
                watch->sent = false;
                return true;
            }
            s_watches.erase(watch);
            return false;
        }

        void SetTarget(RE::FormID a_object, Kind a_kind, MechanismState a_desired)
        {
            const auto previous = std::ranges::find(s_targets, a_object, &Target::object);
            const auto sinceMove = previous != s_targets.end() ? previous->sinceMove : kSettleSeconds;
            EraseTarget(a_object);
            if (s_targets.size() >= kMaximumTargets)
            {
                logs::debug("Dropped the oldest mechanism target {:08X}", s_targets.front().object);
                s_targets.erase(s_targets.begin());
            }
            s_targets.push_back(
                Target{ .object = a_object, .kind = a_kind, .desired = std::move(a_desired), .sinceMove = sinceMove });
            s_sinceChange = 0.0;
        }

        void Replay(RE::TESObjectREFR& a_object, Kind a_kind, const MechanismState& a_state)
        {
            const auto id = a_object.GetFormID();
            if (a_kind == Kind::kKeyhole)
            {
                if (Mechanisms::IsLoaded(a_object) && !Mechanisms::IsKeyholeOpen(Mechanisms::Read(a_object, a_kind)))
                {
                    logs::debug(
                        "Turned the claw in {:08X} for {}", id, static_cast<unsigned long long>(a_state.session));
                    Mechanisms::TurnClaw(a_object);
                }
                return;
            }
            // The member moved it on from the state a target still aims at.
            EraseTarget(id);
            if (!Mechanisms::IsLoaded(a_object))
            {
                logs::debug("Skipped the activation of mechanism {:08X}: not loaded", id);
                return;
            }
            if (a_kind == Kind::kPositioned)
            {
                const auto local = Mechanisms::Read(a_object, a_kind);
                if (!local.settled || !Mechanisms::HaveSameStates(a_state.scripts, local.scripts))
                {
                    // The state it settles in follows.
                    logs::debug("Skipped the activation of mechanism {:08X}: from {}, here {} settled={}", id,
                        DescribeScripts(a_state.scripts), DescribeScripts(local.scripts), local.settled);
                    return;
                }
            }
            else if (a_kind != Kind::kTrigger)
            {
                logs::debug("Skipped the activation of mechanism {:08X}: {} here", id, Mechanisms::GetKindName(a_kind));
                return;
            }
            logs::debug("Activated mechanism {:08X} for {}", id, static_cast<unsigned long long>(a_state.session));
            Mechanisms::Activate(a_object, true);
            s_sinceUse = 0.0;
            s_sinceMotion = 0.0;
            // It may move any of these.
            for (auto& watch : s_watches)
            {
                watch.Restart();
            }
            std::erase_if(s_targets, [](const Target& a_target) { return a_target.reached; });
        }

        // What a member was just handed is older than this member's change, but may come after it. A
        // use can move any object linked to the one used.
        void HandAgain(RE::FormID a_object, const MechanismState& a_state)
        {
            const bool use = a_state.activated && a_state.door == DoorState::kNone;
            std::erase_if(s_handed, [&](const Handover& a_handover) {
                if ((!use && a_handover.object != a_object) || a_handover.member == a_state.session)
                {
                    return false;
                }
                s_handovers.push_back(Handover{ .member = a_handover.member, .object = a_handover.object });
                // Kept for the race with this member, if it was handed the object too.
                return a_handover.member != 0;
            });
        }

        void Accept(MechanismState& a_state)
        {
            auto* object = FormLookup::ResolveForm<RE::TESObjectREFR>(a_state.object);
            if (!object)
            {
                logs::debug("Dropped mechanism {}|{:06X} from {}: no such reference", a_state.object.plugin,
                    a_state.object.localFormID, static_cast<unsigned long long>(a_state.session));
                return;
            }
            const auto id = object->GetFormID();
            const auto kind = Mechanisms::Classify(*object);
            HandAgain(id, a_state);
            if (a_state.unlocked && (kind == Kind::kDoor || kind == Kind::kLoadDoor) && Mechanisms::Unlock(*object))
            {
                logs::debug("Unlocked door {:08X} for {}", id, static_cast<unsigned long long>(a_state.session));
            }
            const bool door = a_state.door != DoorState::kNone;
            if (a_state.activated && !door)
            {
                Replay(*object, kind, a_state);
                return;
            }
            if (door ? kind != Kind::kDoor
                     : a_state.scripts.empty() || (kind != Kind::kPositioned && kind != Kind::kKeyhole))
            {
                return;
            }
            if (LosesRace(id, kind, a_state))
            {
                logs::debug("Kept mechanism {:08X}, moved here at the same time", id);
                return;
            }
            SetTarget(id, kind, std::move(a_state));
        }

        void AcceptReceived(const Multiplayer::PartyState& a_party)
        {
            for (auto& state : s_received)
            {
                if (a_party.FindMember(state.session))
                {
                    Accept(state);
                }
            }
            s_received.clear();
        }

        bool IsReached(const Target& a_target)
        {
            const auto& state = a_target.observed.state;
            switch (a_target.kind)
            {
                case Kind::kDoor:
                    return state.door == a_target.desired.door;
                case Kind::kKeyhole:
                    return Mechanisms::IsKeyholeOpen(state);
                default:
                    return Mechanisms::HaveSameStates(a_target.desired.scripts, state.scripts);
            }
        }

        // How long the object must have stood in the wrong state before it takes a step.
        double GetPatience(const Target& a_target)
        {
            // Nothing else opens a door the member opened by hand, or a keyhole.
            const bool alone
                = a_target.kind == Kind::kKeyhole || (a_target.kind == Kind::kDoor && a_target.desired.activated);
            if (alone && a_target.moves == 0)
            {
                return 0.0;
            }
            // The last step is done, or no use is left that would bring the object there by itself.
            // Standing still for a check then tells it from one whose scripts are just putting it in place.
            const bool stepped = a_target.moves > 0 && !a_target.observed.state.IsSamePosition(a_target.before);
            const bool undisturbed = s_sinceUse >= kWatchSeconds && a_target.sinceMove >= kSettleSeconds;
            return stepped || undisturbed ? kCheckSeconds : kSettleSeconds;
        }

        // One step: a door's other state, a ring's next position.
        void Move(Target& a_target, RE::TESObjectREFR& a_object)
        {
            logs::debug("Moved mechanism {:08X} for {}: kind={} door={} scripts={} from={} step={}", a_target.object,
                static_cast<unsigned long long>(a_target.desired.session), Mechanisms::GetKindName(a_target.kind),
                GetDoorName(a_target.desired.door), DescribeScripts(a_target.desired.scripts),
                DescribeScripts(a_target.observed.state.scripts), a_target.moves);
            switch (a_target.kind)
            {
                case Kind::kDoor:
                    Mechanisms::Activate(a_object, a_target.desired.activated && a_target.moves == 0);
                    break;
                case Kind::kKeyhole:
                    Mechanisms::OpenKeyhole(a_object);
                    break;
                default:
                    Mechanisms::AdvanceScripts(a_object);
                    break;
            }
            ++a_target.moves;
            a_target.before = a_target.observed.state;
            a_target.elapsed = 0.0;
            a_target.sinceMove = 0.0;
            s_sinceChange = 0.0;
            if (a_target.kind == Kind::kPositioned)
            {
                s_sinceMotion = 0.0;
            }
            a_target.observed.seconds = 0.0;
        }

        // A replayed use may still move something, or a puzzle piece here is on its way to a member's
        // state and may move a gate as it goes.
        bool IsPuzzleMoving()
        {
            return s_sinceMotion < kLinkedSeconds
                || std::ranges::any_of(
                    s_targets,
                    [](const Target& a_target) {
                        return a_target.kind == Kind::kPositioned && a_target.loaded && !a_target.reached;
                    });
        }

        void CheckTargets(double a_elapsed)
        {
            s_sinceChange += a_elapsed;
            s_sinceMotion += a_elapsed;
            s_sinceUse += a_elapsed;
            const bool hold = s_sinceChange < kLinkedSeconds || IsPuzzleMoving();
            std::erase_if(s_targets, [&](Target& a_target) {
                a_target.elapsed += a_elapsed;
                a_target.sinceMove += a_elapsed;
                auto* object = FindObject(a_target.object);
                if (!object)
                {
                    return true;
                }
                a_target.loaded = Mechanisms::IsLoaded(*object);
                if (a_target.loaded)
                {
                    a_target.observed.Update(Mechanisms::Read(*object, a_target.kind), a_elapsed);
                    const auto& [state, seconds] = a_target.observed;
                    const bool right = state.settled && IsReached(a_target);
                    const bool byHand = a_target.kind == Kind::kDoor && a_target.desired.activated;
                    // Scripts start a moment after the step, until when the object still looks as before.
                    a_target.reached = right && (a_target.kind == Kind::kDoor || a_target.sinceMove >= kSettleSeconds);
                    if (a_target.reached && (byHand || !hold))
                    {
                        return true;
                    }
                    if (state.settled && !right && seconds >= GetPatience(a_target) && a_target.moves < kMaximumMoves)
                    {
                        Move(a_target, *object);
                    }
                }
                if (a_target.elapsed < kTargetSeconds)
                {
                    return false;
                }
                if (!a_target.reached)
                {
                    logs::debug("Gave up on mechanism {:08X} after {} steps", a_target.object, a_target.moves);
                }
                return true;
            });
        }

        // A door opened by hand moves for the members at once, not at the next check.
        bool IsDoorMoving()
        {
            return std::ranges::any_of(s_watches, [](const Watch& a_watch) {
                return a_watch.kind == Kind::kDoor && a_watch.direct && !a_watch.sent
                    && a_watch.elapsed < kCheckSeconds;
            }) || std::ranges::any_of(s_targets, [](const Target& a_target) {
                return a_target.kind == Kind::kDoor && a_target.desired.activated && a_target.moves == 0;
            });
        }

        Space GetSpace(const Multiplayer::PartyMember& a_member)
        {
            return Space{ .interiorCell = a_member.interiorCell, .worldspace = a_member.worldspace };
        }

        void QueueHandovers(SessionID a_member)
        {
            auto* world = RE::TES::GetSingleton();
            if (!world)
            {
                return;
            }
            const auto before = s_handovers.size();
            // The cell is locked during the call, so the scripts are looked at later.
            world->ForEachReference([&](RE::TESObjectREFR* a_object) {
                const auto* base = a_object ? a_object->GetBaseObject() : nullptr;
                if (base && (base->Is(RE::FormType::Door) || base->Is(RE::FormType::Activator))
                    && !a_object->extraList.HasType(RE::ExtraDataType::kPrimitive))
                {
                    s_handovers.push_back(Handover{ .member = a_member, .object = a_object->GetFormID() });
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            logs::debug("Handing the doors and mechanisms among {} objects to {}", s_handovers.size() - before,
                a_member == 0 ? std::string{ "all members" } : std::format("member {}", a_member));
        }

        enum class HandoverResult : std::uint8_t
        {
            kSent,
            // Nothing a member needs to know.
            kNothing,
            // Not loaded, or still moving.
            kNotReady
        };

        HandoverResult HandOver(const RE::TESObjectREFR& a_object, SessionID a_member)
        {
            const auto id = a_object.GetFormID();
            const bool moving = std::ranges::any_of(
                s_targets, [&](const Target& a_target) { return a_target.object == id && !a_target.reached; });
            if (moving || !Mechanisms::IsLoaded(a_object))
            {
                return HandoverResult::kNotReady;
            }
            const auto kind = Mechanisms::Classify(a_object);
            const auto state = Mechanisms::Read(a_object, kind);
            if (kind == Kind::kPositioned && !state.settled)
            {
                return HandoverResult::kNotReady;
            }
            const bool worth = kind == Kind::kDoor || kind == Kind::kPositioned
                || (kind == Kind::kLoadDoor && state.unlocked)
                || (kind == Kind::kKeyhole && Mechanisms::IsKeyholeOpen(state));
            if (!worth)
            {
                return HandoverResult::kNothing;
            }
            Send(a_object, state, false, a_member);
            if (const auto watch = std::ranges::find(s_watches, id, &Watch::object); watch != s_watches.end())
            {
                watch->sinceSent = 0.0;
            }
            return HandoverResult::kSent;
        }

        void SendHandovers(double a_elapsed)
        {
            for (auto& handed : s_handed)
            {
                handed.elapsed += a_elapsed;
            }
            std::erase_if(s_handed, [](const Handover& a_handover) { return a_handover.elapsed >= kRaceSeconds; });
            // What is handed over now would be another state in a moment.
            if (IsPuzzleMoving())
            {
                return;
            }
            for (auto& handover : s_handovers)
            {
                handover.elapsed += a_elapsed;
            }
            std::size_t sent = 0;
            for (auto looks = (std::min)(kHandoverLooksPerCheck, s_handovers.size());
                looks > 0 && sent < kHandoversPerCheck; --looks)
            {
                const auto handover = s_handovers.front();
                s_handovers.pop_front();
                const auto* object = FindObject(handover.object);
                const auto result = object ? HandOver(*object, handover.member) : HandoverResult::kNothing;
                if (result == HandoverResult::kSent)
                {
                    s_handed.push_back(Handover{ .member = handover.member, .object = handover.object });
                    ++sent;
                }
                else if (result == HandoverResult::kNotReady && handover.elapsed < kArrivalSeconds)
                {
                    s_handovers.push_back(handover);
                }
            }
        }

        // The leader's part: a member it meets takes its state, whichever of them came to the other.
        void UpdateArrivals(const Peers& a_peers, const Multiplayer::PartyState& a_party, double a_elapsed)
        {
            const auto local = ChatRoster::GetLocalSession();
            const auto* self = a_party.leader == local ? a_party.FindMember(local) : nullptr;
            const auto space = self ? GetSpace(*self) : Space{};
            if (space.IsEmpty())
            {
                ClearArrivals();
                return;
            }
            if (!(space == s_space))
            {
                ClearArrivals();
                s_space = space;
                s_sinceEntered = 0.0;
            }
            s_sinceEntered += a_elapsed;
            std::size_t others = 0;
            for (const auto& member : a_party.members)
            {
                const auto session = member.player.session;
                const bool connected = session != local && member.player.playerID != 0;
                others += connected ? 1 : 0;
                const bool here = connected && GetSpace(member) == space;
                const bool present = std::ranges::contains(s_present, session);
                if (here && !present)
                {
                    s_present.push_back(session);
                    s_arrivals.push_back(Arrival{ .member = session });
                }
                else if (!here && present)
                {
                    std::erase(s_present, session);
                    std::erase_if(s_arrivals, [&](const Arrival& a_arrival) { return a_arrival.member == session; });
                    std::erase_if(
                        s_handovers, [&](const Handover& a_handover) { return a_handover.member == session; });
                }
            }
            // The scripts of a cell the leader just entered first put its objects in place.
            if (s_sinceEntered < kSettleSeconds)
            {
                return;
            }
            std::vector<SessionID> ready;
            std::erase_if(s_arrivals, [&](Arrival& a_arrival) {
                a_arrival.waited += a_elapsed;
                const auto* member = a_party.FindMember(a_arrival.member);
                // A worldspace is one space, but a member at its other end has none of these objects.
                if (!space.interiorCell.IsEmpty() || (member && a_peers.contains(member->player.playerID)))
                {
                    ready.push_back(a_arrival.member);
                    return true;
                }
                return a_arrival.waited >= kArrivalSeconds;
            });
            if (ready.size() > 1 && ready.size() == others)
            {
                QueueHandovers(0);
                return;
            }
            std::ranges::for_each(ready, QueueHandovers);
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        std::ranges::move(a_changes.mechanismStates, std::back_inserter(s_received));
        if (s_received.size() > kMaximumReceived)
        {
            s_received.erase(s_received.begin(), s_received.end() - kMaximumReceived);
        }
    }

    void Sync(const Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Mechanisms");
        if (!GameThread::Require("MechanismSync::Sync"))
        {
            return;
        }
        const auto& party = PartySync::GetParty();
        const bool shared = a_player && party.id != 0 && party.sharedMechanisms;
        MechanismCapture::SetWatching(shared && a_inWorld);
        if (!shared)
        {
            s_received.clear();
            Clear();
            return;
        }
        if (!a_inWorld)
        {
            // What the members send meanwhile waits for the world to come.
            Clear();
            return;
        }
        SendActivations();
        AcceptReceived(party);

        const double seconds = FrameTime::Clamp(a_delta);
        s_sinceCheck += seconds;
        if (s_sinceCheck >= kCheckSeconds || IsDoorMoving())
        {
            const auto elapsed = std::exchange(s_sinceCheck, 0.0);
            CheckWatches(elapsed);
            CheckTargets(elapsed);
        }
        s_sinceHandover += seconds;
        if (s_sinceHandover >= kCheckSeconds)
        {
            const auto elapsed = std::exchange(s_sinceHandover, 0.0);
            UpdateArrivals(a_peers, party, elapsed);
            SendHandovers(elapsed);
        }
    }
}
