#include "sync/party/PartySync.h"
#include "actor/ActorHealth.h"
#include "actor/CombatIsolation.h"
#include "actor/EnemyHealthScale.h"
#include "actor/PlayerDown.h"
#include "config/PluginConfig.h"
#include "forms/LocationName.h"
#include "runtime/FrameTime.h"
#include "runtime/GameThread.h"
#include "runtime/PluginTime.h"
#include "runtime/Profiling.h"
#include "sync/chat/ChatRoster.h"
#include "sync/filters/PlayerFilters.h"
#include "sync/notices/Notices.h"
#include "text/Text.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace PartySync
{
    namespace
    {
        using Multiplayer::PartyChange;
        using Multiplayer::PartyInviteCloseReason;
        using Multiplayer::PlayerIdentity;
        using Text::ID;

        // A lost close or answer would otherwise keep an invitation or a request forever.
        constexpr float kInviteFallbackSeconds = kInviteSeconds + 5.0F;
        constexpr float kRequestFallbackSeconds = 10.0F;
        constexpr float kVitalsIntervalSeconds = 0.25F;
        constexpr std::uint16_t kVitalsStep = 5;
        constexpr std::size_t kMaximumCommands = 64;

        struct Command
        {
            enum class Kind : std::uint8_t
            {
                kInvite,
                kAnswer,
                kWithdraw,
                kLeave,
                kKick,
                kTeleport,
                kFriendlyFire,
                kSharedTime,
                kSharedWeather,
                kSharedEnemies,
                kEnemyHealth,
                kSharedMechanisms
            };

            Kind kind{ Kind::kInvite };
            PlayerIdentity player;
            bool accept{ false };
            std::uint8_t percent{ 0 };
        };

        struct Received
        {
            Multiplayer::PartyInviteID id{ 0 };
            PlayerIdentity sender;
            float waited{ 0.0F };
            // Kept until the server closes it, which tells whether joining worked.
            bool answered{ false };
        };

        struct Sent
        {
            Multiplayer::PartyInviteID id{ 0 };
            PlayerIdentity recipient;
            float waited{ 0.0F };
        };

        struct Request
        {
            PlayerIdentity player;
            float waited{ 0.0F };
        };

        // Overlay thread to game thread.
        std::mutex s_commandsLock;
        std::vector<Command> s_commands;

        // Game thread to overlay thread.
        std::mutex s_viewLock;
        View s_view;
        std::uint64_t s_viewRevision = 1;
        std::atomic_bool s_inParty{ false };
        std::atomic_bool s_hasInvitation{ false };

        // Game thread only.
        std::vector<Multiplayer::PartyEvent> s_events;
        bool s_connected = false;
        std::uint64_t s_connectionGeneration = 0;
        Multiplayer::PartyState s_party;
        // Parallel to s_party.members, resolved once per state.
        std::vector<std::optional<std::string>> s_locations;
        std::optional<Received> s_received;
        std::vector<Sent> s_sent;
        // Requests the server has not answered, oldest first, since a refusal names no player.
        std::deque<Request> s_requests;
        // The server whose party this client was in when its connection ended, so a party that
        // ended meanwhile is noticed on the reconnect.
        std::string s_awayServer;
        std::optional<std::uint16_t> s_sentHealth;
        std::uint32_t s_sentMaximumHealth = 0;
        float s_sinceVitals = kVitalsIntervalSeconds;
        std::uint32_t s_secondsLeft = 0;
        bool s_viewDirty = false;
        PartyTeleport::Block s_teleportBlock = PartyTeleport::Block::kNone;
        std::optional<Multiplayer::PartyEnvironment> s_leaderEnvironment;

        // The settings last sent and not yet answered by a state, so a second change before the
        // answer keeps the first.
        std::optional<Multiplayer::PartySettings> s_requestedSettings;

        std::string_view UnknownName()
        {
            return Text::Get(ID::kUnknownPlayer);
        }

        // The member's name from the party as it was before the change.
        std::string FindName(const Multiplayer::PartyState& a_party, Multiplayer::SessionID a_session)
        {
            const auto* member = a_party.FindMember(a_session);
            return member ? member->player.name : std::string{ UnknownName() };
        }

        void Post(ID a_id, std::string_view a_name)
        {
            Notices::Post(Text::Format(a_id, a_name));
        }

        void Post(ID a_id)
        {
            Notices::Post(std::string{ Text::Get(a_id) });
        }

        void PublishView()
        {
            View view;
            const auto local = ChatRoster::GetLocalSession();
            view.members.reserve(s_party.members.size());
            for (std::size_t index = 0; index < s_party.members.size(); ++index)
            {
                const auto& member = s_party.members[index];
                view.members.push_back(Member{ .player = member.player,
                    .health = static_cast<float>(member.health) / Multiplayer::kMaximumPartyHealth,
                    .maximumHealth = member.maximumHealth,
                    .level = member.level,
                    .race = member.race,
                    .location = s_locations[index],
                    .leader = member.player.session == s_party.leader,
                    .local = member.player.session == local });
            }
            view.localLeader = s_party.id != 0 && s_party.leader == local;
            view.friendlyFire = s_party.id != 0 ? s_party.friendlyFire : Multiplayer::FriendlyFire::kUnavailable;
            view.sharedTime = s_party.id != 0 && s_party.sharedTime;
            view.sharedWeather = s_party.id != 0 && s_party.sharedWeather;
            view.sharedEnemies = s_party.id != 0 && s_party.sharedEnemies;
            view.enemyHealth = s_party.enemyHealth;
            view.sharedMechanisms = s_party.id != 0 && s_party.sharedMechanisms;
            view.teleportBlock = s_teleportBlock;
            if (s_received && !s_received->answered)
            {
                view.invitation
                    = Invitation{ .id = s_received->id, .sender = s_received->sender, .secondsLeft = s_secondsLeft };
            }
            view.invited.reserve(s_sent.size());
            for (const auto& sent : s_sent)
            {
                view.invited.push_back(sent.recipient);
            }
            s_inParty.store(s_party.id != 0, std::memory_order_release);
            CombatIsolation::SetInParty(s_party.id != 0);
            EnemyHealthScale::SetFactor(view.localLeader ? Multiplayer::GetEnemyHealthFactor(s_party) : 1.0F);
            s_hasInvitation.store(view.invitation.has_value(), std::memory_order_release);
            const std::scoped_lock lock{ s_viewLock };
            s_view = std::move(view);
            ++s_viewRevision;
        }

        void ClearParty()
        {
            s_party = {};
            s_locations.clear();
            s_sentHealth.reset();
            s_leaderEnvironment.reset();
            s_requestedSettings.reset();
            PartyTeleport::Forget();
            s_viewDirty = true;
        }

        void ForgetConnection()
        {
            if (s_party.id != 0)
            {
                s_awayServer = Network::GetServerKey();
                logs::info("Party {} kept on the server while the connection is down", s_party.id);
            }
            ClearParty();
            s_received.reset();
            s_sent.clear();
            s_requests.clear();
            s_events.clear();
        }

        std::optional<Request> TakeRequest(Multiplayer::PeerSlot a_recipient)
        {
            if (s_requests.empty())
            {
                return std::nullopt;
            }
            auto found = std::ranges::find(s_requests, a_recipient,
                [](const Request& a_request) { return a_request.player.playerID; });
            if (found == s_requests.end())
            {
                found = s_requests.begin();
            }
            auto request = *found;
            s_requests.erase(found);
            return request;
        }

        void OnInvite(const Multiplayer::PartyInvite& a_invite)
        {
            if (a_invite.outgoing)
            {
                static_cast<void>(TakeRequest(a_invite.recipient.playerID));
                std::erase_if(s_sent, [&](const Sent& a_sent) { return a_sent.id == a_invite.id; });
                s_sent.push_back(Sent{ .id = a_invite.id, .recipient = a_invite.recipient });
                Post(ID::kPartyInviteSent, a_invite.recipient.name);
                s_viewDirty = true;
                return;
            }
            // A muted player's invitation goes unanswered and expires for its sender, as a trade's does.
            if (PlayerFilters::IsMuted(a_invite.sender.session))
            {
                logs::debug("Ignored a party invitation from muted {}", a_invite.sender.name);
                return;
            }
            if (s_received)
            {
                logs::warn("Party invitation {} from {} replaces {} from {}", a_invite.id, a_invite.sender.name,
                    s_received->id, s_received->sender.name);
            }
            s_received = Received{ .id = a_invite.id, .sender = a_invite.sender };
            s_viewDirty = true;
        }

        void OnRefusal(PartyInviteCloseReason a_reason)
        {
            const auto request = TakeRequest(0);
            const std::string name = request ? request->player.name : std::string{ UnknownName() };
            logs::debug("Party request for {} refused: {}", name, Multiplayer::GetPartyInviteCloseReasonName(a_reason));
            switch (a_reason)
            {
                case PartyInviteCloseReason::kFull:
                    Post(ID::kPartyFull);
                    break;
                default:
                    Post(ID::kPartyInviteUnavailable, name);
                    break;
            }
        }

        void OnSentClosed(const Sent& a_sent, PartyInviteCloseReason a_reason)
        {
            const auto& name = a_sent.recipient.name;
            switch (a_reason)
            {
                case PartyInviteCloseReason::kDeclined:
                    Post(ID::kPartyInviteDeclined, name);
                    break;
                case PartyInviteCloseReason::kExpired:
                    Post(ID::kPartyInviteNoAnswer, name);
                    break;
                case PartyInviteCloseReason::kFull:
                    Post(ID::kPartyFull);
                    break;
                case PartyInviteCloseReason::kDisconnected:
                    Post(ID::kPartyInviteDisconnected, name);
                    break;
                case PartyInviteCloseReason::kBusy:
                case PartyInviteCloseReason::kUnavailable:
                    Post(ID::kPartyInviteUnavailable, name);
                    break;
                // Accepting is told by the party's state; a cancel follows the local player's own
                // withdrawal or its leaving the party.
                case PartyInviteCloseReason::kAccepted:
                case PartyInviteCloseReason::kCancelled:
                    break;
            }
        }

        void OnReceivedClosed(const Received& a_received, PartyInviteCloseReason a_reason)
        {
            const auto& name = a_received.sender.name;
            switch (a_reason)
            {
                case PartyInviteCloseReason::kExpired:
                    Post(ID::kPartyInvitationExpired, name);
                    break;
                case PartyInviteCloseReason::kCancelled:
                    Post(ID::kPartyInvitationWithdrawn, name);
                    break;
                case PartyInviteCloseReason::kDisconnected:
                    Post(ID::kPartyInviteDisconnected, name);
                    break;
                case PartyInviteCloseReason::kBusy:
                case PartyInviteCloseReason::kFull:
                case PartyInviteCloseReason::kUnavailable:
                    Post(ID::kPartyInvitationUnavailable, name);
                    break;
                case PartyInviteCloseReason::kAccepted:
                case PartyInviteCloseReason::kDeclined:
                    break;
            }
        }

        void OnInviteClose(const Multiplayer::PartyInviteClose& a_close)
        {
            if (a_close.id == 0)
            {
                OnRefusal(a_close.reason);
                return;
            }
            if (s_received && s_received->id == a_close.id)
            {
                OnReceivedClosed(*s_received, a_close.reason);
                s_received.reset();
                s_viewDirty = true;
                return;
            }
            const auto sent = std::ranges::find(s_sent, a_close.id, &Sent::id);
            if (sent != s_sent.end())
            {
                OnSentClosed(*sent, a_close.reason);
                s_sent.erase(sent);
                s_viewDirty = true;
            }
        }

        // The notice for a change of the party the local player stays in.
        void PostChange(const Multiplayer::PartyState& a_previous, const Multiplayer::PartyState& a_state,
            Multiplayer::SessionID a_local)
        {
            const bool self = a_state.subject == a_local;
            const auto name = FindName(a_state.change == PartyChange::kJoined ? a_state : a_previous, a_state.subject);
            switch (a_state.change)
            {
                case PartyChange::kJoined:
                    if (self)
                    {
                        Post(ID::kPartyJoined);
                    }
                    else
                    {
                        Post(ID::kPartyMemberJoined, name);
                    }
                    break;
                case PartyChange::kLeft:
                case PartyChange::kTimedOut:
                    Post(ID::kPartyMemberLeft, name);
                    break;
                case PartyChange::kKicked:
                    Post(ID::kPartyMemberKicked, name);
                    break;
                case PartyChange::kDisconnected:
                    Post(ID::kPartyMemberDisconnected, name);
                    break;
                case PartyChange::kReconnected:
                    if (self)
                    {
                        Post(ID::kPartyRejoined);
                    }
                    else
                    {
                        Post(ID::kPartyMemberReconnected, name);
                    }
                    break;
                case PartyChange::kNone:
                    // The state after the roster of a reconnect that took the seat back unseen.
                    if (a_previous.id == 0)
                    {
                        Post(ID::kPartyRejoined);
                    }
                    break;
                case PartyChange::kDisbanded:
                    break;
            }
        }

        // The notice for the local player's party ending, or its leaving one.
        void PostEnd(const Multiplayer::PartyState& a_state, Multiplayer::SessionID a_local)
        {
            const bool self = a_state.subject == a_local;
            switch (a_state.change)
            {
                case PartyChange::kLeft:
                    Post(self ? ID::kPartyYouLeft : ID::kPartyDisbanded);
                    break;
                case PartyChange::kKicked:
                    Post(self ? ID::kPartyYouKicked : ID::kPartyDisbanded);
                    break;
                case PartyChange::kTimedOut:
                case PartyChange::kDisbanded:
                    Post(ID::kPartyDisbanded);
                    break;
                default:
                    break;
            }
        }

        void OnState(Multiplayer::PartyState&& a_state)
        {
            const auto local = ChatRoster::GetLocalSession();
            const auto previous = std::exchange(s_party, Multiplayer::PartyState{});
            const auto away = std::exchange(s_awayServer, std::string{});
            s_requestedSettings.reset();
            logs::debug("Party state: id={} members={} change={} subject={}", a_state.id, a_state.members.size(),
                Multiplayer::GetPartyChangeName(a_state.change), static_cast<unsigned long long>(a_state.subject));
            if (a_state.id == 0)
            {
                if (previous.id != 0)
                {
                    PostEnd(a_state, local);
                    logs::info("Left party {}: {}", previous.id, Multiplayer::GetPartyChangeName(a_state.change));
                }
                else if (a_state.change == PartyChange::kNone && !away.empty() && away == Network::GetServerKey())
                {
                    Post(ID::kPartyDisbanded);
                }
                ClearParty();
                return;
            }
            if (std::ranges::none_of(a_state.members,
                    [&](const Multiplayer::PartyMember& a_member) { return a_member.player.session == local; }))
            {
                logs::warn("Party state {} does not list the local session; ignored", a_state.id);
                s_party = previous;
                return;
            }
            if (previous.id != a_state.id)
            {
                s_sentHealth.reset();
                logs::info("In party {} with {} members", a_state.id, a_state.members.size());
            }
            if (a_state.friendlyFire != previous.friendlyFire || previous.id != a_state.id)
            {
                logs::debug(
                    "Party {} friendly fire: {}", a_state.id, Multiplayer::GetFriendlyFireName(a_state.friendlyFire));
            }
            if (a_state.sharedTime != previous.sharedTime || a_state.sharedWeather != previous.sharedWeather
                || a_state.sharedEnemies != previous.sharedEnemies || a_state.enemyHealth != previous.enemyHealth
                || a_state.sharedMechanisms != previous.sharedMechanisms || previous.id != a_state.id)
            {
                logs::debug(
                    "Party {} shared time: {}, weather: {}, enemies: {}, enemy health: +{}% per member, mechanisms: {}",
                    a_state.id, a_state.sharedTime, a_state.sharedWeather, a_state.sharedEnemies, a_state.enemyHealth,
                    a_state.sharedMechanisms);
            }
            PostChange(previous, a_state, local);
            s_party = std::move(a_state);
            s_locations.clear();
            for (const auto& member : s_party.members)
            {
                s_locations.push_back(Forms::GetLocationName(member.interiorCell, member.worldspace, member.location));
            }
            s_viewDirty = true;
        }

        void OnVitals(const Multiplayer::PartyVitals& a_vitals)
        {
            const auto member = std::ranges::find(s_party.members, a_vitals.session,
                [](const Multiplayer::PartyMember& a_member) { return a_member.player.session; });
            if (member == s_party.members.end())
            {
                return;
            }
            if (member->health != a_vitals.health || member->maximumHealth != a_vitals.maximumHealth)
            {
                member->health = a_vitals.health;
                member->maximumHealth = a_vitals.maximumHealth;
                s_viewDirty = true;
            }
        }

        void HandleEvent(Multiplayer::PartyEvent&& a_event)
        {
            std::visit(
                [](auto&& a_value) {
                    using T = std::decay_t<decltype(a_value)>;
                    if constexpr (std::is_same_v<T, Multiplayer::PartyInvite>)
                    {
                        OnInvite(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyInviteClose>)
                    {
                        OnInviteClose(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyState>)
                    {
                        OnState(std::move(a_value));
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyVitals>)
                    {
                        OnVitals(a_value);
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyEnvironment>)
                    {
                        if (s_party.id != 0)
                        {
                            s_leaderEnvironment = std::move(a_value);
                        }
                    }
                    else if constexpr (std::is_same_v<T, Multiplayer::PartyDestination>)
                    {
                        PartyTeleport::OnDestination(std::move(a_value));
                    }
                },
                std::move(a_event));
        }

        Multiplayer::PartySettings GetPreferredSettings()
        {
            const auto config = Config::Get();
            const auto& preferences = config->partyPreferences;
            return Multiplayer::PartySettings{ .friendlyFire = preferences.friendlyFire,
                .sharedTime = preferences.sharedTime,
                .sharedWeather = preferences.sharedWeather,
                .sharedEnemies = preferences.sharedEnemies,
                .enemyHealth = static_cast<std::uint8_t>(preferences.enemyHealth),
                .sharedMechanisms = preferences.sharedMechanisms };
        }

        void HandleCommand(const RE::PlayerCharacter* a_player, const Command& a_command)
        {
            switch (a_command.kind)
            {
                case Command::Kind::kInvite:
                    if (!Network::PublishPartyRequest(a_command.player.playerID, GetPreferredSettings()))
                    {
                        Post(ID::kNotConnected);
                        return;
                    }
                    s_requests.push_back(Request{ .player = a_command.player });
                    break;
                case Command::Kind::kAnswer:
                    if (s_received && !s_received->answered)
                    {
                        Network::PublishPartyAnswer(s_received->id, a_command.accept);
                        s_received->answered = true;
                        s_viewDirty = true;
                    }
                    break;
                case Command::Kind::kWithdraw:
                {
                    const auto sent = std::ranges::find(
                        s_sent, a_command.player.playerID, [](const Sent& a_sent) { return a_sent.recipient.playerID; });
                    if (sent != s_sent.end())
                    {
                        Network::PublishPartyAnswer(sent->id, false);
                    }
                    break;
                }
                case Command::Kind::kLeave:
                    if (s_party.id != 0)
                    {
                        Network::PublishPartyLeave();
                    }
                    break;
                case Command::Kind::kKick:
                    if (s_party.id != 0 && a_command.player.session != 0)
                    {
                        Network::PublishPartyKick(a_command.player.session);
                    }
                    break;
                case Command::Kind::kTeleport:
                    if (a_player && s_connected && s_party.FindMember(a_command.player.session))
                    {
                        PartyTeleport::Request(*a_player, a_command.player);
                    }
                    break;
                case Command::Kind::kFriendlyFire:
                case Command::Kind::kSharedTime:
                case Command::Kind::kSharedWeather:
                case Command::Kind::kSharedEnemies:
                case Command::Kind::kEnemyHealth:
                case Command::Kind::kSharedMechanisms:
                {
                    if (s_party.id == 0
                        || (a_command.kind == Command::Kind::kFriendlyFire
                            && s_party.friendlyFire == Multiplayer::FriendlyFire::kUnavailable))
                    {
                        break;
                    }
                    auto settings = s_requestedSettings.value_or(Multiplayer::PartySettings{
                        .friendlyFire = s_party.friendlyFire == Multiplayer::FriendlyFire::kOn,
                        .sharedTime = s_party.sharedTime,
                        .sharedWeather = s_party.sharedWeather,
                        .sharedEnemies = s_party.sharedEnemies,
                        .enemyHealth = s_party.enemyHealth,
                        .sharedMechanisms = s_party.sharedMechanisms });
                    switch (a_command.kind)
                    {
                        case Command::Kind::kFriendlyFire:
                            settings.friendlyFire = a_command.accept;
                            break;
                        case Command::Kind::kSharedTime:
                            settings.sharedTime = a_command.accept;
                            break;
                        case Command::Kind::kSharedWeather:
                            settings.sharedWeather = a_command.accept;
                            break;
                        case Command::Kind::kSharedEnemies:
                            settings.sharedEnemies = a_command.accept;
                            break;
                        case Command::Kind::kEnemyHealth:
                            settings.enemyHealth = a_command.percent;
                            break;
                        case Command::Kind::kSharedMechanisms:
                            settings.sharedMechanisms = a_command.accept;
                            break;
                        default:
                            break;
                    }
                    Network::PublishPartySettings(settings);
                    s_requestedSettings = settings;
                    break;
                }
            }
        }

        void PushCommand(Command a_command)
        {
            const std::scoped_lock lock{ s_commandsLock };
            if (s_commands.size() < kMaximumCommands)
            {
                s_commands.push_back(std::move(a_command));
            }
        }

        void AdvanceTimers(float a_seconds)
        {
            if (s_received)
            {
                s_received->waited += a_seconds;
                if (s_received->waited >= kInviteFallbackSeconds)
                {
                    logs::warn("Party invitation {} from {} got no close; dropped", s_received->id, s_received->sender.name);
                    s_received.reset();
                    s_viewDirty = true;
                }
            }
            const auto secondsLeft = s_received && !s_received->answered
                ? static_cast<std::uint32_t>(std::ceil((std::max)(kInviteSeconds - s_received->waited, 0.0F)))
                : 0;
            if (secondsLeft != s_secondsLeft)
            {
                s_secondsLeft = secondsLeft;
                s_viewDirty = true;
            }
            for (auto& sent : s_sent)
            {
                sent.waited += a_seconds;
            }
            if (std::erase_if(s_sent, [](const Sent& a_sent) { return a_sent.waited >= kInviteFallbackSeconds; }) != 0)
            {
                s_viewDirty = true;
            }
            for (auto& request : s_requests)
            {
                request.waited += a_seconds;
            }
            std::erase_if(s_requests, [](const Request& a_request) { return a_request.waited >= kRequestFallbackSeconds; });
        }

        // 0 without a positive maximum.
        std::uint32_t ReadMaximumPoints(RE::PlayerCharacter& a_player)
        {
            const auto maximum = ActorHealth::ReadMaximum(a_player);
            if (!(maximum > 0.0F) || !std::isfinite(maximum))
            {
                return 0;
            }
            return static_cast<std::uint32_t>(
                std::lround((std::min)(maximum, static_cast<float>(Multiplayer::kMaximumHealthPoints))));
        }

        void SyncVitals(RE::PlayerCharacter& a_player, float a_seconds)
        {
            s_sinceVitals += a_seconds;
            if (s_party.id == 0)
            {
                return;
            }
            const auto health = ActorHealth::ReadPerMille(a_player);
            const auto maximum = ReadMaximumPoints(a_player);
            const bool due = !s_sentHealth
                || std::abs(static_cast<int>(health) - static_cast<int>(*s_sentHealth)) >= kVitalsStep
                || (health != *s_sentHealth && (health == 0 || health == Multiplayer::kMaximumPartyHealth))
                || maximum != s_sentMaximumHealth;
            if (s_connected && due && s_sinceVitals >= kVitalsIntervalSeconds)
            {
                Network::PublishPartyVitals(health, maximum);
                s_sentHealth = health;
                s_sentMaximumHealth = maximum;
                s_sinceVitals = 0.0F;
            }
        }

        void SyncTeleport(RE::PlayerCharacter& a_player, float a_seconds)
        {
            if (s_party.id == 0)
            {
                return;
            }
            PartyTeleport::Sync(a_player, a_seconds);
            if (const auto block = PartyTeleport::FindBlock(a_player); block != std::exchange(s_teleportBlock, block))
            {
                s_viewDirty = true;
            }
        }
    }

    bool View::IsMember(Multiplayer::SessionID a_session) const
    {
        return a_session != 0 && std::ranges::contains(members, a_session, [](const Member& a_member) {
            return a_member.player.session;
        });
    }

    bool View::IsInvited(Multiplayer::PeerSlot a_player) const
    {
        return a_player != 0 && std::ranges::contains(invited, a_player, &PlayerIdentity::playerID);
    }

    bool View::IsFull() const
    {
        return members.size() + invited.size() >= Multiplayer::kMaximumPartyMembers;
    }

    void Invite(const PlayerIdentity& a_player)
    {
        PushCommand(Command{ .kind = Command::Kind::kInvite, .player = a_player });
    }

    void AnswerInvitation(bool a_accept)
    {
        PushCommand(Command{ .kind = Command::Kind::kAnswer, .accept = a_accept });
    }

    void Withdraw(Multiplayer::PeerSlot a_player)
    {
        PushCommand(Command{ .kind = Command::Kind::kWithdraw, .player = PlayerIdentity{ .playerID = a_player } });
    }

    void Leave()
    {
        PushCommand(Command{ .kind = Command::Kind::kLeave });
    }

    void Kick(const PlayerIdentity& a_player)
    {
        PushCommand(Command{ .kind = Command::Kind::kKick, .player = a_player });
    }

    void Teleport(const PlayerIdentity& a_member)
    {
        PushCommand(Command{ .kind = Command::Kind::kTeleport, .player = a_member });
    }

    void SetFriendlyFire(bool a_on)
    {
        PushCommand(Command{ .kind = Command::Kind::kFriendlyFire, .accept = a_on });
    }

    void SetSharedTime(bool a_on)
    {
        PushCommand(Command{ .kind = Command::Kind::kSharedTime, .accept = a_on });
    }

    void SetSharedWeather(bool a_on)
    {
        PushCommand(Command{ .kind = Command::Kind::kSharedWeather, .accept = a_on });
    }

    void SetSharedEnemies(bool a_on)
    {
        PushCommand(Command{ .kind = Command::Kind::kSharedEnemies, .accept = a_on });
    }

    void SetEnemyHealth(std::uint8_t a_percent)
    {
        PushCommand(Command{ .kind = Command::Kind::kEnemyHealth, .percent = a_percent });
    }

    void SetSharedMechanisms(bool a_on)
    {
        PushCommand(Command{ .kind = Command::Kind::kSharedMechanisms, .accept = a_on });
    }

    const Multiplayer::PartyState& GetParty()
    {
        return s_party;
    }

    bool IsMember(Multiplayer::PeerSlot a_player)
    {
        return a_player != 0
            && std::ranges::contains(s_party.members, a_player,
                [](const Multiplayer::PartyMember& a_member) { return a_member.player.playerID; });
    }

    std::optional<Multiplayer::PartyEnvironment> TakeLeaderEnvironment()
    {
        return std::exchange(s_leaderEnvironment, std::nullopt);
    }

    bool CopyView(std::uint64_t& a_revision, View& a_view)
    {
        const std::scoped_lock lock{ s_viewLock };
        if (a_revision == s_viewRevision)
        {
            return false;
        }
        a_revision = s_viewRevision;
        a_view = s_view;
        return true;
    }

    bool IsInParty()
    {
        return s_inParty.load(std::memory_order_acquire);
    }

    bool HasInvitation()
    {
        return s_hasInvitation.load(std::memory_order_acquire);
    }

    void QueueNetworkChanges(Network::RemotePlayerChanges& a_changes)
    {
        if (s_connectionGeneration != a_changes.connectionGeneration || (s_connected && !a_changes.connected))
        {
            ForgetConnection();
        }
        s_connected = a_changes.connected;
        s_connectionGeneration = a_changes.connectionGeneration;
        for (auto& event : a_changes.partyEvents)
        {
            s_events.push_back(std::move(event));
        }
    }

    void OnGameLoaded()
    {
        if (!GameThread::Require("PartySync::OnGameLoaded"))
        {
            return;
        }
        PartyTeleport::Forget();
        if (auto* player = RE::PlayerCharacter::GetSingleton())
        {
            PlayerDown::Update(*player, s_party.id != 0, 0.0F);
        }
    }

    void Sync(RE::PlayerCharacter* a_player, float a_delta)
    {
        PROFILE_FUNCTION();
        PLUGIN_TIME_STAGE("Party");
        if (!GameThread::Require("PartySync::Sync"))
        {
            return;
        }
        for (auto& event : s_events)
        {
            HandleEvent(std::move(event));
        }
        s_events.clear();

        std::vector<Command> commands;
        {
            const std::scoped_lock lock{ s_commandsLock };
            commands.swap(s_commands);
        }
        for (const auto& command : commands)
        {
            HandleCommand(a_player, command);
        }

        const auto seconds = FrameTime::Clamp(a_delta);
        AdvanceTimers(seconds);
        if (a_player)
        {
            PlayerDown::Update(*a_player, s_party.id != 0, seconds);
            SyncVitals(*a_player, seconds);
            SyncTeleport(*a_player, seconds);
        }
        else
        {
            PartyTeleport::Forget();
        }
        if (std::exchange(s_viewDirty, false))
        {
            PublishView();
        }
    }
}
