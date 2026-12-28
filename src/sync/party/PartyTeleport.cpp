#include "sync/party/PartyTeleport.h"
#include "actor/PlayerDown.h"
#include "actor/PlayerTeleport.h"
#include "forms/FormLookup.h"
#include "network/ServerClient.h"
#include "sync/enemies/EnemyMirror.h"
#include "sync/notices/Notices.h"

#include <optional>
#include <string>
#include <utility>

namespace PartyTeleport
{
    namespace
    {
        constexpr float kRequestFallbackSeconds = 10.0F;
        // The game advances only once the loading screen is over, so this waits for the engine alone.
        constexpr float kArrivalFallbackSeconds = 5.0F;

        struct Pending
        {
            Multiplayer::PlayerIdentity member;
            float waited{ 0.0F };
        };

        struct Arrival
        {
            PlayerTeleport::Place place;
            float waited{ 0.0F };
        };

        // Game thread only.
        std::optional<Pending> s_request;
        std::optional<Multiplayer::PartyDestination> s_destination;
        std::optional<Arrival> s_arrival;

        const char* GetBlockName(Block a_block)
        {
            switch (a_block)
            {
                case Block::kNone:
                    return "none";
                case Block::kDown:
                    return "down";
                case Block::kCombat:
                    return "combat";
                case Block::kMounted:
                    return "mounted";
                case Block::kControls:
                    return "controls disabled";
            }
            return "unknown";
        }

        bool IsBlocked(const RE::PlayerCharacter& a_player, const Multiplayer::PlayerIdentity& a_member)
        {
            const auto block = FindBlock(a_player);
            if (block == Block::kNone)
            {
                return false;
            }
            logs::debug("Party teleport to {} refused: {}", a_member.name, GetBlockName(block));
            Notices::Post(std::string{ Text::Get(GetBlockText(block)) });
            return true;
        }

        void Teleport(RE::PlayerCharacter& a_player, const Multiplayer::PlayerIdentity& a_member,
            const Multiplayer::PartyDestination& a_destination)
        {
            if (!a_destination.HasSpace())
            {
                logs::debug("Party teleport to {} refused by the server", a_member.name);
                Notices::Post(Text::Format(Text::ID::kPartyTeleportUnavailable, a_member.name));
                return;
            }
            // The player's state may have changed while the server answered.
            if (IsBlocked(a_player, a_member))
            {
                return;
            }
            PlayerTeleport::Place place{ .interior
                = FormLookup::ResolveForm<RE::TESObjectCELL>(a_destination.interiorCell),
                .worldspace = FormLookup::ResolveForm<RE::TESWorldSpace>(a_destination.worldspace),
                .position = RE::NiPoint3{ a_destination.x, a_destination.y, a_destination.z },
                .heading = a_destination.heading };
            if (place.interior && !place.interior->IsInteriorCell())
            {
                place.interior = nullptr;
            }
            const bool moved = PlayerTeleport::Move(a_player, place);
            logs::debug(
                "Party teleport to {}: moved={} interior={}|{:06X} worldspace={}|{:06X} "
                "position=({:.1f}, {:.1f}, {:.1f})",
                a_member.name, moved, a_destination.interiorCell.plugin, a_destination.interiorCell.localFormID,
                a_destination.worldspace.plugin, a_destination.worldspace.localFormID, a_destination.x, a_destination.y,
                a_destination.z);
            if (!moved)
            {
                Notices::Post(Text::Format(Text::ID::kPartyTeleportMissingLocation, a_member.name));
                return;
            }
            s_arrival = Arrival{ .place = place };
        }

        // The place is where the member stood, whose stand-in is solid to the player.
        void Arrive(RE::PlayerCharacter& a_player, float a_seconds)
        {
            if (PlayerTeleport::HasArrived(a_player, s_arrival->place))
            {
                const auto settled = a_player.GetPosition();
                const bool stepped = PlayerTeleport::StepAside(a_player);
                const auto position = a_player.GetPosition();
                logs::debug(
                    "Party teleport arrived: settled=({:.1f}, {:.1f}, {:.1f}) steppedAside={} "
                    "position=({:.1f}, {:.1f}, {:.1f})",
                    settled.x, settled.y, settled.z, stepped, position.x, position.y, position.z);
                s_arrival.reset();
                return;
            }
            s_arrival->waited += a_seconds;
            if (s_arrival->waited >= kArrivalFallbackSeconds)
            {
                logs::warn("Party teleport did not reach its place: cell={:08X}",
                    a_player.GetParentCell() ? a_player.GetParentCell()->GetFormID() : 0);
                s_arrival.reset();
            }
        }
    }

    Text::ID GetBlockText(Block a_block)
    {
        switch (a_block)
        {
            case Block::kDown:
                return Text::ID::kPartyTeleportDown;
            case Block::kCombat:
                return Text::ID::kPartyTeleportCombat;
            case Block::kMounted:
                return Text::ID::kPartyTeleportMounted;
            default:
                return Text::ID::kPartyTeleportControls;
        }
    }

    Block FindBlock(const RE::PlayerCharacter& a_player)
    {
        if (a_player.IsDead() || PlayerDown::IsDown(a_player))
        {
            return Block::kDown;
        }
        // The leader's enemies fight a member as stand-ins, which leave its own combat state alone.
        if (a_player.IsInCombat() || EnemyMirror::IsFighting())
        {
            return Block::kCombat;
        }
        if (a_player.IsOnMount())
        {
            return Block::kMounted;
        }
        const auto* controls = RE::ControlMap::GetSingleton();
        return controls && controls->IsMovementControlsEnabled() ? Block::kNone : Block::kControls;
    }

    void Request(const RE::PlayerCharacter& a_player, const Multiplayer::PlayerIdentity& a_member)
    {
        if (s_request || s_arrival || a_member.session == 0 || IsBlocked(a_player, a_member))
        {
            return;
        }
        logs::debug("Party teleport requested to {}", a_member.name);
        Network::PublishPartyTeleport(a_member.session);
        s_request = Pending{ .member = a_member };
    }

    void OnDestination(Multiplayer::PartyDestination&& a_destination)
    {
        if (s_request && s_request->member.session == a_destination.session)
        {
            s_destination = std::move(a_destination);
        }
    }

    void Forget()
    {
        s_request.reset();
        s_destination.reset();
        s_arrival.reset();
    }

    void Sync(RE::PlayerCharacter& a_player, float a_seconds)
    {
        if (const auto destination = std::exchange(s_destination, std::nullopt); destination && s_request)
        {
            const auto member = std::exchange(s_request, std::nullopt)->member;
            Teleport(a_player, member, *destination);
        }
        else if (s_arrival)
        {
            Arrive(a_player, a_seconds);
        }
        if (s_request && (s_request->waited += a_seconds) >= kRequestFallbackSeconds)
        {
            logs::warn("Party teleport to {} got no answer; dropped", s_request->member.name);
            s_request.reset();
        }
    }
}
