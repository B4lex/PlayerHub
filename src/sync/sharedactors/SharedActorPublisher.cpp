#include "sync/sharedactors/SharedActorPublisher.h"
#include "actor/ActorFlight.h"
#include "actor/ActorFurniture.h"
#include "actor/ActorHealth.h"
#include "actor/DragonCorpse.h"
#include "actor/EnemyRules.h"
#include "actor/HeadTracking.h"
#include "forms/FormLookup.h"
#include "protocol/Quantization.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/Profiling.h"
#include "sync/combat/CombatSync.h"
#include "sync/effects/EffectSync.h"
#include "sync/equipment/EquipmentSync.h"
#include "sync/party/PartyActors.h"
#include "sync/voice/VoiceSync.h"
#include "text/ASCIICase.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <mutex>
#include <utility>
#include <variant>

namespace SharedActorPublisher
{
    namespace
    {
        using Multiplayer::SharedActorID;
        namespace SharedActorFlags = Multiplayer::SharedActorFlags;

        constexpr float kScanIntervalSeconds = 0.5F;
        // The checkpoint's rate; the server takes 25 batches a second.
        constexpr float kStatesIntervalSeconds = 0.05F;
        // An actor that neither fights, moves, nor changes goes at this interval.
        constexpr float kIdleIntervalSeconds = 0.2F;
        // As the player's own effects are polled.
        constexpr float kEffectsIntervalSeconds = 0.1F;
        // Effect changes keep well under the server's 20 SharedActorInfo and SharedActorRemove messages a
        // second, which drops the rest, so equipment changes and new actors still fit.
        constexpr float kEffectsSendsPerSecond = 8.0F;
        constexpr float kEffectsSendBurst = 16.0F;
        constexpr float kMovedUnits = 1.0F;
        // While the game is paused, the flag is repeated this often.
        constexpr auto kPausedInterval = std::chrono::milliseconds{ 500 };
        constexpr std::size_t kMaximumQueuedEquipEvents = 64;
        static_assert(ActorHealth::kFullPerMille == Multiplayer::kMaximumSharedActorHealth);

        // By roster kind. Any thread.
        struct EquipQueue
        {
            std::atomic_bool watching{ false };
            std::mutex lock;
            std::vector<RE::FormID> changed;
        };

        std::array<EquipQueue, std::to_underlying(Multiplayer::kLastRosterKind) + 1> s_equipQueues;

        class EquipEventSink final : public RE::BSTEventSink<RE::TESEquipEvent>
        {
        public:
            static EquipEventSink* GetSingleton()
            {
                static EquipEventSink singleton;
                return std::addressof(singleton);
            }

