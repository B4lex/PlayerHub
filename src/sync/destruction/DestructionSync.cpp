#include "sync/destruction/DestructionSync.h"
#include "actor/DestructionStages.h"
#include "forms/FormLookup.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace DestructionSync
{
    namespace
    {
        // Past the sender's playout delay, so its stand-in's replay of the same moment lands
        // first and the destruction only adds what the replay missed; the replayed hit frame or
        // projectile impact may trail the played checkpoint slightly.
        constexpr double kHoldMarginSeconds = 0.3;
        constexpr std::size_t kMaximumHeld = 64;

        struct Held
        {
            Multiplayer::ObjectDestruction destruction;
            double waitedSeconds{ 0.0 };
        };

        // Game thread only.
        std::vector<Held> s_held;
        std::vector<RE::FormID> s_changed;
        std::uint64_t s_connectionGeneration = 0;

        void SendChanged(bool a_inParty)
        {
            DestructionStages::TakeChanged(s_changed);
            if (!a_inParty)
            {
                return;
            }
            for (const auto id : s_changed)
            {
                const auto* object = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
                const auto reference = object ? FormLookup::MakeFormReference(object) : std::nullopt;
                const auto health = object ? DestructionStages::ReadHealth(*object) : std::nullopt;
                if (!reference || !health)
                {
                    logs::debug("Kept object destruction of {:08X} local: reference={} destructible={}", id,
                        reference.has_value(), health.has_value());
                    continue;
                }
                Network::PublishObjectDestruction(
                    Multiplayer::ObjectDestruction{ .object = *reference, .health = *health });
                logs::debug("Sent object destruction: object={:08X} health={}", id, *health);
            }
        }

        const Multiplayer::PartyMember* FindMember(
            const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_session)
        {
            const auto found = std::ranges::find(a_party.members, a_session,
                [](const Multiplayer::PartyMember& a_member) { return a_member.player.session; });
            return found != a_party.members.end() ? std::addressof(*found) : nullptr;
        }

        // The sender's playout delay while its stand-in is spawned, whose replay can damage the
        // object too; without one nothing else will, so the destruction is due at once.
        std::optional<double> GetHoldSeconds(Peers& a_peers, const Multiplayer::PartyMember& a_member)
        {
            const auto slot = a_member.player.playerID;
            const auto peer = slot != 0 ? a_peers.find(slot) : a_peers.end();
            if (peer == a_peers.end() || !peer->second.lifecycle.actor)
            {
                return std::nullopt;
            }
            return peer->second.playout.GetDelay() + kHoldMarginSeconds;
        }

        void Apply(const Multiplayer::ObjectDestruction& a_destruction, double a_waitedSeconds)
        {
            auto* object = FormLookup::ResolveForm<RE::TESObjectREFR>(a_destruction.object);
            if (!object)
            {
                logs::debug("Dropped object destruction of {}|{:06X} from {}: no such reference",
                    a_destruction.object.plugin, a_destruction.object.localFormID,
                    static_cast<unsigned long long>(a_destruction.session));
                return;
            }
            const auto result = DestructionStages::Apply(*object, a_destruction.health);
            logs::debug("Applied party object destruction: object={:08X} from={} health={} held={:.2f}s result={}",
                object->GetFormID(), static_cast<unsigned long long>(a_destruction.session), a_destruction.health,
                a_waitedSeconds, DestructionStages::GetApplyResultName(result));
        }

        void ApplyDue(Peers& a_peers, const Multiplayer::PartyState& a_party, bool a_inParty, float a_seconds)
        {
            std::erase_if(s_held, [&](Held& a_held) {
                const auto& destruction = a_held.destruction;
                const auto* member = a_inParty ? FindMember(a_party, destruction.session) : nullptr;
                if (!member)
                {
                    logs::debug("Dropped object destruction of {}|{:06X} from {}: inParty={}",
                        destruction.object.plugin, destruction.object.localFormID,
                        static_cast<unsigned long long>(destruction.session), a_inParty);
                    return true;
                }
                a_held.waitedSeconds += a_seconds;
                const auto hold = GetHoldSeconds(a_peers, *member);
                if (hold && a_held.waitedSeconds < *hold)
                {
                    return false;
                }
                Apply(destruction, a_held.waitedSeconds);
                return true;
            });
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        if (a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            s_held.clear();
        }
        for (auto& destruction : a_changes.objectDestructions)
        {
            if (s_held.size() >= kMaximumHeld)
            {
                logs::warn("Dropped the oldest held object destruction");
                s_held.erase(s_held.begin());
            }
            s_held.push_back(Held{ .destruction = std::move(destruction) });
        }
    }

    void Sync(Peers& a_peers, RE::PlayerCharacter* a_player, bool a_inWorld, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Destruction");
        if (!GameThread::Require("DestructionSync::Sync"))
        {
            return;
        }
        const auto& party = PartySync::GetParty();
        const bool inParty = a_player && a_inWorld && party.id != 0;
        DestructionStages::SetWatching(inParty);
        SendChanged(inParty);
        ApplyDue(a_peers, party, inParty, FrameTime::Clamp(a_delta));
    }
}
