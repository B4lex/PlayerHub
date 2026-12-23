#pragma once

#include "actor/SharedActorGraphCapture.h"
#include "network/ServerClient.h"
#include "protocol/SharedActorState.h"

#include <RE/Skyrim.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_set>
#include <vector>

// The part of sharing the local player's own actors that is the same for every kind: while the server
// names an audience, the actors a kind picks are described and streamed to the members near.
namespace SharedActorPublisher
{
    struct Tracked
    {
        RE::ActorHandle handle;
        Multiplayer::SharedActorInfo info;
        std::optional<Multiplayer::SharedActorState> sent;
        float sinceSent{ 0.0F };
        bool equipmentChanged{ false };
        // The furniture it is getting out of, empty once it is out.
        Multiplayer::FormReference leavingFurniture;
        bool leavingHeldLogged{ false };
    };

    struct SharedActor
    {
        RE::NiPointer<RE::Actor> actor;
        // Its SharedActorInfo.level, by which the hits on and by it are measured.
        std::uint16_t level{ 1 };
    };

    void RegisterEventSinks();

    // Game thread.
    class Roster
    {
    public:
        Roster(Multiplayer::RosterKind a_kind, std::size_t a_maximum);
        virtual ~Roster() = default;

        Roster(const Roster&) = delete;
        Roster& operator=(const Roster&) = delete;

        void QueueNetworkChanges(const Network::RemotePlayerChanges& a_changes);
        // Every pass the game advances; without a player too.
        void Sync(RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta);
        // Every main-loop pass the game does not advance, which the sync pass skips.
        void SyncPaused();

        [[nodiscard]] bool IsSharing() const;
        [[nodiscard]] std::optional<SharedActor> Find(Multiplayer::SharedActorID a_id) const;

    protected:
        // Whether a tracked actor, loaded in the player's space, stays shared.
        [[nodiscard]] virtual bool Keeps(RE::Actor& a_actor) = 0;
        // On each scan: calls Consider for the actors to share that IsNew.
        virtual void Collect(RE::PlayerCharacter& a_player) = 0;
        // The first pass of an audience with the player in the world, and its end.
        virtual void OnStarted() {}
        virtual void OnReset() {}
        virtual void OnRosterChanged() {}

        // Not tracked or rejected, and loaded in the player's space.
        [[nodiscard]] bool IsNew(RE::Actor& a_actor, RE::PlayerCharacter& a_player) const;
        // Shared, nearest first, while the roster has room; a_reason goes to the log.
        void Consider(RE::Actor& a_actor, const char* a_reason);
        [[nodiscard]] std::span<const Tracked> GetTracked() const { return _tracked; }

    private:
        struct Candidate
        {
            RE::ActorHandle handle;
            float distanceSquared{ 0.0F };
            const char* reason{ "" };
        };

        void Reset(std::string_view a_reason, bool a_publishRemovals);
        void UpdateWatched();
        void UpdateFurniture(Tracked& a_tracked, RE::Actor& a_actor);
        std::optional<Multiplayer::SharedActorInfo> MakeInfo(RE::Actor& a_actor);
        void UpdateDragonScript(Tracked& a_tracked, const RE::Actor& a_actor);
        void ApplyEquipmentChanges();
        void RecaptureEquipment(Tracked& a_tracked, RE::Actor& a_actor);
        void UpdateEffects(float a_elapsed);
        void Scan(RE::PlayerCharacter& a_player);
        void BeginStates(bool a_paused);
        void PublishStates(float a_elapsed, bool a_all);
        void PublishActions();
        [[nodiscard]] const char* GetName() const { return Multiplayer::GetRosterKindName(_kind); }

        const Multiplayer::RosterKind _kind;
        const std::size_t _maximum;
        std::uint64_t _connectionGeneration{ 0 };
        Multiplayer::RosterEpoch _epoch{ 0 };
        std::vector<Tracked> _tracked;
        std::unordered_set<Multiplayer::SharedActorID> _trackedIDs;
        // Actors never shared: no referenceable base or race, or an info the wire refuses.
        std::unordered_set<RE::FormID> _rejected;
        std::vector<Candidate> _candidates;
        RE::NiPoint3 _scanOrigin;
        float _scanElapsed{ 0.0F };
        float _statesElapsed{ 0.0F };
        float _effectsElapsed{ 0.0F };
        float _effectsSends{ 0.0F };
        // Where the next effects poll starts in _tracked: at the actor the budget ran out before.
        std::size_t _effectsNext{ 0 };
        bool _sharing{ false };
        bool _paused{ false };
        std::chrono::steady_clock::time_point _pausedSentAt{};
        std::size_t _overLimit{ 0 };
        std::size_t _droppedEvents{ 0 };
        Multiplayer::SharedActorStates _states;
        Multiplayer::SharedActorActions _actions;
        // Drained from the capture and not sent yet: past an actor's events per message, in order.
        std::vector<SharedActorGraphCapture::Captured> _events;
    };
}