            // May fire off the main-loop thread and before the change is complete; the next scan
            // captures the items.
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
            {
                if (!a_event || !a_event->actor)
                {
                    return RE::BSEventNotifyControl::kContinue;
                }
                const auto id = a_event->actor->GetFormID();
                for (auto& queue : s_equipQueues)
                {
                    if (!queue.watching.load(std::memory_order_acquire))
                    {
                        continue;
                    }
                    const std::scoped_lock lock{ queue.lock };
                    if (queue.changed.size() < kMaximumQueuedEquipEvents && !std::ranges::contains(queue.changed, id))
                    {
                        queue.changed.push_back(id);
                    }
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        std::uint32_t GetSampleTime()
        {
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch());
            return static_cast<std::uint32_t>(now.count() % Network::kSampleTimeModulus);
        }

        // In the player's interior cell, or anywhere in its worldspace's loaded exterior.
        bool IsInPlayerSpace(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            const auto* cell = a_player.GetParentCell();
            if (!cell)
            {
                return false;
            }
            if (cell->IsInteriorCell())
            {
                return a_actor.GetParentCell() == cell;
            }
            const auto* actorCell = a_actor.GetParentCell();
            const auto* worldspace = a_player.GetWorldspace();
            return worldspace && actorCell && !actorCell->IsInteriorCell() && a_actor.GetWorldspace() == worldspace;
        }

        bool IsPresent(RE::Actor& a_actor, RE::PlayerCharacter& a_player)
        {
            return !a_actor.IsDisabled() && !a_actor.IsDeleted() && a_actor.Is3DLoaded()
                && IsInPlayerSpace(a_actor, a_player);
        }

        RE::SIT_SLEEP_STATE GetSitSleepState(const RE::Actor& a_actor)
        {
            const auto* actorState = a_actor.AsActorState();
            return actorState ? actorState->GetSitSleepState() : RE::SIT_SLEEP_STATE::kNormal;
        }

        // Set from the start of the entry, and none once the actor stands up or wakes, so members start
        // their stand-ins' exits with its own. A reference created at run time has no form reference
        // and is none.
        Multiplayer::FormReference ReadFurniture(RE::Actor& a_actor)
        {
            const auto sitSleepState = GetSitSleepState(a_actor);
            if (a_actor.IsDead() || !ActorFurniture::IsInLocalFurniture(a_actor)
                || sitSleepState == RE::SIT_SLEEP_STATE::kWantToStand
                || sitSleepState == RE::SIT_SLEEP_STATE::kWantToWake)
            {
                return {};
            }
            const auto furniture = a_actor.GetOccupiedFurniture().get();
            return FormLookup::MakeFormReference(furniture.get()).value_or(Multiplayer::FormReference{});
        }

        // Members seat the stand-in of an actor in furniture only from the start, so one that is
        // already getting up, or sits in furniture without a form reference, is shared once out of it.
        bool MayShareFurniture(RE::Actor& a_actor)
        {
            return a_actor.IsDead() || !ActorFurniture::IsInLocalFurniture(a_actor)
                || !ReadFurniture(a_actor).IsEmpty();
        }

        // A leveled actor's own base is created at run time; the leveled list's pick is not.
        std::optional<Multiplayer::FormReference> GetBaseReference(RE::Actor& a_actor)
        {
            if (auto base = FormLookup::MakeFormReference(a_actor.GetActorBase()))
            {
                return base;
            }
            return FormLookup::MakeFormReference(a_actor.GetTemplateBase());
        }

        Multiplayer::PlayerEquipment CaptureEquipment(RE::Actor& a_actor, std::uint64_t a_revision)
        {
            std::uint32_t skipped = 0;
            auto equipment = EquipmentSync::CaptureActorEquipment(a_actor, skipped);
            equipment.revision = a_revision;
            if (skipped != 0)
            {
                logs::debug("Shared actor equipment skipped {} items: id={:08X}", skipped, a_actor.GetFormID());
            }
            return equipment;
        }

        std::uint32_t SampleCastFlags(RE::Actor& a_actor)
        {
            const auto* actorState = a_actor.AsActorState();
            if (!actorState || !actorState->IsWeaponDrawn())
            {
                return 0;
            }
            const auto left = CombatSync::ReadHandCast(a_actor, true);
            const auto right = CombatSync::ReadHandCast(a_actor, false);
            std::uint32_t flags = 0;
            if (left.casting)
            {
                flags |= SharedActorFlags::kCastingLeft;
                // A dual cast runs on the left caster (Actor::TryDualCast, ID 38762).
                flags |= (left.released ? SharedActorFlags::kCastReleasedLeft : 0)
                    | (a_actor.IsDualCasting() ? SharedActorFlags::kDualCasting : 0);
            }
            if (right.casting)
            {
                flags |= SharedActorFlags::kCastingRight | (right.released ? SharedActorFlags::kCastReleasedRight : 0);
            }
            return flags;
        }

        // A shout that cannot be referenced is not sent.
        std::uint32_t SampleShout(RE::Actor& a_actor, Multiplayer::FormReference& a_shout)
        {
            const auto voice = VoiceSync::ReadVoice(a_actor);
            const auto* high = voice.shouting ? a_actor.GetHighProcess() : nullptr;
            auto reference = high ? FormLookup::MakeFormReference(high->currentShout) : std::nullopt;
            if (!reference)
            {
                return 0;
            }
            a_shout = std::move(*reference);
            return SharedActorFlags::kShouting | (voice.released ? SharedActorFlags::kShoutReleased : 0)
                | (voice.released && voice.failed ? SharedActorFlags::kShoutFailed : 0)
                | SharedActorFlags::MakeShoutWords(voice.words);
        }

        Multiplayer::PartyActor SampleLookTarget(const RE::Actor& a_actor)
        {
            const auto target = HeadTracking::ReadTarget(a_actor);
            const auto* actor = target ? target->As<RE::Actor>() : nullptr;
            return actor ? PartyActors::Identify(*actor) : Multiplayer::PartyActor{};
        }

        // What the engine feeds the actor's graph. While a clip moves the actor, such as a power attack's,
        // it holds Speed and moves the graph neither into locomotion nor out of it (ID 42767).
        void SampleLocomotion(const Tracked& a_tracked, RE::Actor& a_actor, Multiplayer::SharedActorState& a_state)
        {
            static const RE::BSFixedString speedVariable{ "Speed" };
            static const RE::BSFixedString directionVariable{ "Direction" };
            if (a_actor.IsDead())
            {
                return;
            }
            float speed = 0.0F;
            if (!a_actor.GetGraphVariableFloat(speedVariable, speed) && a_tracked.sent && a_tracked.sinceSent > 0.0F)
            {
                // The ice wraith's and the chaurus hunter's graphs have none.
                speed = std::hypot(a_state.x - a_tracked.sent->x, a_state.y - a_tracked.sent->y) / a_tracked.sinceSent;
            }
            float direction = 0.0F;
            (void)a_actor.GetGraphVariableFloat(directionVariable, direction);
            // The encoder replaces values that are not finite.
            a_state.speed = speed;
            a_state.direction = direction;
        }

        bool IsMovingInGraph(const Multiplayer::SharedActorState& a_state)
        {
            return a_state.speed >= Multiplayer::kMinimumMovingGraphSpeed;
        }

        Multiplayer::SharedActorState SampleState(const Tracked& a_tracked, RE::Actor& a_actor)
        {
            const auto position = a_actor.GetPosition();
            std::uint32_t flags = 0;
            if (a_actor.IsDead())
            {
                flags |= SharedActorFlags::kDead;
            }
            if (a_actor.AsActorState()->IsWeaponDrawn())
            {
                flags |= SharedActorFlags::kWeaponDrawn;
            }
            if (a_actor.IsInCombat())
            {
                flags |= SharedActorFlags::kInCombat;
            }
            if (a_actor.IsSneaking())
            {
                flags |= SharedActorFlags::kSneaking;
            }
            if (!a_actor.IsDead() && ActorFurniture::IsInLocalFurniture(a_actor))
            {
                flags |= SharedActorFlags::kInFurniture;
            }
            if (a_actor.IsGhost())
            {
                flags |= SharedActorFlags::kGhost;
            }
            flags |= SampleCastFlags(a_actor);
            Multiplayer::FormReference shout;
            flags |= SampleShout(a_actor, shout);
            float pitch = 0.0F;
            Multiplayer::PartyActor lookTarget;
            if (a_tracked.info.flies)
            {
                if (!a_actor.IsDead())
                {
                    const auto flyState = ActorFlight::ReadFlyState(a_actor);
                    flags |= SharedActorFlags::MakeFlight(flyState, ActorFlight::ReadWingState(a_actor, flyState));
                    lookTarget = SampleLookTarget(a_actor);
                }
                pitch = a_actor.GetAngleX();
            }
            Multiplayer::SharedActorState state{ .id = a_tracked.info.id,
                .x = position.x,
                .y = position.y,
                .z = position.z,
                .heading = a_actor.GetAngleZ(),
                .health = ActorHealth::ReadPerMille(a_actor),
                .flags = flags,
                .shout = std::move(shout),
                .pitch = pitch,
                .lookTarget = lookTarget };
            SampleLocomotion(a_tracked, a_actor, state);
            return state;
        }

        // Fighting and moving actors go in every batch; the rest at the idle interval, unless their
        // health, flags, shout, or look target changed, or their graph stopped or started moving.
        bool IsDue(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state)
        {
            const auto& sent = a_tracked.sent;
            if (!sent || a_tracked.sinceSent >= kIdleIntervalSeconds || sent->health != a_state.health
                || sent->flags != a_state.flags || sent->shout != a_state.shout
                || sent->lookTarget != a_state.lookTarget || IsMovingInGraph(*sent) != IsMovingInGraph(a_state))
            {
                return true;
            }
            if ((a_state.flags & SharedActorFlags::kDead) != 0)
            {
                return false;
            }
            const bool moved = std::abs(a_state.x - sent->x) >= kMovedUnits
                || std::abs(a_state.y - sent->y) >= kMovedUnits || std::abs(a_state.z - sent->z) >= kMovedUnits
                || Network::QuantizeHeading(a_state.heading) != Network::QuantizeHeading(sent->heading)
                || Network::Detail::QuantizePitch(a_state.pitch) != Network::Detail::QuantizePitch(sent->pitch);
            return moved || (a_state.flags & SharedActorFlags::kInCombat) != 0;
        }

        void LogCastChange(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state, RE::Actor& a_actor)
        {
            constexpr auto kCastFlags = SharedActorFlags::kCastingLeft | SharedActorFlags::kCastingRight
                | SharedActorFlags::kCastReleasedLeft | SharedActorFlags::kCastReleasedRight
                | SharedActorFlags::kDualCasting;
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & kCastFlags : 0;
            if ((a_state.flags & kCastFlags) == previous)
            {
                return;
            }
            const auto formID = [&a_actor](bool a_leftHand) {
                const auto* object = a_actor.GetEquippedObject(a_leftHand);
                return object ? object->GetFormID() : 0;
            };
            logs::debug("Shared actor cast changed: id={:08X} flags={:#x} previous={:#x} right={:08X} left={:08X}",
                a_tracked.info.id, a_state.flags & kCastFlags, previous, formID(false), formID(true));
        }

        void LogShoutChange(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state)
        {
            constexpr auto kShoutFlags = SharedActorFlags::kShouting | SharedActorFlags::kShoutReleased
                | SharedActorFlags::kShoutTwoWords | SharedActorFlags::kShoutThreeWords
                | SharedActorFlags::kShoutFailed;
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & kShoutFlags : 0;
            if ((a_state.flags & kShoutFlags) == previous)
            {
                return;
            }
            logs::debug("Shared actor shout changed: id={:08X} flags={:#x} previous={:#x} shout={}|{:06X}",
                a_tracked.info.id, a_state.flags & kShoutFlags, previous, a_state.shout.plugin,
                a_state.shout.localFormID);
        }

        void LogFlightChange(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state)
        {
            const auto previous = SharedActorFlags::GetFlyState(a_tracked.sent ? a_tracked.sent->flags : 0);
            const auto current = SharedActorFlags::GetFlyState(a_state.flags);
            if (current != previous)
            {
                logs::debug("Shared actor flight changed: id={:08X} flyState={} previous={} z={:.0f} furniture={}",
                    a_tracked.info.id, Multiplayer::GetFlyStateName(current), Multiplayer::GetFlyStateName(previous),
                    a_state.z, !a_tracked.info.furniture.IsEmpty());
            }
        }

        void LogLookChange(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state)
        {
            const auto previous = a_tracked.sent ? a_tracked.sent->lookTarget : Multiplayer::PartyActor{};
            if (a_state.lookTarget != previous)
            {
                logs::debug("Shared actor look target changed: id={:08X} session={} companion={:08X}",
                    a_tracked.info.id, a_state.lookTarget.session, a_state.lookTarget.companion);
            }
        }

        void LogGhostChange(const Tracked& a_tracked, const Multiplayer::SharedActorState& a_state)
        {
            const auto previous = a_tracked.sent ? a_tracked.sent->flags & SharedActorFlags::kGhost : 0;
            if ((a_state.flags & SharedActorFlags::kGhost) != previous)
            {
                logs::debug("Shared actor ghost changed: id={:08X} ghost={}", a_tracked.info.id, previous == 0);
            }
        }
    }

