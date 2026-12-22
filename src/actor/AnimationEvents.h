#pragma once

#include "text/ASCIICase.h"

#include <cstddef>
#include <string_view>

namespace AnimationEvents
{
    constexpr bool IsWeaponTransitionTraceEvent(std::string_view a_eventName) noexcept
    {
        return a_eventName.find("Equip") != std::string_view::npos
            || a_eventName.find("equip") != std::string_view::npos
            || a_eventName.find("Weapon") != std::string_view::npos
            || a_eventName.find("weapon") != std::string_view::npos;
    }

    static_assert(IsWeaponTransitionTraceEvent("BeginWeaponSheathe"));
    static_assert(IsWeaponTransitionTraceEvent("Unequip_OutMoving"));
    static_assert(IsWeaponTransitionTraceEvent("weaponDraw"));
    static_assert(!IsWeaponTransitionTraceEvent("FootLeft"));
    // A creature's draw and sheathe: Actor::DrawWeaponMagicHands sends combatStanceStart before
    // weaponDraw, and the frostbite spider's graph leaves NonCombatState only on it; its attacks
    // need iCombatStance 1.
    constexpr bool IsCombatStanceEvent(std::string_view a_eventName) noexcept
    {
        return ASCIICase::Equals(a_eventName, "combatStanceStart")
            || ASCIICase::Equals(a_eventName, "combatStanceStop");
    }

    static_assert(IsCombatStanceEvent("CombatStanceStart"));
    static_assert(!IsCombatStanceEvent("spitStanceStart"));

    // Flight requests, the events of Skyrim.esm's dragon flight idles (FlyStartTakeOff,
    // FlyStartCruise, HoverStart, FlyStopDefault, and their variants).
    constexpr bool IsFlightEvent(std::string_view a_eventName) noexcept
    {
        using ASCIICase::StartsWith;
        return StartsWith(a_eventName, "TakeOff") || StartsWith(a_eventName, "FlyStart")
            || StartsWith(a_eventName, "FlyStop") || StartsWith(a_eventName, "HoverStart")
            || StartsWith(a_eventName, "HoverStop") || ASCIICase::Equals(a_eventName, "HoverToCruise");
    }

    static_assert(IsFlightEvent("FlyStopDefault"));
    static_assert(IsFlightEvent("takeOff_Vertical"));
    static_assert(!IsFlightEvent("FlightCruising"));

    constexpr bool IsWeaponTransitionEndEvent(std::string_view a_eventName, bool a_weaponDrawn) noexcept
    {
        // Spell hands draw and sheathe through the magic equip branch instead.
        return a_weaponDrawn ? (a_eventName == "WeapEquip_Out" || a_eventName == "WeapEquip_OutMoving"
                                   || a_eventName == "Magic_Equip_Out" || a_eventName == "Magic_Equip_OutMoving")
                             : (a_eventName == "Unequip_Out" || a_eventName == "Unequip_OutMoving"
                                   || a_eventName == "Magic_Unequip_Out" || a_eventName == "Magic_Unequip_OutMoving");
    }

    // Graph event names are case-insensitive, and the left release idle sends MLH_SpellRelease_event.
    // Creature casters' idles send Spell_*: a flame atronach's Spell_FireForget_LH, Spell_Ready,
    // Spell_Release, and Spell_Interrupt.
    constexpr bool IsCastAnimationEvent(std::string_view a_eventName) noexcept
    {
        for (const std::string_view prefix : { "MLh_", "MRh_", "DualMagic_", "RitualSpell", "Spell_" })
        {
            if (ASCIICase::Equals(a_eventName.substr(0, prefix.size()), prefix))
            {
                return true;
            }
        }
        return ASCIICase::Contains(a_eventName, "Cast");
    }

