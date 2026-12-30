#pragma once

#include <RE/Skyrim.h>

namespace EnemyRules
{
    // Enough for the summon of a mage a follower raised; only stops a loop of commanders.
    inline constexpr int kMaximumCommandDepth = 4;

    // Any thread: whose summon, raised dead, or thrall a_actor is, or null.
    [[nodiscard]] RE::NiPointer<RE::Actor> GetCommander(const RE::Actor& a_actor);

    // Any thread: an actor that may be shared as an enemy: not prey, a remote actor, or on the player's side.
    [[nodiscard]] bool MayShare(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // The caller checks MayShare first, once for all the rules it asks.

    // Any thread: an actor a party leader shares, and a member holds out of play: hostile to the player,
    // fighting it, or commanded by such an actor.
    [[nodiscard]] bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // An actor a member holds out of play before its own world wakes it: Unaggressive, with an
    // activate parent, and one that would attack the player once very aggressive, such as a draugr
    // waiting in its coffin for its trigger.
    [[nodiscard]] bool IsDormantEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // Any thread: the player, its followers, and the actors either commands, such as summons and the
    // raised dead. Their hits and kills make an actor one the party fights.
    [[nodiscard]] bool IsPlayerSide(const RE::TESObjectREFR* a_reference);
}