    Roster::Roster(Multiplayer::RosterKind a_kind, std::size_t a_maximum)
        : _kind(a_kind)
        , _maximum(a_maximum)
        , _scanElapsed(kScanIntervalSeconds)
        , _effectsSends(kEffectsSendBurst)
    {
    }

    void Roster::UpdateWatched()
    {
        std::vector<SharedActorGraphCapture::Watched> watched;
        watched.reserve(_tracked.size());
        for (const auto& tracked : _tracked)
        {
            if (const auto actor = tracked.handle.get())
            {
                watched.push_back({ .holder = SharedActorGraphCapture::GetHolder(*actor), .id = tracked.info.id });
            }
        }
        SharedActorGraphCapture::SetWatched(_kind, std::move(watched));
        OnRosterChanged();
    }

    // The server forgets the roster with the epoch, so removals go only while it lasts.
    void Roster::Reset(std::string_view a_reason, bool a_publishRemovals)
    {
        if (_sharing)
        {
            logs::debug(
                "Stopped sharing {}: epoch={} tracked={} reason={}", GetName(), _epoch, _tracked.size(), a_reason);
        }
        if (a_publishRemovals && _epoch != 0)
        {
            for (const auto& tracked : _tracked)
            {
                Network::PublishSharedActorRemove({ .epoch = _epoch, .id = tracked.info.id });
            }
        }
        _tracked.clear();
        _trackedIDs.clear();
        _rejected.clear();
        _events.clear();
        UpdateWatched();
        _scanElapsed = kScanIntervalSeconds;
        _statesElapsed = 0.0F;
        _effectsElapsed = 0.0F;
        _effectsSends = kEffectsSendBurst;
        _effectsNext = 0;
        _sharing = false;
        _paused = false;
        _overLimit = 0;
        auto& queue = s_equipQueues[std::to_underlying(_kind)];
        queue.watching.store(false, std::memory_order_release);
        {
            const std::scoped_lock lock{ queue.lock };
            queue.changed.clear();
        }
        OnReset();
    }

