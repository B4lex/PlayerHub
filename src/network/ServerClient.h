#pragma once

#include "network/Refusal.h"
#include "protocol/AppearanceState.h"
#include "protocol/ChatMessage.h"
#include "protocol/DestructionState.h"
#include "protocol/EffectState.h"
#include "protocol/SharedActorState.h"
#include "protocol/EquipmentState.h"
#include "protocol/HitState.h"
#include "protocol/MechanismState.h"
#include "protocol/PartyState.h"
#include "protocol/PeerSlot.h"
#include "protocol/PlayerInspection.h"
#include "protocol/PlayerState.h"
#include "protocol/Session.h"
#include "protocol/TradeState.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Network
{
    struct RemotePlayerTransform
    {
        Multiplayer::PeerSlot playerID{ 0 };
        PlayerTransform transform;
        std::chrono::steady_clock::time_point received{};
    };

    struct RemotePlayerAppearance
    {
        Multiplayer::PeerSlot playerID{ 0 };
        Multiplayer::PlayerAppearance appearance;
    };

    struct RemotePlayerEquipment
    {
        Multiplayer::PeerSlot playerID{ 0 };
        Multiplayer::PlayerEquipment equipment;
    };

    struct RemotePlayerEffects
    {
        Multiplayer::PeerSlot playerID{ 0 };
        Multiplayer::PlayerEffects effects;
    };

    struct ReceivedHit
    {
        Multiplayer::Hit hit;
        std::chrono::steady_clock::time_point received{};
    };

    struct RemotePlayerChanges
    {
        std::vector<RemotePlayerTransform> transforms;
        std::vector<RemotePlayerAppearance> appearances;
        std::vector<RemotePlayerEquipment> equipment;
        std::vector<RemotePlayerEffects> effects;
        std::vector<AnimationAction> animationActions;
        std::vector<Multiplayer::PlayerInspection> inspections;
        std::vector<Multiplayer::TradeEvent> tradeEvents;
        bool tradeEventsLost = false;
        std::vector<Multiplayer::PartyEvent> partyEvents;
        std::vector<ReceivedHit> hits;
        std::vector<Multiplayer::ObjectDestruction> objectDestructions;
        std::vector<Multiplayer::MechanismState> mechanismStates;
        std::vector<Multiplayer::SharedActorEvent> sharedActorEvents;
        // Shared actor messages were dropped: the rosters received so far are incomplete.
        bool sharedActorEventsLost = false;
        std::vector<Multiplayer::PeerSlot> exitedPlayerIDs;
        std::vector<Multiplayer::PeerSlot> disconnectedPlayerIDs;
        std::uint64_t connectionGeneration = 0;
        bool connected = false;
    };

    void Initialize();

    [[nodiscard]] bool IsConnected();

    [[nodiscard]] bool IsTransportOpen();

    [[nodiscard]] std::uint64_t GetConnectionGeneration();

    void PublishLocalWorldEnter();
    void PublishLocalWorldExit();

    void PublishLocalPlayerTransform(const PlayerTransform& a_transform);

    void PublishLocalAppearance(const Multiplayer::PlayerAppearance& a_appearance);

    void PublishLocalEquipment(const Multiplayer::PlayerEquipment& a_equipment);

    void PublishLocalEffects(const Multiplayer::PlayerEffects& a_effects);

    void PublishLocalAttack(const Attack& a_attack, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence);
    void PublishLocalBeastAction(
        Multiplayer::BeastAction a_action, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence);
    void PublishLocalIdleAction(
        std::string_view a_event, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence);
    void PublishLocalPowerAction(
        const Multiplayer::FormReference& a_power, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence);
    void PublishLocalShotAction(
        const Multiplayer::Shot& a_shot, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence);

    [[nodiscard]] bool PublishChatMessage(Multiplayer::ChatChannel a_channel, Multiplayer::PeerSlot a_recipient,
        std::string_view a_text, std::function<void(Multiplayer::ChatRejection)> a_onRejected);

    void PublishVanish(std::string_view a_server, Multiplayer::SessionID a_session, bool a_vanished);

    [[nodiscard]] bool RequestInspection(Multiplayer::PeerSlot a_playerID);

    [[nodiscard]] bool PublishTradeRequest(Multiplayer::PeerSlot a_playerID);
    void PublishTradeAnswer(Multiplayer::TradeID a_trade, bool a_accept);
    void PublishTradeOffer(const Multiplayer::TradeOffer& a_offer);
    void PublishTradeReport(const Multiplayer::TradeReport& a_report);
    void PublishTradePluginQuery(const Multiplayer::TradePluginQuery& a_query);
    void PublishTradePluginReply(const Multiplayer::TradePluginReply& a_reply);
    void PublishTradeAccept(const Multiplayer::TradeAcceptance& a_acceptance);
    void PublishTradeCancel(Multiplayer::TradeID a_trade, Multiplayer::TradeCloseReason a_reason);

    [[nodiscard]] bool PublishPartyRequest(
        Multiplayer::PeerSlot a_playerID, const Multiplayer::PartySettings& a_settings);
    void PublishPartyAnswer(Multiplayer::PartyInviteID a_invite, bool a_accept);
    void PublishPartyLeave();
    void PublishPartyKick(Multiplayer::SessionID a_session);
    void PublishPartyVitals(std::uint16_t a_health, std::uint32_t a_maximumHealth);
    void PublishPartySettings(const Multiplayer::PartySettings& a_settings);
    void PublishPartyEnvironment(const Multiplayer::PartyEnvironment& a_environment);
    void PublishPartyTeleport(Multiplayer::SessionID a_session);
    void PublishHit(const Multiplayer::Hit& a_hit);
    void PublishSharedActorInfo(const Multiplayer::SharedActorInfo& a_info);
    void PublishSharedActorRemove(const Multiplayer::SharedActorRemove& a_remove);
    void PublishSharedActorStates(const Multiplayer::SharedActorStates& a_states);
    void PublishSharedActorActions(const Multiplayer::SharedActorActions& a_actions);
    void PublishObjectDestruction(const Multiplayer::ObjectDestruction& a_destruction);
    void PublishMechanismState(const Multiplayer::MechanismState& a_state);

    [[nodiscard]] std::string GetServerKey();

    void EmitLatencyProbe(std::function<void()> a_onAcknowledged);

    void AbandonConnection();

    [[nodiscard]] bool BeginReconnect();

    [[nodiscard]] bool BeginClose();

    [[nodiscard]] bool DidReconnectAttemptFail();

    [[nodiscard]] std::optional<Refusal> GetRefusal();

    [[nodiscard]] RemotePlayerChanges DrainRemotePlayerChanges();

    [[nodiscard]] std::vector<Multiplayer::ChatMessage> DrainChatMessages();

    void CopyNearbyPlayers(std::vector<Multiplayer::PeerSlot>& a_players);

    [[nodiscard]] bool CopyRosterIfChanged(std::uint64_t& a_revision, Multiplayer::Roster& a_roster);
}