    static_assert(IsCastAnimationEvent("MLH_SpellRelease_event"));
    static_assert(IsCastAnimationEvent("DualMagic_SpellAimedStart"));
    static_assert(IsCastAnimationEvent("RitualSpellAimConcentrationStart"));
    static_assert(IsCastAnimationEvent("BeginCastLeft"));
    static_assert(IsCastAnimationEvent("Spell_FireForget_LH"));
    static_assert(!IsCastAnimationEvent("attackStart"));

    // The voice idles' events (Skyrim.esm VoiceRoot and its children): shoutStart, the
    // release's breath exhale or ShoutSprint*Start and shoutReleaseSlowTime, and
    // shoutStop.
    constexpr bool IsVoiceAnimationEvent(std::string_view a_eventName) noexcept
    {
        return ASCIICase::Contains(a_eventName, "shout") || ASCIICase::Contains(a_eventName, "BreathExhale");
    }

    static_assert(IsVoiceAnimationEvent("shoutStart"));
    static_assert(IsVoiceAnimationEvent("ShoutSprintLongestStart"));
    static_assert(IsVoiceAnimationEvent("MT_BreathExhaleShort"));
    static_assert(IsVoiceAnimationEvent("CombatReady_BreathExhaleShort"));
    static_assert(!IsVoiceAnimationEvent("attackStart"));

    enum class AttackEventHand
    {
        kRight,
        kLeft,
        kDual
    };

    constexpr AttackEventHand GetAttackEventHand(std::string_view a_eventName) noexcept
    {
        // attackPowerStartH2HCombo is the power attack of both fists.
        if (ASCIICase::Contains(a_eventName, "DualWield") || ASCIICase::Contains(a_eventName, "H2HCombo"))
        {
            return AttackEventHand::kDual;
        }
        // attackPowerStartLeft is a right-hand power attack toward the left, so only
        // the hand suffixes count.
        if (ASCIICase::EndsWith(a_eventName, "LeftHand") || ASCIICase::EndsWith(a_eventName, "H2HLeft"))
        {
            return AttackEventHand::kLeft;
        }
        return AttackEventHand::kRight;
    }

    static_assert(GetAttackEventHand("attackStart") == AttackEventHand::kRight);
    static_assert(GetAttackEventHand("attackPowerStartLeft") == AttackEventHand::kRight);
    static_assert(GetAttackEventHand("attackStartLeftHand") == AttackEventHand::kLeft);
    static_assert(GetAttackEventHand("attackStartSprintLeftHand") == AttackEventHand::kLeft);
    static_assert(GetAttackEventHand("attackPowerStartForwardH2HLeftHand") == AttackEventHand::kLeft);
    static_assert(GetAttackEventHand("AttackStartH2HLeft") == AttackEventHand::kLeft);
    static_assert(GetAttackEventHand("AttackStartH2HRight") == AttackEventHand::kRight);
    static_assert(GetAttackEventHand("attackPowerStartDualWield") == AttackEventHand::kDual);
    static_assert(GetAttackEventHand("attackPowerStartH2HCombo") == AttackEventHand::kDual);
    static_assert(GetAttackEventHand("attackPowerStartLeftLeftHand") == AttackEventHand::kLeft);
    static_assert(GetAttackEventHand("attackPowerStart_SprintLeftHand") == AttackEventHand::kLeft);

    // The vanilla race attack data names a power attack's direction after the
    // hand prefix (attackPowerStartLeftLeftHand is a left-hand attack toward the
    // left).
    enum class PowerAttackEventDirection
    {
        kStanding,
        kForward,
        kBackward,
        kLeft,
        kRight
    };