    void Roster::UpdateFurniture(Tracked& a_tracked, RE::Actor& a_actor)
    {
        auto furniture = ReadFurniture(a_actor);
        auto& leaving = a_tracked.leavingFurniture;
        if (!leaving.IsEmpty())
        {
            if (!ActorFurniture::IsInLocalFurniture(a_actor))
            {
                leaving = {};
            }
            // Arvel, cut out of his web, left WantToStand again within 50 ms while the web still
            // held him for the rest of his exit. Shared again, the furniture would make members drop
            // the exit event.
            else if (furniture == leaving)
            {
                if (!std::exchange(a_tracked.leavingHeldLogged, true))
                {
                    logs::debug(
                        "Shared actor furniture stays cleared during its exit: id={:08X} "
                        "sitSleepState={}",
                        a_tracked.info.id, std::to_underlying(GetSitSleepState(a_actor)));
                }
                return;
            }
        }
        if (furniture == a_tracked.info.furniture)
        {
            return;
        }
        if (furniture.IsEmpty())
        {
            leaving = std::move(a_tracked.info.furniture);
            a_tracked.leavingHeldLogged = false;
        }
        a_tracked.info.furniture = std::move(furniture);
        Network::PublishSharedActorInfo(a_tracked.info);
        logs::debug("Shared actor furniture changed: id={:08X} furniture={}|{:06X} sitSleepState={}", a_tracked.info.id,
            a_tracked.info.furniture.plugin, a_tracked.info.furniture.localFormID,
            std::to_underlying(GetSitSleepState(a_actor)));
    }

