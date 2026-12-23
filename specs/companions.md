# Companions

## Status

Companions passing doors or fast travel, a summon killed by the leader's
enemies, and a follower they bring down have not run in game.

## Scope

A companion is a party member's conjured creature or follower. Every other
member near its owner sees it as a stand-in, and while the party shares enemies
the companions fight the leader's enemies in both directions, each hit counting
once.

This system owns which actors are companions, the members' rosters of each
other's companions, how a member's companions join a fight with stand-ins, and
who applies a hit on or by one. The roster, its audience, publishing, and the
stand-in are [Shared actors](shared-actors.md); hit capture and application are
in [Damage](damage.md#companions); hostility is in
[Remote actor](remote-actor.md#combat-isolation).

Goal: party members see the creatures and followers that fight beside them, and
bringing one helps against the leader's enemies as it does alone.

Decisions:

- Party members only, always on, without a setting. Companions fight the
  leader's enemies only while the party
  [shares enemies](shared-enemies.md#sharing); otherwise members just see them.
- Companions and party members never harm each other, whatever friendly fire
  says, and neither do two members' companions.
- Two members with the same follower see both, and a member's own copy of
  another's follower is left alone, so the NPC may show twice.
- Players walk through other members' companions, so one cannot block a doorway.
  Everything else meets them: an arrow or spell lands on an actor through the
  character body a passable actor lacks, so they are
  [solid](remote-actor.md#solid-remote-actors) and only the player's own movement
  ignores them.

Non-goals:

- The dead a player raises, and what those summon. Their raised state belongs to
  a corpse each world has its own copy of.
- A summoned mount, which [mount sync](native-interactions.md#mounts) shows while
  it is ridden.
- A nameplate, health bar, or party panel entry.
- Talking to, healing, commanding, or trading with another member's companion.

## Components

| Module | Responsibility |
| --- | --- |
| `actor/CompanionRules` | Which local actors are companions |
| `sync/companions/CompanionPublisher` | The owner's `Roster` of kind `COMPANIONS` and the attackers `HitCapture` captures |
| `sync/companions/CompanionCombat` | Starting and ending the own companions' combat with enemy stand-ins |
| `sync/companions/CompanionMirror` | A roster per owner in whose scope the local player is: stand-ins, removal around loads and saves, targets and aggressors for `DamageSync` |

## Owner

`CompanionRules::IsCompanion` accepts a teammate (`Actor::IsPlayerTeammate`), and
a commanded actor with the summoned mark whose commander is the player, a
teammate, or another such summon, so a follower's own summon counts. It refuses a
remote actor, a mount (`kIsAMount`), and a commanded actor without the mark, which
is a raised corpse. `CompanionPublisher` also leaves out an actor `HeldActors`
holds.

Only living actors are added. A dead one stays until its body unloads: its death
ended its command, so it no longer names whose summon it was. A dismissed
follower leaves at the next scan.

A member's followers are not held while the party shares enemies
([Hold](shared-enemies.md#hold)).

## Member

`CompanionMirror` keeps a roster per epoch and hands each states and actions
message to its stand-ins. Stand-ins show only with the player in the world and in
a party; loading screens and a pass out of the world remove them and keep the
rosters. A save load forgets them (`OnGameLoadStarted`), as the enemies' are, and
a save leaves them out.

Before a companion stand-in dies, the script effects of its abilities are ended
(`SurvivalPolicy::DispelScriptedAbilities`): the flame atronach's
`FlameAtronachEffectScript` places its death explosion in `OnDying` without an
owner, so it would harm the local player like a trap. In its owner's world the
explosion stays.

## Fighting

| Pair | Judged in | Applied in |
| --- | --- | --- |
| Leader's companion and a shared enemy | The leader's world, natively | Nothing to send |
| Member's companion hits a shared enemy | The member's world, on the enemy's stand-in | The leader's world, with the companion's stand-in as aggressor |
| Shared enemy hits a member's companion | The leader's world, on the companion's stand-in | The owner's world, with the enemy's stand-in as aggressor |
| Enemy's shout on a member's companion | The owner's world, natively, as on the member | Nothing to send |
| Companion and any player or other member's companion | Nowhere | Dropped |

### Combat start

The local player never enters combat with a stand-in, and the engine brings
allies in through the player's combat: the hostility decision (ID 37534) finds a
teammate or commanded actor hostile only to one already fighting it or its
commander, and a familiar has aggression 0 and no faction. So the plugin does
both halves:

- An enemy stand-in is engaged while its enemy is in combat (`IN_COMBAT`), or for
  10 s after the member or its companion last hit it, unless it is dead, hidden,
  or the leader's game is paused (`EnemyMirror::IsEngaged`). `CombatIsolation`
  answers hostile between an own companion and an engaged stand-in and lets the
  companion's `StartCombat` through; the stand-in's own stays refused.
- `CompanionCombat::Update`, every 1 s, calls `Actor::StartCombat` for each own
  companion out of combat, not bleeding out, on the nearest engaged stand-in
  within 3000 units, and ends the combat of one whose target is a stand-in no
  longer engaged, which would never leave combat by itself.

On the leader, an enemy judges a companion's stand-in as it judges the leader,
like a member's.

### Hits

- **Capture:** `HitCapture` keeps one table of attackers (the leader's shared
  enemies, the local player's companions) and one of targets.
  `FindAttackerTarget` lets an enemy land on members' and companions' stand-ins
  and a companion on enemies' stand-ins alone. The local player lands on no
  companion's stand-in, with a heal neither.
- **Unit:** every hit is a share of the [reference health](damage.md#units) at
  the enemy's `SharedActorInfo.level`, whichever side the enemy is on.
- **Rates:** companions' hits, and enemies' hits on companions, each have a rate
  of their own on the server, so they never use up a player's
  ([Network](network.md#hits)).
- **Application:** `HitApplication::ApplyToActor` in both directions, with the
  victim's own armor, block, resistances, and perks. An essential or protected
  follower goes down and gets up as its owner's game decides.
- **Shouts:** an enemy stand-in's shout acts on the member's companions natively
  (`GameplayPolicy::MayReach`), so the leader's world sends no hit for it. A
  companion's own shout is captured, since its stand-in's acts on nothing.
- **Kill credit:** a kill by a companion's stand-in counts as a member's does
  ([Remote actor](remote-actor.md#kill-credit)).

## Party bot

`companions <n>` gives a bot up to 16 scripted companions, and `companions attack
on|off` makes them hit the leader's nearest enemy
([Party](party.md#party-bot)).

## Engine assumptions

1. A companion keeps fighting a stand-in that never fights back through the
   engine, as the leader's enemies keep fighting members' stand-ins.
2. `Actor::StartCombat` (ID 38561) does not ask whether the target is hostile
   before it starts; it refuses the player, the dead, and an actor in a few other
   states (checked by disassembly on 1.7.104).
3. Ending the script effect before the kill keeps `OnDying` from reaching
   `FlameAtronachEffectScript`.

## Acceptance criteria

1. A member near another sees its atronachs, familiars, Dremora Lords, humanoid
   followers, and dogs move, fight, sit, die, and vanish as their owner's world
   has them, indoors and outdoors, and again after a door or fast travel.
2. A creature conjured in sight comes through a summoning portal and leaves
   through a banishing one.
3. Near its leader's enemies, a member's companion joins the fight within about a
   second once an enemy fights anyone of the party, damages and can kill the real
   enemy, and stops when the enemies stop.
4. The leader's enemies notice a member's companion as they would the leader,
   turn on it, and can kill it in its owner's world. A protected follower goes
   down and gets up instead.
5. No companion harms a player or another member's companion, and no player harms
   another's companion, with friendly fire on too.
6. A dying flame atronach of another member does not hurt the local player.
7. Every player walks through other members' companions.
8. With shared enemies off, members still see each other's companions, which
   fight nothing of another world.

## Known limitations

- The dead a player raises are unseen by others and do not fight the leader's
  enemies on a member's side.
- Dragons a player calls (Odahviing, Durnehviir) are neither summons nor
  followers to the engine and are not shown.
- A player's arrow or spell stops on another member's companion without effect.
- [Health scaling](shared-enemies.md#health-scaling) counts members, not
  companions, so more companions make the leader's fights easier.
- A companion joins a fight between two of the leader's enemies too, since
  `IN_COMBAT` does not say whom an enemy fights.
- A companion's death explosion in its owner's world has no owner, so it does not
  harm the leader's enemies from a member's world.
- An area effect of the owner's companion that needs a hostile target finds only
  engaged stand-ins.