    constexpr PowerAttackEventDirection GetPowerAttackEventDirection(std::string_view a_eventName) noexcept
    {
        std::string_view name = a_eventName;
        for (const std::string_view handSuffix : { "LeftHand", "RightHand" })
        {
            if (ASCIICase::EndsWith(name, handSuffix))
            {
                name.remove_suffix(handSuffix.size());
                break;
            }
        }
        if (ASCIICase::Contains(name, "Forward") || ASCIICase::Contains(name, "Sprint"))
        {
            return PowerAttackEventDirection::kForward;
        }
        if (ASCIICase::Contains(name, "Back"))
        {
            return PowerAttackEventDirection::kBackward;
        }
        if (ASCIICase::EndsWith(name, "Left"))
        {
            return PowerAttackEventDirection::kLeft;
        }
        if (ASCIICase::EndsWith(name, "Right"))
        {
            return PowerAttackEventDirection::kRight;
        }
        return PowerAttackEventDirection::kStanding;
    }

    static_assert(GetPowerAttackEventDirection("attackPowerStartInPlace") == PowerAttackEventDirection::kStanding);
    static_assert(GetPowerAttackEventDirection("attackPowerStartForward") == PowerAttackEventDirection::kForward);
    static_assert(GetPowerAttackEventDirection("attackPowerStartBackward") == PowerAttackEventDirection::kBackward);
    static_assert(GetPowerAttackEventDirection("attackPowerStartLeft") == PowerAttackEventDirection::kLeft);
    static_assert(GetPowerAttackEventDirection("attackPowerStartRight") == PowerAttackEventDirection::kRight);
    static_assert(
        GetPowerAttackEventDirection("attackPowerStartInPlaceLeftHand") == PowerAttackEventDirection::kStanding);
    static_assert(
        GetPowerAttackEventDirection("attackPowerStartForwardLeftHand") == PowerAttackEventDirection::kForward);
    static_assert(GetPowerAttackEventDirection("attackPowerStartBackLeftHand") == PowerAttackEventDirection::kBackward);
    static_assert(GetPowerAttackEventDirection("attackPowerStartLeftLeftHand") == PowerAttackEventDirection::kLeft);
    static_assert(GetPowerAttackEventDirection("attackPowerStartRightLeftHand") == PowerAttackEventDirection::kRight);
    static_assert(
        GetPowerAttackEventDirection("attackPowerStartForwardH2HRightHand") == PowerAttackEventDirection::kForward);
    static_assert(
        GetPowerAttackEventDirection("attackPowerStartForwardH2HLeftHand") == PowerAttackEventDirection::kForward);
    static_assert(GetPowerAttackEventDirection("attackPowerStart_Sprint") == PowerAttackEventDirection::kForward);
    static_assert(GetPowerAttackEventDirection("attackPowerStart_2HWSprint") == PowerAttackEventDirection::kForward);
    static_assert(
        GetPowerAttackEventDirection("attackPowerStart_SprintLeftHand") == PowerAttackEventDirection::kForward);
    static_assert(GetPowerAttackEventDirection("attackPowerStartDualWield") == PowerAttackEventDirection::kStanding);
    static_assert(GetPowerAttackEventDirection("attackPowerStartH2HCombo") == PowerAttackEventDirection::kStanding);
    static_assert(GetPowerAttackEventDirection("bashPowerStart") == PowerAttackEventDirection::kStanding);

    static_assert(IsCastAnimationEvent("MRh_SpellAimedConcentrationStart"));
    static_assert(IsCastAnimationEvent("MLH_SpellRelease_event"));
    static_assert(IsCastAnimationEvent("InterruptCast"));
    static_assert(!IsCastAnimationEvent("attackStart"));
    static_assert(!IsCastAnimationEvent("MRh"));

    static_assert(IsWeaponTransitionEndEvent("Magic_Equip_OutMoving", true));

    static_assert(!IsWeaponTransitionEndEvent("weaponDraw", true));
    static_assert(IsWeaponTransitionEndEvent("WeapEquip_OutMoving", true));
    static_assert(!IsWeaponTransitionEndEvent("weaponSheathe", false));
    static_assert(IsWeaponTransitionEndEvent("Unequip_OutMoving", false));
    static_assert(!IsWeaponTransitionEndEvent("AttackStart", true));
}