    std::optional<Multiplayer::SharedActorInfo> Roster::MakeInfo(RE::Actor& a_actor)
    {
        const auto id = a_actor.GetFormID();
        auto* race = a_actor.GetRace();
        const auto base = GetBaseReference(a_actor);
        const auto raceReference = FormLookup::MakeFormReference(race);
        if (!base || !raceReference)
        {
            _rejected.insert(id);
            logs::debug("Actor not shared, no referenceable base or race: kind={} id={:08X} race={:08X}", GetName(), id,
                race ? race->GetFormID() : 0);
            return std::nullopt;
        }

        const auto* npc = a_actor.GetActorBase();
        Multiplayer::SharedActorInfo info{ .epoch = _epoch,
            .id = id,
            .reference = FormLookup::MakeFormReference(&a_actor).value_or(Multiplayer::FormReference{}),
            .base = *base,
            .race = *raceReference,
            .female = npc && npc->IsFemale(),
            .level = a_actor.GetLevel(),
            .scale = std::clamp(static_cast<float>(a_actor.GetReferenceRuntimeData().refScale) / 100.0F,
                Multiplayer::kMinimumSharedActorScale, Multiplayer::kMaximumSharedActorScale),
            .equipment = CaptureEquipment(a_actor, 1),
            .furniture = ReadFurniture(a_actor),
            .flies = ActorFlight::IsFlyingRace(a_actor) };
        info.dragonScript = info.flies && DragonCorpse::HasDeathScript(a_actor);
        info.summoned = a_actor.IsSummoned();
        if (!Multiplayer::IsValidSharedActorInfo(info))
        {
            _rejected.insert(id);
            logs::debug("Actor not shared, invalid info: kind={} id={:08X} base={}|{:06X}", GetName(), id, base->plugin,
                base->localFormID);
            return std::nullopt;
        }
        return info;
    }

    // Skyrim binds a new reference's scripts after it is created, so a dragon shared at once may
    // not have its script yet.
    void Roster::UpdateDragonScript(Tracked& a_tracked, const RE::Actor& a_actor)
    {
        if (!a_tracked.info.flies || a_tracked.info.dragonScript || !DragonCorpse::HasDeathScript(a_actor))
        {
            return;
        }
        a_tracked.info.dragonScript = true;
        Network::PublishSharedActorInfo(a_tracked.info);
        logs::debug("Shared dragon has its script: id={:08X}", a_tracked.info.id);
    }

    void Roster::ApplyEquipmentChanges()
    {
        std::vector<RE::FormID> changed;
        {
            auto& queue = s_equipQueues[std::to_underlying(_kind)];
            const std::scoped_lock lock{ queue.lock };
            if (queue.changed.empty())
            {
                return;
            }
            changed.swap(queue.changed);
        }
        for (const auto id : changed)
        {
            const auto tracked
                = std::ranges::find(_tracked, id, [](const Tracked& a_tracked) { return a_tracked.info.id; });
            if (tracked != _tracked.end())
            {
                tracked->equipmentChanged = true;
            }
        }
    }

