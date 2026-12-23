#include "sync/destruction/DestructionSync.h"
#include "actor/DestructionStages.h"
#include "forms/FormLookup.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <vector>

namespace DestructionSync
{
    namespace
    {
        // Past the sender's playout delay: the replayed hit frame or projectile impact may trail
        // the played checkpoint slightly.
        constexpr double kReplayMarginSeconds = 0.3;

        // Game thread only.
        std::vector<Multiplayer::ObjectDestruction> s_received;
        std::vector<RE::FormID> s_changed;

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

        // The sender's stand-in replays the same moment one playout delay after the message, and
        // its damage would count that moment again.
        void IgnoreReplay(const Peers& a_peers, const Multiplayer::PartyMember& a_member,
            const RE::TESObjectREFR& a_object)
        {
            const auto slot = a_member.player.playerID;
            const auto peer = slot != 0 ? a_peers.find(slot) : a_peers.end();
            if (peer == a_peers.end() || !peer->second.lifecycle.actor)
            {
                return;
            }
            if (const auto standIn = peer->second.lifecycle.actor->handle.get())
            {
                DestructionStages::IgnoreDamage(
                    a_object, *standIn, peer->second.playout.GetDelay() + kReplayMarginSeconds);
            }
        }

        void Apply(const Peers& a_peers, const Multiplayer::PartyMember& a_member,
            const Multiplayer::ObjectDestruction& a_destruction)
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
            logs::debug("Applied party object destruction: object={:08X} from={} health={} result={}",
                object->GetFormID(), static_cast<unsigned long long>(a_destruction.session), a_destruction.health,
                DestructionStages::GetApplyResultName(result));
            using enum DestructionStages::ApplyResult;
            if (result == kApplied || result == kReached)
            {
                IgnoreReplay(a_peers, a_member, *object);
            }
        }

        void ApplyReceived(const Peers& a_peers, const Multiplayer::PartyState& a_party, bool a_inParty)
        {
            for (const auto& destruction : s_received)
            {
                const auto* member = a_inParty ? a_party.FindMember(destruction.session) : nullptr;
                if (!member)
                {
                    logs::debug("Dropped object destruction of {}|{:06X} from {}: inParty={}",
                        destruction.object.plugin, destruction.object.localFormID,
                        static_cast<unsigned long long>(destruction.session), a_inParty);
                    continue;
                }
                Apply(a_peers, *member, destruction);
            }
            s_received.clear();
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        std::ranges::move(a_changes.objectDestructions, std::back_inserter(s_received));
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
        DestructionStages::AdvanceIgnored(FrameTime::Clamp(a_delta));
        ApplyReceived(a_peers, party, inParty);
    }
}
