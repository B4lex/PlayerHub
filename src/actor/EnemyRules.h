#pragma once

#include <RE/Skyrim.h>

namespace EnemyRules
{
    // An actor that may be shared as an enemy: not the player, prey, a follower, a summon, or a
    // remote actor.
    [[nodiscard]] bool MayShare(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // The caller checks MayShare first, once for all the rules it asks.

    // An actor a party leader shares, and a member holds out of play: hostile to the player or
    // fighting it.
    [[nodiscard]] bool IsEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // An actor a member holds out of play before its own world wakes it: Unaggressive, with an
    // activate parent, and one that would attack the player once very aggressive, such as a draugr
    // waiting in its coffin for its trigger.
    [[nodiscard]] bool IsDormantEnemy(RE::Actor& a_actor, RE::PlayerCharacter& a_player);

    // Any thread: the player, its followers, and its summons, whose hits and kills make an actor
    // the party fights.
    [[nodiscard]] bool IsPlayerSide(const RE::TESObjectREFR* a_reference);
}