    void Roster::RecaptureEquipment(Tracked& a_tracked, RE::Actor& a_actor)
    {
        a_tracked.equipmentChanged = false;
        auto& sent = a_tracked.info.equipment;
        auto equipment = CaptureEquipment(a_actor, sent.revision + 1);
        if (equipment.HasSameItems(sent))
        {
            return;
        }
        sent = std::move(equipment);
        Network::PublishSharedActorInfo(a_tracked.info);
        logs::debug("Shared actor equipment changed: id={:08X} revision={}", a_tracked.info.id, sent.revision);
    }

    // A change goes as a new SharedActorInfo, which a member entering the scope also receives. One
    // past the budget stays unsent, and the next poll starts at it.
    void Roster::UpdateEffects(float a_elapsed)
    {
        PROFILE_FUNCTION();
        _effectsSends = (std::min)(_effectsSends + a_elapsed * kEffectsSendsPerSecond, kEffectsSendBurst);
        const auto count = _tracked.size();
        const auto start = _effectsNext;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto index = (start + i) % count;
            if (_effectsSends < 1.0F)
            {
                _effectsNext = index;
                return;
            }
            auto& tracked = _tracked[index];
            const auto actor = tracked.handle.get();
            if (!actor)
            {
                continue;
            }
            std::uint32_t skipped = 0;
            auto effects = EffectSync::CaptureEffects(*actor, skipped);
            if (effects == tracked.info.effects)
            {
                continue;
            }
            _effectsSends -= 1.0F;
            tracked.info.effects = std::move(effects);
            Network::PublishSharedActorInfo(tracked.info);
            logs::debug("Shared actor effects changed: id={:08X} effects={} skipped={}", tracked.info.id,
                tracked.info.effects.size(), skipped);
        }
    }

    bool Roster::IsNew(RE::Actor& a_actor, RE::PlayerCharacter& a_player) const
    {
        const auto id = a_actor.GetFormID();
        return !_trackedIDs.contains(id) && !_rejected.contains(id) && IsPresent(a_actor, a_player);
    }

    void Roster::Consider(RE::Actor& a_actor, const char* a_reason)
    {
        if (MayShareFurniture(a_actor))
        {
            _candidates.push_back({ .handle = a_actor.GetHandle(),
                .distanceSquared = a_actor.GetPosition().GetSquaredDistance(_scanOrigin),
                .reason = a_reason });
        }
    }

    // Keeps every tracked actor its kind keeps while it stays loaded in the player's space, dead or back
    // in furniture too, and adds the nearest new ones up to the limit.
    void Roster::Scan(RE::PlayerCharacter& a_player)
    {
        PROFILE_FUNCTION();
        std::size_t removed = 0;
        std::erase_if(_tracked, [&](Tracked& a_tracked) {
            const auto actor = a_tracked.handle.get();
            const bool present = actor && IsPresent(*actor, a_player);
            if (present && Keeps(*actor))
            {
                if (a_tracked.equipmentChanged)
                {
                    RecaptureEquipment(a_tracked, *actor);
                }
                UpdateDragonScript(a_tracked, *actor);
                return false;
            }
            Network::PublishSharedActorRemove({ .epoch = _epoch, .id = a_tracked.info.id });
            _trackedIDs.erase(a_tracked.info.id);
            logs::debug("Stopped sharing actor: kind={} id={:08X} loaded={} present={}", GetName(), a_tracked.info.id,
                static_cast<bool>(actor), present);
            ++removed;
            return true;
        });

        _candidates.clear();
        _scanOrigin = a_player.GetPosition();
        Collect(a_player);
        std::ranges::sort(_candidates, {}, &Candidate::distanceSquared);

        std::size_t added = 0;
        std::size_t overLimit = 0;
        for (const auto& candidate : _candidates)
        {
            const auto actor = candidate.handle.get();
            if (!actor)
            {
                continue;
            }
            if (_tracked.size() >= _maximum)
            {
                ++overLimit;
                continue;
            }
            auto info = MakeInfo(*actor);
            if (!info)
            {
                continue;
            }
            const auto commander = EnemyRules::GetCommander(*actor);
            const auto occupied = actor->GetOccupiedFurniture().get();
            std::uint32_t skippedEffects = 0;
            info->effects = EffectSync::CaptureEffects(*actor, skippedEffects);
            Network::PublishSharedActorInfo(*info);
            logs::debug(
                "Sharing actor: kind={} id={:08X} reason={} reference={}|{:06X} base={}|{:06X} race={}|{:06X} "
                "level={} furniture={}|{:06X} occupied={:08X} sitSleepState={} distance={:.0f} dead={} "
                "commander={:08X} summoned={}",
                GetName(), info->id, candidate.reason, info->reference.plugin, info->reference.localFormID,
                info->base.plugin, info->base.localFormID, info->race.plugin, info->race.localFormID, info->level,
                info->furniture.plugin, info->furniture.localFormID, occupied ? occupied->GetFormID() : 0,
                std::to_underlying(GetSitSleepState(*actor)), std::sqrt(candidate.distanceSquared), actor->IsDead(),
                commander ? commander->GetFormID() : 0, info->summoned);
            _trackedIDs.insert(info->id);
            _tracked.push_back(Tracked{ .handle = candidate.handle, .info = std::move(*info) });
            ++added;
        }

        if (added != 0 || removed != 0 || overLimit != _overLimit)
        {
            UpdateWatched();
            logs::debug(
                "Shared actors changed: kind={} epoch={} tracked={} added={} removed={} overLimit={} rejected={}",
                GetName(), _epoch, _tracked.size(), added, removed, overLimit, _rejected.size());
        }
        _overLimit = overLimit;
    }

