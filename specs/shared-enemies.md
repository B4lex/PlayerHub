# Shared enemies

## Status

Only vanilla bandits (mages included), wolves, trolls, flame atronachs,
draugr, skeevers, a frostbite spider, a dragon priest, and dragons have been
shared in game; the spider's attacks have not been seen on its stand-in. A
creature stand-in's casts, a humanoid stand-in's ward, and an enemy's effects
shared from `SharedActorInfo` have not been seen in game. Solid stand-ins, a stand-in
made from another base of its enemy's race or from the storm atronach
([Missing base](#missing-base)), the release of held actors whose cell
detaches, and creature stand-ins wearing the leader's equipment have not run in
game. Engine assumptions 2 to 7, 9, 11 to 15, 17, and 32 are unchecked.
Enemies noticing members by their movement has not run in game. Scripted
ability effects on stand-ins, such as the atronachs' storm and flame trail,
and the flame atronach's death explosion in a member's world, have not run in
game. Sharing fought actors that are not hostile, moving a local copy without
a stand-in, stand-ins made from a copy of another base than the leader's
enemy's ([Look](#stand-ins)), an enemy that enters furniture while it is shared
([Furniture](#furniture)), and furniture kept cleared through an exit that
leaves WantToStand early ([Leader](#leader)) have not run in game. Dragons
([Dragons](#dragons)): a corpse that burns without giving its soul and the tail
and wing effects of `DragonEffects` have not run in game, nor have the aim of a
stand-in's balls and the reach of their explosions, unlike its flames. No run has
shown a swing passing a held copy by ([Hold](#hold)). A copy taking its enemy's health
([Copy health](#copy-health)) has not been confirmed in game. The summons of
the leader's enemies and the dead they raise have not been shared in game, nor
have actors [listed](#shared-actor-list) by the base they were placed with.
[Health scaling](#health-scaling) has only been seen in game with two members
and melee hits: spells, poisons, arrows, falls, the predicted lethal hits, and a
party changing size during a fight have not.

## Scope

A party member near its leader fights the leader's enemies: the hostile actors
the leader's game has loaded near the leader appear in the member's world as
stand-ins that move, attack, and die where the leader's game has them, and the
member's hits on them damage the real enemies in the leader's world. The
leader is the authority: an enemy's position, health, death, and hits are
decided in the leader's world; the member's world decides its own defense
(armor, block, resistances) against a hit.

This system owns which enemies a leader shares, the member's hold of its own
actors, the stand-ins' motion and graph event replay, the routing of hits on and
by shared enemies, and the member's own copies dying with the leader's enemies
and taking their stand-ins' places. The roster, its audience and scope, and how
the leader describes and streams its enemies are [Shared
actors](shared-actors.md), which it has in common with
[Companions](companions.md); party membership is [Party](party.md); the wire
messages and their validation are in [Network](network.md#shared-actors); hit
capture and application, which this system extends with enemy targets and
attackers, in [Damage](damage.md#shared-enemies); the stand-in's actor layer in
[Remote actor](remote-actor.md#shared-actor-stand-ins).

Sharing is one way, leader to members: a member's own enemies are never shown
to the leader or to other members. A party shares enemies unless its leader
turns it off ([Sharing](#sharing)).

Goal: party members near their leader see and fight the same enemies as the
leader, each hit counting once in the leader's world, while each member's own
world stays as it was once the party ends, except that, while the member is
in questing mode, the copies of the enemies the leader's world killed are
dead there too, where those enemies fell ([Local kills](#local-kills)),
those of the enemies it wounded are as wounded ([Copy health](#copy-health)),
and the living ones stand where the member last saw those enemies
([Takeover](#takeover)).

Non-goals:

- Followers and summons of the players, which are [companions](companions.md).
  An enemy's summons are enemies ([Leader](#leader)).
- Scaling the enemies' damage or number by party size (their health is,
  [Health scaling](#health-scaling)), shared loot, traps, and world
  events. Doors and levers are [shared mechanisms](shared-mechanisms.md).
- Prey: wildlife that flees, which the game counts as hostile
  ([Leader](#leader)).
- Kill moves, which no world plays in a party ([Kill moves](#kill-moves)).
- Save-on-join, which would need XP, skill, and item carry-over: members are
  held at run time instead ([Hold](#hold)).

## Components

| Module | Responsibility |
| --- | --- |
| `sync/enemies/EnemyPublisher` | Leader: which actors are shared, as a `SharedActorPublisher::Roster`, the actors the player's side fought, and the attackers `HitCapture` captures |
| `actor/EnemyRules` | Which actors may be shared, the hostility and dormant enemy rules the leader shares by and the member holds by, and who counts as the player's side in a fight |
| `actor/EnemyHealthScale` | Leader: the damage its enemies take, cut by the party's size ([Health scaling](#health-scaling)) |
| `actor/SharedActorList` | The actor bases listed in `PlayerHub/shared-actors/`, read at `kDataLoaded` |
| `sync/enemies/EnemyMirror` | Member: scope, roster, states and actions to stand-ins, the hold scan, releases around loads and saves, hit targets and attackers for `DamageSync` and the hits it sent, copies' health, local kills, takeovers |
| `sync/sharedactors/SharedActorCopy` | Member: one stand-in ([Shared actors](shared-actors.md#stand-in)); for an enemy also hidden until it takes its copy's place |
| `sync/enemies/EnemyLook` | Member: a stand-in's base, scale, and gear taken from the member's own copy of its enemy, the gear merged with the leader's hands |
| `actor/HeldActors` | Member: its own actors taken out of play, shown frozen or hidden, woken while hidden, given a health share, and restored as they were |
| `actor/LocalPlacement` | A member's own actor moved where its enemy shows: onto the stand-in, into its cell if needed, or to a position in its own cell; never one in furniture |
| `actor/ActorDeath` | `KillLocal`: a member's own actor killed where it stands by the local player, with its death animation or as an instant ragdoll; `IsGraphActive`: whether the actor's graph takes events; `IsKeptAlive` and `BringDownLocal`: whether an actor is essential or protected as of now, and such an actor put into the engine's essential bleedout |
| `actor/RagdollTransfer` | Pairs two actors' ragdoll bodies by bone, tells whether a ragdoll is simulated, and writes one actor's body positions, rotations, and velocities into the other's |
| `actor/ActorFlight` | A flying race's fly and wing state read on the leader, and a stand-in's flight graph driven on a member ([Dragon flight](native-interactions.md#dragon-flight)) |
| `actor/ProjectileAim` | Member: aims a dragon stand-in's breath at whom its enemy's dragon looks at ([Dragons](#dragons)) |
| `actor/HeadTracking` | Whom a dragon's head follows: read on the leader, set on a member's stand-in ([Dragons](#dragons)) |
| `actor/DragonCorpse` | Member: a dragon stand-in's corpse burnt, with or without its soul |
| `actor/DragonEffects` | Member: the sounds and dust of a dragon stand-in's takeoffs, landings, tail and wing strikes, and flybys |
| `actor/EnemyHUD` | Member: the fighting stand-ins on the enemy meter and the compass |
| `equipment/EquipmentSync` | `CaptureActorEquipment`, an enemy's items in a player's equipment shape |

## Sharing

The leader turns sharing on or off with the shared enemies switch in the
[party preferences window](ui-overlay.md#party-preferences), on by default:
`PartySync::SetSharedEnemies` sends it in `PartySettings` with the other party
settings ([Party](party.md#party-settings)), and every member gets it in
`PartyState.shared_enemies` ([Network](network.md#party)). No server option turns
it off.

While the setting is on, the members near the leader receive its enemies
([Audience and scope](shared-actors.md#audience-and-scope)). While it is off, the
leader has no audience and no member a scope; turned on again, sharing starts a
new epoch.

## Leader

`EnemyPublisher` picks the actors its roster shares; describing and streaming
them is the roster's ([Owner](shared-actors.md#owner)):

- **Scan**, every 0.5 s: the high and middle-high process lists, nearest to
  the player first, up to 64 enemies. An enemy is not the player, not a
  remote actor, not on the player's side (below), not Cowardly
  (base `kConfidence` 0), and is hostile to the player
  (`Actor::IsHostileToActor`, which counts the combat group) or has the player
  as combat target (`EnemyRules::IsEnemy`). The Cowardly rule leaves out
  prey: in vanilla every deer, elk, fox, hare, goat, chicken, and cow base is
  Cowardly, and no fighting creature is; aggression would not do, since
  mudcrabs, sabre cats, and some wolves are Unaggressive and hostile through
  their factions. A commanded actor is never prey. A dead actor is not added,
  so corpses from before the audience began are never shared.
- **Side:** the player's side (`EnemyRules::IsPlayerSide`) is the player, its
  teammates, and every actor either commands (`EnemyRules::GetCommander`):
  summons, the raised dead, and thralls, a follower's included. None of them is
  shared, and an enemy that joins it, such as a summon the leader takes over
  with Command Daedra, leaves the roster at the next scan.
- **Commanded:** any other commanded actor, such as a conjurer's atronach or a
  necromancer's raised corpse, is an enemy when it or its commander is
  (`EnemyRules::IsEnemy`): the engine finds a commanded actor hostile only to
  one already in combat with it or its commander
  ([assumption 34](#engine-assumptions)), so one that has met nobody yet, or
  fights only a member, would not pass by itself. One without a commander to
  ask is not shared. A summon is created at run time, so it has no `reference`
  and no copy. Its death ends its command, so a dead summon
  (`Actor::IsSummoned`) names no side and is not added: the leader's own,
  killed in a fight, would otherwise be shared as fought. A corpse a necromancer
  raises goes on under its own ID: its states lose `DEAD`, and its stand-in is
  spawned again.
- **Listed:** an actor whose base is listed ([Shared actor list](#shared-actor-list))
  is shared without the hostility check, if it passes `MayShare`. Arvel the
  Swift neither turns hostile nor is hit before he flees on an ignore-combat
  package, and is shared while he hangs in his web. Ambushers the dormant rule
  misses are listed too.
- **Dormant:** a dormant ambusher (`EnemyRules::IsDormantEnemy`,
  [Hold](#hold)) is shared while it is in furniture, such as a draugr in its
  coffin or alcove or a spider in its ceiling hole, which a member would
  otherwise see empty. One waiting at a post is not shared until it wakes,
  unless it is listed.
- **Fought:** an actor the player's side hits or kills during the audience
  is also shared, hostile or not, alive or dead, if it passes the same
  exclusions (`EnemyRules::MayShare`): the player's side is read from
  `TESHitEvent.cause` and `TESDeathEvent.actorKiller`. This covers actors
  that never turn hostile, such as Arvel the Swift fleeing on an
  ignore-combat package, and one killed at once, so members' copies of them
  die with them ([Local kills](#local-kills)). The events may come from any
  thread; they queue the target (up to 64 between scans), and the next scan
  adds the queued actors, looking a fought one up by form ID, since a corpse
  may have left the process lists. The fought set lasts for the audience.
- A shared enemy stays shared while it is loaded in the leader's space, dead
  or alive, even once it is no longer hostile, unless it joins the player's side.

## Shared actor list

`SharedActorList::Initialize`, at `kDataLoaded`, reads every `.txt` file in
`PlayerHub/shared-actors/` under `Config::GetDirectory`, in file name order.
The plugin ships `vanilla.txt` from `assets/shared-actors/`, which the build
copies to each install directory; a modpack adds its own file, which a plugin
update does not overwrite.

- A line is an actor base as `Plugin.esp|0xFormID`
  (`Config::ParseFormReference`), optionally followed by a tab and a note
  that is ignored; empty lines and lines starting with `;` are skipped.
- An entry from a plugin that is not loaded is skipped without a warning, so
  one file can list bases of optional mods. A malformed line or a form that
  is not a `TESNPC` is logged as a warning and skipped.
- An actor matches when its base (`GetActorBase`) is listed or, for a leveled
  actor, the base it was placed with or the leveled list's pick
  (`ExtraLeveledCreature::originalBase` and `templateBase`), so every reference
  of the base matches, including copies a mod places or spawns.
- A leveled actor runs on a temporary base, which no line can name: leveling it
  (ID 14374, SE 14256) keeps the other two in the extra data (checked by
  disassembly on 1.7.104 and 1.5.97). List the placed base, which is the same in
  every game with the same plugins. The pick, which an in-game console may show
  as the base, differs between games.
- A listed base takes in all its references, and a member's copies of them are
  held wherever it is in the party, so a base that is also placed as a
  peaceful actor should not be listed.
- The bases are kept in a set written once before the main loop reads it.
  Each side's scan asks only after its other rules, and an empty list costs
  one check.
- Listed: Arvel the Swift (`Skyrim.esm|0x039646`, `MS13Arvel`), and 51 ambusher
  bases that `masterAmbushScript` keeps at aggression 0, each with an enabled
  reference without an activate parent, which the
  [dormant rule](#hold) misses. An example is the draugr `0008009E` of Bleak Falls
  Barrow, placed from `LvlDraugrAmbushWarlock` (`Skyrim.esm|0x06F83E`). They
  cover 164 of the 181 such references in `Skyrim.esm` and the DLC masters. The
  rest are two in an unused demo cell and 15 whose base does not carry the
  script. 27 of the 785 enabled references of these bases wait outside
  furniture, and are shared there before they wake.

In furniture or out of it, the leader shares a listed actor and a member
[holds](#hold) its own copy from the first scan that finds it, as with a
dormant ambusher in its coffin.

## Member

`EnemyMirror` runs while the local player is in a party that shares enemies
and that it does not lead.

### Hold

`HeldActors` takes the member's own actors out of play while it is a member of
a party that shares enemies, wherever it is, not only near the leader:

- Held: living actors that pass `EnemyRules::MayShare` and are hostile
  (`EnemyRules::IsEnemy`) or listed, living dormant enemies
  (below), living actors a held one commands, and
  the references the leader's roster names, alive or dead, which the leader's
  enemy stands in for, except one killed for its enemy
  ([Local kills](#local-kills)). The member's side (`EnemyRules::IsPlayerSide`)
  stays in play: its followers and summons fight the stand-ins
  ([Companions](companions.md#fighting)).
- A held conjurer's summon is held with it, asked for by its commander
  (`IsCommandedByHeld`), since a held actor is hostile to nobody. It stays until
  the conjurer is released: the conjurer's frozen AI does not advance the
  effect that ends the summon.
- A dormant enemy (`EnemyRules::IsDormantEnemy`) passes `MayShare`, has
  aggression 0 (Unaggressive), has an activate parent (`ExtraActivateRef`),
  and its reaction to the player (`Actor::GetFactionReaction`, ID 37666) is
  Neutral or Enemy. Ambushers wait this way: `masterAmbushScript` and similar
  scripts keep them at aggression 0 in a coffin, alcove, or post until a hit,
  combat, getting up, or an activation wakes them to aggression 2, which
  attacks a Neutral target too. The activation usually comes from a trigger
  box that is the actor's activate parent and that fires for the player only
  (`defaultActivateSelf`). Draugr are Neutral to the player, since their
  factions have no relation to `PlayerFaction`, so the reaction alone would
  also take in townspeople. Among the enabled actors placed in `Skyrim.esm`
  that are Unaggressive and not Cowardly, the 785 with an activate parent
  are all ambushers (760 with `masterAmbushScript`, the rest ambush ghosts,
  bandits, and sailors); a missing crime faction would not have separated
  them from wildlife and horses. Ambushers without an activate parent, woken
  by detection or by another ambusher's script, are held through the
  [shared actor list](#shared-actor-list), or once hostile when their base is
  not listed. A copy left in play would wake on the member's own
  box and then be held once hostile, out of step with the leader's actor.
  Held from the start, the copy is out of sight; the leader shares its actor
  while it waits in furniture, whose stand-in lies there in its place
  ([Furniture](#furniture)), and once it wakes. A dormant actor waiting
  elsewhere stays out of sight until it wakes, unless it is listed, and one the
  leader kills before it wakes is shared as fought ([Leader](#leader)).
- Scanned every 0.5 s over the high and middle-high process lists, and on the
  next pass after a `TESCombatEvent` that puts an actor in combat with the
  player.
- Only an actor in an attached cell is held. A held actor's combat stops, its
  AI is disabled, activation blocked, its 3D culled, and Precision excludes
  it. `RemoteCollision::SetHeldBodiesIsolated` sets the no-collision bit on
  its character body and, while it lives, on its bone bodies, so bodies, ray
  picks such as the crosshair's and the swing target's, and projectiles pass
  through it; a dead one's ragdoll keeps its collision, since it is simulated
  and would fall through the world. `CombatIsolation` treats it like a remote
  actor, so nothing fights it and it fights nothing.
- A held actor neither takes nor deals a hit, whatever finds it: the actor
  hit, swing target, weapon swing, knock, and `HitData` hooks and Precision's
  pre-hit callback drop any hit with a held actor on either side,
  `SpellIsolation` attaches no hostile or detrimental effect from another
  caster to it, and the `DoDamage` health write and `HandleHealthDamage`
  guards keep any other damage off its health, so it never shows on the enemy
  meter. A swing that picks one goes on to the weapon's reach cast, as for a
  ghost ([Combat isolation](remote-actor.md#combat-isolation)), so it still
  reaches a stand-in or an object in the same place.
- Each scan first runs `HeldActors::Refresh`: it culls 3D and isolates the
  bodies again, since a reloaded 3D is drawn and collides again, releases an
  actor whose cell is no longer attached, as at a party's end, and forgets one
  whose reference is gone. Skyrim keeps a detached actor's frozen AI with its
  cell ([assumption 5](#engine-assumptions)), so an actor the member walks
  away from would otherwise return frozen after the party; a later scan holds
  it again once it is back in the process lists.
- Released, with AI and activation restored as they were, when the player is
  no longer a member (leaving, the party ending, a disconnect, which clears
  the client's party) or its party stops sharing enemies, and before a
  loading screen. A leader's disconnect
  with its seat kept does not release them, so a short disconnect does not
  bring the member's own enemies back for a moment. For a save load the
  release is SKSE's `kPreLoadGame`, which comes before Skyrim starts
  unloading the world; the `LoadingMenu` opens inside the load, so releasing
  the actors there would change them while their cells are being torn down.
  Other loading screens release them when the `LoadingMenu` opens (from a
  menu sink on the game thread, else the next paused pass) or on a pass out
  of the world. They are held again after the load.
- Around a save, `OnGameSave` restores AI and activation for the save writer
  and the first pass after the save freezes them again.
- `HeldActors::SetAwake` gives a held actor its AI back while it stays
  hidden and isolated, so its graph takes events again for a
  [local kill](#local-kills) or a furniture exit ([Takeover](#takeover)). A
  woken actor is out of the hold scans, and a save keeps its AI on.
- A held copy stays where the hold took it while its enemy is shown; only a
  [local kill](#local-kills) or the end of its stand-in
  ([Takeover](#takeover)) moves it. Disabled AI alone does not keep it
  there: Skyrim's movement job still integrates it with gravity, and without
  collision it would fall out of the world, so the
  [movement update hook](remote-actor.md#skipped-movement-update) skips it
  while `HeldActors::IsFrozen` holds (living and not woken).

#### Release

`RemoteCollision::SetHeldBodiesIsolated` writes the no-collision bit straight
into the bodies' filters. Havok checks a pair's filter only as the bodies'
bounds start to overlap, so a frozen actor keeps its contact with the ground
through the hold. The engine's furniture exit removes it: its state change
(ID 39912) queues the character body's filter as it is, with the hold's bit,
as a task (ID 36928) that writes it and has Havok check every pair again
(ID 37006, `updateCollisionFilterOnEntity`). A body moved onto other ground
while it has the bit may gain no contact there either. With the bit only
cleared again, such an actor sank into the ground once released.

- On release a living actor's character body therefore gets its filter through
  the same task (`QueueFilterUpdate`), so Havok makes its contacts anew. The
  queue keeps its order, so the write lands after that of an exit from the same
  pass. A dead actor's ragdoll lies on the world by itself and gets the plain
  write.
- `Restoring held local actor` logs each release with how far the actor strayed
  from its place. `Released local actor settled` logs a living one again 1 s
  later (`HeldActors::LogSettled`, `kSettleSeconds`) unless it was held again:
  its position, how far it moved, its height over the ground, and whether its
  controller is supported and its body collides.

### Stand-ins

Each roster enemy with a state gets an `SharedActorCopy`:

- **Spawn:** through `ActorSpawner` from the member's own copy's base
  ([Look](#stand-ins)), else the leader's resolved base, at the latest
  state's position once its cell is loaded, taking a share of
  `[Advanced] SpawnsPerSecond` (`ActorLifecycle::TakeSpawnAllowance`); a failed
  spawn retries after 1 s. Without a copy to make it from, a base this game
  does not have is replaced ([Missing base](#missing-base)). The
  stand-in is registered with `ActorRegistry::SetEnemy`, its Papyrus scripts
  are unbound once it is ready (`ActorSpawner::DetachScripts`), and the
  copy's scale, else the leader's, is applied once.
  A base of a playable race wears the leader's equipment through
  `EquipmentSync`, and so does a creature once an `SharedActorInfo` carries a
  weapon hand or armor (`SharedActorCopy::UpdateWearsEquipment`), since draugr,
  falmer, and skeletons roll their own weapon and armor from leveled lists at
  spawn and would otherwise only match the leader's in kind. A stand-in that
  starts wearing them keeps doing so until it respawns. Other creatures and
  the [substitute](#missing-base) use their own. A wearer's own inventory is removed once the equips it
  queued at spawn have run
  ([Reconciliation](appearance-and-equipment.md#reconciliation)).
- **Look:** a stand-in whose enemy's copy, the reference
  `SharedActorInfo.reference` names, is loaded, enabled, alive, and of the leader's
  enemy's race (`SharedActorInfo.race`) or of a race with the same behavior graph at
  spawn is made from that copy
  (`EnemyLook::FindSource`, once per spawn attempt): its base, its scale, and
  its gear. The reference is the same placed actor in both worlds, which a
  [local kill](#local-kills) also finds it by, while each world decides who
  stands there: a modpack may give the reference another base or leveled
  list, and each world rolls a leveled actor's pick by its own player's
  level. Made from the copy, the stand-in looks as the copy does, so the
  handoff and the local kill swap between actors that look alike, and the
  loot is what the stand-in wore. The race check keeps the leader's graph
  events playable, since the stand-in's graph is its race's. A race that
  differs passes when its `TESRace::behaviorGraphs` model for the copy's sex
  names the same file, case ignored, as the leader's race's for
  `SharedActorInfo.female`: a modpack may give a reference a race of its own, such
  as a stronger draugr, that keeps the vanilla graph. A dead copy, whose gear
  may be looted, is left out too.
  - base: the copy's own (`GetActorBase`) when it comes from a plugin. A
    leveled actor's own base is a temporary form that the engine deletes
    when it levels the actor again (ID 36460, called from IDs 37292 and
    37323, checked by disassembly), so a stand-in of a leveled copy is made
    from its leveled list's pick (`GetTemplateBase`) instead
    ([assumption 3](#engine-assumptions)).
  - The stand-in's maximum health and perks are that base's in the member's
    world; neither enters the member's hits ([Hits](#hits)).

  A stand-in made from a copy wears the copy's gear merged with the leader's
  hands (`EnemyLook::Merge`, on every `SharedActorInfo`):
  - armor: the copy's worn armor, but a shield only while the leader's
    enemy wears one (the copy's, else the leader's), since the leader's left
    hand may hold a torch, a spell, or a second weapon instead;
  - each weapon hand of the leader's, but a staff: the copy's weapon of the
    same `weaponType`, its equipped hands first, then what it carries, the
    exact form with its enchantment, and for a second hand another item than
    the first when the copy has one; the leader's weapon when the copy has
    none of the type. Torches, spells, and staves stay the leader's, which
    the leader's combat AI picks during the fight and a frozen copy never
    does, and the replayed attacks and casts need;
  - ammunition: the copy's worn ammunition when the leader's enemy wears
    some and the kind fits its bow or crossbow.

  The copy's base and look are kept until the stand-in respawns, so a copy
  that loads later does not change a stand-in that shows. The enemy's hits
  on the member still come from the leader's world, with the leader's
  weapon's enchantments and poisons ([Hits](#hits)).
- **Handoff:** a stand-in spawned while the member's own copy shows, loaded in
  an attached cell and in play (an actor the leader's side first hits that
  neither world finds hostile, or a copy no hold scan has taken yet), stays
  hidden (`SharedActorCopy::SetHidden`): its 3D is culled each pass, since it loads
  after the spawn, it is not solid, and it is left out of the member's hit
  targets and the fighting list. The roster's hold scan leaves the copy in play
  meanwhile. Once the stand-in is ready to show (`SharedActorCopy::IsReadyToShow`:
  ready for 0.1 s, its graph state applied, seated if it [awaits a
  seat](#furniture), and a wearer's equipment reconciled,
  `EquipmentSync::IsSettled`, since the reconciliation that removes the base's
  own items ran after Arvel's stand-in showed), or after 2 s
  (`kHandoffMaximumSeconds`), or when the leader's enemy dies, the copy is held
  and the stand-in shown in the same pass, so neither a gap nor both show. A
  stand-in lost before it showed leaves the copy to the hold scans.
- **Motion:** each state is played from where the stand-in is shown toward
  the new position over the time since the enemy's previous state, between
  0.05 and 0.3 s, with the heading turned the short way. On foot the stand-in
  follows at that motion's own speed (`State::pathSpeed`), so it neither falls
  behind an enemy that speeds up nor jumps after it. Placement goes
  through `ActorMovement` with the ground probe, after the peers in the pass
  so the stand-ins share its probe budget. While the enemy is in furniture
  (`SharedActorInfo.furniture` or `IN_FURNITURE`), a new placement keeps the
  leader's height without the ground probe, so a spider in its ceiling hole
  or a draugr in a raised coffin is not dropped to the floor.
- **Gait:** the legs play the enemy's graph `Speed` and `Direction`
  (`SharedActorState.speed`, `direction`), eased between states as a peer's are
  between checkpoints
  ([Locomotion](locomotion.md#graph-state)), never the ground covered: a swing,
  stagger, or taunt moves an enemy whose legs do not walk, and one circling or
  backing off faces another way than it goes. The stand-in stands below 5
  (`kMinimumMovingGraphSpeed`, Skyrim's own threshold,
  [assumption 38](#engine-assumptions)), runs from 200, and walks again under
  150; it sneaks from `SNEAKING`. A speed more than 0.3 s past its motion counts
  as 0, so a stream that ends leaves no stand-in walking on the spot. A dragon
  in flight keeps the speed measured over the states of the last 0.2 s
  ([Dragons](#dragons)).
- **Stance:** a humanoid or creature stand-in draws and sheathes with the
  leader's `WEAPON_DRAWN`. A wearer's first draw waits for its hands
  (`EquipmentSync::IsReadyForWeaponDraw`); a drawn one stays drawn while new
  hand objects are equipped, so a swap in combat happens in place and the
  graph can take the attack that follows it. A creature's graph leaves its
  non-combat behavior only on a draw and refuses attacks until then, and a
  remote actor's weapon state is held to the network's, which would sheathe a
  replayed draw. A creature stand-in is marked `creature`, so its draw
  completes on the engine's weapon state
  ([Beast graphs](locomotion.md#beast-graphs)).
- **Casts:** a humanoid or creature stand-in's hands cast through their
  casters from the leader's cast flags while it is drawn, as a remote
  player's do (`HandPresentation::ApplySpellCast`,
  [Combat presentation](combat-presentation.md#spells)): the spell in the hand
  charges, readies, releases, or loops natively, with a dual cast on the left
  caster. Its fire stays visual ([Hits](#hits)); its self-contained self
  effects that are not presented, such as a ward, apply to it natively. A
  wearer's hands come from
  its equipment; any other creature's base equips its spells only when its own AI
  fights, so `EquipmentSync::EquipHandSpells` equips the spell hands of the
  latest `SharedActorInfo` that the member's game has, once the creature is ready
  and on each new info, retried every 0.5 s up to 4 times while a spell has
  not reached its hand.
- **Shouts:** a humanoid or creature stand-in shouts natively from its
  enemy's shout bits, as a remote player does from its checkpoint
  (`VoicePresentation::ApplyShout`,
  [Combat presentation](combat-presentation.md#shout-and-power-receiver)):
  it charges, speaks its words, releases, and fires the shout, whose breath,
  wave, or projectile shows in flight and whose self effects that are not
  presented apply to it. While it holds the shout, conditions find it in combat,
  so a creature's combat-only voice idles play
  ([Shout and power receiver](combat-presentation.md#shout-and-power-receiver)).
  `SharedActorCopy` counts the enemy's shouts as `VoiceSync` counts a player's: a
  shouting state after one that was not, a charge after a release, or another
  `shout` starts the next. The shout resolves through
  `EquipmentSync::ResolveShoutOrStandIn`, so a shout the member's game lacks
  becomes Unrelenting Force. `[Gameplay] ShowShoutEffects` does not hide it.
  Death and removal end the shout. The shout acts on the local
  player, its companions, and the world around them natively, on no other actor
  ([Hits](#hits)).
- **Effects:** a stand-in shows its enemy's latest effects
  through `EffectSync` as a remote player's
  ([Active effects](combat-presentation.md#active-effects)), at once rather
  than after a hold, since enemy actions replay as they arrive, and whatever
  `[Gameplay] ShowSpellEffects` says. As for a player, the `AddTarget` hook
  drops a presented effect from the stand-in's own casts, shouts, abilities,
  and enchantments, so the effect shows once and ends when the enemy's does.
  Effect sync leaves out hostile and detrimental effects, so the stand-in keeps
  those it casts on itself, which the remote actor's
  [magic firewall](remote-actor.md#survival-and-ai-policy) refuses on a remote
  player, such as an atronach's cloak and elemental weakness. The cloak's
  spell reaches no other actor, as for any spell of a stand-in
  ([Hits](#hits)). The stand-in also keeps its abilities' scripted effects,
  which the [self allowlist](combat-presentation.md#spell-world-isolation)
  drops for a remote player, because some creatures' look comes from such
  scripts: the atronachs' `AbFXAtronachStorm` and `AbFXAtronachFlame`
  (`FXAtronachStormSCRIPT`, `FlameAtronachEffectScript`) play the storm, the
  flame trail, their shaders, and the storm armor, and their death effects.
  An explosion such a script places with `PlaceAtMe`, such as the flame
  atronach's death explosion, has no owner and acts on the member's world as
  in vanilla, on the local player included. Its damage reaches the member only
  this way: in the leader's world the enemy's own explosion has no owner
  either, so `HitCapture` sends no hit for it, and the
  [remote actor's health block](remote-actor.md#survival-and-ai-policy) keeps
  it off the member's stand-in.
- **Hostility:** a stand-in is hostile to the local player and the player
  to it, whatever its base's factions say, so conditions, spells, and other
  mods that ask `Actor::IsHostileToActor` treat it as an enemy
  ([Combat isolation](remote-actor.md#combat-isolation)). It still never
  starts combat: its motion and attacks are the leader's.
- **Fighting:** a ready, living stand-in whose state has `IN_COMBAT` and
  not `DEAD` counts as fighting the local player, whoever its enemy fights in
  the leader's world. `EnemyMirror` hands the list to `EnemyHUD` every pass;
  removing the stand-ins clears it. The vanilla HUD takes its enemies from
  combat groups, which a stand-in never joins, so `EnemyHUD` adds the fighting
  ones itself:
  - Enemy meter: the meter's target message (ID 51672, SE 50777) and its
    update (ID 51671, SE 50776) ask `Actor::IsCombatTarget` (ID 38571, SE
    37618) of the target and the player; call detours answer true for a
    fighting stand-in, so the meter shows it from the crosshair and keeps it
    while it fights, as for a local enemy.
  - Compass: after the engine fills
    `PlayerCharacter::actorsToDisplayOnTheHUDArray` from the combat groups
    that target the player (ID 41240, SE 40237, hooked at entry), the fighting
    stand-ins are appended, and the compass shows them as enemy markers.

  The player's own combat state is unchanged, so combat music does not
  start. Waiting, sleeping, and fast travel are refused near a hostile actor
  through the hostility decision, which a stand-in passes
  ([assumption 9](#engine-assumptions)).
- **Ghost:** a ready stand-in is a ghost exactly while its enemy is
  (`GHOST`, `SharedActorCopy::SyncGhost`, `CombatIsolation::SetGhost`): swings and
  projectiles pass through it to what else they reach
  ([assumption 23](#engine-assumptions)), and the member's hits on it neither
  land nor are sent. Scripts make an actor a ghost to keep hits off it, as
  Arvel's package does while his web holds him, so that a swing at both cuts
  the web. The stand-in runs neither the scripts nor the package.
- **Health:** the share from `health` is held on the stand-in
  (`ActorHealth::Target`), which the vanilla enemy meter shows. The member's
  own hits never lower it ([Remote actor](remote-actor.md#survival-and-ai-policy)),
  so it drops only with the leader's state. Since the engine's health
  callback, which points the meter at an actor the player damages, then never
  runs for it, `DamageSync` tells `EnemyMirror::OnHitSent` of each hit it
  sends on the enemy, and a drop of the held share within
  `kMeterHitSeconds` (2 s) of it applies at once and sends the meter's target
  message (`ActorHealth::TargetEnemyMeter`).
- **Death:** `DEAD` kills a ready stand-in (`ActorDeath::Kill`) and the body
  is left to the engine, unless the member's own copy of the enemy takes its
  place ([Local kills](#local-kills)). One killed in its furniture, such as a
  draugr still climbing out, leaves it first and dies 2 update passes later
  ([Native interactions](native-interactions.md#death)). A corpse cannot be
  looted or activated. Only a stand-in that was spawned alive leaves one: no
  stand-in is spawned while the newest state has `DEAD`, so an enemy the leader
  killed before the member joined, or one whose stand-in a new scope or loading
  screen removed, stays absent. A state without `DEAD` on a dead stand-in, or on
  an enemy without one, spawns it.
- **Pause:** the leader's paused states repeat the last positions, so the
  stand-ins stand still, and it sends no events to replay.
- **Furniture:** a stand-in other than the substitute or a dragon sits or lies in its
  enemy's furniture ([Furniture](#furniture)).
- A new scope removes every stand-in; `SharedActorRemove` removes one; leaving the
  world, a save load, or a loading screen removes them all and later states
  spawn them again. At a save load (`kPreLoadGame`) the stand-ins are only
  forgotten (`SharedActorCopy::Forget`, `ActorSpawner::Forget`) and the load
  destroys them: `Disable` queues a task that the
  load runs after it has released the stand-in's form ID, and that disable
  rebuilds the actor's movement controller from form ID 0 and crashes
  ([assumption 17](#engine-assumptions)). `Forget` first gives the stand-in a
  change record (`AddChange`), without which the load would leave it in the
  world as a local actor that nothing removes and the next save keeps
  ([Saves](sync-pipeline.md#saves)). Around a save, the stand-ins are
  excluded from it as remote players are.

### Missing base

`SharedActorBase::Choose` picks what a stand-in is spawned from: the member's copy's
base, else the leader's, else, when the member's game has neither:

1. **A base of the enemy's race** (`SharedActorInfo.race`), since most modded enemies
   are new actors of a vanilla race. The race's graph is the enemy's, so
   movement, attacks, casts, shouts, and furniture replay as from the leader's
   own base, and a humanoid wears the leader's equipment. The game's actor bases
   are indexed by race once, at the first enemy that needs it, without dynamic
   bases, face presets, ghosts, invulnerable actors, and bases that take their
   traits from a template, whose own race is a placeholder (`FoxRace` for the
   leveled ones of Skyrim.esm). Among a race's bases the order is: not unique,
   essential, or protected; of the enemy's sex; aggressive; respawning; nearest
   to `SharedActorInfo.level`. This finds an ordinary enemy of the race with a likely
   name. The enemy's ID picks among equals, so several enemies differ and each
   keeps its look when it respawns.
2. **A vanilla dragon** for a flying enemy ([Dragons](#dragons)).
3. **The substitute**, a storm atronach (`EncAtronachStorm`, Skyrim.esm
   `0x23AA8`, `SharedActorCopy::State::substitute`), for an enemy whose race the
   member's game lacks too, or has no base of. Its graph is not its enemy's:
   - `SharedActorBase::GetSubstituteEvent` turns the enemy's strikes into its
     own: any `attackStart*`, `bowAttackStart`, or `bashStart` into
     `attackStart_Attack_Swipe`, and those naming `Power` into
     `attackPowerStart_ForwardAttack`. These patterns cover every attack event
     the races of Skyrim, Dawnguard, and Dragonborn name. `staggerStart` stays,
     every `recoil*Start` becomes `recoilStart`, and nothing else is replayed.
   - It draws, moves, casts the enemy's spells that the member's game has, and
     shows its effects as any creature stand-in does. It wears and holds none of
     the leader's equipment, plays no shouts, for which its graph has no events,
     and sits in no furniture.

The storm atronach was chosen because its hits read clearly both ways, it can
cast, and it is rare enough to be taken for a placeholder. A wisp (`EncWisp`)
was dropped: its graph has no ragdoll and one attack, so neither the member's
hits nor the enemy's showed. The flame atronach was left out for its death
explosion, which would harm the member ([Effects](#stand-ins)).

`Spawned enemy stand-in` logs the enemy's base and race, the resolved base, and
`substitute`.

### Furniture

`SharedActorCopy` keeps the leader's `SharedActorInfo.furniture`, resolved in
the member's game (`FormLookup::ResolveFormID`; 0 when it lacks the plugin), and
drives `ActorFurniture` as `FurnitureSync` drives a remote player's
([Furniture](native-interactions.md#furniture)):

- **Linked reference:** each furniture is set as the stand-in's linked
  reference without a keyword (`ExtraDataList::SetLinkedRef`), and the last
  stays for the exit. Every placed ambusher links to its furniture this way,
  and the coffin, alcove, ceiling hole, and web idles of `Skyrim.esm` check
  that reference's base ([assumption 21](#engine-assumptions)), so a stand-in
  without it has no entry idle.
- **Seat:** a stand-in spawned while the enemy has furniture resumes in it
  (`ActorFurniture::ResumeFurniture`): once ready, its native instant entry
  snaps it onto the marker nearest the enemy. When the entry point choice
  (ID 39923) offers none, as for furniture whose idles are all instant, the
  quick entry (ID 37324) is called with that marker directly, as Skyrim's own
  reseat (ID 29122) does ([Furniture](native-interactions.md#enemy-stand-in-seats)).
  The member's held copy in the same furniture does not block it
  ([assumption 22](#engine-assumptions)).
- **Awaiting the seat:** a stand-in spawned while its enemy has furniture or
  `IN_FURNITURE` stays concealed (`SharedActorCopy::IsConcealed`), as a hidden
  handoff stand-in is (culled, not solid, out of hit targets, the fighting
  list, and ragdoll sources), until it is seated in its target furniture,
  its enemy is out of furniture, or the enemy dies (`Shared actor stand-in stopped
  waiting for its seat` in the log, with the reason). A stand-in whose seat
  fails thus shows only once its enemy stands, never standing beside the
  furniture. The substitute waits concealed until its enemy is out.
- **Later furniture:** a shared enemy that enters furniture is followed with
  the transition entry once the stand-in's locomotion has settled, shown as
  it walks in, as a remote player's.
- **Events:** while the enemy has furniture, the leader's graph events are
  skipped: the enemy's exit event comes only after the `SharedActorInfo` that
  clears it. While the stand-in plays a furniture transition after that, they
  wait unplayed, and those older than the replay's 1 s limit are dropped
  ([Replay](#replay)).
- **Exit:** when `furniture` clears while the stand-in is still seated, the
  first waiting event named as a furniture exit idle's (`Idle` prefix and `Exit`
  in the name, as `IdleSleepLayExitStart`, `idleSleepHoleExitStart`, and
  `IdleWebExit`; `IsFurnitureExitEvent`) is sent through
  `ActorFurniture::StartExitWithEvent`, and the events before it are dropped: a
  seated graph may also take other events, such as `IdleStop`, without leaving
  its furniture. Taken, the exit idle plays as the enemy chose it and the
  stand-in is set to WantToStand or WantToWake, and the clip's exit handler ends
  the furniture. The stand-in's own get-up would pick by the exit idles'
  conditions, which a stand-in without scripts may fail, such as Arvel's web
  exits, which need the `Variable03` actor value his web's script sets. A
  refused event is dropped (`Shared actor stand-in graph refused its source's
  furniture exit`). With none taken within 0.5 s (`kExitEventWaitSeconds`), the
  stand-in's own get-up runs, then the forced exit, as for a remote player
  (`Shared actor stand-in got no furniture exit event from its source`, with the
  waiting events).

### Dragons

A shared enemy of a flying race flies, lands, perches, and breathes on its
members as the leader's does. Its stand-in's base decides
(`SharedActorCopy::State::flies`): the member's copy's or the leader's, else one of
its race ([Missing base](#missing-base)), else `EncDragon01FireNoScript`
(Skyrim.esm `0x0F8115`), since every vanilla dragon
race uses `DragonProject.hkx` and so takes the leader's events.

- **Leader:** each state carries Skyrim's fly state (`ActorFlight::ReadFlyState`,
  `ActorState::GetFlyState`), the wing stroke while cruising or in a flight
  action (`ActorFlight::ReadWingState`), none of either once dead, and
  `data.angle.x` as `pitch`: the body's pitch in flight and the aim on the
  ground. A living dragon's states also carry `look_target`, whom its head
  follows (**Head** below).
- **Transitions:** takeoffs, landings, hovers, and perch landings are replayed
  graph events ([Replay](#replay)), so the stand-in plays the variant the
  leader's dragon chose, such as a crash or a tower landing.
  `ActorFlight::Apply` runs every pass with the state's fly state
  (`ActorRuntime::Update`'s `ActorFlight::Request`) and sends no event for a
  change (`Flight::replaysEvents`), except on its first pass, which brings a
  stand-in spawned for a flying dragon into flight. A takeoff whose event never
  came is sent in its place: the graph still on the ground 0.3 s into the state
  with no flight event taken since 1 s before it (`MissedTakeOff`), as when the
  leader's dragon takes off before its new stand-in is ready. The check of the
  graph's own state ([Dragon flight](native-interactions.md#dragon-flight))
  waits 5 s after a replayed flight event, whose transition may outlast or
  precede the source's fly state by seconds: a stand-in took up to 4.6 s to its
  hover, and a source kept its hover state over 2 s after its `HoverStop`.
- **In flight** (`Multiplayer::IsAirborne`: any fly state but none and
  `perching`), the stand-in's gait stands, its speed is measured in three
  dimensions, its heading rate between states banks it, `pitch` tilts it, and
  the ground probe is off. The flight channels drive its graph
  (`ActorRegistry::SetFlightChannels`), and `ActorAnimation` leaves its speed
  and turn variables to them.
- **On the ground or a perch**, `ActorFlight::Release` clears the channels
  (`ActorRegistry::ClearFlight`), the gait drives it as any creature, its body
  levels out, and `pitch` goes to `data.angle.x` alone
  (`ActorMovement::ApplyFlyerPitch`), since a network-placed actor skips the
  movement update that would level it.
- **Perches:** Skyrim's perches, nests, and mounds are furniture, but a
  stand-in never enters them as furniture: the replayed events land it there,
  its events are not skipped while its enemy has furniture, and it does not
  await a seat. The perch's pose sets the sitting state without a furniture
  request, which the furniture recovery would take for a stuck exit, holding the
  dragon for 10 s and dropping its takeoff; so `ActorRuntime::Update` runs no
  furniture for a dragon, and `ActorFurniture::EndPerchPose` clears the state
  once it is in the air. A stand-in spawned while its enemy is on one, not in flight,
  gets the instant entry event of that furniture's base (`GetPerchEvent`: word
  wall, tower, rock, tower attack, nest, mound, trap, and Dawnguard's lake
  dive), once it is ready. Other furniture leaves it standing at the enemy's
  position.
- **Head:** a dragon turns its neck to its target, up to 120 degrees while it
  shouts on a perch, where its body cannot turn, and only its combat gives it
  one ([assumption 37](#engine-assumptions)), which a stand-in never has. So the
  leader sends the party member or companion the dragon's head tracks
  (`HeadTracking::ReadTarget`, `PartyActors::Identify`), and each pass
  `SharedActorCopy` sets the same actor of this world (`PartyActors::Resolve`)
  as the stand-in's combat head target (`HeadTracking::SetTarget`), none while
  that actor is not loaded here. The target travels rather than an angle,
  because the head is far from the dragon's origin and the breath harms in the
  member's own world, where the target may stand a little elsewhere.
- **Breath:** a shout like any other enemy's ([Stand-ins](#stand-ins)), which
  harms in the member's own world ([Hits](#hits)). Skyrim aims a ball only for a
  dragon in combat, and a flame by the head alone
  ([assumption 26](#engine-assumptions)), whose rays miss whoever stands between
  the middle and the rim of its cone
  ([assumption 29](#engine-assumptions)). A stand-in has no combat, and its head
  need not point exactly, so `ProjectileAim` aims its shouts at the target the
  head has, with the hooks that aim a remote player's spells ([Strike
  point](combat-presentation.md#strike-point)). Each pass
  `ProjectileAim::SetBreathTarget` stores the middle of the target's body and its
  level velocity (`ActorRegistry::AimTarget`, with `shoutsOnly`), which the hooks
  read on the projectiles' threads:
  - A flame's rotation, as `FlameProjectile::UpdateImpl` takes it from ID 44212
    (SE 43021, call detour), points from the fire node at the target in every
    update, so its rays, cast in the first, have the target in their middle.
    `FlameProjectile::ShouldUseDesiredTarget` (vfunc 0xC1) answers true for it
    during its life of 1 s, which makes a race without
    `kSpellsAlignWithMagicNode` use that rotation too; past it, true would keep
    the flame alive. Skyrim's own branch for a target is not used, because it
    leads a moving target by the flame's speed, while the rays strike at once.
  - Any other projectile, such as a ball, gets its launch angles in
    `SpellLaunchHook` ([Spell world
    isolation](combat-presentation.md#spell-world-isolation)), led by the
    target's velocity over its flight, as Skyrim's combat leads it.

  A target farther from the body's direction than the graph's
  `LookAtHeadingMaxAngle` (80 degrees without the variable) is left alone, as the
  head turns away from it there ([assumption 37](#engine-assumptions)) and the
  breath would leave through the neck; so is one that is not loaded. The breath
  then follows the mouth. In the air, on a perch, and in a nest,
  mound, or trap (`IsDragonOffItsFeet`) it does not wait for the weapon state
  (`ShoutRequest::ignoresWeapon`): `dragonbehavior.hkx` finishes a draw only on
  the ground, refusing `equip` on a perch and taking it in flight without a draw.
  A stand-in spawned in flight or on a perch, as for a dragon already fighting
  when the party forms, so stays in `kWantToDraw` or `kDrawing` until it first
  stands on the ground, which a dragon that only flies between perches may never
  do. Skyrim's shout start and voice update do not read
  the weapon state, and every flight, hover, and perch state takes `shoutStart`.
- **Sounds and dust:** the wing flaps and roars are `SoundPlay` annotations of
  the graph's clips, which the stand-in's graph plays itself. The flight roar's
  clip, `MTFlight_Roar.hkx`, plays on a replayed `roarStart`, which the leader's
  dragon sends from its idle `DragonFlightRoar` (Skyrim.esm `0x0435E1`, a random
  chance without a combat condition), often a third of a second after a takeoff
  ends. The graph takes it only while cruising, so it waits for a stand-in still
  taking off ([Replay](#replay)). The rest come from the base's
  `dragonActorScript`, unbound like every script, on graph events:
  `DragonEffects` takes its place for an enemy with `SharedActorInfo.dragon_script`,
  with the forms every vanilla dragon's script names: Skyrim.esm's
  `FXDragonTakeoffImpactSet` (`0x019A01`), `FXDragonLandingImpactSet`
  (`0x02BD39`), `FXDragonTailstompImpactSet` (`0x03F819`), and `NPCDragonFlyby`
  (`0x018B58`). The graph output sink records `DragonTakeoffEffect`,
  `DragonLandEffect`, `DragonForcefulLandEffect`, `DragonTailAttackEffect`,
  `DragonLeftWingAttackEffect`, `DragonRightWingAttackEffect`, and
  `DragonPassByEffect` (`ActorRegistry::RecordDragonEffect`), and the next pass
  plays them (`DragonEffects::Play`) with the script's nodes and pick lengths;
  a concealed stand-in's, or one's without the script, are dropped. The flyby
  follows the local player, not the enemy's target
  ([assumption 28](#engine-assumptions)).
- **Equipment:** a dragon's worn armor is the blood and skin effects its script
  equips, so a stand-in never wears the leader's.
- **Script:** whether a dragon runs `dragonActorScript` is the leader's to say
  (`SharedActorInfo.dragon_script`, `DragonCorpse::HasDeathScript` on its own
  actor). The stand-in's base does not tell: a leveled dragon has the script
  from its own base, such as `lvlDragon` (Skyrim.esm `0x05EACE`), while the pick
  that `SharedActorInfo.base` names is a `NoScript` one, such as
  `EncDragon01FrostNoScript` (`0x0F8116`). Skyrim binds scripts after it creates
  the reference, so the leader asks again on each scan until it finds the
  script, and then sends the info again.
- **Death:** a dragon is killed as any stand-in. `dragonActorScript`, which
  burns a dead dragon and gives its soul, never runs on a stand-in, so
  `DragonCorpse` takes its place for an enemy that has it. Once the local
  player is within 1024 units of the corpse, the script's own range, checked
  every second:
  - In [questing mode](#local-kills), a dragon whose reference the member's
    game lacks or has disabled, and every one created at run time, runs
    `MQKillDragonScript.DeathSequence` on `MQKillDragon` (Skyrim.esm `0x35D56`)
    for the corpse: the member absorbs a soul, which may also advance `MQ104`
    in the member's world, and the corpse burns.
  - Otherwise the corpse only burns: `DragonCorpse` replays the sequence's
    skin animations, shaders, hand effects, and sounds at the script's times
    through the script engine, with the forms the quest's script holds as
    properties, so a mod that changes them changes the burn. The soul, its
    effects, and the quest stage are left out.
  - A corpse in the script's `NoDragonAbsorb` faction does neither.

  A questing member's own copy dies as any other ([Local kills](#local-kills)),
  still has its scripts, and gives its soul itself; until then its stand-in
  only burns, so one dragon never gives two souls.
- Logs: `Shared actor flight changed`, `Shared actor look target changed`, and
  `Shared dragon has its script` on the leader; `Remote flight state changed`,
  `Shared actor stand-in graph took a flight event`,
  `Shared actor stand-in look target changed`,
  `Shared actor stand-in spawned on a perch`, `Dragon stand-in effect`, and
  `Dragon stand-in corpse burns` on a member. A roar logs `Shared actor roars` as
  the leader sends it, `Shared actor stand-in graph took a roar` or the refused line
  ([Replay](#replay)) as the member replays it, and `Dragon stand-in roar sounds`
  as its clip reaches the sound (`NPCDragonFlightRoarTag`).

### Copy health

While `[Gameplay] QuestingMode` is on, a member's held copy of a leader's enemy
takes the enemy's health, so the member's quests that wait for an actor to be
worn down or beaten, rather than killed, advance: conditions on
`GetActorValuePercent` or `IsBleedingOut`, such as those of Durnehviir's scene
`DLC01VQ05DragonFightShouts`, scripts that poll the health, such as
`MQ304TsunScript`, and `OnEnterBleedout` scripts, such as those of brawls
(`DGIntimidateAliasScript`) and the Companions' training fights
(`C00TrainerScript`).

- The copy is the reference `SharedActorInfo.reference` names, once a hold scan found
  it [held](#hold) and alive (`Enemy::heldCopy`). It gets the newest state's
  `health` as a share of its own maximum (`EnemyMirror::SyncCopyHealth`,
  `HeldActors::SetHealthShare`), up as well as down, and 0 once the enemy is
  dead. A copy about to die for its enemy ([Local kills](#local-kills)) is left
  out.
- It is written only when the enemy's health changed or the copy was held anew:
  `Actor::Update` (ID 37347) returns at once for an actor whose AI is off, so a
  held copy neither regenerates nor gets up from a bleedout by itself.
- A drop writes the damage modifier directly (`ActorHealth::SetShare`). Skyrim's
  own damage handling (`HandleHealthDamage`) would queue a kill at 0, and at low
  health may put a copy that is not essential into a bleedout at random (ID
  38631).
- At 0 an essential or protected copy goes down in the engine's essential
  bleedout (`ActorDeath::BringDownLocal`), as from a lethal hit, which sends its
  bleedout event. `KillImpl` without a killer does this: the kill handler lets
  only the player kill a protected actor and nobody an essential one (ID 37229).
  A copy whose enemy dies goes down the same way when it may not die. Any other
  copy keeps 1 point, since only a local kill may end it.
- A rise to 1 point or more ends the bleedout through the engine's health
  callback (ID 38492). The callback then heals the actor in full while its
  bleedout timer runs, which each end of a bleedout sets to 2 s and a frozen
  actor never counts down, so the share is written again after it.
- Whether a copy is essential or protected is read after the engine's own flag
  update (ID 37227, SE 36245; `ActorDeath::IsKeptAlive`), here and for a local
  kill: that update runs only in `Actor::Update` and the kill handler, so a
  frozen copy's flags would outlive the quest stage that set them.
- A released copy keeps its health and bleedout, and Skyrim regenerates it and
  gets it up as any actor. Turning the setting off leaves the copies at the
  health they had.
- Log: `Local copy took its enemy's health`, for each hold and each tenth of the
  maximum the health crosses, with `down` for a bleedout.

### Local kills

While `[Gameplay] QuestingMode` is on ([Configuration](configuration.md#gameplay)),
a leader's enemy that dies also dies in the member's world, so the member's
quests that need it dead and its locations to clear count the kill:

- The member's copy is the reference `SharedActorInfo.reference` names, resolved
  through `FormLookup`; the same reference the [hold](#hold) takes out of
  play. An enemy without one, created at run time in the leader's game, has
  no copy, and its stand-in dies as before.
- `EnemyMirror` tries the copy in the first pass whose newest state has `DEAD`,
  before `SharedActorCopy` would kill the stand-in. A copy that is loaded in an
  attached cell, enabled, and alive is woken in the hold (`StartLocalKill`,
  [Hold](#hold)), hidden and isolated, and the stand-in lives on
  (`Enemy::killWaiting`, `SharedActorCopy::State::deathDeferred`): it finishes
  its last living motion and keeps replaying but does not die. A frozen copy's
  graph is inactive and takes no event (its `hkbBehaviorGraph::isActive` is
  clear), so a copy killed as it was released played no death; the kill waits
  until `ActorDeath::IsGraphActive` holds, or 1 s (`kGraphWaitSeconds`) has
  passed. A copy not held, such as one whose enemy left the roster, stays in
  play for its kill.
- The kill (`FinishKill`) first moves the living copy where the stand-in
  shows (`LocalPlacement::Move`: `SetPosition` and heading in the same cell,
  `MoveTo` into the stand-in's cell otherwise, so the corpse is saved with the
  cell it lies in, then the 3D warped there). A copy that
  [takes the stand-in's ragdoll](#ragdoll-transfer) stays hidden in the hold;
  any other is released from the hold and the stand-in removed in that pass,
  so the copy shows only in the stand-in's place. Without a ready stand-in, such as for an enemy shared already
  dead or a state that arrives dead at scope start, the copy is moved to the
  leader's latest state's position and heading when that position lies in the
  copy's own cell (its interior, or the exterior cell `TES::GetCell` finds
  there), and otherwise stays where it stands. One whose enemy the roster or a
  new scope removed while the kill waited moved then ([Takeover](#takeover)),
  or, in furniture, dies beside it.
- A copy in furniture first leaves it: `ActorFurniture::LeaveLocalFurniture`
  runs `Actor::StopInteractingQuick`, the engine's instant exit that
  `TESObjectREFR::MoveTo` (ID 56626) runs on an actor before moving it; one
  whose exit fails dies in its furniture.
- The copy dies where it stands 2 engine update passes later
  (`kPlacementPasses`), with the local player as its killer and the death
  event sent (`ActorDeath::KillLocal`), so the kill counts then whether or not
  its corpse shows yet. A held copy's graph does not drive
  its bone bodies, so they stay where the copy was last in play, and a copy
  killed in the pass it moved started its ragdoll there: its corpse lay at that old place while
  its reference and quest marker were at the stand-in's. A furniture exit
  also queues work that runs on the actor's next updates and puts its bodies
  back on the biped layer, and a copy killed in the same pass as its exit had
  its ragdoll taken off the dead layer, so character controllers threw the
  corpse, sometimes through the floor. The member's corpse holds its own
  inventory, which the member can loot; one that does not take its stand-in's
  ragdoll plays its own death.
- A loading screen or the member no longer holding drops the waiting kills:
  their living copies stay alive, and one whose enemy is still in the roster,
  or that is pending, is tried again later.
- An essential or protected copy is kept alive and held, brought down
  ([Copy health](#copy-health)): the member's world may still need it. A dead,
  deleted, or registered one is left as it is.
- A copy that is not loaded is retried on each hold scan while its enemy is
  in the roster, and then moved onto the stand-in's corpse. One whose enemy
  leaves the roster or the scope first is kept by reference and dies where
  it stands once it loads, until the member stops holding.
- A killed copy is not held again, also when the leader's enemy revives.
- The setting is read when an enemy dies and on each hold scan, so turning it
  on kills the copies of the roster's dead enemies on the next scan; turning
  it off brings back no copy.

#### Ragdoll transfer

Goal: at a local kill the member's corpse continues from where and how the
stand-in's body was, rather than jumping to the copy's own pose and death.
Non-goal: playing the leader's death animation or kill move, which replay
leaves out ([Replay](#replay)).

- A held copy moved onto a shown, living stand-in that is not the substitute takes
  its ragdoll when `RagdollTransfer::MatchBodies` pairs every body of each
  actor's ragdoll with one of the other's and their scales match within 0.01
  (`KillWait::takesRagdoll`). The ragdoll is the bodies the active graph's
  `hkbCharacter::ragdollDriver` lists (`hkbRagdollDriver::ragdoll`, `+0x88`),
  which are the `bhkRigidBody` objects of the bone nodes in the actor's
  third-person 3D, paired by the node whose collision object holds each one; a
  name two bodies of one actor share pairs neither. A stand-in made from the
  copy ([Look](#stand-ins)) has its race, sex, and scale, so its skeleton is
  the copy's; one made from the leader's base at another scale, or whose
  skeleton differs, and the substitute do not match.
- Such a copy stays held, woken and hidden, through its placement passes; the
  stand-in keeps playing. Then the copy is released from the hold, so the
  corpse has its activation and collision back, culled again in that pass, and
  killed as an instant ragdoll (`ActorDeath::KillLocal` with
  `a_ragdollInstant`), so no death animation pulls its bodies toward another
  pose. The stand-in turns passable (`SharedActorCopy::SetPassable`: not solid, its
  bone bodies without collision through `RemoteCollision::SetSkeletonIsolated`),
  so the copy's ragdoll, which lies in the same place, does not push it.
- The stand-in finishes its last living motion and keeps that position, heading,
  and stance (`SharedActorFlags::kStance`: drawn, sneaking, flight) while it
  waits (`AcceptDeath` in `SharedActorCopy`); a dead state changes only its
  health and other flags. The leader's game moves a dead enemy's reference with
  its ragdoll, to about 40 to 110 units above its feet, mostly before the first
  `DEAD` state is sampled, and a dead enemy's weapon is not drawn. A stand-in
  following them rose and sheathed within the wait, and its corpse started in
  the air with that upward velocity. A copy without a stand-in still goes to the
  leader's latest position.
- `KillImpl` (ID 37896) only queues the death's action,
  `ActionRagdollInstant` (default object 110) or else `ActionDeathWait` (95),
  and until the ragdoll takes over on a later graph update its graph keyframes
  the bodies to the copy's own pose: the graph manager's update (ID 63358)
  drives the ragdoll in its pre-physics step (ID 63587) before it copies the
  generated pose into the bone nodes (ID 63589), so a pose written to the
  nodes would never reach the bodies (checked by disassembly on 1.7.104).
  Once every body of the copy's ragdoll is simulated
  (`RagdollTransfer::IsSimulated`: motion type dynamic or an inertia type,
  none keyframed or fixed), `RagdollTransfer::Transfer` gives each body the
  stand-in's paired body's position, rotation, and linear and angular
  velocity: the stand-in's bodies follow its animation and movement, so their
  velocities are its body's motion. The ragdoll is simulated in the pass after
  the kill, its graph no longer moves the written bodies, and its nodes follow
  them before the frame it first shows. In that pass the copy shows and the
  stand-in is removed.
- A copy whose ragdoll is not simulated after 1 s (`kGraphWaitSeconds`), or
  whose stand-in is gone or no longer qualifies, shows as it lies, and the
  stand-in is removed. A stand-in lost before the hidden kill leaves the copy
  to the shown kill. A loading screen or the member no longer holding shows a
  hidden corpse as it lies.
- Logs: `Local copy of a dead leader enemy took its place` carries
  `takesRagdoll` and the body counts; `Killed local copy of a leader enemy
  hidden`; `Local corpse of a leader enemy took its stand-in's ragdoll` with
  `simulated`, the wait, whether the bodies were written, the stand-in's `rise`
  over the leader's enemy's last living position, and the `maximumSpeed` of the
  written bodies in units per second; `Shared actor stand-in keeps its last
  living place` with the dead state's offset from it.

### Takeover

While `[Gameplay] QuestingMode` is on, a member's living held copy takes the
place of its enemy's stand-in as the stand-in goes, so once released it goes on
from where the member last saw the enemy, facing the same way, rather than from
where the hold took it.

- It covers every end of a stand-in but a save load and a local kill: the
  member leaving the party, the party ending, sharing turned off, a disconnect,
  the member leaving the leader's scope, an enemy the leader's roster removes,
  and a loading screen or a pass out of the world. A save load tears the world
  down, so its copies stay (`CopyRemoval::kForget`).
- The copy moves when the stand-in goes, not when the hold ends
  (`EnemyMirror::TakeStandInPlace`, from `RetireEnemy` and `ReleaseForLoad`):
  the stand-in then still names the cell to move into. A copy whose hold goes
  on, as after a roster removal, waits there hidden. When the hold ends too, the
  scope ends first, so the copy shows only in the stand-in's place, in the pass
  the stand-in goes.
- The place is the ready stand-in's, into its cell if needed, or else the
  leader's latest position when it lies in the copy's own cell, as for a
  [local kill](#local-kills) (`FindEnemyPlace`, `HeldActors::Move`).
- A copy in furniture first leaves it. It is woken in the hold, and its enemy
  moves from the roster to `s_takeovers` with its stand-in, which stands still
  and shows meanwhile (`FinishTakeover`): once the copy's graph is active, or
  after 1 s (`kGraphWaitSeconds`), the copy leaves its furniture and moves, and 2
  engine update passes later (`kPlacementPasses`) it is released, or frozen again
  while the member still holds, and the stand-in is removed.
  `HeldActors::ReleaseAll` leaves out these copies.
- A copy stays where it is when it is dead, not held, or not loaded in an
  attached cell; when its place cannot be reached; when it sits in the
  furniture its enemy sits in; and, for a flying race, unless both it and its
  enemy are airborne or both are on the ground, neither on a perch: a frozen
  copy keeps its fly state, so one on the ground would fall from the air. A copy
  in furniture also stays at a loading screen, which leaves no pass for the exit.
- The member's other held actors have no stand-in and are released where they
  were held.
- The setting is read as the stand-in goes.
- Logs: `Local copy at its enemy stand-in's end`, with whether it moved, sat in
  furniture, or why it stays, and `Local copy left its furniture for its enemy
  stand-in's place`.

### Replay

`SharedActorCopy` replays the leader's graph events raw on the stand-in through
`AnimationFirewall::NotifyNetworkAnimationGraph`: a humanoid or creature
stand-in has its source's vanilla graph, and the isolation already keeps its
swings and spells harmless. Left out:

- locomotion (`move*`, `turn*`, `cannedTurn*`, `Cyclic*`, `SprintStart`,
  `SprintStop`, `sneakStart`, `sneakStop`, `IdleForceDefaultState`), which the
  stand-in's own movement state sends. A wolf's graph refuses replayed
  `moveForward` and `moveBackward`, and a replayed canned turn holds it in
  `CannedTurnState`, where it refuses the movement state's events too, while
  the states already turn it;
- `Ragdoll` and any event naming `Death`, which `DEAD` drives;
- any event naming `KillMove` or `Paired`;
- draw and equip events (`AnimationEvents::IsWeaponTransitionTraceEvent`) and
  `combatStanceStart` and `combatStanceStop`
  (`AnimationEvents::IsCombatStanceEvent`), which `WEAPON_DRAWN` and a
  wearer's equipment drive: a replayed stance start would draw a creature
  before its `WEAPON_DRAWN` arrives, and the weapon state hold would sheathe
  it again;
- cast events (`AnimationEvents::IsCastAnimationEvent`, a creature's
  `Spell_*` included), which its casters send;
- voice events (`AnimationEvents::IsVoiceAnimationEvent`: `shoutStart`, the
  release's `*BreathExhale*` and `Shout*` events, `shoutStop`), which its
  voice caster sends;
- on the [substitute](#missing-base), whose graph is not its enemy's,
  everything but strikes, staggers, and recoils, which become its own events.

Each event is sent with the stand-in's `kAttackingDisabled` and
`kCastingDisabled` cleared for that call only, as `AttackDispatch` does for a
remote player's attack: the flags keep its AI from fighting, but its graph
also refuses a replayed attack while they are set. Events reach only a ready,
living stand-in, not while it is in furniture ([Furniture](#furniture)) but a
dragon on its perch, in arrival order, at most 48 waiting per stand-in (the
oldest dropped). A paused leader sends none, so events that arrive before the states that end its pause
are played.

Each queued event keeps the sample time of the `SharedActorActions` that carried it,
since the states sent before it may be replaced by a batch that arrives after
it ([Interest and delivery](interest-and-delivery.md)). An event more than 1 s
older than the leader's newest `SharedActorStates` or `SharedActorActions` is
dropped unplayed: a stalled connection delivers its backlog in one pass, and
the stand-in would otherwise play seconds of attacks long after its enemy did.
An event the graph refuses holds the events behind it while it is retried:

- an attack, power attack, bow draw or release (any event naming `attack`),
  `blockStart`, a dragon's flight event (`AnimationEvents::IsFlightEvent`), or
  its `roarStart` waits up to 1 s, since the graph refuses it while the
  stand-in's previous swing, shout, takeoff, or landing still plays, which can
  end later than its enemy's;
- an event ending in `Stop`, but a flight event, is dropped at once: the
  graph is not in the state it stops, as after an idle the stand-in never
  played. So are `blockAnticipateStart` and `blockHitStart`, which only a raised
  block takes, since a retry only holds back the enemy's next attack;
- any other event, such as an attack while the draw that precedes it still
  plays, is retried for 0.25 s.

An accepted swing or bash (`GetStartedSwing`: an attack or bash start, a bow's
draw excepted) owns the stand-in's graph until its attack state ends, as a
peer's attack does (`AttackDispatch::Own`,
[Dispatch](combat-presentation.md#dispatch)). Meanwhile the stand-in stops and
starts walking with its enemy, but without `moveStart` and `moveStop`, which the
states a swing plays in do not take ([assumption 39](#engine-assumptions)): each
would be refused and retried for the rest of the swing. A dragon's attacks are
left out, since an owned attack holds back its breath
([Shout and power receiver](combat-presentation.md#shout-and-power-receiver)).

A stand-in never waits for its graph to take a locomotion edge before it moves
(`ActorAnimation::GetTranslationMode`,
[Translation](locomotion.md#translation)): a graph that refuses one plays a clip
of the enemy's, whose motion the states carry. A human's swing blends from the
standing clip to the walking and running ones by its speed, which the graph eases
itself ([Graph state](locomotion.md#graph-state)).

Shots that came with the events are not replayed: `SharedActorCopy::SyncShots`
hands them to `ArrowPresentation` after the replay
([Shots](combat-presentation.md#shots)), under the same 1 s age limit. A
stand-in that is concealed or not ready launches none.

Refused and late-taken events are logged (`Shared actor stand-in graph refused an
event`, `Shared actor stand-in graph took a retried event`) with the time waited and
the event's age; debug builds add the stand-in's active clips. The mirror's
5 s summary counts replayed, skipped, dropped, and `stale` events.

Staggers and recoils are replayed like any other event and play out on the
stand-in; [graph recovery](remote-actor.md#graph-recovery) does not revert
them.

## Hits

All hits judge in the attacker's world and apply in the victim's, through
[Damage](damage.md#shared-enemies)'s capture and application:

- **Member on enemy:** the local player's melee hit, arrow, and spell
  effects on a stand-in are captured as on a party member's stand-in, with
  `target_enemy_id`, measured as a hit between members: the share of the member's [reference health](damage.md#units) at the enemy's
  `SharedActorInfo.level`. The member keeps its skill XP, sees its effects on the
  stand-in, and is fed by its absorb effects
  ([Shown effects](damage.md#shown-effects)).
  The leader applies it to the real enemy with the member's stand-in as the
  aggressor (`HitApplication::ApplyToActor`), measured by its own reference
  health at that level, with the real enemy's armor, block, resistances, and
  perks. Only the leader's version of the enemy, its health and gear, decides
  how much a hit takes off it, whatever the member's version of it is. The
  enemy staggers, aggroes the member's stand-in, and may die, a kill that
  counts as the leader's in the leader's questing mode
  ([Remote actor](remote-actor.md#kill-credit)).
  The member drops its hits while the leader is paused; the leader drops
  those that waited out its pause or a stall
  ([Damage](damage.md#application)).
- **Enemy on member:** in the leader's world a shared enemy fights a party
  member's stand-in, and one of a member's [companion](companions.md#fighting);
  the leader's followers and other local actors stay isolated from both. It
  judges the stand-in as it judges the leader, hostile exactly when it, or for a
  commanded enemy its commander, is hostile to the leader, and hears the
  member's walking, running, and sneaking from the member's movement state, so
  it notices and attacks a member as it would the leader ([Remote
  actor](remote-actor.md#combat-isolation),
  [Detection](remote-actor.md#detection)). Its melee hits, arrows, and spell
  effects, but not its shouts', on the stand-in are captured with
  `attacker_enemy_id`, whatever friendly fire says. The member applies them with
  the enemy's stand-in as the aggressor, with its own armor, block at the hit's
  time, resistances, and perks. The leader's enemies keep hitting the stand-in
  of a member whose game is paused; the member drops those hits when it resumes
  ([Damage](damage.md#application)).
- **Unit:** every hit, either way, is a share of the
  [reference health](damage.md#units) at the enemy's `SharedActorInfo.level`. The
  leader's world sets the damage of its enemies, not the stand-in's own weapon,
  which differs with the member's leveled stats and look, and the substitute needs no
  special case.
- **Enemy shouts on a member:** a stand-in's shout acts on the member natively
  and whole (`GameplayPolicy::MayAffectWorld` passes a shared enemy's shouts):
  its health damage, push, ragdoll, stagger, and other effects land where the
  member's world has the shout, so a member takes, dodges, or blocks what it
  sees, and every member the shout touches takes it. The leader's world sends
  no hit for it, the one harm of an enemy that the member's world decides: a
  breath is a few rays that stop at the first body
  ([assumption 29](#engine-assumptions)), so the two worlds' breaths often
  strike different players, and a health hit from the leader's would come
  without the breath the member sees, or the breath without the hit (at least 7
  of a dragon's 19 breaths in one session).
  The damage is the member's own version of the shout, scaled by the member's
  resistances and difficulty. Besides the member it reaches only the member's
  [companions](companions.md#hits): the enemy's
  allies and the party's stand-ins take it in their own worlds, and the member's
  own hostile actors are held.
- **Double counting:** a member's native remote spell never harms a shared
  enemy in the leader's world (`GameplayPolicy::MayReach`), nor an enemy
  stand-in's spell the member (`MayAffectWorld` passes no spell of an enemy);
  `PartySpellHealth` cuts the health loss of a member's weapon enchantment or
  poison on a shared enemy, which the hit's effects carry; and an enemy's shout,
  which harms the member natively, is not captured
  (`HitCapture::CaptureSpellEffect`).

### Health scaling

Goal: an enemy lasts longer the more members there are to fight it, by an
amount the leader sets. Non-goals: scaling the enemies' damage, and counting
companions.

- **Factor:** an enemy counts for 1 + (connected members − 1) ×
  `PartyState.enemy_health` / 100 times its own health
  (`Multiplayer::GetEnemyHealthFactor`), so at the default of 50 for 1.5 times
  with two members and 3 times with five, which keeps a fight a little easier
  for more players, who miss and go down too. Every connected member counts,
  wherever it is, so the leader's enemies are as tough with nobody near it; a
  member keeping its seat while disconnected does not. The factor is 1 while the
  party does not share enemies, when each member fights its own.
- **How:** the damage an enemy takes is divided by the factor in the leader's
  world, where all of it lands: the leader's, its companions', and the members'
  and their companions' hits, spells, enchantments, and poisons, and falls.
  Members scale nothing: their stand-ins follow the enemy's health share.
  Stagger, effects other than health damage, and what an absorb effect gives its
  caster stay whole.
- Raising the maximum health instead was rejected: Skyrim saves the modifier,
  so it would have to be taken off around every save and release, a member
  joining or leaving would move the health of an enemy in a fight, and scripts
  that compare health in points would see other values. Cutting each player's
  outgoing hits was too: it needs its own handling for each kind of hit, where
  the damage lands in one function.
- **Whose:** `EnemyHealthScale` scales damage to the actors the leader shares,
  by the rules it shares them by ([Leader](#leader)), since it has no roster
  while no member is near: one in the roster (`HitCapture::IsSharedEnemy`), or
  one that passes `EnemyRules::MayShare` and is hostile (`IsEnemy`) or takes the
  damage from the player's side (`IsPlayerSide`).
- **Where:** an entry detour of `Actor::DoDamage` (ID 37335, SE 36345), which
  applies Skyrim's own difficulty multiplier the same way. Skyrim predicts a
  lethal hit apart from it, through ID 37506 (SE 36506), which returns a health
  change with the difficulty applied; its calls for a hit's fatal flag (ID 44017,
  SE 42845), a killing spell (ID 34416, SE 33638), and the kill camera of the
  player's projectiles (ID 44283 twice, SE 43088 and 43118) are detoured to
  scale too, so an arrow the enemy survives shows no kill camera.
- `PartySync` sets the factor with each party view it publishes, 1 for anyone
  but the leader. Log: `Enemy health factor` on a change, and `Scaled damage to
  enemy` (throttled).

### Kill moves

No kill move starts in a party ([Party](party.md#kill-moves)), so a lethal
attack on a shared enemy or its stand-in, and a shared enemy's on the leader,
land as hits; replay drops paired events ([Replay](#replay)).

## Party bot

`partybot`'s `share enemies on|off` turns sharing on or off as the leader, and
`enemies <n>` makes a bot a scripted leader of up to 64 enemies
([Party](party.md#party-bot)).

## Engine assumptions

1. Every graph input event of an NPC, AI actions included, reaches the base
   graph notify (ID 32901) through the thunk ID 38048, mostly on worker
   threads (checked by disassembly and a capture on 1.7.104).
2. A creature stand-in moved by `ActorMovement` and driven with the player
   locomotion events plays its own locomotion.
3. A leveled pick that still uses templates may roll a new look at spawn; the
   stand-in may differ from the leader's actor or the member's copy.
4. A spawned base's own default outfit stays beside the leader's equipment on
   a stand-in that wears it.
5. A held actor's culled 3D and isolated bodies keep it out of sight and play
   between scans; the collision filter (ID 78553 on 1.7.104) skips a body
   with the no-collision bit for body pairs and for every ray layer but 44
   (checked by disassembly), and no pick the member's crosshair, swings, or
   projectiles use is on layer 44. The save keeps nothing of the hold when AI
   and activation are restored for it. A detached cell keeps a held actor's disabled AI and
   blocked activation, as an unloaded one does, and keeps the reference for
   longer than a scan, so `HeldActors::Refresh` can restore it.
6. Raw replay of an enemy's attack, block, and bow events plays them on a
   stand-in that has the same weapon drawn.
7. A stand-in whose hostility to the player is true but whose `StartCombat`
   is refused stays in its DoNothing package and plays only what the leader's
   states and events drive.
8. The enemy meter reads `Actor::IsCombatTarget` only in its target message
   and update, and the compass enemy markers come only from
   `actorsToDisplayOnTheHUDArray`, which ID 41240 refills on the player each
   combat update (checked by disassembly on 1.7.104 and 1.5.97). Another
   caller of `IsCombatTarget` may read the combat group after a true result,
   so its entry is not hooked.
9. The check for hostile actors near the player (ID 41402), which refuses
   waiting, sleeping, and fast travel, counts an actor within
   `fHostileActorInteriorDistance` or `fHostileActorExteriorDistance` that
   the hostility decision (ID 37533 to 37534) finds hostile, so it counts a
   stand-in.
10. `Actor::DrawWeaponMagicHands` draws a creature stand-in whose AI runs the
    DoNothing package, and the engine's weapon state reaches drawn and
    sheathed for it as for the leader's enemy, without equip clip exit
    annotations in its graph.
11. Every creature's cast events match `IsCastAnimationEvent`, as the flame
    atronach's `Spell_*` do; a creature whose casts send other names has them
    blocked by the firewall.
12. A shared enemy that is hostile to a member's stand-in and detects it
    starts combat with it through its own AI, as with the leader, or adds it
    to the targets of the combat it is already in.
13. An NPC's shout runs through the same voice states as the player's, with
    its shout in `currentShout` from `kRequest` through `kPostcast`. Every
    creature's voice idles send events that match `IsVoiceAnimationEvent`, as
    the vanilla draugr, dragon, and dwarven centurion idles' `shoutStart`,
    `shoutRelease`, and `shoutStop` do; a creature whose shout sends other
    names has them blocked by the firewall. No voice idle has a condition
    other than `IsInCombat` that a stand-in fails.
14. `Actor::KillImpl` with a killer and `a_sendEvent` set kills a loaded actor
    as Papyrus `Kill` does: the death event reaches its and its aliases'
    `OnDeath` with the killer, and the engine's location clearing and kill
    statistics count it.
15. `TESObjectREFR::MoveTo` of a loaded actor into another attached exterior
    cell moves it there at once, with its AI enabled before a kill or disabled
    while it is held, and `SetPosition` of a held actor within its cell keeps
    its parent cell right.
16. A loaded reference keeps its plugin activate parents (XAPR) in its
    `ExtraActivateRef`, and `Actor::GetFactionReaction` toward the player
    answers Neutral for an actor whose factions have no relation to
    `PlayerFaction` and that has no relationship with the player.
17. `TESObjectREFR::Disable` (virtual slot 0x89, ID 37267) only queues packed
    task 0x50, and a save load runs its queued tasks (ID 36890) after it has
    torn down the world, so a created reference disabled at `kPreLoadGame` is
    disabled (ID 19801) with form ID 0. Its new movement controller then finds
    no actor (ID 41702).
18. After a woken copy has moved, 2 engine update passes with its graph
    active bring its bone bodies to its new place, so a ragdoll started then
    begins there.
19. A held actor whose AI is enabled again while its 3D stays culled updates
    its graph, which turns active, and runs a furniture exit as a drawn one
    does.
20. A spawned stand-in's 3D attaches before the sync pass of the frame that
    first renders it, so a hidden one is culled before it is ever drawn.
21. In `Skyrim.esm`, the instant entry and the exit idles of the coffin
    (`SarcophagusEnterInstant` `07DCAB`), alcove (`AlcoveLayEnterInstant`
    `049969`), ceiling hole (`AmbushIdleEnter` `05CFAB`), and web
    (`EnterWebInstant` `045D9B`) furniture check `GetIsID` of the furniture's
    base run on the actor's linked reference (run on 4, no keyword), and the
    placed ambushers link to their furniture without a keyword, such as the
    alcove draugr `0380B3` to `03809A`, the spider `03A1E1` to `046BEF`,
    Arvel `039655` to `046E90`, and the coffin's dragon priest `09BCB9` to
    `09BCBB`. Arvel's web exits (`WebIdleExit` `04A592`,
    `WebIdleExitQuickTurn` `0EB579`) also need `Variable03` (actor value
    `0x46`) at 5.
22. The quick entry (ID 37324, through ID 37325) reserves its marker with
    ID 20159 without the owner check and ignores the result, so it seats an
    actor on a marker another actor's `ExtraUsedMarkers` entry holds.
23. The melee hit frame (ID 38603) picks the closest loaded actor in reach and
    angle (ID 38608), ghosts included, and takes the weapon's reach cast
    (ID 38628), which strikes objects too, when that actor is a ghost
    (`Actor::IsGhost`, ID 37275). Projectile impacts and the actor hit
    (ID 38627) check it too. Papyrus `SetGhost` runs ID 37276, which writes
    `ExtraGhost` and the process's cached flag; `IsGhost` reads the flag while
    the actor has a process, and the base's flag without an `ExtraGhost`
    (checked by disassembly on 1.7.104 and 1.5.97). Arvel's package in the web
    (`MS13ArvelWebForcegreetPackage`, `02FFD1`) sets it on its start, and the
    `MS13` quest and its `MS13ArvelRunsScene` clear it.
24. A perch's instant entry event puts a stand-in's graph in the perch's pose at
    the enemy's position without the furniture's marker.
25. A stand-in killed in flight falls as a ragdoll and comes to rest.
26. A spell cast by any actor but the player launches along the caster's heading
    and `data.angle.x`, or along its fire node for a race with
    `kSpellsAlignWithMagicNode`, as `DragonRace` has; only for an actor in combat
    does its combat controller's aim replace that (IDs 34410 and 34450). A flame
    projectile of such a race then turns to its fire node before its one pick
    (`FlameProjectile::UpdateImpl`, ID 43894), whatever the launch angles were, so
    a breath follows the dragon's head (checked by disassembly on 1.7.104).
27. The script engine reads a call's arguments before the call returns and never
    frees them (IDs 104802 and 104804, checked by disassembly on 1.7.104), and
    binds an actor again when one is passed to it after its scripts were
    unbound. `Actor.PlaySubGraphAnimation` and `Actor.EquipItem` work on a dead
    stand-in as on a dead dragon.
28. `dragonbehavior.hkx`'s `BSPassByTargetTriggerModifier` (update ID 63300)
    sends `DragonPassByEffect` once as the dragon starts to move away from the
    target within 4000 units. Skyrim gives it the local camera's position as the
    target for every dragon (ID 43662) and a direction from `data.angle` (ID
    43663), checked by disassembly on 1.7.104. A stand-in's graph sends it.
29. A flame projectile, which every fire of a breath launches, picks once
    (`FlameProjectile::RunTargetPick`, ID 43895): one ray along its axis and
    three evenly spaced on the rim of a cone 0.9 times as wide as its particle
    emitter's (ID 44156), each ending at the first body it may strike (ID 44166).
    Nothing between the axis and the rim is struck, however the flame looks: the
    pick gives the look only its length (`fFlameProjectileLength`). A ghost is
    never struck (ID 44202; checked by disassembly on 1.7.104).
30. The kill handler (ID 37896) brings down an actor whose AI is off and whose 3D
    is culled as it does one in play, the bleedout event reaches the actor's and
    its aliases' scripts, and the bleedout action its frozen graph refuses leaves
    nothing behind that keeps it down once released. The branches themselves were
    checked by disassembly on 1.7.104.
31. A held actor moved as the `LoadingMenu` opens keeps its new place with its
    cell, and one released in the pass it moved updates its graph and bodies
    there as one in play does (unchecked).
32. `AtronachStormBehavior.hkx` takes `attackStart_Attack_Swipe`, for which it
    picks one of four swings, and both of its power attacks from its combat idle
    state, `recoilStart` only during a swing, and `staggerStart` from any state
    (read from the file; its attacks have not been replayed in game).
33. A released actor whose character body lost its contact with the ground
    gains it again from the filter task (ID 36928), also while its bounds
    already overlap the ground's. That the task has Havok look for the body's
    pairs again and drop those its filter rejects was checked by disassembly on
    1.7.104, and the same task on 1.5.97.
34. The hostility decision (ID 37534) of a commanded actor, and of a teammate,
    is true only for a target in combat that has the actor or its commander as
    combat target; a target that is commanded is judged as its commander. The
    summoned mark (`MiddleHighProcessData::summonedCreature`) is set by the
    conjure effect alone (`SummonCreatureEffect`, ID 34992 through ID 38796) and
    never cleared; a raised corpse gets only its commander (`CommandEffect`,
    ID 34256). Either effect's end clears the commander and the commanded flag
    (ID 38800). Checked by disassembly on 1.7.104.
35. A frozen conjurer's summon effect does not advance, so its held summon
    stays until the release and then expires as in play.

36. An enemy loses health to hits, magic effects, and falls only through ID
    37335. Its callers were read on 1.7.104 and match on 1.5.97.
37. `dragonbehavior.hkx` turns the neck with a `BSLookAtModifier` to the graph's
    `TargetLocation` while `bHeadTracking` and the state's `bCanLookAtTarget`
    hold: within 80 degrees while cruising, 90 while hovering, and 120 in a
    perch's shout. `Actor::ProcessTracking` (vfunc 0x122, ID 38009) writes both
    with every animation update from the highest of the high process's head
    targets, for a race with `kUsesHeadTrackAnims`, as `DragonRace` has, within
    12000 units of the player for an extra large one. The combat target is set
    and cleared only by a combat controller (IDs 38565 and 38566), so one set on
    a stand-in stays (checked by disassembly on 1.7.104).

38. Skyrim writes every actor's graph `Speed` and `Direction` with each animation
    update (IDs 42767 and 42777) and sends `ActionMoveStart` and `ActionMoveStop`
    (default objects 97 and 98) as `Speed` crosses 5. While
    `MovementTweenerAgentAnimationDriven` moves the actor, which sets
    `HighProcess + 0x46D` (IDs 42238 and 42239), both keep their last values and
    neither action is sent (checked by disassembly on 1.7.104). That an enemy the
    leader does not look at still updates both was not checked in game.
39. No state that an attack or bash start enters holds a `moveStart` or `moveStop`
    transition in the vanilla actor behaviors, but the intro of a one-handed
    sneak attack; a drawn bow's lower body does. Every attack state sends
    `attackStop` as it is left, or a human's as the ready state is entered, which
    ends the actor's attack state (read from the files).
40. `1hm_behavior.hkx` weighs the swing clips of NPCs and players by `SpeedDamped`:
    standing up to 25, walking at 82, running at 288 forward. Its right, left, and
    left-hand attack states ease it toward `Speed` in any perspective
    (`SpeedDamped_BSInterpValueModifier`, gain 0.1), and the executable does not
    name it (read from the files).

## Acceptance criteria

1. A member near the leader sees each of the leader's loaded hostile humanoids
   and creatures where the leader's game has them, as the member's own
   copy looks when it is loaded, alive, and of the same race or behavior graph,
   wearing the copy's armor and its weapons of the leader's enemy's weapon
   types, else with the leader's enemy's base and gear; a member sees none of
   its own hostile actors, dormant enemies, or listed actors
   anywhere while in a party, and its crosshair, hits, arrows, and spells pass
   through them without damage or an enemy meter.
2. A base from a plugin the member lacks shows as another enemy of the same
   race, which moves and fights as its enemy does, and one whose race the member
   lacks too as a storm atronach that moves, strikes when its enemy strikes,
   staggers, takes hits, and dies.
3. Enemy movement, attacks, blocks, bow draws, casts, and shouts play on the
   stand-ins in step with the leader's enemies; a stand-in's shout, a
   draugr's included, speaks its words, shows its breath, wave, or projectile,
   and damages, pushes, ragdolls, or staggers each member it strikes natively,
   with its health damage and its other effects together.
   An enemy's lasting effects, such as Dragon Aspect or a flesh spell, show
   on its stand-in, also when the member did not see the cast.
4. A member's melee hit, arrow, or spell on a stand-in damages, staggers,
   aggroes, and can kill the real enemy; the member sees and hears its hit
   natively, the effects of its spells and enchantments included, is fed by its
   absorb effects, and gains skill XP. The damage depends on the leader's
   version of the enemy, its health, gear, and perks, and not on the member's.
5. A leader's enemy notices a member who walks or runs near it as it would
   the leader, notices a sneaking member less readily, and attacks a member it
   notices.
6. An enemy's hit, but not its shout, on a member's stand-in in the leader's
   world lands on the member with the member's armor, block, and resistances. A
   lethal hit or shout downs the member ([Damage](damage.md#down)).
7. The leader's followers never attack members' stand-ins; local actors that
   are neither shared enemies nor [companions](companions.md) never fight any
   remote actor.
8. On a member, every stand-in is hostile to the local player and the player
   to it, including one whose base is not hostile in the member's game; one
   whose enemy is in combat in the leader's world shows on the enemy meter
   under the crosshair and as an enemy marker on the compass.
9. While the leader's game is paused, stand-ins stand still and members' hits
   do nothing.
10. A living stand-in blocks the member and stops the member's arrows as a
    local enemy does ([Remote actor](remote-actor.md#solid-remote-actors)).
11. Leaving the party, the party ending, sharing turned off, or a disconnect
    returns the member's own actors as they were, except that a dormant copy
    its own wake box activated is awake. With `[Gameplay] QuestingMode` on, each
    living copy of a shared enemy appears where its stand-in was as that
    vanishes, also one held in a chair or coffin the enemy had left; other
    actors, and with the setting off every one, return where they were held.
    Each stands on the ground and goes on from there, without sinking into it. A
    save made in a party and loaded outside it has no held or spawned actor in a changed state.
    Loading a save right after making it, without restarting the game, leaves no
    stand-in, living or dead, from before the load.
12. 64 shared enemies add no measurable frame time on the leader or a member
    beyond the stand-ins' own rendering.
13. The leader's party preferences window has a shared enemies switch, on by
    default. With it off, a member sees none of the leader's enemies and plays
    with its own actors as outside a party; turning it off during a fight
    removes the stand-ins and returns the member's own actors at once, and
    turning it on again shares the leader's enemies anew.
14. With `[Gameplay] QuestingMode` on, an enemy that dies in the leader's
    world, by anyone's hand, or an actor the leader's side killed that was
    never hostile, such as Arvel the Swift with the Golden Claw, also dies in the member's world where its
    stand-in fell: the member's own corpse lies there with its own inventory
    and can be looted, the member's quests that need it dead advance, and a
    location the leader clears is cleared for the member too; after the party
    ends it stays dead. An essential or protected copy stays alive. With the
    setting off, the member's own copies return alive after the party. Before
    its death, the copy is worn down with the leader's enemy: a quest of the
    member that waits for the enemy's health to fall to a share, or for an
    essential enemy to be beaten into bleedout, advances when the leader's enemy
    gets there.
15. When a member's own copy is in play as the leader's actor is first shared,
    the copy shows until its stand-in appears, at most 2 s, and both never show
    together; at a local kill, the copy shows only once it stands in the
    stand-in's place, never where it was held, and the stand-in keeps playing
    until then; a copy of the stand-in's skeleton shows already dead, its
    corpse continuing from the stand-in's body's pose and motion without a
    jump.
16. A member near the leader sees Arvel the Swift's stand-in hanging in his
    web while the leader's Arvel hangs there and where the leader's Arvel
    runs once cut free, whether or not anyone has hit him, and not its own
    Arvel. A line in a file of `PlayerHub/shared-actors/` naming another base
    shares that base's actors the same way once the game restarts.
17. A member sees the leader's draugr lying in their coffins and alcoves, with
    or without an activate parent, and the frostbite spider in its ceiling hole
    where the leader's wait, and sees each get out as the leader's does, also when the member hit the
    stand-in first; a stand-in is never seen standing inside or beside the
    furniture its enemy lies in, and one killed in it or while getting out falls
    from the pose it was in. A member's swings and spells at Arvel in his
    web break the web, and hit him once the leader's can.
18. A member near the leader sees the leader's dragon circle, hover, land,
    perch, take off, and breathe where the leader's does, banked and pitched
    along its flight, also when the member arrives while it flies or perches.
    Its takeoffs, landings, tail and wing strikes, and passes over the member
    raise the dust and sound a dragon of the member's own world would, and it
    roars in flight when the leader's does.
    The member's hits on it, its head, wings, and tail included, and its bites
    and breath on the member land as other enemies' do. Its head follows the
    player or companion the leader's dragon fights, so a breath from a perch at
    a member standing to its side burns that member.
19. A member near the leader sees an atronach or familiar the leader's enemy
    conjures, and a corpse it raises, fight, die, and vanish as the leader's
    world has them, also while they fight only a member, and can hit and kill
    them. A summon of the leader never shows as an enemy, dead or alive.
20. A shared dragon's corpse burns to a skeleton once the member is near it. In
    questing mode the member absorbs one soul from it, also from a dragon the
    leader's game created at run time; otherwise its souls stay as they were.
21. With two members connected and enemy health at 100, a hit of the leader and
    one of the member each take half as much of an enemy's health as at 0, and
    so do a burn, a poison, and a companion's hit; staggers stay the same. A
    third member connecting makes it a third at once, without a jump in the
    enemy's health, and a member disconnecting undoes its part. Damage to the
    leader, its followers, and prey does not change, nor any damage with shared
    enemies off or outside a party.

## Known limitations

- A flat heal of an enemy, such as a potion's or a spell's, restores as many
  points as ever, so it undoes more hits the higher the
  [factor](#health-scaling).
- Damage that a script or another mod writes to an enemy's health directly, past
  ID 37335, is not [scaled](#health-scaling), and a health bar mod shows the
  enemy's own points.
- A member sees and hits its leader's enemies farther out than the two players
  see each other (`interest.enter_radius`,
  [Interest and delivery](interest-and-delivery.md#subscriptions)): anywhere in
  one interior, and up to `enemies.share_distance` outdoors. The leader's game
  has no stand-in of the member there, so it drops the hits (`Dropped member
  hit`, `standIn=false`) and the enemy takes no damage. This is intended.
- A stand-in made from another base of its enemy's race, or a storm atronach,
  has that base's name and look, not its enemy's
  ([Missing base](#missing-base)); a storm atronach strikes in melee for its
  enemy's bow shots too, without an arrow, and shows no blocks or shouts, so an
  enemy's shout through it does not harm the member.
- An effect on an enemy, such as a burn, shows only to whoever dealt it, and a
  member's spell on it not even to the leader.
- Only the leader's Dragonrend grounds a shared dragon. A member's native magic
  never reaches a shared enemy ([Hits](#hits)), so its Dragonrend, like any
  other control effect, does nothing to the leader's dragon.
- A dragon that looks at an actor outside the party, such as a guard, holds its
  stand-in's head straight and its breath unaimed, so its breath there may strike
  or miss a member where the leader's does not.
- A breath is aimed at one player or companion. Another one in its flames is
  struck only by a ray on the cone's rim, as in Skyrim
  ([assumption 29](#engine-assumptions)), so it may stand in them unharmed.
- A necromancer's raised corpse may show beside the member's own dead copy in
  questing mode, since a copy killed for its enemy stays dead.
- A dragon's stand-in shakes no camera or controller, applies no screen effect,
  and knocks no one down as it lands or passes, which `dragonActorScript` does
  from its animation events.
- A dragon's stand-in does not cry out when hit, since stand-ins speak no
  dialogue.
- A dragon's stand-in over 1 s behind its enemy's takeoff, such as one spawned
  during it, misses a roar right after the takeoff ([Replay](#replay)).
- A grounded dragon's stand-in stands level on a slope.
- In questing mode, a soul comes from the member's own copy only once that copy
  is loaded and dies ([Local kills](#local-kills)); a copy that flew off to
  another cell may give none before the party ends. An essential, protected, or
  already dead copy gives none.
- Miraak does not steal the soul of a dragon without a copy, as he may in a
  world of its own.
- A member far from the leader has an enemy-free world it can loot.
- An enemy the leader's roster removes stays held on the member until the
  party ends.
- A copy whose cell detached while its enemy followed the party elsewhere was
  released there, so it does not [take its stand-in's place](#takeover).
- A copy takes only its stand-in's place and heading, not its pose, its fight,
  or its seat: it stands where the enemy sat, and starts a fight only once its
  own AI does. A dormant copy, such as a draugr only the leader woke, is still
  dormant there, and its own package is expected to send it back to its
  furniture.
- At a local kill, the stand-in plays on without dying until the copy's
  graph is active, up to 1 s, and for 2 update passes more; a copy that takes
  its ragdoll then shows once its ragdoll is simulated, up to 1 s later. A
  copy of another skeleton stands alive in the stand-in's place, in its own
  pose, for those 2 passes and dies its own death.
- A handoff matches only who shows, not where or how: the stand-in appears
  at the leader's enemy's position in its own graph's pose, and a copy of
  another skeleton at its kill in its own pose, so differing positions or
  poses still jump.
- A hidden stand-in still makes the sounds of what it casts or shouts.
- A held copy stays where the hold took it while its stand-in shows, so a quest
  marker on it points there rather than at its enemy. Moving held copies after
  their enemies was dropped: the melee hit frame
  picks its target by reach and angle among loaded actors (ID 38608 through
  ID 47272), not by collision, so a hidden copy kept next to its stand-in
  took many of the member's swings. A copy left where it was held is still
  picked by a swing near that spot, such as at a draugr fighting beside its
  coffin; the swing then hits only what the weapon's reach cast strikes, which
  is narrower than the pick.
- Quest-scripted enemy behavior runs only in the leader's world; a member's
  quest target held by `HeldActors` stays alive there unless it dies with its
  enemy ([Local kills](#local-kills)).
- Only enemies with a reference count as local kills: one the leader's game
  created at run time, such as a random encounter, has no copy to kill. An
  enemy that was already dead when the leader's audience began was never
  shared, so it is not counted either.
- A local kill shows the member's copy, whose look and gear differ from a
  stand-in that was not made from it, whose death may differ, and whose kill is counted as the local
  player's, which may count as a crime where the copy was not hostile.
- A copy killed for its enemy stays dead when the leader's enemy revives.
- A quest script that reads the health only in its `OnHit` event does not advance
  from a [copy's health](#copy-health), since the member's hits land on the
  stand-in and nothing hits the copy: Stig's brawl (`MS10StigScript`) and most
  dungeon bosses' phases (such as `dunGhoruunBossBattle`,
  `dunHalldirBossBattle2`, and `dunReachwaterRockJyrikBossBattle`) are such.
  Alduin's Bane waits for the bleedout too (`MQ206PresentDayScene`), but first
  for the member's own Dragonrend on Alduin (`MQ206AlduinScript`), which never
  reaches the copy.
- A copy that its quest has act once it is worn down or beaten, such as by a
  forced greeting or a scene action, does so only after it is released, since it
  stays held. One brought down stands in its old pose when it is released down,
  until it recovers.
- The copy's share is of its own maximum, and a health state may be skipped, so a
  threshold the leader's enemy passed only between two states, before a script
  healed it, is missed.
- A stand-in whose seat fails stays out of sight until its enemy stands;
  one whose furniture the member's game lacks, created at run time, or
  occupied by the local player is never seated. A dormant ambusher waiting
  outside furniture, or an Unaggressive actor of an enemy faction that never
  wakes, ambusher or not, stays out of sight for the member until it wakes
  or the party ends.
- A stand-in's furniture exit plays its enemy's exit idle only when that
  event reaches it within 0.5 s of the cleared furniture; otherwise its own
  get-up chooses, which may differ, or a forced exit cuts the animation.
- A member's stand-in does not wake the leader's dormant ambushers: their
  wake boxes compare the entering actor with `Game.GetPlayer()`
  ([Remote actor](remote-actor.md#known-limitations)), so they wake only for
  the leader or once something else, such as a hit, starts their combat.
- A member's own wake box still activates its held copy, whose script then
  raises its aggression or wakes it, so the copy returns awake after the
  party.
- An actor that is not hostile and not listed is shared only from the
  player's side's first hit on it; until then, a member sees its own copy
  where its own world has it. Each world plays such an actor's scenes on its
  own, so a member's copy that turns hostile first is held and vanishes, and
  the stand-in appears only once the leader's actor turns hostile or is hit,
  where the leader's world has it.
- A member away from its leader does not see a listed actor at all: Arvel's
  web hangs empty until the leader's Arvel is shared. The list is read once
  at startup.
- An enemy that starts to get up and settles back without leaving its
  furniture shows out of it for members until it next leaves.
- An enemy in furniture created at run time is not shared until it gets up;
  a member's own hostile copy is held hidden meanwhile, so the member sees
  neither.
- A non-hostile actor the leader only hits, such as a brawl opponent, stays
  shared and its member copies held while it is loaded in the leader's
  space; if it dies, a member's copy dies as the local player's kill, which
  may count as a crime there.
- An enemy whose base the member has, but changed by its own mods, looks as
  the member's version.
- A stand-in made from its copy keeps the copy's armor when the leader's
  enemy changes its own, and shows the copy's weapon while hits carry the
  leader's weapon's enchantment or poison, so a plain blade may burn the
  member. The leader and the members may see another NPC, with other gear,
  in the same enemy. A copy of a leveled actor whose pick takes its traits
  from a leveled list may still show another face than its stand-in.
- A refused or lost `SharedActorInfo` leaves that enemy without a stand-in until the
  next audience; the client warns when its enemy queue overflowed
  ([Network](network.md#shared-actors)).
- Replay has no catch-up: a late stand-in plays an attack at normal speed.
- A member's hit lowers a stand-in's health on the enemy meter only once the
  leader's state returns it, a round trip after the impact.
- Events dropped as stale after a stall are not made up for: an enemy that
  started a lasting state during the stall, such as a bleedout, shows it only
  once a later event or state brings it.
- The leader's enemies detect a member's stand-in with its own Sneak skill
  and perks, not the member's.
- A creature whose spell the member's game lacks does not cast.
- An enemy's cast carries no cast target or aim pitch.
- An enemy's shout harms a member by the member's own version of it, unlike
  every other enemy hit. One the member's game lacks shows as Unrelenting Force
  and does no health damage, and neither does one whose stand-in is not in the
  member's world yet.
