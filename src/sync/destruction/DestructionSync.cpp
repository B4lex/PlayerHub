#include "sync/destruction/DestructionSync.h"
#include "actor/DestructionStages.h"
#include "forms/FormLookup.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/party/PartySync.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace DestructionSync
{
    namespace
    {
        // Game thread only.
        std::vector<Multiplayer::ObjectDestruction> s_received;
        std::vector<RE::FormID> s_changed;
        std::uint64_t s_connectionGeneration = 0;

        bool IsMember(const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_session)
        {
            return std::ranges::contains(a_party.members, a_session,
                [](const Multiplayer::PartyMember& a_member) { return a_member.player.session; });
        }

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

        void ApplyReceived(const Multiplayer::PartyState& a_party, bool a_inParty)
        {
            for (const auto& destruction : s_received)
            {
                if (!a_inParty || !IsMember(a_party, destruction.session))
                {
                    logs::debug("Dropped object destruction of {}|{:06X} from {}: inParty={}",
                        destruction.object.plugin, destruction.object.localFormID,
                        static_cast<unsigned long long>(destruction.session), a_inParty);
                    continue;
                }
                auto* object = FormLookup::ResolveForm<RE::TESObjectREFR>(destruction.object);
                if (!object)
                {
                    logs::debug("Dropped object destruction of {}|{:06X} from {}: no such reference",
                        destruction.object.plugin, destruction.object.localFormID,
                        static_cast<unsigned long long>(destruction.session));
                    continue;
                }
                const auto result = DestructionStages::Apply(*object, destruction.health);
                logs::debug("Applied party object destruction: object={:08X} from={} health={} result={}",
                    object->GetFormID(), static_cast<unsigned long long>(destruction.session), destruction.health,
                    DestructionStages::GetApplyResultName(result));
            }
            s_received.clear();
        }
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        if (a_changes.connectionGeneration != s_connectionGeneration)
        {
            s_connectionGeneration = a_changes.connectionGeneration;
            s_received.clear();
        }
        s_received.insert(s_received.end(), std::make_move_iterator(a_changes.objectDestructions.begin()),
            std::make_move_iterator(a_changes.objectDestructions.end()));
    }

    void Sync(RE::PlayerCharacter* a_player, bool a_inWorld)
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
        ApplyReceived(party, inParty);
    }
}