    void Roster::BeginStates(bool a_paused)
    {
        _states.epoch = _epoch;
        _states.sampleTime = GetSampleTime();
        _states.paused = a_paused;
        _states.actors.clear();
    }

    // a_all sends every actor, as after a pause.
    void Roster::PublishStates(float a_elapsed, bool a_all)
    {
        PROFILE_FUNCTION();
        BeginStates(false);
        for (auto& tracked : _tracked)
        {
            tracked.sinceSent += a_elapsed;
            const auto actor = tracked.handle.get();
            if (!actor)
            {
                continue;
            }
            // Before the states, so a member has the furniture of the exit the batch's events start.
            UpdateFurniture(tracked, *actor);
            const auto state = SampleState(tracked, *actor);
            if (!a_all && !IsDue(tracked, state))
            {
                continue;
            }
            LogCastChange(tracked, state, *actor);
            LogShoutChange(tracked, state);
            LogGhostChange(tracked, state);
            LogFlightChange(tracked, state);
            LogLookChange(tracked, state);
            tracked.sent = state;
            tracked.sinceSent = 0.0F;
            _states.actors.push_back(state);
        }
        if (!_states.actors.empty())
        {
            Network::PublishSharedActorStates(_states);
        }
    }

    // After PublishStates, whose sample time they carry. Past an actor's limit per message, the
    // rest wait for the next one, in order.
    void Roster::PublishActions()
    {
        if (const auto dropped = SharedActorGraphCapture::Drain(_kind, _events); dropped != 0)
        {
            _droppedEvents += dropped;
            logs::debug("Shared actor graph events dropped, the capture queue was full: kind={} dropped={} total={}",
                GetName(), dropped, _droppedEvents);
        }
        if (_events.empty())
        {
            return;
        }
        _actions.epoch = _epoch;
        _actions.sampleTime = _states.sampleTime;
        _actions.actors.clear();
        std::size_t kept = 0;
        for (auto& captured : _events)
        {
            // An actor removed since its event was captured is no longer in the server's roster.
            const std::string_view name{ captured.event.c_str() ? captured.event.c_str() : "" };
            if (!_trackedIDs.contains(captured.id)
                || (!captured.shot && !Multiplayer::IsValidSharedActorGraphEvent(name)))
            {
                continue;
            }
            auto group = std::ranges::find(_actions.actors, captured.id, &Multiplayer::SharedActorGraphEvents::id);
            if (group == _actions.actors.end())
            {
                _actions.actors.push_back(Multiplayer::SharedActorGraphEvents{ .id = captured.id });
                group = std::prev(_actions.actors.end());
            }
            const bool full = captured.shot ? group->shots.size() >= Multiplayer::kMaximumSharedActorShots
                                            : group->events.size() >= Multiplayer::kMaximumSharedActorGraphEvents;
            if (full)
            {
                _events[kept++] = std::move(captured);
                continue;
            }
            if (const auto& shot = captured.shot)
            {
                group->shots.push_back(*shot);
                logs::debug("Shared actor fired a shot: id={:08X} pitch={:.3f} heading={:.3f} power={:.2f}",
                    captured.id, shot->pitch, shot->heading, shot->power);
                continue;
            }
            group->events.emplace_back(name);
            if (ASCIICase::Equals(name, "roarStart"))
            {
                logs::debug("Shared actor roars: id={:08X}", captured.id);
            }
        }
        _events.resize(kept);
        if (!_actions.actors.empty())
        {
            Network::PublishSharedActorActions(_actions);
        }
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
            logs::critical("Unable to register the shared actor equip event sink");
            return;
        }
        eventSources->AddEventSink<RE::TESEquipEvent>(EquipEventSink::GetSingleton());
        registered = true;
    }

