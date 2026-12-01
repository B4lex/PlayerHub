#include "sync/damage/DamageSync.h"
#include "actor/HitApplication.h"
#include "actor/HitCapture.h"
#include "actor/PrecisionIsolation.h"
#include "network/ConnectionMonitor.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

namespace DamageSync
{
    namespace
    {
        // Game thread only.
        std::vector<Network::ReceivedHit> s_received;
        std::vector<Multiplayer::Hit> s_captured;
        std::vector<HitCapture::Target> s_targets;
        std::vector<HitCapture::Target> s_nextTargets;
        std::vector<RE::ActorHandle> s_nextTargetHandles;
        // Per connection, as the server counts it.
        std::uint32_t s_sequence = 0;
        std::uint64_t s_connectionGeneration = 0;

        const Multiplayer::PartyMember* FindMember(const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_session)
        {
            const auto found = std::ranges::find(a_party.members, a_session,
                [](const Multiplayer::PartyMember& a_member) { return a_member.player.session; });
            return found != a_party.members.end() ? std::addressof(*found) : nullptr;
        }

        RE::Actor* FindStandIn(Peers& a_peers, Multiplayer::PeerSlot a_slot)
        {
            const auto peer = a_slot != 0 ? a_peers.find(a_slot) : a_peers.end();
            if (peer == a_peers.end() || !peer->second.lifecycle.actor)
            {
                return nullptr;
            }
            return peer->second.lifecycle.actor->handle.get().get();
        }

        // The stand-ins of the connected members other than the local player, while friendly fire is on.
        void UpdateTargets(Peers& a_peers, const Multiplayer::PartyState& a_party, bool a_enabled)
        {
            s_nextTargets.clear();
            s_nextTargetHandles.clear();
            const auto local = ChatRoster::GetLocalSession();
            for (const auto& member : a_party.members)
            {
                if (!a_enabled || member.player.session == local || member.player.playerID == 0)
                {
                    continue;
                }
                const auto peer = a_peers.find(member.player.playerID);
                if (peer == a_peers.end() || !peer->second.lifecycle.actor)
                {
                    continue;
                }
                const auto& appearance = peer->second.appearance.latest;
                const auto handle = peer->second.lifecycle.actor->handle;
                s_nextTargetHandles.push_back(handle);
                s_nextTargets.push_back(HitCapture::Target{
                    .actorHandle = handle.native_handle(),
                    .session = member.player.session,
                    .level = appearance ? (std::max)(appearance->level, std::uint16_t{ 1 }) : std::uint16_t{ 1 } });
            }
            const auto same = [](const HitCapture::Target& a_left, const HitCapture::Target& a_right) {
                return a_left.actorHandle == a_right.actorHandle && a_left.session == a_right.session
                    && a_left.level == a_right.level;
            };
            if (!std::ranges::equal(s_nextTargets, s_targets, same))
            {
                s_targets = s_nextTargets;
                HitCapture::SetTargets(s_targets);
                PrecisionIsolation::SetHittable(s_nextTargetHandles);
                logs::debug("Party hit targets: {}", s_targets.size());
            }
        }

        void SendCaptured(const Multiplayer::PartyState& a_party, bool a_enabled)
        {
            HitCapture::DrainHits(s_captured);
            for (auto& hit : s_captured)
            {
                if (!a_enabled || !FindMember(a_party, hit.session))
                {
                    continue;
                }
                hit.sequence = ++s_sequence;
                Network::PublishHit(hit);
            }
            s_captured.clear();
        }

        // The hit's time here: its receipt less the server's age and this client's one-way latency.
        HitApplication::Clock::time_point EstimateHitTime(const Network::ReceivedHit& a_received)
        {
            const auto oneWay = Network::GetLatency().value_or(std::chrono::milliseconds{ 0 }) / 2;
            const auto age = std::chrono::duration_cast<HitApplication::Clock::duration>(
                std::chrono::duration<float>{ a_received.hit.ageSeconds });
            return a_received.received - oneWay - age;
        }

        void ApplyReceived(Peers& a_peers, RE::PlayerCharacter& a_player, const Multiplayer::PartyState& a_party,
            bool a_enabled)
        {
            for (const auto& received : s_received)
            {
                const auto& hit = received.hit;
                const auto* member = FindMember(a_party, hit.session);
                auto* standIn = member ? FindStandIn(a_peers, member->player.playerID) : nullptr;
                if (!a_enabled || !standIn)
                {
                    logs::debug("Dropped party hit {} from {}: enabled={} member={} standIn={}", hit.sequence,
                        static_cast<unsigned long long>(hit.session), a_enabled, member != nullptr, standIn != nullptr);
                    continue;
                }
                HitApplication::Apply(a_player, *standIn, hit, EstimateHitTime(received));
            }
            s_received.clear();
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        if (a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            s_sequence = 0;
            s_received.clear();
        }
        for (auto& hit : a_changes.hits)
        {
            s_received.push_back(std::move(hit));
        }
    }

    void Sync(Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Damage");
        if (!GameThread::Require("DamageSync::Sync"))
        {
            return;
        }
        const auto& party = PartySync::GetParty();
        const bool enabled = a_player && a_inWorld && party.id != 0
            && party.friendlyFire == Multiplayer::FriendlyFire::kOn;
        UpdateTargets(a_peers, party, enabled);
        SendCaptured(party, enabled);
        if (!a_player)
        {
            s_received.clear();
            return;
        }
        HitApplication::Update(*a_player);
        ApplyReceived(a_peers, *a_player, party, enabled);
    }
}
