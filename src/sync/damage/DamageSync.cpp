#include "sync/damage/DamageSync.h"
#include "actor/ActorHealth.h"
#include "actor/DamageScale.h"
#include "actor/HitApplication.h"
#include "actor/HitCapture.h"
#include "actor/PrecisionIsolation.h"
#include "network/ConnectionMonitor.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/enemies/EnemyMirror.h"
#include "sync/enemies/EnemyPublisher.h"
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
        bool s_sharingHittable = false;
        // The peers whose stand-ins hold their party health.
        std::vector<Multiplayer::PeerSlot> s_heldPeers;
        std::vector<Multiplayer::PeerSlot> s_nextHeldPeers;

        // How long a sent hit waits for the member's lower health, which returns through the
        // server, to point the enemy meter at its stand-in.
        constexpr float kMeterHitSeconds = 2.0F;
        // A received hit older than this is dropped. Hits queue while this game is paused or stalls,
        // and the first pass after it would land them all at once.
        constexpr std::chrono::seconds kHitMaximumAge{ 1 };

        struct MeterHit
        {
            Multiplayer::SessionID session{ 0 };
            float secondsLeft{ 0.0F };
        };
        std::vector<MeterHit> s_meterHits;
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

        // The stand-ins of the connected members other than the local player, while it is in the
        // world, which take hits while friendly fire is on and heals always, and the leader's shared
        // enemies' stand-ins. A leader sharing enemies lets them hit every member's stand-in.
        void UpdateTargets(Peers& a_peers, const Multiplayer::PartyState& a_party, bool a_inParty, bool a_friendlyFire)
        {
            s_nextTargets.clear();
            s_nextTargetHandles.clear();
            const bool sharing = a_inParty && EnemyPublisher::IsSharing();
            const auto local = ChatRoster::GetLocalSession();
            for (const auto& member : a_party.members)
            {
                if (!a_inParty || member.player.session == local || member.player.playerID == 0)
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
                if (a_friendlyFire || sharing)
                {
                    s_nextTargetHandles.push_back(handle);
                }
                s_nextTargets.push_back(HitCapture::Target{ .actorHandle = handle.native_handle(),
                    .session = member.player.session,
                    .level = appearance ? (std::max)(appearance->level, std::uint16_t{ 1 }) : std::uint16_t{ 1 },
                    .damage = a_friendlyFire });
            }
            if (a_inParty)
            {
                EnemyMirror::AppendHitTargets(s_nextTargets, s_nextTargetHandles);
            }
            const auto same = [](const HitCapture::Target& a_left, const HitCapture::Target& a_right) {
                return a_left.actorHandle == a_right.actorHandle && a_left.session == a_right.session
                    && a_left.level == a_right.level && a_left.damage == a_right.damage
                    && a_left.enemy == a_right.enemy && a_left.maximumHealth == a_right.maximumHealth;
            };
            if (!std::ranges::equal(s_nextTargets, s_targets, same) || sharing != s_sharingHittable)
            {
                s_targets = s_nextTargets;
                s_sharingHittable = sharing;
                HitCapture::SetTargets(s_targets);
                PrecisionIsolation::SetHittable(s_nextTargetHandles);
                logs::debug("Party hit targets: {} friendlyFire={} sharingEnemies={}", s_targets.size(),
                    a_friendlyFire, sharing);
            }
        }

        // Friendly fire governs harm between members alone, so a heal passes whatever it says, and
        // so does a hit on or by a shared enemy.
        bool MayLand(const Multiplayer::Hit& a_hit, bool a_inParty, bool a_friendlyFire)
        {
            if (a_hit.targetEnemy != 0 || a_hit.attackerEnemy != 0)
            {
                return a_inParty;
            }
            return a_hit.kind == Multiplayer::HitKind::kHeal ? a_inParty : a_friendlyFire;
        }

        void RememberMeterHit(Multiplayer::SessionID a_session)
        {
            if (auto found = std::ranges::find(s_meterHits, a_session, &MeterHit::session); found != s_meterHits.end())
            {
                found->secondsLeft = kMeterHitSeconds;
                return;
            }
            s_meterHits.push_back(MeterHit{ .session = a_session, .secondsLeft = kMeterHitSeconds });
        }

        void ReleaseHeldHealth(Peers& a_peers, Multiplayer::PeerSlot a_slot)
        {
            const auto peer = a_peers.find(a_slot);
            if (peer == a_peers.end() || !peer->second.lifecycle.actor || peer->second.lifecycle.actor->dead)
            {
                return;
            }
            auto& remote = *peer->second.lifecycle.actor;
            remote.health = {};
            if (auto actor = remote.handle.get())
            {
                (void)ActorHealth::HoldTarget(*actor, remote.health);
            }
        }

        // Whatever the friendly fire setting, as a companion's health shows whoever wounded it.
        void HoldMemberHealth(Peers& a_peers, const Multiplayer::PartyState& a_party, float a_seconds)
        {
            for (auto& hit : s_meterHits)
            {
                hit.secondsLeft -= a_seconds;
            }
            std::erase_if(s_meterHits, [](const MeterHit& a_hit) { return a_hit.secondsLeft <= 0.0F; });

            s_nextHeldPeers.clear();
            const auto local = ChatRoster::GetLocalSession();
            for (const auto& member : a_party.members)
            {
                if (member.player.session == local || member.player.playerID == 0)
                {
                    continue;
                }
                const auto peer = a_peers.find(member.player.playerID);
                if (peer == a_peers.end() || !peer->second.lifecycle.actor || peer->second.lifecycle.actor->dead)
                {
                    continue;
                }
                s_nextHeldPeers.push_back(member.player.playerID);
                auto& remote = *peer->second.lifecycle.actor;
                const ActorHealth::Target health{
                    .share = static_cast<float>(member.health) / Multiplayer::kMaximumPartyHealth,
                    .maximum = member.maximumHealth };
                if (remote.health == health)
                {
                    continue;
                }
                remote.health = health;
                auto actor = remote.handle.get();
                if (actor && ActorHealth::HoldTarget(*actor, health).change < 0.0F
                    && std::ranges::contains(s_meterHits, member.player.session, &MeterHit::session))
                {
                    ActorHealth::TargetEnemyMeter(*actor);
                }
            }
            for (const auto slot : s_heldPeers)
            {
                if (!std::ranges::contains(s_nextHeldPeers, slot))
                {
                    ReleaseHeldHealth(a_peers, slot);
                }
            }
            s_heldPeers.swap(s_nextHeldPeers);
        }

        void SendCaptured(const Multiplayer::PartyState& a_party, bool a_inParty, bool a_friendlyFire)
        {
            HitCapture::DrainHits(s_captured);
            for (auto& hit : s_captured)
            {
                const bool enemyTarget = hit.targetEnemy != 0;
                if (!MayLand(hit, a_inParty, a_friendlyFire) || (!enemyTarget && !FindMember(a_party, hit.session)))
                {
                    continue;
                }
                if (enemyTarget && EnemyMirror::IsPaused())
                {
                    logs::debug("Dropped hit on enemy {:08X}: the leader's game is paused", hit.targetEnemy);
                    continue;
                }
                hit.sequence = ++s_sequence;
                Network::PublishHit(hit);
                if (hit.kind == Multiplayer::HitKind::kHeal || hit.attackerEnemy != 0)
                {
                    continue;
                }
                if (enemyTarget)
                {
                    EnemyMirror::OnHitSent(hit.targetEnemy);
                }
                else
                {
                    RememberMeterHit(hit.session);
                }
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

        // A shared enemy's hit on the local player, from the leader's world.
        void ApplyEnemyHit(RE::PlayerCharacter& a_player, const Multiplayer::Hit& a_hit,
            HitApplication::Clock::time_point a_hitTime, bool a_inParty)
        {
            const auto attacker = a_inParty ? EnemyMirror::FindAttacker(a_hit.attackerEnemy) : std::nullopt;
            if (!attacker)
            {
                logs::debug("Dropped enemy hit {}: attackerEnemy={:08X} inParty={} standIn=false", a_hit.sequence,
                    a_hit.attackerEnemy, a_inParty);
                return;
            }
            HitApplication::Apply(
                a_player, *attacker->standIn, a_hit, a_hitTime, DamageScale::GetBaseHit(attacker->level));
        }

        // A member's hit on one of the local leader's shared enemies.
        void ApplyHitOnEnemy(
            Peers& a_peers, const Multiplayer::PartyState& a_party, const Multiplayer::Hit& a_hit, bool a_inParty)
        {
            const auto enemy = a_inParty ? EnemyPublisher::FindEnemy(a_hit.targetEnemy) : RE::NiPointer<RE::Actor>{};
            const auto* member = FindMember(a_party, a_hit.session);
            auto* standIn = member ? FindStandIn(a_peers, member->player.playerID) : nullptr;
            if (!enemy || !standIn)
            {
                logs::debug("Dropped member hit {} on enemy {:08X} from {}: enemy={} standIn={}", a_hit.sequence,
                    a_hit.targetEnemy, static_cast<unsigned long long>(a_hit.session), enemy != nullptr,
                    standIn != nullptr);
                return;
            }
            HitApplication::ApplyToEnemy(*enemy, *standIn, a_hit);
        }

        void ApplyReceived(Peers& a_peers, RE::PlayerCharacter& a_player, const Multiplayer::PartyState& a_party,
            bool a_inParty, bool a_friendlyFire)
        {
            const auto now = HitApplication::Clock::now();
            for (const auto& received : s_received)
            {
                const auto& hit = received.hit;
                const auto hitTime = EstimateHitTime(received);
                if (const auto age = now - hitTime; age > kHitMaximumAge)
                {
                    logs::debug("Dropped old hit {} from {}: age={}ms attackerEnemy={:08X} targetEnemy={:08X}",
                        hit.sequence, static_cast<unsigned long long>(hit.session),
                        std::chrono::duration_cast<std::chrono::milliseconds>(age).count(), hit.attackerEnemy,
                        hit.targetEnemy);
                    continue;
                }
                if (hit.attackerEnemy != 0)
                {
                    ApplyEnemyHit(a_player, hit, hitTime, a_inParty);
                    continue;
                }
                if (hit.targetEnemy != 0)
                {
                    ApplyHitOnEnemy(a_peers, a_party, hit, a_inParty);
                    continue;
                }
                const auto* member = FindMember(a_party, hit.session);
                auto* standIn = member ? FindStandIn(a_peers, member->player.playerID) : nullptr;
                if (!MayLand(hit, a_inParty, a_friendlyFire) || !standIn)
                {
                    logs::debug("Dropped party hit {} from {}: kind={} inParty={} friendlyFire={} member={} standIn={}",
                        hit.sequence, static_cast<unsigned long long>(hit.session),
                        Multiplayer::GetHitKindName(hit.kind), a_inParty, a_friendlyFire, member != nullptr,
                        standIn != nullptr);
                    continue;
                }
                HitApplication::Apply(
                    a_player, *standIn, hit, hitTime, DamageScale::GetReferenceHealth(a_player.GetLevel()));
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

    void Sync(Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Damage");
        if (!GameThread::Require("DamageSync::Sync"))
        {
            return;
        }
        const auto& party = PartySync::GetParty();
        const bool inParty = a_player && a_inWorld && party.id != 0;
        const bool friendlyFire = inParty && party.friendlyFire == Multiplayer::FriendlyFire::kOn;
        const auto seconds = FrameTime::Clamp(a_delta);
        UpdateTargets(a_peers, party, inParty, friendlyFire);
        HitCapture::Advance(seconds);
        SendCaptured(party, inParty, friendlyFire);
        HoldMemberHealth(a_peers, party, seconds);
        if (!a_player)
        {
            s_received.clear();
            return;
        }
        HitApplication::Update(*a_player);
        ApplyReceived(a_peers, *a_player, party, inParty, friendlyFire);
    }
}