    void Roster::QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes)
    {
        if (!a_changes.connected || a_changes.connectionGeneration != _connectionGeneration)
        {
            _connectionGeneration = a_changes.connectionGeneration;
            if (_epoch != 0)
            {
                Reset("connection", false);
                _epoch = 0;
            }
        }
        for (const auto& event : a_changes.sharedActorEvents)
        {
            const auto* audience = std::get_if<Multiplayer::SharedActorAudience>(&event);
            if (!audience || audience->kind != _kind || audience->epoch == _epoch)
            {
                continue;
            }
            // Each epoch starts from an empty roster on the server.
            Reset("audience changed", false);
            _epoch = audience->epoch;
            logs::debug("Shared actor audience: kind={} epoch={}", GetName(), _epoch);
        }
    }

    void Roster::Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        if (!GameThread::Require("SharedActorPublisher::Roster::Sync"))
        {
            return;
        }
        if (!a_player || _epoch == 0 || !Network::IsConnected())
        {
            if (_sharing)
            {
                Reset(a_player ? "no audience" : "no player", true);
            }
            return;
        }
        // Loading screens and menus that keep the game running hold the stream; the roster stands.
        if (!a_inWorld)
        {
            return;
        }
        if (!_sharing)
        {
            _sharing = true;
            s_equipQueues[std::to_underlying(_kind)].watching.store(true, std::memory_order_release);
            OnStarted();
            logs::debug("Sharing {}: epoch={}", GetName(), _epoch);
        }

        const float delta = FrameTime::Clamp(a_delta);
        // The first batch after a pause carries every actor with the flag cleared.
        const bool resumed = std::exchange(_paused, false);
        if (resumed)
        {
            logs::debug("Shared actors resumed: kind={} epoch={}", GetName(), _epoch);
        }
        ApplyEquipmentChanges();
        _scanElapsed += delta;
        if (_scanElapsed >= kScanIntervalSeconds)
        {
            _scanElapsed = 0.0F;
            Scan(*a_player);
        }
        _effectsElapsed += delta;
        if (_effectsElapsed >= kEffectsIntervalSeconds)
        {
            UpdateEffects(std::exchange(_effectsElapsed, 0.0F));
        }
        _statesElapsed += delta;
        if (resumed || _statesElapsed >= kStatesIntervalSeconds)
        {
            const float elapsed = _statesElapsed;
            // Whole missed intervals are dropped, not sent as a burst.
            _statesElapsed = std::fmod(_statesElapsed, kStatesIntervalSeconds);
            PublishStates(elapsed - _statesElapsed, resumed);
            PublishActions();
        }
    }

    void Roster::SyncPaused()
    {
        if (!_sharing || _epoch == 0 || !Network::IsConnected()
            || !GameThread::Require("SharedActorPublisher::Roster::SyncPaused"))
        {
            return;
        }
        // The main menu and loading screens stop the game too, and the server ends the audience there.
        auto* ui = RE::UI::GetSingleton();
        if (!ui || !ui->GameIsPaused() || ui->IsMenuOpen(RE::MainMenu::MENU_NAME)
            || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME))
        {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (_paused && now - _pausedSentAt < kPausedInterval)
        {
            return;
        }
        if (!_paused)
        {
            logs::debug("Shared actors paused: kind={} epoch={} tracked={}", GetName(), _epoch, _tracked.size());
        }
        _paused = true;
        _pausedSentAt = now;
        // The last sent states, so the latest-wins relay never trades a queued batch for an empty one.
        BeginStates(true);
        for (const auto& tracked : _tracked)
        {
            if (tracked.sent)
            {
                // It stands still in the paused game.
                _states.actors.push_back(*tracked.sent);
                _states.actors.back().speed = 0.0F;
            }
        }
        Network::PublishSharedActorStates(_states);
    }

    bool Roster::IsSharing() const
    {
        return _sharing && !_tracked.empty();
    }

    std::optional<SharedActor> Roster::Find(SharedActorID a_id) const
    {
        if (!_trackedIDs.contains(a_id))
        {
            return std::nullopt;
        }
        const auto tracked
            = std::ranges::find(_tracked, a_id, [](const Tracked& a_tracked) { return a_tracked.info.id; });
        auto actor = tracked != _tracked.end() ? tracked->handle.get() : RE::NiPointer<RE::Actor>{};
        if (!actor)
        {
            return std::nullopt;
        }
        return SharedActor{ .actor = std::move(actor), .level = tracked->info.level };
    }
}
