#include "network/ServerClient.h"
#include "config/PluginConfig.h"
#include "network/PlayerFilterStore.h"
#include "network/ServerKey.h"
#include "network/SessionStore.h"
#include "network/SkeletonDelta.h"
#include "network/TrafficMeter.h"
#include "network/VoiceTransport.h"
#include "network/WireCodec.h"
#include "protocol/Quantization.h"
#include "runtime/Profiling.h"

#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Network
{
    namespace
    {
        using Multiplayer::PeerSlot;

        constexpr std::uint16_t kProtocolMismatchCloseCode = 4001;
        constexpr std::uint16_t kDisplayNameTakenCloseCode = 4004;
        constexpr std::uint16_t kDisplayNameInvalidCloseCode = 4005;
        constexpr std::uint16_t kSessionReplacedCloseCode = 4006;
        constexpr std::uint16_t kServerFullCloseCode = 4007;
        constexpr std::uint16_t kTooManyNewSessionsCloseCode = 4008;
        constexpr std::uint16_t kAddressFullCloseCode = 4009;
        constexpr std::uint16_t kBannedCloseCode = 4010;
        constexpr std::uint16_t kKickedCloseCode = 4011;
        constexpr int kHandshakeTimeoutSeconds = 10;

        std::atomic_bool connected{ false };
        std::atomic_bool transportOpen{ false };
        std::atomic_uint64_t connectionGeneration{ 0 };
        std::atomic_bool reconnectWorkerRunning{ false };
        std::atomic_bool attemptFailed{ false };
        std::atomic_bool closeRequested{ false };

        std::mutex remoteChangesLock;
        std::unordered_map<PeerSlot, RemotePlayerTransform> pendingTransforms;
        std::unordered_map<PeerSlot, std::uint64_t> latestReceivedSequences;
        std::unordered_map<PeerSlot, CheckpointContext> peerContexts;
        std::unordered_map<PeerSlot, RemotePlayerAppearance> pendingAppearances;
        std::unordered_map<PeerSlot, std::uint64_t> latestReceivedAppearanceRevisions;
        std::unordered_map<PeerSlot, RemotePlayerEquipment> pendingEquipment;
        std::unordered_map<PeerSlot, std::uint64_t> latestReceivedEquipmentRevisions;
        std::unordered_map<PeerSlot, RemotePlayerEffects> pendingEffects;
        std::unordered_map<PeerSlot, std::uint64_t> latestReceivedEffectsRevisions;
        std::deque<AnimationAction> pendingAnimationActions;
        std::unordered_map<PeerSlot, std::uint64_t> latestReceivedActionSequences;
        std::unordered_map<PeerSlot, Multiplayer::PlayerInspection> pendingInspections;
        constexpr std::size_t kMaximumPendingTradeEvents = 256;
        std::deque<Multiplayer::TradeEvent> pendingTradeEvents;
        bool tradeEventsLost = false;
        // A PartyState carries the whole party, so a full queue drops its oldest events.
        constexpr std::size_t kMaximumPendingPartyEvents = 128;
        std::deque<Multiplayer::PartyEvent> pendingPartyEvents;
        // The server's rate limits keep this far above what a party deals; a full queue drops the oldest.
        constexpr std::size_t kMaximumPendingHits = 64;
        std::deque<ReceivedHit> pendingHits;
        // Members' stage changes come at the server's relay rate; a full queue drops the oldest.
        constexpr std::size_t kMaximumPendingObjectDestructions = 64;
        std::deque<Multiplayer::ObjectDestruction> pendingObjectDestructions;
        // The leader's states for an arriving member wait here through its loading screen.
        constexpr std::size_t kMaximumPendingMechanismStates = 512;
        std::deque<Multiplayer::MechanismState> pendingMechanismStates;
        // The game thread drains these every pass, but not during a loading screen: a roster's states
        // batches merge while nothing else of it comes between, and graph events beyond
        // kMaximumPendingSharedActorActions are dropped.
        constexpr std::size_t kMaximumPendingSharedActorEvents = 1024;
        constexpr std::size_t kMaximumPendingSharedActorActions = 256;
        std::deque<Multiplayer::SharedActorEvent> pendingSharedActorEvents;
        std::size_t pendingSharedActorActions = 0;
        std::uint32_t droppedSharedActorActions = 0;
        bool sharedActorEventsLost = false;
        std::unordered_set<PeerSlot> pendingExits;
        std::unordered_set<PeerSlot> pendingDisconnects;
        struct ReceivedPose
        {
            QuantizedSkeletonPose skeleton;
            std::optional<QuantizedFacePose> face;
        };
        // The pose the server last sent of each peer, which a layout-3 pose and a face change are
        // changes from. Reset where the server resets its own: PeerEnter, PeerLeave, a new
        // connection.
        std::unordered_map<PeerSlot, ReceivedPose> receivedPoses;
        // Peers whose last pose could not be resolved, so each failure run is logged once.
        std::unordered_set<PeerSlot> unresolvedPoses;
        PeerSlot localSlot = 0;

        constexpr std::size_t kMaximumPendingChatMessages = 128;
        std::mutex chatMessagesLock;
        std::deque<Multiplayer::ChatMessage> pendingChatMessages;

        std::mutex rosterLock;
        Multiplayer::Roster roster;
        std::atomic_uint64_t rosterRevision{ 0 };
        std::vector<PeerSlot> nearbyPlayers;

        std::mutex requestsLock;
        std::uint32_t lastRequestID = 0;
        std::unordered_map<std::uint32_t, std::function<void(Multiplayer::ChatRejection)>> pendingRequests;

        std::mutex publishLock;
        std::optional<CheckpointContext> sentContext;
        std::uint64_t localActionSequence = 0;
        // The pose last sent on sentPoseSocket; the server keeps the same per connection.
        std::weak_ptr<ix::WebSocket> sentPoseSocket;
        std::optional<QuantizedSkeletonPose> sentPose;
        std::optional<QuantizedFacePose> sentFace;

        std::mutex attemptLock;
        Config::ServerAddress attemptAddress;
        std::string attemptDisplayName;
        std::optional<Refusal> refusal;
        std::string welcomedServer;

        std::mutex vanishLock;
        std::string helloServer;

        std::mutex socketLock;
        std::shared_ptr<ix::WebSocket> socket;

        Config::ServerAddress GetAttemptAddress()
        {
            const std::scoped_lock lock{ attemptLock };
            return attemptAddress;
        }

        std::shared_ptr<ix::WebSocket> GetSocket()
        {
            const std::scoped_lock lock{ socketLock };
            return socket;
        }

        void SendOn(const std::shared_ptr<ix::WebSocket>& a_socket, const std::string& a_message)
        {
            if (a_message.empty())
            {
                logs::error("Could not encode a message for the server");
                return;
            }
            if (a_socket)
            {
                PROFILE_SCOPE("WebSocket send");
                const auto info = a_socket->sendBinary(a_message);
                if (info.success)
                {
                    CountSentBytes(info.wireSize);
                }
            }
        }

        void Send(const std::string& a_message)
        {
            SendOn(GetSocket(), a_message);
        }

        // The caller sends a_skeleton and a_face on a_socket next, so that socket's server session
        // holds the same reference.
        void EncodeSentPoseLocked(
            const std::shared_ptr<ix::WebSocket>& a_socket, EncodedSkeletonPose& a_skeleton, EncodedFacePose& a_face)
        {
            const auto pose = ReadSkeletonPose(a_skeleton.view());
            if (!pose)
            {
                a_skeleton = {};
                a_face = {};
                return;
            }
            if (sentPoseSocket.owner_before(a_socket) || a_socket.owner_before(sentPoseSocket))
            {
                sentPoseSocket = a_socket;
                sentPose.reset();
                sentFace.reset();
            }
            a_skeleton = EncodeSkeletonPoseChange(*pose, sentPose ? &*sentPose : nullptr);
            sentPose = *pose;
            const auto face = a_face.empty() ? std::nullopt : ReadFacePose(a_face.view());
            a_face = face ? EncodeFacePoseChange(*face, sentFace ? &*sentFace : nullptr) : EncodedFacePose{};
            sentFace = face;
        }

        void SendHello(ix::WebSocket& a_socket)
        {
            const auto config = Config::Get();
            const auto server = ToServerKey(GetAttemptAddress());
            const auto token = SessionStore::Find(server);
            {
                const std::scoped_lock lock{ attemptLock };
                attemptDisplayName = config->connection.displayName;
            }
            const std::scoped_lock lock{ vanishLock };
            helloServer = server;
            std::vector<Multiplayer::SessionID> vanished;
            PlayerFilterStore::CopyVanished(server, vanished);
            if (vanished.size() > Multiplayer::kMaximumVanishedSessions)
            {
                logs::warn("Vanished {} players on {}; the server accepts {}, so the rest are shown", vanished.size(),
                    DescribeServer(server), Multiplayer::kMaximumVanishedSessions);
                vanished.resize(Multiplayer::kMaximumVanishedSessions);
            }
            const auto hello
                = Wire::EncodeHello(config->advanced.viewRadius, config->connection.displayName, token, vanished);
            if (hello.empty())
            {
                logs::error("Could not encode the hello for the server");
                return;
            }
            logs::debug("Sending hello: session={} vanished={}", token ? "kept" : "none, asking for a new one",
                vanished.size());
            if (const auto info = a_socket.sendBinary(hello); info.success)
            {
                CountSentBytes(info.wireSize);
            }
        }

        // The server closes a mismatch with the reason "protocol <server version>".
        Refusal MakeProtocolRefusal(std::string_view a_closeReason)
        {
            constexpr std::string_view kPrefix = "protocol ";
            const auto client = Wire::GetProtocolVersion();
            std::uint32_t server = 0;
            const auto* const end = a_closeReason.data() + a_closeReason.size();
            if (!a_closeReason.starts_with(kPrefix)
                || std::from_chars(a_closeReason.data() + kPrefix.size(), end, server).ptr != end)
            {
                logs::warn("Could not read the server's protocol version from \"{}\"; this client has {}", a_closeReason,
                    client);
                return Refusal{ RefusalReason::kClientOutdated };
            }
            logs::error("The server has protocol {}, this client has {}", server, client);
            return Refusal{ server < client ? RefusalReason::kServerOutdated : RefusalReason::kClientOutdated };
        }

        std::optional<Refusal> MakeRefusal(std::uint16_t a_closeCode, const std::string& a_closeReason)
        {
            switch (a_closeCode)
            {
                case kProtocolMismatchCloseCode:
                    return MakeProtocolRefusal(a_closeReason);
                case kDisplayNameTakenCloseCode:
                    return Refusal{ RefusalReason::kDisplayNameTaken };
                case kDisplayNameInvalidCloseCode:
                    return Refusal{ RefusalReason::kDisplayNameInvalid };
                case kSessionReplacedCloseCode:
                    return Refusal{ RefusalReason::kSessionReplaced };
                case kServerFullCloseCode:
                    return Refusal{ RefusalReason::kServerFull };
                case kTooManyNewSessionsCloseCode:
                    return Refusal{ RefusalReason::kTooManyNewSessions };
                case kAddressFullCloseCode:
                    return Refusal{ RefusalReason::kAddressFull };
                case kBannedCloseCode:
                    return Refusal{ RefusalReason::kBanned };
                case kKickedCloseCode:
                    return Refusal{ RefusalReason::kKicked };
                default:
                    return std::nullopt;
            }
        }

        void ClearRequests()
        {
            const std::scoped_lock lock{ requestsLock };
            pendingRequests.clear();
        }

        std::uint32_t RegisterRequest(std::function<void(Multiplayer::ChatRejection)> a_onAnswer)
        {
            const std::scoped_lock lock{ requestsLock };
            if (++lastRequestID == 0)
            {
                ++lastRequestID;
            }
            pendingRequests.insert_or_assign(lastRequestID, std::move(a_onAnswer));
            return lastRequestID;
        }

        void ForgetRemotePlayersLocked()
        {
            pendingTransforms.clear();
            latestReceivedSequences.clear();
            peerContexts.clear();
            pendingAppearances.clear();
            latestReceivedAppearanceRevisions.clear();
            pendingEquipment.clear();
            latestReceivedEquipmentRevisions.clear();
            pendingEffects.clear();
            latestReceivedEffectsRevisions.clear();
            pendingAnimationActions.clear();
            latestReceivedActionSequences.clear();
            pendingInspections.clear();
            pendingTradeEvents.clear();
            tradeEventsLost = false;
            pendingPartyEvents.clear();
            pendingHits.clear();
            pendingObjectDestructions.clear();
            pendingMechanismStates.clear();
            pendingSharedActorEvents.clear();
            pendingSharedActorActions = 0;
            sharedActorEventsLost = false;
            pendingExits.clear();
            pendingDisconnects.clear();
            receivedPoses.clear();
            unresolvedPoses.clear();
        }

        void ResetRoster(PeerSlot a_localSlot)
        {
            const std::scoped_lock lock{ rosterLock };
            roster.localPlayerID = a_localSlot;
            roster.players.clear();
            roster.roles.clear();
            nearbyPlayers.clear();
            rosterRevision.fetch_add(1, std::memory_order_acq_rel);
        }

        void MarkDisconnected()
        {
            VoiceTransport::Stop();
            {
                std::scoped_lock lock{ remoteChangesLock };
                connected.store(false, std::memory_order_release);
                attemptFailed.store(true, std::memory_order_release);
                ForgetRemotePlayersLocked();
            }
            ResetRoster(0);
            ClearRequests();
        }

        // Only on PeerEnter and PeerLeave, which also reset the server's pose reference.
        void ForgetRemoteWorldStateLocked(PeerSlot a_slot)
        {
            receivedPoses.erase(a_slot);
            unresolvedPoses.erase(a_slot);
            pendingTransforms.erase(a_slot);
            latestReceivedSequences.erase(a_slot);
            peerContexts.erase(a_slot);
            latestReceivedActionSequences.erase(a_slot);
            std::erase_if(pendingAnimationActions,
                [a_slot](const AnimationAction& a_action) { return a_action.playerID == a_slot; });
        }

        // Every received checkpoint, in order, whether or not it is accepted: the server's
        // reference moves with each pose it sends. A face travels only with a skeleton pose.
        void ResolvePoseLocked(PeerSlot a_slot, EncodedSkeletonPose& a_skeleton, EncodedFacePose& a_face)
        {
            if (a_skeleton.empty())
            {
                a_face = {};
                return;
            }
            const auto reference = receivedPoses.find(a_slot);
            const auto* previous = reference != receivedPoses.end() ? &reference->second : nullptr;
            const auto pose = ResolveSkeletonPose(a_skeleton.view(), previous ? &previous->skeleton : nullptr);
            const auto face = a_face.empty() ? std::nullopt
                                             : ResolveFacePose(a_face.view(),
                                                   previous && previous->face ? &*previous->face : nullptr);
            if (!pose || (!a_face.empty() && !face))
            {
                if (unresolvedPoses.insert(a_slot).second)
                {
                    logs::warn("Dropped an unresolvable skeleton pose of peer {}, and its next ones until one "
                               "resolves: layout={} size={} faceLayout={} faceSize={} reference={}",
                        a_slot, a_skeleton.bytes[0], a_skeleton.size, a_face.empty() ? 0 : a_face.bytes[0],
                        a_face.size, previous != nullptr);
                }
                // Later changes build on the pose this one would have given.
                if (reference != receivedPoses.end())
                {
                    receivedPoses.erase(reference);
                }
                a_skeleton = {};
                a_face = {};
                return;
            }
            receivedPoses.insert_or_assign(a_slot, ReceivedPose{ .skeleton = *pose, .face = face });
            unresolvedPoses.erase(a_slot);
            a_skeleton = EncodeSkeletonPose(*pose);
            a_face = face ? EncodeFacePose(*face) : EncodedFacePose{};
        }

        void AcceptCheckpointLocked(
            PeerSlot a_slot, const QuantizedCheckpoint& a_checkpoint, std::chrono::steady_clock::time_point a_received)
        {
            const auto context = peerContexts.find(a_slot);
            if (context == peerContexts.end())
            {
                logs::debug("Ignored a checkpoint of peer {} before its PeerEnter", a_slot);
                return;
            }
            const auto latest = latestReceivedSequences.find(a_slot);
            if (latest != latestReceivedSequences.end() && a_checkpoint.sequence <= latest->second)
            {
                logs::debug("Ignored stale checkpoint: player={} sequence={} newestSequence={}", a_slot,
                    static_cast<unsigned long long>(a_checkpoint.sequence),
                    static_cast<unsigned long long>(latest->second));
                return;
            }
            latestReceivedSequences.insert_or_assign(a_slot, a_checkpoint.sequence);
            pendingTransforms.insert_or_assign(a_slot,
                RemotePlayerTransform{ .playerID = a_slot,
                    .transform = Dequantize(a_checkpoint, context->second),
                    .received = a_received });
        }

        void AcceptAppearanceLocked(PeerSlot a_slot, Multiplayer::PlayerAppearance&& a_appearance)
        {
            const auto latest = latestReceivedAppearanceRevisions.find(a_slot);
            if (latest != latestReceivedAppearanceRevisions.end() && a_appearance.revision <= latest->second)
            {
                return;
            }
            latestReceivedAppearanceRevisions.insert_or_assign(a_slot, a_appearance.revision);
            pendingAppearances.insert_or_assign(
                a_slot, RemotePlayerAppearance{ .playerID = a_slot, .appearance = std::move(a_appearance) });
        }

        void AcceptEquipmentLocked(PeerSlot a_slot, Multiplayer::PlayerEquipment&& a_equipment)
        {
            const auto latest = latestReceivedEquipmentRevisions.find(a_slot);
            if (latest != latestReceivedEquipmentRevisions.end() && a_equipment.revision <= latest->second)
            {
                return;
            }
            latestReceivedEquipmentRevisions.insert_or_assign(a_slot, a_equipment.revision);
            pendingEquipment.insert_or_assign(
                a_slot, RemotePlayerEquipment{ .playerID = a_slot, .equipment = std::move(a_equipment) });
        }

        void AcceptEffectsLocked(PeerSlot a_slot, Multiplayer::PlayerEffects&& a_effects)
        {
            const auto latest = latestReceivedEffectsRevisions.find(a_slot);
            if (latest != latestReceivedEffectsRevisions.end() && a_effects.revision <= latest->second)
            {
                return;
            }
            latestReceivedEffectsRevisions.insert_or_assign(a_slot, a_effects.revision);
            pendingEffects.insert_or_assign(
                a_slot, RemotePlayerEffects{ .playerID = a_slot, .effects = std::move(a_effects) });
        }

        void OnWelcome(const Wire::Welcome& a_welcome)
        {
            // Kept even when the connection is closing: the session exists on the server and
            // holds its display name either way.
            auto server = ToServerKey(GetAttemptAddress());
            if (a_welcome.issuedToken)
            {
                SessionStore::Save(server, *a_welcome.issuedToken);
            }
            {
                const std::scoped_lock lock{ attemptLock };
                welcomedServer = std::move(server);
            }
            unsigned long long generation;
            {
                std::scoped_lock lock{ remoteChangesLock };
                if (closeRequested.load(std::memory_order_acquire))
                {
                    logs::info("Server welcomed a connection that is closing; ignoring it");
                    return;
                }
                ForgetRemotePlayersLocked();
                localSlot = a_welcome.slot;
                generation = connectionGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
                connected.store(true, std::memory_order_release);
            }
            ResetRoster(a_welcome.slot);
            {
                const std::scoped_lock lock{ publishLock };
                sentContext.reset();
                localActionSequence = 0;
            }
            logs::info(
                "Server welcomed this client as slot {}: session={} ({}) displayName=\"{}\" connectionGeneration={} "
                "voice={}",
                a_welcome.slot, static_cast<unsigned long long>(a_welcome.sessionID),
                a_welcome.issuedToken ? "new" : "resumed", a_welcome.displayName, generation, a_welcome.voice.has_value());
            if (a_welcome.voice)
            {
                VoiceTransport::Start(*a_welcome.voice, GetAttemptAddress().host);
            }
            else
            {
                VoiceTransport::Stop();
            }
        }

        void OnRequestAnswered(std::uint32_t a_requestID, Multiplayer::ChatRejection a_rejection)
        {
            std::function<void(Multiplayer::ChatRejection)> callback;
            {
                const std::scoped_lock lock{ requestsLock };
                const auto request = pendingRequests.find(a_requestID);
                if (request == pendingRequests.end())
                {
                    return;
                }
                callback = std::move(request->second);
                pendingRequests.erase(request);
            }
            callback(a_rejection);
        }

        void OnPeerStates(Wire::PeerStates& a_states)
        {
            const auto received = std::chrono::steady_clock::now();
            std::scoped_lock lock{ remoteChangesLock };
            for (auto& entry : a_states.entries)
            {
                ResolvePoseLocked(entry.slot, entry.checkpoint.skeleton, entry.checkpoint.face);
                if (entry.slot != localSlot)
                {
                    AcceptCheckpointLocked(entry.slot, entry.checkpoint, received);
                }
            }
        }

        void OnPeerEnter(Wire::PeerEnter&& a_enter)
        {
            logs::debug("Peer {} entered: cell={}|{:06X} worldspace={}|{:06X} sequence={} appearance={} equipment={}",
                a_enter.slot, a_enter.context.interiorCell.plugin, a_enter.context.interiorCell.localFormID,
                a_enter.context.worldspace.plugin, a_enter.context.worldspace.localFormID,
                static_cast<unsigned long long>(a_enter.state.sequence), a_enter.appearance.has_value(),
                a_enter.equipment.has_value());
            std::scoped_lock lock{ remoteChangesLock };
            pendingDisconnects.erase(a_enter.slot);
            ForgetRemoteWorldStateLocked(a_enter.slot);
            if (a_enter.appearance)
            {
                AcceptAppearanceLocked(a_enter.slot, std::move(*a_enter.appearance));
            }
            if (a_enter.equipment)
            {
                AcceptEquipmentLocked(a_enter.slot, std::move(*a_enter.equipment));
            }
            peerContexts.insert_or_assign(a_enter.slot, a_enter.context);
            ResolvePoseLocked(a_enter.slot, a_enter.state.skeleton, a_enter.state.face);
            AcceptCheckpointLocked(a_enter.slot, a_enter.state, std::chrono::steady_clock::now());
        }

        void OnPeerContext(const Wire::PeerContext& a_context)
        {
            std::scoped_lock lock{ remoteChangesLock };
            const auto previous = peerContexts.find(a_context.slot);
            if (previous == peerContexts.end())
            {
                logs::debug("Ignored the context of peer {} before its PeerEnter", a_context.slot);
                return;
            }
            if (a_context.context.graphEpoch < previous->second.graphEpoch)
            {
                logs::warn("Ignored peer context with a falling graph epoch: player={} epoch={} newestEpoch={}",
                    a_context.slot, static_cast<unsigned long long>(a_context.context.graphEpoch),
                    static_cast<unsigned long long>(previous->second.graphEpoch));
                return;
            }
            previous->second = a_context.context;
        }

        void OnPeerLeave(const Wire::PeerLeave& a_leave)
        {
            logs::debug("Peer {} left: reason={}", a_leave.slot, Wire::GetLeaveReasonName(a_leave.reason));
            std::scoped_lock lock{ remoteChangesLock };
            ForgetRemoteWorldStateLocked(a_leave.slot);
            if (a_leave.reason == Wire::LeaveReason::kDisconnected)
            {
                pendingAppearances.erase(a_leave.slot);
                latestReceivedAppearanceRevisions.erase(a_leave.slot);
                pendingEquipment.erase(a_leave.slot);
                latestReceivedEquipmentRevisions.erase(a_leave.slot);
                pendingEffects.erase(a_leave.slot);
                latestReceivedEffectsRevisions.erase(a_leave.slot);
                pendingExits.erase(a_leave.slot);
                pendingDisconnects.insert(a_leave.slot);
                return;
            }
            // Unlike a disconnect, a later message does not cancel the leave: the main-loop
            // pass must drop the old actor before a new checkpoint.
            pendingExits.insert(a_leave.slot);
        }

        void OnPeerAction(AnimationAction&& a_action)
        {
            std::scoped_lock lock{ remoteChangesLock };
            const auto latest = latestReceivedActionSequences.find(a_action.playerID);
            if (latest != latestReceivedActionSequences.end())
            {
                if (a_action.actionSequence <= latest->second)
                {
                    logs::debug("Animation sync ignored stale action: player={} actionSequence={} newestActionSequence={}",
                        a_action.playerID, static_cast<unsigned long long>(a_action.actionSequence),
                        static_cast<unsigned long long>(latest->second));
                    return;
                }
                if (a_action.actionSequence != latest->second + 1)
                {
                    logs::warn("Animation sync rejected action sequence gap: player={} expected={} received={}",
                        a_action.playerID, static_cast<unsigned long long>(latest->second + 1),
                        static_cast<unsigned long long>(a_action.actionSequence));
                    return;
                }
            }

            latestReceivedActionSequences.insert_or_assign(a_action.playerID, a_action.actionSequence);
            if (a_action.idle)
            {
                logs::debug("Idle sync received idle action: player={} event={} actionSequence={} graphEpoch={} "
                            "checkpointSequence={}",
                    a_action.playerID, *a_action.idle, static_cast<unsigned long long>(a_action.actionSequence),
                    static_cast<unsigned long long>(a_action.graphEpoch),
                    static_cast<unsigned long long>(a_action.checkpointSequence));
            }
            else if (a_action.beast != Multiplayer::BeastAction::kNone)
            {
                logs::debug("Shapeshift sync received beast action: player={} action={} actionSequence={} "
                            "graphEpoch={} checkpointSequence={}",
                    a_action.playerID, static_cast<unsigned>(a_action.beast),
                    static_cast<unsigned long long>(a_action.actionSequence),
                    static_cast<unsigned long long>(a_action.graphEpoch),
                    static_cast<unsigned long long>(a_action.checkpointSequence));
            }
            else if (a_action.shot)
            {
                logs::debug("Animation sync received shot: player={} pitch={:.3f} heading={:.3f} power={:.2f} "
                            "actionSequence={} graphEpoch={} checkpointSequence={}",
                    a_action.playerID, a_action.shot->pitch, a_action.shot->heading, a_action.shot->power,
                    static_cast<unsigned long long>(a_action.actionSequence),
                    static_cast<unsigned long long>(a_action.graphEpoch),
                    static_cast<unsigned long long>(a_action.checkpointSequence));
            }
            else
            {
                logs::debug(
                    "Animation sync received attack: player={} action={} power={} direction={} actionSequence={} "
                    "graphEpoch={} checkpointSequence={}",
                    a_action.playerID, GetAttackActionName(a_action.attack.action), a_action.attack.power,
                    GetPowerAttackDirectionName(a_action.attack.direction),
                    static_cast<unsigned long long>(a_action.actionSequence),
                    static_cast<unsigned long long>(a_action.graphEpoch),
                    static_cast<unsigned long long>(a_action.checkpointSequence));
            }
            pendingAnimationActions.push_back(std::move(a_action));
        }

        void OnChatMessage(Multiplayer::ChatMessage&& a_message)
        {
            // Compared here, since the slot belongs to the connection the message arrived on.
            a_message.outgoing = a_message.sender.playerID == localSlot;
            std::scoped_lock lock{ chatMessagesLock };
            if (pendingChatMessages.size() >= kMaximumPendingChatMessages)
            {
                pendingChatMessages.pop_front();
            }
            pendingChatMessages.push_back(std::move(a_message));
        }

        void OnTradeEvent(Multiplayer::TradeEvent&& a_event)
        {
            std::scoped_lock lock{ remoteChangesLock };
            if (auto* invite = std::get_if<Multiplayer::TradeInvite>(&a_event))
            {
                // Compared here, since the slot belongs to the connection the message arrived on.
                invite->outgoing = invite->sender.playerID == localSlot;
            }
            if (pendingTradeEvents.size() >= kMaximumPendingTradeEvents)
            {
                // A trade's messages only make sense in order, so the trade ends instead.
                logs::warn("Dropped {} queued trade messages", pendingTradeEvents.size());
                pendingTradeEvents.clear();
                tradeEventsLost = true;
            }
            pendingTradeEvents.push_back(std::move(a_event));
        }

        void OnPartyEvent(Multiplayer::PartyEvent&& a_event)
        {
            std::scoped_lock lock{ remoteChangesLock };
            if (auto* invite = std::get_if<Multiplayer::PartyInvite>(&a_event))
            {
                // Compared here, since the slot belongs to the connection the message arrived on.
                invite->outgoing = invite->sender.playerID == localSlot;
            }
            if (pendingPartyEvents.size() >= kMaximumPendingPartyEvents)
            {
                logs::warn("Dropped the oldest queued party message");
                pendingPartyEvents.pop_front();
            }
            pendingPartyEvents.push_back(std::move(a_event));
        }

        // A newer state of an actor replaces the older one; the batch keeps the newer time.
        static void MergeSharedActorStates(
            Multiplayer::SharedActorStates& a_older, Multiplayer::SharedActorStates&& a_newer)
        {
            for (auto& state : a_newer.actors)
            {
                const auto older = std::ranges::find(a_older.actors, state.id, &Multiplayer::SharedActorState::id);
                if (older != a_older.actors.end())
                {
                    *older = std::move(state);
                }
                else
                {
                    a_older.actors.push_back(std::move(state));
                }
            }
            a_older.sampleTime = a_newer.sampleTime;
            a_older.paused = a_newer.paused;
        }

        void OnSharedActorEvent(Multiplayer::SharedActorEvent&& a_event)
        {
            std::scoped_lock lock{ remoteChangesLock };
            if (auto* states = std::get_if<Multiplayer::SharedActorStates>(&a_event))
            {
                // The batches of up to five rosters alternate, so the newest event of this one is looked for.
                const auto last = std::ranges::find_if(pendingSharedActorEvents.rbegin(),
                    pendingSharedActorEvents.rend(), [states](const Multiplayer::SharedActorEvent& a_pending) {
                        return std::visit([](const auto& a_value) { return a_value.epoch; }, a_pending)
                            == states->epoch;
                    });
                auto* older = last != pendingSharedActorEvents.rend()
                    ? std::get_if<Multiplayer::SharedActorStates>(std::addressof(*last))
                    : nullptr;
                if (older)
                {
                    MergeSharedActorStates(*older, std::move(*states));
                    return;
                }
            }
            if (std::holds_alternative<Multiplayer::SharedActorActions>(a_event))
            {
                if (pendingSharedActorActions >= kMaximumPendingSharedActorActions)
                {
                    // Log throttling only.
                    if (++droppedSharedActorActions == 1 || droppedSharedActorActions % 100 == 0)
                    {
                        logs::debug("Dropped queued shared actor graph events: count={}", droppedSharedActorActions);
                    }
                    return;
                }
                ++pendingSharedActorActions;
            }
            if (pendingSharedActorEvents.size() >= kMaximumPendingSharedActorEvents)
            {
                // The roster cannot be rebuilt from what is left, so the mirror starts over.
                logs::warn("Dropped {} queued shared actor messages", pendingSharedActorEvents.size());
                pendingSharedActorEvents.clear();
                pendingSharedActorActions = 0;
                sharedActorEventsLost = true;
            }
            pendingSharedActorEvents.push_back(std::move(a_event));
        }

        void OnHit(Multiplayer::Hit&& a_hit)
        {
            const auto received = std::chrono::steady_clock::now();
            std::scoped_lock lock{ remoteChangesLock };
            if (pendingHits.size() >= kMaximumPendingHits)
            {
                logs::warn("Dropped the oldest queued hit");
                pendingHits.pop_front();
            }
            pendingHits.push_back(ReceivedHit{ .hit = std::move(a_hit), .received = received });
        }

        void OnObjectDestruction(Multiplayer::ObjectDestruction&& a_destruction)
        {
            std::scoped_lock lock{ remoteChangesLock };
            if (pendingObjectDestructions.size() >= kMaximumPendingObjectDestructions)
            {
                logs::warn("Dropped the oldest queued object destruction");
                pendingObjectDestructions.pop_front();
            }
            pendingObjectDestructions.push_back(std::move(a_destruction));
        }

        void OnMechanismState(Multiplayer::MechanismState&& a_state)
        {
            std::scoped_lock lock{ remoteChangesLock };
            if (pendingMechanismStates.size() >= kMaximumPendingMechanismStates)
            {
                logs::warn("Dropped the oldest queued mechanism state");
                pendingMechanismStates.pop_front();
            }
            pendingMechanismStates.push_back(std::move(a_state));
        }

        void OnRosterChange(Wire::RosterChange&& a_change)
        {
            logs::debug("Roster changed: joined={} left={}", a_change.joined.size(), a_change.left);
            const std::scoped_lock lock{ rosterLock };
            if (a_change.left != 0)
            {
                std::erase_if(roster.players,
                    [&](const Multiplayer::PlayerIdentity& a_player) { return a_player.playerID == a_change.left; });
                std::erase(nearbyPlayers, a_change.left);
            }
            for (auto& joined : a_change.joined)
            {
                const auto known
                    = std::ranges::find(roster.players, joined.playerID, &Multiplayer::PlayerIdentity::playerID);
                if (known != roster.players.end())
                {
                    known->name = std::move(joined.name);
                    known->role = joined.role;
                }
                else
                {
                    roster.players.push_back(std::move(joined));
                }
            }
            rosterRevision.fetch_add(1, std::memory_order_acq_rel);
        }

        void OnRoles(Wire::RoleList&& a_list)
        {
            logs::debug("Roles changed: count={}", a_list.roles.size());
            const std::scoped_lock lock{ rosterLock };
            roster.roles = std::move(a_list.roles);
            rosterRevision.fetch_add(1, std::memory_order_acq_rel);
        }

        void OnNearbyPlayersChange(const Wire::NearbyPlayersChange& a_change)
        {
            logs::debug("Nearby players changed: joined={} left={}", a_change.joined.size(), a_change.left.size());
            const std::scoped_lock lock{ rosterLock };
            std::erase_if(nearbyPlayers, [&](PeerSlot a_slot) { return std::ranges::contains(a_change.left, a_slot); });
            for (const auto slot : a_change.joined)
            {
                if (const auto at = std::ranges::lower_bound(nearbyPlayers, slot); at == nearbyPlayers.end() || *at != slot)
                {
                    nearbyPlayers.insert(at, slot);
                }
            }
        }

        void Dispatch(Wire::ServerMessage&& a_message)
        {
            if (const auto* welcome = std::get_if<Wire::Welcome>(&a_message))
            {
                OnWelcome(*welcome);
                return;
            }
            if (!connected.load(std::memory_order_acquire))
            {
                return;
            }
            std::visit(
                [](auto&& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Wire::ChatResult>)
                    {
                        OnRequestAnswered(a_value.requestID, a_value.rejection);
                    }
                    else if constexpr (std::is_same_v<T, Wire::Pong>)
                    {
                        OnRequestAnswered(a_value.requestID, Multiplayer::ChatRejection::kNone);
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerStates>)
                    {
                        OnPeerStates(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerEnter>)
                    {
                        OnPeerEnter(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerContext>)
                    {
                        OnPeerContext(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerLeave>)
                    {
                        OnPeerLeave(a_value);
                    }
                    else if constexpr (std::is_same_v<T, AnimationAction>)
                    {
                        OnPeerAction(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerAppearance>)
                    {
                        std::scoped_lock lock{ remoteChangesLock };
                        AcceptAppearanceLocked(a_value.slot, std::move(a_value.appearance));
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerEquipment>)
                    {
                        std::scoped_lock lock{ remoteChangesLock };
                        AcceptEquipmentLocked(a_value.slot, std::move(a_value.equipment));
                    }
                    else if constexpr (std::is_same_v<T, Wire::PeerEffects>)
                    {
                        std::scoped_lock lock{ remoteChangesLock };
                        AcceptEffectsLocked(a_value.slot, std::move(a_value.effects));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::ChatMessage>)
                    {
                        OnChatMessage(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Wire::RosterChange>)
                    {
                        OnRosterChange(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Wire::RoleList>)
                    {
                        OnRoles(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Wire::NearbyPlayersChange>)
                    {
                        OnNearbyPlayersChange(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PlayerInspection>)
                    {
                        std::scoped_lock lock{ remoteChangesLock };
                        pendingInspections.insert_or_assign(a_value.playerID, std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::TradeEvent>)
                    {
                        OnTradeEvent(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyEvent>)
                    {
                        OnPartyEvent(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::Hit>)
                    {
                        OnHit(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::SharedActorEvent>)
                    {
                        OnSharedActorEvent(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::ObjectDestruction>)
                    {
                        OnObjectDestruction(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::MechanismState>)
                    {
                        OnMechanismState(std::move(a_value));
                    }
                },
                std::move(a_message));
        }

        PROFILE_HOOK_COUNTER(s_serverMessageProfile, "server messages");

        void OnSocketMessage(const ix::WebSocketMessagePtr& a_message)
        {
            switch (a_message->type)
            {
                case ix::WebSocketMessageType::Open:
                {
                    PROFILE_THREAD_NAME("Server connection");
                    transportOpen.store(true, std::memory_order_release);
                    logs::debug("WebSocket connected");
                    if (const auto current = GetSocket())
                    {
                        SendHello(*current);
                    }
                    break;
                }
                case ix::WebSocketMessageType::Message:
                {
                    PROFILE_SCOPE("Server message");
                    PROFILE_HOOK(s_serverMessageProfile);
                    PROFILE_ALLOCATIONS("server message");
                    PROFILE_PLOT("Server message bytes", a_message->wireSize);
                    CountReceivedBytes(a_message->wireSize);
                    if (!a_message->binary)
                    {
                        logs::warn("Ignored a text message from the server");
                        break;
                    }
                    // One decoder per transport thread; the socket has one.
                    static thread_local Wire::Decoder decoder;
                    const auto& data = a_message->str;
                    auto decoded = decoder.Decode(std::as_bytes(std::span{ data.data(), data.size() }));
                    if (!decoded)
                    {
                        logs::warn("Ignored a malformed server message: {}", decoded.error());
                        // It may have carried poses the server now builds on.
                        std::scoped_lock lock{ remoteChangesLock };
                        receivedPoses.clear();
                        break;
                    }
                    Dispatch(std::move(*decoded));
                    break;
                }
                case ix::WebSocketMessageType::Close:
                {
                    transportOpen.store(false, std::memory_order_release);
                    const auto& close = a_message->closeInfo;
                    if (auto refused = MakeRefusal(close.code, close.reason))
                    {
                        logs::error("Server refused this client: code={} reason={}", close.code, close.reason);
                        const std::scoped_lock lock{ attemptLock };
                        refusal = std::move(refused);
                    }
                    MarkDisconnected();
                    logs::info("WebSocket closed: code={} reason={} remote={}; forgetting remote players", close.code,
                        close.reason, close.remote);
                    break;
                }
                case ix::WebSocketMessageType::Error:
                    transportOpen.store(false, std::memory_order_release);
                    MarkDisconnected();
                    logs::warn("Could not connect to {}: {} (http status {})",
                        DescribeServer(ToServerKey(GetAttemptAddress())), a_message->errorInfo.reason,
                        a_message->errorInfo.http_status);
                    break;
                default:
                    break;
            }
        }

        void StopSocket()
        {
            {
                const std::scoped_lock lock{ vanishLock };
                helloServer.clear();
            }
            std::shared_ptr<ix::WebSocket> old;
            {
                const std::scoped_lock lock{ socketLock };
                old = std::exchange(socket, nullptr);
            }
            if (old)
            {
                old->stop();
            }
            transportOpen.store(false, std::memory_order_release);
        }

        void OpenSocket()
        {
            // ConnectionMonitor opens none without an address; one removed since then fails to connect.
            const auto address = Config::GetServerAddress(*Config::Get()).value_or(Config::ServerAddress{});
            {
                const std::scoped_lock lock{ attemptLock };
                attemptAddress = address;
            }
            auto next = std::make_shared<ix::WebSocket>();
            next->setUrl(ToWebSocketURL(address));
            // ConnectionMonitor owns every retry.
            next->disableAutomaticReconnection();
            next->setPerMessageDeflateOptions(ix::WebSocketPerMessageDeflateOptions(false));
            next->setHandshakeTimeout(kHandshakeTimeoutSeconds);
            // IXWebSocket answers the server's pings on its own thread, so the client sends none. Not 0:
            // IXWebSocket polls an open socket with the interval as its timeout, and 0 spins its thread.
            next->setPingInterval(-1);
            next->setOnMessageCallback(OnSocketMessage);
            {
                const std::scoped_lock lock{ socketLock };
                socket = next;
            }
            logs::debug("Opening WebSocket connection");
            next->start();
        }
    }

    void Initialize()
    {
        static std::once_flag initializeOnce;
        std::call_once(initializeOnce, [] {
            if (!ix::initNetSystem())
            {
                logs::error("Could not initialize the network system");
            }
        });
    }

    bool IsConnected()
    {
        return connected.load(std::memory_order_acquire);
    }

    bool IsTransportOpen()
    {
        return transportOpen.load(std::memory_order_acquire);
    }

    std::uint64_t GetConnectionGeneration()
    {
        return connectionGeneration.load(std::memory_order_acquire);
    }

    void PublishLocalWorldEnter()
    {
        if (!IsConnected())
        {
            return;
        }
        {
            const std::scoped_lock lock{ publishLock };
            sentContext.reset();
        }
        Send(Wire::EncodeEnter());
    }

    void PublishLocalWorldExit()
    {
        if (IsConnected())
        {
            Send(Wire::EncodeExit());
        }
    }

    void PublishLocalPlayerTransform(const PlayerTransform& a_transform)
    {
        PROFILE_FUNCTION();
        if (!IsConnected())
        {
            return;
        }
        const auto context = GetCheckpointContext(a_transform);
        bool contextChanged = false;
        {
            const std::scoped_lock lock{ publishLock };
            if (sentContext != context)
            {
                sentContext = context;
                contextChanged = true;
            }
        }
        if (contextChanged)
        {
            logs::debug(
                "Publishing context: cell={}|{:06X} worldspace={}|{:06X} location={}|{:06X} graphEpoch={} "
                "furniture={}:{:06X} shapeshift={} idle={}",
                context.interiorCell.plugin, context.interiorCell.localFormID, context.worldspace.plugin,
                context.worldspace.localFormID, context.location.plugin, context.location.localFormID,
                static_cast<unsigned long long>(context.graphEpoch),
                context.furniture.plugin, context.furniture.localFormID,
                Multiplayer::GetShapeshiftName(context.shapeshift),
                context.idle ? std::string_view{ *context.idle } : std::string_view{ "-" });
            Send(Wire::EncodeContext(context));
        }
        auto checkpoint = Quantize(a_transform);
        const auto current = GetSocket();
        if (!checkpoint.skeleton.empty())
        {
            const std::scoped_lock lock{ publishLock };
            EncodeSentPoseLocked(current, checkpoint.skeleton, checkpoint.face);
        }
        else
        {
            checkpoint.face = {};
        }
        SendOn(current, Wire::EncodeCheckpoint(checkpoint));
    }

    void PublishLocalAppearance(const Multiplayer::PlayerAppearance& a_appearance)
    {
        PROFILE_FUNCTION();
        if (IsConnected() && Multiplayer::IsValidAppearance(a_appearance))
        {
            Send(Wire::EncodeAppearance(a_appearance));
        }
    }

    void PublishLocalEquipment(const Multiplayer::PlayerEquipment& a_equipment)
    {
        PROFILE_FUNCTION();
        if (IsConnected() && Multiplayer::IsValidEquipment(a_equipment))
        {
            Send(Wire::EncodeEquipment(a_equipment));
        }
    }

    void PublishLocalEffects(const Multiplayer::PlayerEffects& a_effects)
    {
        PROFILE_FUNCTION();
        if (IsConnected() && Multiplayer::IsValidEffects(a_effects))
        {
            Send(Wire::EncodeEffects(a_effects));
        }
    }

    void PublishLocalAttack(const Attack& a_attack, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence)
    {
        PROFILE_FUNCTION();
        if (!IsConnected() || a_graphEpoch == 0 || a_checkpointSequence == 0)
        {
            return;
        }
        std::uint64_t actionSequence;
        {
            const std::scoped_lock lock{ publishLock };
            actionSequence = ++localActionSequence;
        }
        logs::debug(
            "Animation sync publishing attack: action={} power={} direction={} actionSequence={} graphEpoch={} "
            "checkpointSequence={}",
            GetAttackActionName(a_attack.action), a_attack.power, GetPowerAttackDirectionName(a_attack.direction),
            static_cast<unsigned long long>(actionSequence), static_cast<unsigned long long>(a_graphEpoch),
            static_cast<unsigned long long>(a_checkpointSequence));
        Send(Wire::EncodeAction(actionSequence, a_graphEpoch, a_checkpointSequence, a_attack));
    }

    void PublishLocalBeastAction(
        Multiplayer::BeastAction a_action, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence)
    {
        PROFILE_FUNCTION();
        if (!IsConnected() || a_graphEpoch == 0 || a_checkpointSequence == 0)
        {
            return;
        }
        std::uint64_t actionSequence;
        {
            const std::scoped_lock lock{ publishLock };
            actionSequence = ++localActionSequence;
        }
        logs::debug("Shapeshift sync publishing beast action: action={} actionSequence={} graphEpoch={} "
                    "checkpointSequence={}",
            static_cast<unsigned>(a_action), static_cast<unsigned long long>(actionSequence),
            static_cast<unsigned long long>(a_graphEpoch), static_cast<unsigned long long>(a_checkpointSequence));
        Send(Wire::EncodeBeastAction(actionSequence, a_graphEpoch, a_checkpointSequence, a_action));
    }

    void PublishLocalIdleAction(
        std::string_view a_event, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence)
    {
        PROFILE_FUNCTION();
        if (!IsConnected() || a_graphEpoch == 0 || a_checkpointSequence == 0)
        {
            return;
        }
        std::uint64_t actionSequence;
        {
            const std::scoped_lock lock{ publishLock };
            actionSequence = ++localActionSequence;
        }
        logs::debug("Idle sync publishing idle action: event={} actionSequence={} graphEpoch={} checkpointSequence={}",
            a_event, static_cast<unsigned long long>(actionSequence), static_cast<unsigned long long>(a_graphEpoch),
            static_cast<unsigned long long>(a_checkpointSequence));
        Send(Wire::EncodeIdleAction(actionSequence, a_graphEpoch, a_checkpointSequence, a_event));
    }

    void PublishLocalPowerAction(
        const Multiplayer::FormReference& a_power, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence)
    {
        PROFILE_FUNCTION();
        // An unencodable power would leave a gap in the action sequence.
        if (!IsConnected() || a_graphEpoch == 0 || a_checkpointSequence == 0 || a_power.IsEmpty()
            || !Multiplayer::IsValidFormReference(a_power, false))
        {
            return;
        }
        std::uint64_t actionSequence;
        {
            const std::scoped_lock lock{ publishLock };
            actionSequence = ++localActionSequence;
        }
        logs::debug("Voice sync publishing power action: power={}|{:06X} actionSequence={} graphEpoch={} "
                    "checkpointSequence={}",
            a_power.plugin, a_power.localFormID, static_cast<unsigned long long>(actionSequence),
            static_cast<unsigned long long>(a_graphEpoch), static_cast<unsigned long long>(a_checkpointSequence));
        Send(Wire::EncodePowerAction(actionSequence, a_graphEpoch, a_checkpointSequence, a_power));
    }

    void PublishLocalShotAction(
        const Multiplayer::Shot& a_shot, std::uint64_t a_graphEpoch, std::uint64_t a_checkpointSequence)
    {
        PROFILE_FUNCTION();
        if (!IsConnected() || a_graphEpoch == 0 || a_checkpointSequence == 0)
        {
            return;
        }
        std::uint64_t actionSequence;
        {
            const std::scoped_lock lock{ publishLock };
            actionSequence = ++localActionSequence;
        }
        logs::debug("Animation sync publishing shot: pitch={:.3f} heading={:.3f} power={:.2f} "
                    "origin=({:.0f},{:.0f},{:.0f}) actionSequence={} graphEpoch={} checkpointSequence={}",
            a_shot.pitch, a_shot.heading, a_shot.power, a_shot.origin.x, a_shot.origin.y, a_shot.origin.z,
            static_cast<unsigned long long>(actionSequence),
            static_cast<unsigned long long>(a_graphEpoch), static_cast<unsigned long long>(a_checkpointSequence));
        Send(Wire::EncodeShotAction(actionSequence, a_graphEpoch, a_checkpointSequence, a_shot));
    }

    bool PublishChatMessage(Multiplayer::ChatChannel a_channel, PeerSlot a_recipient, std::string_view a_text,
        std::function<void(Multiplayer::ChatRejection)> a_onRejected)
    {
        if (!IsConnected())
        {
            return false;
        }
        const auto requestID
            = RegisterRequest([onRejected = std::move(a_onRejected)](Multiplayer::ChatRejection a_rejection) {
                  if (a_rejection == Multiplayer::ChatRejection::kNone)
                  {
                      return;
                  }
                  logs::debug("Server rejected chat message: {}", Multiplayer::GetChatRejectionName(a_rejection));
                  onRejected(a_rejection);
              });
        Send(Wire::EncodeChat(requestID, a_channel, a_recipient, a_text));
        return true;
    }

    void PublishVanish(std::string_view a_server, Multiplayer::SessionID a_session, bool a_vanished)
    {
        const std::scoped_lock lock{ vanishLock };
        if (!helloServer.empty() && helloServer == a_server)
        {
            Send(Wire::EncodeVanish(a_session, a_vanished));
        }
    }

    bool RequestInspection(PeerSlot a_playerID)
    {
        if (!IsConnected())
        {
            return false;
        }
        Send(Wire::EncodeInspect(a_playerID));
        return true;
    }

    bool PublishPartyRequest(PeerSlot a_playerID, const Multiplayer::PartySettings& a_settings)
    {
        if (!IsConnected())
        {
            return false;
        }
        Send(Wire::EncodePartyRequest(a_playerID, a_settings));
        return true;
    }

    void PublishPartyAnswer(Multiplayer::PartyInviteID a_invite, bool a_accept)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyAnswer(a_invite, a_accept));
        }
    }

    void PublishPartyLeave()
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyLeave());
        }
    }

    void PublishPartyKick(Multiplayer::SessionID a_session)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyKick(a_session));
        }
    }

    void PublishPartyVitals(std::uint16_t a_health, std::uint32_t a_maximumHealth)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyVitals(a_health, a_maximumHealth));
        }
    }

    void PublishPartySettings(const Multiplayer::PartySettings& a_settings)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartySettings(a_settings));
        }
    }

    void PublishPartyEnvironment(const Multiplayer::PartyEnvironment& a_environment)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyEnvironment(a_environment));
        }
    }

    void PublishPartyTeleport(Multiplayer::SessionID a_session)
    {
        if (IsConnected())
        {
            Send(Wire::EncodePartyTeleport(a_session));
        }
    }

    void PublishHit(const Multiplayer::Hit& a_hit)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeHit(a_hit));
        }
    }

    void PublishObjectDestruction(const Multiplayer::ObjectDestruction& a_destruction)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeObjectDestruction(a_destruction));
        }
    }

    void PublishMechanismState(const Multiplayer::MechanismState& a_state)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeMechanismState(a_state));
        }
    }

    void PublishSharedActorInfo(const Multiplayer::SharedActorInfo& a_info)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeSharedActorInfo(a_info));
        }
    }

    void PublishSharedActorRemove(const Multiplayer::SharedActorRemove& a_remove)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeSharedActorRemove(a_remove));
        }
    }

    void PublishSharedActorStates(const Multiplayer::SharedActorStates& a_states)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeSharedActorStates(a_states));
        }
    }

    void PublishSharedActorActions(const Multiplayer::SharedActorActions& a_actions)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeSharedActorActions(a_actions));
        }
    }

    bool PublishTradeRequest(PeerSlot a_playerID)
    {
        if (!IsConnected())
        {
            return false;
        }
        Send(Wire::EncodeTradeRequest(a_playerID));
        return true;
    }

    void PublishTradeAnswer(Multiplayer::TradeID a_trade, bool a_accept)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradeAnswer(a_trade, a_accept));
        }
    }

    void PublishTradeOffer(const Multiplayer::TradeOffer& a_offer)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradeOffer(a_offer));
        }
    }

    void PublishTradeReport(const Multiplayer::TradeReport& a_report)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradeReport(a_report));
        }
    }

    void PublishTradePluginQuery(const Multiplayer::TradePluginQuery& a_query)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradePluginQuery(a_query));
        }
    }

    void PublishTradePluginReply(const Multiplayer::TradePluginReply& a_reply)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradePluginReply(a_reply));
        }
    }

    void PublishTradeAccept(const Multiplayer::TradeAcceptance& a_acceptance)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradeAccept(a_acceptance));
        }
    }

    void PublishTradeCancel(Multiplayer::TradeID a_trade, Multiplayer::TradeCloseReason a_reason)
    {
        if (IsConnected())
        {
            Send(Wire::EncodeTradeCancel(a_trade, a_reason));
        }
    }

    std::string GetServerKey()
    {
        {
            const std::scoped_lock lock{ attemptLock };
            if (!welcomedServer.empty())
            {
                return welcomedServer;
            }
        }
        const auto config = Config::Get();
        const auto address = Config::GetServerAddress(*config);
        return address ? ToServerKey(*address) : std::string{};
    }

    void EmitLatencyProbe(std::function<void()> a_onAcknowledged)
    {
        if (!IsConnected())
        {
            return;
        }
        const auto requestID = RegisterRequest(
            [onAcknowledged = std::move(a_onAcknowledged)](Multiplayer::ChatRejection) { onAcknowledged(); });
        Send(Wire::EncodePing(requestID));
    }

    void AbandonConnection()
    {
        logs::warn("Abandoning the connection to {}; forgetting remote players",
            DescribeServer(ToServerKey(GetAttemptAddress())));
        MarkDisconnected();
    }

    bool BeginReconnect()
    {
        if (reconnectWorkerRunning.exchange(true, std::memory_order_acq_rel))
        {
            return false;
        }
        closeRequested.store(false, std::memory_order_release);
        {
            const std::scoped_lock lock{ attemptLock };
            refusal.reset();
        }

        // Stopping a socket joins its thread and may wait on its close handshake.
        std::thread([] {
            try
            {
                StopSocket();
                attemptFailed.store(false, std::memory_order_release);
                OpenSocket();
            }
            catch (const std::exception& a_exception)
            {
                logs::error("Reconnect attempt threw: {}", a_exception.what());
                attemptFailed.store(true, std::memory_order_release);
            }
            reconnectWorkerRunning.store(false, std::memory_order_release);
        }).detach();
        return true;
    }

    bool BeginClose()
    {
        closeRequested.store(true, std::memory_order_release);
        MarkDisconnected();
        if (reconnectWorkerRunning.exchange(true, std::memory_order_acq_rel))
        {
            return false;
        }

        std::thread([] {
            try
            {
                StopSocket();
                logs::debug("Server connection closed on request");
            }
            catch (const std::exception& a_exception)
            {
                logs::error("Close threw: {}", a_exception.what());
            }
            reconnectWorkerRunning.store(false, std::memory_order_release);
        }).detach();
        return true;
    }

    bool DidReconnectAttemptFail()
    {
        return !reconnectWorkerRunning.load(std::memory_order_acquire) && attemptFailed.load(std::memory_order_acquire);
    }

    std::optional<Refusal> GetRefusal()
    {
        const std::scoped_lock lock{ attemptLock };
        return refusal;
    }

    RemotePlayerChanges DrainRemotePlayerChanges()
    {
        PROFILE_FUNCTION();
        RemotePlayerChanges changes;
        std::scoped_lock lock{ remoteChangesLock };

        // An abandoned transport may still deliver messages until it is replaced.
        if (!connected.load(std::memory_order_acquire))
        {
            ForgetRemotePlayersLocked();
        }

        changes.transforms.reserve(pendingTransforms.size());
        for (auto& entry : pendingTransforms)
        {
            changes.transforms.push_back(std::move(entry.second));
        }
        pendingTransforms.clear();

        changes.appearances.reserve(pendingAppearances.size());
        for (auto& entry : pendingAppearances)
        {
            changes.appearances.push_back(std::move(entry.second));
        }
        pendingAppearances.clear();

        changes.equipment.reserve(pendingEquipment.size());
        for (auto& entry : pendingEquipment)
        {
            changes.equipment.push_back(std::move(entry.second));
        }
        pendingEquipment.clear();

        changes.effects.reserve(pendingEffects.size());
        for (auto& entry : pendingEffects)
        {
            changes.effects.push_back(std::move(entry.second));
        }
        pendingEffects.clear();

        changes.animationActions.reserve(pendingAnimationActions.size());
        while (!pendingAnimationActions.empty())
        {
            changes.animationActions.push_back(std::move(pendingAnimationActions.front()));
            pendingAnimationActions.pop_front();
        }

        changes.inspections.reserve(pendingInspections.size());
        for (auto& entry : pendingInspections)
        {
            changes.inspections.push_back(std::move(entry.second));
        }
        pendingInspections.clear();

        changes.tradeEvents.reserve(pendingTradeEvents.size());
        for (auto& event : pendingTradeEvents)
        {
            changes.tradeEvents.push_back(std::move(event));
        }
        pendingTradeEvents.clear();
        changes.tradeEventsLost = std::exchange(tradeEventsLost, false);

        changes.partyEvents.reserve(pendingPartyEvents.size());
        for (auto& event : pendingPartyEvents)
        {
            changes.partyEvents.push_back(std::move(event));
        }
        pendingPartyEvents.clear();

        changes.hits.assign(std::make_move_iterator(pendingHits.begin()), std::make_move_iterator(pendingHits.end()));
        pendingHits.clear();

        changes.objectDestructions.assign(std::make_move_iterator(pendingObjectDestructions.begin()),
            std::make_move_iterator(pendingObjectDestructions.end()));
        pendingObjectDestructions.clear();

        changes.mechanismStates.assign(std::make_move_iterator(pendingMechanismStates.begin()),
            std::make_move_iterator(pendingMechanismStates.end()));
        pendingMechanismStates.clear();

        changes.sharedActorEvents.assign(
            std::make_move_iterator(pendingSharedActorEvents.begin()), std::make_move_iterator(pendingSharedActorEvents.end()));
        pendingSharedActorEvents.clear();
        pendingSharedActorActions = 0;
        changes.sharedActorEventsLost = std::exchange(sharedActorEventsLost, false);

        changes.exitedPlayerIDs.assign(pendingExits.begin(), pendingExits.end());
        pendingExits.clear();
        changes.disconnectedPlayerIDs.assign(pendingDisconnects.begin(), pendingDisconnects.end());
        pendingDisconnects.clear();

        changes.connectionGeneration = connectionGeneration.load(std::memory_order_acquire);
        changes.connected = connected.load(std::memory_order_acquire);
        return changes;
    }

    std::vector<Multiplayer::ChatMessage> DrainChatMessages()
    {
        std::vector<Multiplayer::ChatMessage> messages;
        std::scoped_lock lock{ chatMessagesLock };
        messages.reserve(pendingChatMessages.size());
        for (auto& message : pendingChatMessages)
        {
            messages.push_back(std::move(message));
        }
        pendingChatMessages.clear();
        return messages;
    }

    void CopyNearbyPlayers(std::vector<PeerSlot>& a_players)
    {
        const std::scoped_lock lock{ rosterLock };
        a_players.insert(a_players.end(), nearbyPlayers.begin(), nearbyPlayers.end());
    }

    bool CopyRosterIfChanged(std::uint64_t& a_revision, Multiplayer::Roster& a_roster)
    {
        if (rosterRevision.load(std::memory_order_acquire) == a_revision)
        {
            return false;
        }
        const std::scoped_lock lock{ rosterLock };
        a_revision = rosterRevision.load(std::memory_order_acquire);
        a_roster = roster;
        return true;
    }
}
