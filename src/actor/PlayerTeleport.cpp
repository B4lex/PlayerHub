#include "actor/PlayerTeleport.h"
#include "actor/GroundProbe.h"
#include "runtime/GameThread.h"

#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace PlayerTeleport
{
    namespace
    {
        constexpr float kArrivalDistance = 1024.0F;
        // Clear of a solid stand-in's body, and near enough to stand on the same ground.
        constexpr float kBesideDistance = 110.0F;
        // The rays reach past the spot by about the player's own body.
        constexpr float kBodyRadius = 32.0F;
        // Above a step and at the chest.
        constexpr std::array<float, 2> kClearHeights{ 40.0F, 96.0F };
        constexpr float kGroundAbove = 48.0F;
        constexpr float kGroundBelow = 64.0F;
        constexpr float kPi = std::numbers::pi_v<float>;
        // From the heading: behind first, in front last.
        constexpr std::array<float, 8> kTurns{ kPi, 0.75F * kPi, -0.75F * kPi, 0.5F * kPi, -0.5F * kPi, 0.25F * kPi,
            -0.25F * kPi, 0.0F };

        std::optional<RE::NiPoint3> FindSpotBeside(
            RE::TESObjectCELL& a_cell, const RE::NiPoint3& a_origin, float a_heading)
        {
            for (const auto turn : kTurns)
            {
                const RE::NiPoint3 direction{ std::sin(a_heading + turn), std::cos(a_heading + turn), 0.0F };
                const auto reach = a_origin + direction * (kBesideDistance + kBodyRadius);
                bool clear = true;
                for (const auto height : kClearHeights)
                {
                    const RE::NiPoint3 up{ 0.0F, 0.0F, height };
                    clear = clear && GroundProbe::IsClear(a_cell, a_origin + up, reach + up);
                }
                if (!clear)
                {
                    continue;
                }
                auto spot = a_origin + direction * kBesideDistance;
                const auto support = GroundProbe::FindSupport(a_cell, spot, kGroundAbove, kGroundBelow);
                if (support.ground && !support.edge)
                {
                    spot.z = support.ground->z;
                    return spot;
                }
            }
            return std::nullopt;
        }
    }

    bool Move(RE::PlayerCharacter& a_player, const Place& a_place)
    {
        if (!GameThread::Require("PlayerTeleport::Move") || (!a_place.interior && !a_place.worldspace))
        {
            return false;
        }
        // The body of TESObjectREFR::MoveTo, which CommonLib keeps private and calls only with a
        // reference to move to. For the player it just stores the target (ID 40442), which
        // the call the main-loop hook wraps (ID 40438) moves to with the loading screen. That one
        // lifts the player onto the landscape and lets it fall until it stands or swims, for up to
        // 100 steps of 0.16 s without fall damage (ID 40744), so a target in the air or slightly
        // underground is safe. It does not move a mount along.
        using MoveTo = void (*)(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*,
            const RE::NiPoint3&, const RE::NiPoint3&);
        static REL::Relocation<MoveTo> moveTo{ RELOCATION_ID(56227, 56626) };
        const RE::ObjectRefHandle noFurniture;
        moveTo(&a_player, noFurniture, a_place.interior, a_place.worldspace, a_place.position,
            RE::NiPoint3{ 0.0F, 0.0F, a_place.heading });
        return true;
    }

    bool HasArrived(const RE::PlayerCharacter& a_player, const Place& a_place)
    {
        const auto* cell = a_player.GetParentCell();
        auto* ui = RE::UI::GetSingleton();
        if (!cell || !cell->IsAttached() || !a_player.Is3DLoaded() || !ui || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME))
        {
            return false;
        }
        const auto position = a_player.GetPosition();
        return (a_place.interior ? cell == a_place.interior : a_player.GetWorldspace() == a_place.worldspace)
            && std::hypot(position.x - a_place.position.x, position.y - a_place.position.y) <= kArrivalDistance;
    }

    bool StepAside(RE::PlayerCharacter& a_player)
    {
        auto* cell = a_player.GetParentCell();
        if (!GameThread::Require("PlayerTeleport::StepAside") || !cell)
        {
            return false;
        }
        const auto origin = a_player.GetPosition();
        const auto spot = FindSpotBeside(*cell, origin, a_player.GetAngleZ());
        if (!spot)
        {
            return false;
        }
        a_player.SetPosition(*spot, true);
        a_player.SetHeading(std::atan2(origin.x - spot->x, origin.y - spot->y));
        return true;
    }
}
