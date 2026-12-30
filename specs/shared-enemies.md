# Shared enemies

## Status

Not seen in game: the balls of a shared dragon's breath and their explosions,
the dust of its tail and wing strikes, a copy worn down or brought down with
its enemy ([Copy health](#copy-health)), summons and raised corpses of the
leader's enemies, and [health scaling](#health-scaling) with more than two
members or of anything but melee hits.

## Scope

A party member near its leader fights the leader's enemies: the hostile actors
the leader's game has loaded near the leader appear in the member's world as
stand-ins that move, attack, and die where the leader's game has them, and the
member's hits on them damage the real enemies. The leader's world decides an
enemy's position, health, death, and hits; the member's world decides its own
defense (armor, block, resistances) against a hit.

This system owns which enemies a leader shares, the member's hold of its own
actors, dragons, the routing of hits on and by shared enemies, their health
scaling, and the member's own copies dying with the leader's enemies and taking
their stand-ins' places. The roster, how the leader streams it, and the
stand-ins with their graph event replay are [Shared actors](shared-actors.md),
which it has in common with [Companions](companions.md); hit capture and
application are in [Damage](damage.md#shared-enemies); messages are in
[Network](network.md#shared-actors).

Goal: party members near their leader see and fight the same enemies as the
leader, each hit counting once in the leader's world, while each member's own
world stays as it was once the party ends. A member in questing mode
(`[Gameplay] QuestingMode`) instead keeps the outcome: the copies of the
enemies the leader's world killed are dead where those fell
([Local kills](#local-kills)), those of the enemies it wounded are as wounded
([Copy health](#copy-health)), and the living ones stand where the member last
saw those enemies ([Takeover](#takeover)).

Non-goals:

- Showing a member's own enemies to the leader or to other members.
- Followers and summons of the players, which are [companions](companions.md).
  An enemy's summons are enemies.
- Scaling the enemies' damage or number by party size, shared loot, traps, and
  world events. Doors and levers are [shared mechanisms](shared-mechanisms.md).
- Prey: wildlife that flees, which the game counts as hostile.
- Kill moves, which no world plays in a party ([Party](party.md#kill-moves)); a
  lethal attack lands as a hit.
- Save-on-join, which would need XP, skill, and item carry-over: members'
  actors are held at run time instead.

## Components

| Module | Responsibility |
| --- | --- |
| `sync/enemies/EnemyPublisher` | Leader: which actors are shared, as a `SharedActorPublisher::Roster`, the actors the player's side fought, and the attackers `HitCapture` captures |
| `actor/EnemyRules` | Which actors may be shared, the hostility and dormant enemy rules the leader shares by and the member holds by, and who counts as the player's side |
| `actor/EnemyHealthScale` | Leader: the damage its enemies take, cut by the party's size |
| `actor/SharedActorList` | The actor bases listed in `PlayerHub/shared-actors/` |
| `sync/enemies/EnemyMirror` | Member: scope, roster, the hold scan, releases around loads and saves, hit targets and attackers for `DamageSync`, copies' health, local kills, takeovers |
| `sync/enemies/EnemyLook` | Member: a stand-in's base, scale, and gear taken from the member's own copy, the gear merged with the leader's hands |
| `actor/HeldActors` | Member: its own actors taken out of play, woken while hidden, given a health share, and restored |
| `actor/LocalPlacement` | A member's own actor moved onto a stand-in, into its cell if needed, or to a position in its own cell |
| `actor/ActorDeath` | `KillLocal`: a member's own actor killed by the local player; `IsKeptAlive` and `BringDownLocal`: whether it is essential or protected as of now, and such an actor put into the engine's essential bleedout |
| `actor/RagdollTransfer` | Pairs two actors' ragdoll bodies by bone and writes one's positions, rotations, and velocities into the other's |
| `actor/HeadTracking`, `actor/ProjectileAim` | Whom a dragon's head follows, and its stand-in's breath aimed there |
| `actor/DragonCorpse`, `actor/DragonEffects` | A dragon stand-in's corpse burnt, with or without its soul, and the sounds and dust of its landings, strikes, and flybys |
| `actor/EnemyHUD` | Member: the fighting stand-ins on the enemy meter and the compass |

## Sharing

The leader turns sharing on or off with the shared enemies switch in the
[party preferences window](ui-overlay.md#party-preferences), on by default:
`PartySync::SetSharedEnemies` sends it in `PartySettings`
([Party](party.md#party-settings)), and every member gets it in
`PartyState.shared_enemies`. While it is off, the leader has no
[audience](shared-actors.md#audience-and-scope) and no member a scope; turned
on again, sharing starts a new epoch.

## Leader

`EnemyPublisher` scans the high and middle-high process lists for the roster's
actors, up to 64, nearest first. `EnemyRules` decides:

- **Hostile:** an actor hostile to the player (`Actor::IsHostileToActor`) or
  with the player as combat target (`IsEnemy`).
- **Excluded** (`MayShare`): the player, remote actors, the player's side, dead
  summons, and actors whose base is Cowardly (`kConfidence` 0). The last leaves
  out prey: in vanilla every deer, elk, fox, hare, goat, chicken, and cow base
  is Cowardly and no fighting creature is, while mudcrabs, sabre cats, and some
  wolves are Unaggressive and hostile through their factions. Actors already
  dead when the audience starts are not added.
- **Side** (`IsPlayerSide`): the player, its teammates, and every actor either
  commands: summons, the raised dead, and thralls. An enemy that joins it
  leaves the roster at the next scan.
- **Commanded:** any other commanded actor, such as a conjurer's atronach or a
  necromancer's corpse, is an enemy when it or its commander is, since the
  engine finds one that has met nobody yet hostile to no one
  ([assumption 7](#engine-assumptions)). A summon is created at run time, so it
  has no `reference` and no copy.
- **Listed:** an actor on the [shared actor list](#shared-actor-list) is shared
  without the hostility check.
- **Dormant:** an ambusher waiting for its trigger (`IsDormantEnemy`,
  [Hold](#hold)) is shared while it is in furniture, such as a draugr in its
  coffin or a spider in its ceiling hole, which a member would otherwise see
  empty. One waiting at a post is shared once it wakes, unless it is listed.
- **Fought:** an actor the player's side hits or kills during the audience is
  shared too, hostile or not, alive or dead, if it passes `MayShare`. This
  covers actors that never turn hostile, and one killed at once, so members'
  copies die with them. `TESHitEvent` and `TESDeathEvent` arrive on any thread
  and queue up to 64 targets between scans.
- A shared enemy stays shared while it is loaded in the leader's space, even
  dead or no longer hostile.

## Shared actor list

Some actors belong in the fight but pass no hostility rule: Arvel the Swift
flees on an ignore-combat package, and some ambushers have no activate parent
for the dormant rule to find. `SharedActorList::Initialize`, at `kDataLoaded`,
reads every `.txt` file in `PlayerHub/shared-actors/` under
`Config::GetDirectory`, in file name order. The plugin ships `vanilla.txt` from
`assets/shared-actors/`; a modpack adds its own file, which a plugin update
does not overwrite.

- A line is an actor base as `Plugin.esp|0xFormID`
  (`Config::ParseFormReference`), optionally followed by a tab and an ignored
  note; empty lines and lines starting with `;` are skipped. An entry of a
  plugin that is not loaded is skipped silently, so one file can list bases of
  optional mods; a malformed line or a form that is not a `TESNPC` logs a
  warning.
- An actor matches when its base is listed or, for a leveled actor, the base it
  was placed with or the leveled list's pick (`ExtraLeveledCreature`). List the
  placed base, which is the same in every game with the same plugins; the pick
  differs between games, and the temporary base a leveled actor runs on cannot
  be named.
- A listed base takes in all its references, and members' copies of them are
  held wherever the member is, so a base that is also placed as a peaceful
  actor should not be listed.
- `vanilla.txt` lists Arvel (`Skyrim.esm|0x039646`) and the 51 bases of vanilla
  ambushers that `masterAmbushScript` keeps at aggression 0 without an activate
  parent.

## Member

`EnemyMirror` runs while the local player is in a party that shares enemies and
that it does not lead.

### Hold

`HeldActors` takes the member's own actors out of play, wherever the member is,
not only near the leader:

- **Held:** living actors that pass `MayShare` and are hostile, dormant,
  listed, or commanded by a held one, and the references the leader's roster
  names, alive or dead, except one killed for its enemy. The member's side
  stays in play: its followers and summons fight the stand-ins
  ([Companions](companions.md#fighting)).
- **Dormant** (`IsDormantEnemy`): aggression 0, an activate parent
  (`ExtraActivateRef`), and a Neutral or Enemy faction reaction to the player.
  Ambush scripts such as `masterAmbushScript` keep actors at aggression 0 until
  a hit, combat, or an activation, usually from a trigger box that is the
  activate parent and fires for the player only. The reaction alone would take
  in townspeople, since draugr are Neutral to the player; among the
  Unaggressive, not Cowardly actors placed in `Skyrim.esm`, all 785 with an
  activate parent are ambushers. A copy left in play would wake on the member's
  own box, out of step with the leader's actor.
- **Scan:** every 0.5 s over the high and middle-high process lists, and on the
  pass after a `TESCombatEvent` that puts an actor in combat with the player.
  Each scan first runs `HeldActors::Refresh`, which culls and isolates reloaded
  3D again, releases an actor whose cell detached, and forgets one whose
  reference is gone.
- **State:** a held actor's combat stops, its AI is disabled, activation
  blocked, its 3D culled, and Precision excludes it.
  `RemoteCollision::SetHeldBodiesIsolated` sets the no-collision bit on its
  character body and, while it lives, on its bone bodies, so bodies, picks, and
  projectiles pass through it ([assumption 1](#engine-assumptions)); a dead
  one's ragdoll keeps its collision, or it would fall through the world. Since
  Skyrim's movement job would still integrate a frozen actor with gravity, the
  [movement update hook](remote-actor.md#skipped-movement-update) skips it
  while `HeldActors::IsFrozen` holds.
- **Hits:** a held actor neither takes nor deals one: every hit hook,
  `SpellIsolation`, and the health guards drop anything with a held actor on
  either side. A swing that picks one goes on to the weapon's reach cast, as
  for a ghost ([Combat isolation](remote-actor.md#combat-isolation)), so it
  still reaches a stand-in in the same place.
- **Woken** (`HeldActors::SetAwake`): a held actor gets its AI back while it
  stays hidden and isolated, so its graph takes events for a
  [local kill](#local-kills) or a furniture exit.
- **Place:** a held copy stays where the hold took it until a local kill or its
  stand-in's end. Moving copies after their enemies would let the hidden copy
  take the member's swings, since the melee hit frame picks its target by reach
  and angle, not by collision ([assumption 6](#engine-assumptions)).

#### Release

Held actors are released, with AI and activation as they were, when the player
is no longer a member, when its party stops sharing enemies, and before a
loading screen. A leader's disconnect with its seat kept does not release them.

- For a save load the release is SKSE's `kPreLoadGame`, which comes before
  Skyrim unloads the world; the `LoadingMenu` opens inside the load, while
  cells are being torn down. For other loading screens it is the
  `LoadingMenu`'s opening, or a pass out of the world.
- Around a save, `OnGameSave` restores AI and activation for the writer, and
  the next pass freezes the actors again.
- A released living actor's character body gets its filter through Havok's own
  update task (`QueueFilterUpdate`, ID 36928), not a plain write: Havok checks
  a pair's filter only as the bodies' bounds start to overlap, so a body whose
  ground contact ended during the hold, as a furniture exit's does, would sink
  into the ground.
- `Restoring held local actor` logs how far each strayed from its place, and
  `Released local actor settled` its height over the ground 1 s later.

### Look

A stand-in whose enemy's own copy (`SharedActorInfo.reference`) is loaded,
enabled, alive, and of the enemy's race, or of a race with the same behavior
graph file, is made from that copy (`EnemyLook::FindSource`, once per spawn).
The reference is the same placed actor in both worlds, but a modpack may give
it another base, and each world rolls a leveled actor by its own player's
level. Made from the copy, the stand-in looks as the copy does, so the handoff
and the local kill swap actors that look alike.

- **Base and scale** are the copy's; for a leveled copy the leveled list's pick
  (`GetTemplateBase`), since the engine deletes the temporary base when it
  levels the actor again (ID 36460).
- **Gear** (`EnemyLook::Merge`, on every `SharedActorInfo`): the copy's armor,
  with a shield only while the leader's enemy wears one; for each weapon hand
  but a staff, the copy's weapon of the same `weaponType`, else the leader's;
  the copy's ammunition when it fits. Torches, spells, and staves stay the
  leader's, which the replayed casts need.
- The look is kept until the stand-in respawns.

### Handoff

A stand-in spawned while the member's own copy still shows stays hidden
(`SharedActorCopy::SetHidden`), and the hold scan leaves the copy in play. Once
the stand-in is ready to show (`IsReadyToShow`: placed, seated if it awaits a
seat, equipment settled), after 2 s (`kHandoffMaximumSeconds`), or when the
enemy dies, the copy is held and the stand-in shown in the same pass, so
neither a gap nor both show.

### Hostility and HUD

- An enemy stand-in is hostile to the local player and the player to it,
  whatever its base's factions say
  ([Combat isolation](remote-actor.md#combat-isolation)). It never starts
  combat: its motion and attacks are the leader's. Waiting, sleeping, and fast
  travel are refused near it as near a local enemy
  ([assumption 3](#engine-assumptions)).
- One whose state has `IN_COMBAT` counts as fighting the local player, whoever
  its enemy fights. The vanilla HUD takes enemies from combat groups, which a
  stand-in never joins, so `EnemyHUD` answers `Actor::IsCombatTarget` for it in
  the enemy meter's target message and update, and appends it to
  `actorsToDisplayOnTheHUDArray` for the compass
  ([assumption 2](#engine-assumptions)). The player's own combat state is
  unchanged, so combat music does not start.

## Dragons

A shared enemy of a flying race flies, lands, perches, and breathes on members
as the leader's does.

- **States** carry Skyrim's fly state, the wing stroke, `pitch` (the body's in
  flight, the aim on the ground), and `look_target`, the party member or
  companion the dragon's head follows (`HeadTracking::ReadTarget`,
  `PartyActors::Identify`).
- **Transitions** (takeoffs, landings, hovers, perch landings) are replayed
  graph events, so the stand-in plays the variant the leader's dragon chose.
  `ActorFlight::Apply` sends no event of its own for them but on its first
  pass, which brings a stand-in spawned for a flying dragon into flight, and
  for a takeoff whose event never came. The check of the graph's own state
  ([Dragon flight](native-interactions.md#dragon-flight)) waits 5 s after a
  replayed flight event, whose transition may outlast or precede the source's
  fly state by seconds.
- **In flight** (`Multiplayer::IsAirborne`) its speed is measured in three
  dimensions over the last 0.2 s, its heading rate banks it, `pitch` tilts it,
  the ground probe is off, and the flight channels drive its graph. On the
  ground or a perch the gait drives it as any creature.
- **Perches,** nests, and mounds are furniture to Skyrim, but a stand-in never
  enters them as furniture: the replayed events land it there. The perch's pose
  sets the sitting state without a furniture request, which furniture recovery
  would take for a stuck exit, so `ActorRuntime::Update` runs no furniture for
  a dragon. A stand-in spawned while its enemy is on a perch gets that
  furniture's instant entry event (`GetPerchEvent`).
- **Head:** the stand-in's combat head target is the same player or companion
  in the member's world (`HeadTracking::SetTarget`, `PartyActors::Resolve`),
  none while that actor is not loaded. The target travels rather than an angle,
  because the head is far from the dragon's origin and the breath harms where
  the target stands in the member's own world.
- **Breath** is a shout that harms in the member's own world ([Hits](#hits)).
  Skyrim aims a ball only for a dragon in combat and a flame by the head alone,
  whose few rays miss whoever stands between them
  ([assumptions 8 and 9](#engine-assumptions)), so
  `ProjectileAim::SetBreathTarget` aims both at the head's target: a flame's
  rotation points from the fire node at the target in each update, and any
  other projectile gets launch angles led by the target's velocity. A target
  past the graph's `LookAtHeadingMaxAngle` is left alone, since the head turns
  away from it there. Off its feet, a dragon's breath does not wait for the
  weapon state (`ShoutRequest::ignoresWeapon`), since its graph finishes a draw
  only on the ground.
- **Sounds and dust:** the clips' own annotations play the wing flaps and
  roars; the flight roar needs a replayed `roarStart`. What `dragonActorScript`
  would add, unbound like every script on a stand-in, `DragonEffects` plays
  from the graph's output events with the script's vanilla forms.
- **Script:** whether the enemy runs `dragonActorScript` is the leader's to say
  (`SharedActorInfo.dragon_script`), since a leveled dragon has the script from
  its own base while its pick is a `NoScript` one. Skyrim binds scripts after
  it creates the reference, so the leader asks again on each scan until it
  finds it.
- **Death:** `DragonCorpse` takes the script's place once the local player is
  within 1024 units of the corpse, the script's own range. In questing mode, a
  dragon the member's game has no enabled copy of runs
  `MQKillDragonScript.DeathSequence` on `MQKillDragon` (Skyrim.esm `0x35D56`),
  so the member absorbs a soul and the corpse burns. Otherwise the corpse only
  burns, with the forms the quest's script holds as properties, so a mod that
  changes them changes the burn. A copy that dies in a
  [local kill](#local-kills) gives its soul itself, so one dragon never gives
  two. A corpse in the script's `NoDragonAbsorb` faction does neither.

## Copy health

In questing mode a member's held copy takes its enemy's health, so the member's
quests that wait for an actor to be worn down or beaten advance: conditions on
`GetActorValuePercent` or `IsBleedingOut`, scripts that poll the health, and
`OnEnterBleedout` scripts.

- The copy gets the newest state's `health` as a share of its own maximum
  (`EnemyMirror::SyncCopyHealth`, `HeldActors::SetHealthShare`), and 0 once the
  enemy is dead. It is written only on a change or a new hold, since a frozen
  copy neither regenerates nor gets up. The write goes to the damage modifier
  directly: Skyrim's own damage handling would queue a kill at 0.
- At 0 an essential or protected copy goes down in the engine's essential
  bleedout (`ActorDeath::BringDownLocal`), which sends its bleedout event; any
  other keeps 1 point, since only a local kill may end it. A later rise ends
  the bleedout through the engine's health callback, after which the share is
  written again, since the callback may heal the actor in full.
- Whether a copy is essential or protected is read after the engine's own flag
  update (ID 37227, `IsKeptAlive`), which a frozen actor does not run, so its
  flags would outlive the quest stage that set them.
- A released copy keeps its health and bleedout, and Skyrim heals it as any
  actor.

## Local kills

In questing mode a leader's enemy that dies also dies in the member's world, so
the member's quests that need it dead and its locations to clear count the
kill. The member's copy is the reference `SharedActorInfo.reference` names; an
enemy without one has no copy, and its stand-in dies as any.

1. **Wake:** in the first pass whose newest state has `DEAD`, a loaded, living
   copy is woken in the hold (`StartLocalKill`), and the stand-in lives on,
   finishing its last living motion (`deathDeferred`). A frozen graph takes no
   event, so the kill waits until the copy's graph is active, at most 1 s
   (`kGraphWaitSeconds`).
2. **Place:** the copy leaves any furniture and moves where the stand-in shows,
   into its cell if needed. Without a stand-in it goes to the leader's latest
   position when that lies in its own cell, and otherwise stays.
3. **Die:** 2 engine update passes later (`kPlacementPasses`) it dies there
   with the local player as its killer and the death event sent
   (`ActorDeath::KillLocal`). Killed in the pass it moved or left its
   furniture, its bone bodies would still be at the old place, and the corpse
   with them. The corpse holds its own inventory, which the member can loot.

A copy whose skeleton is the stand-in's stays hidden until it is dead and takes
the stand-in's ragdoll; any other shows in the stand-in's place as that is
removed, and plays its own death.

- An essential or protected copy is kept alive and brought down
  ([Copy health](#copy-health)): the member's world may still need it.
- A copy that is not loaded is retried on each hold scan while its enemy is in
  the roster; one whose enemy left first is kept by reference
  (`s_pendingKills`) and dies where it stands once it loads, while the member
  still holds.
- A killed copy is not held again, also when the leader's enemy revives. A
  loading screen or the end of the hold drops waiting kills.
- The setting is read on each hold scan, so turning it on kills the copies of
  the roster's dead enemies.

### Ragdoll transfer

Goal: the member's corpse continues from where and how the stand-in's body was.
Non-goal: playing the leader's death animation.

- `RagdollTransfer::MatchBodies` must pair every body of each actor's ragdoll
  by bone node, with the scales within 0.01; a stand-in
  [made from the copy](#look) matches.
- The hidden copy is released, so the corpse has its activation and collision,
  and killed as an instant ragdoll. The stand-in turns passable, so it does not
  push the ragdoll in the same place. Until the ragdoll takes over, the copy's
  graph keyframes the bodies to its own pose and would overwrite them, so the
  transfer waits until every body is simulated (`IsSimulated`), at most 1 s;
  then each body takes the paired body's position, rotation, and velocities,
  the copy shows, and the stand-in is removed in the same pass.
- The stand-in keeps its last living position, heading, and stance meanwhile
  (`AcceptDeath`): the leader's game moves a dead enemy's reference with its
  ragdoll, about 40 to 110 units above its feet, and a stand-in that followed
  would hand the corpse that upward motion.

## Takeover

In questing mode a member's living held copy moves to its enemy's stand-in's
place, facing the same way, as the stand-in goes, so once released it goes on
from where the member last saw the enemy. It covers every end of a stand-in but
a save load and a local kill (`EnemyMirror::TakeStandInPlace`): the party or
sharing ending, a disconnect, the member leaving the scope, a roster removal,
and a loading screen.

- A copy whose hold goes on waits there hidden; when the hold ends too, the
  copy shows in the pass the stand-in goes.
- A copy in furniture first leaves it: it is woken, and its stand-in stands
  still until the copy is in its place (`s_takeovers`, `FinishTakeover`), with
  the waits of a local kill. At a loading screen it stays instead.
- A copy stays where it is when it is dead or not loaded, its place cannot be
  reached, it sits in the furniture its enemy sits in, or, for a dragon, unless
  both are airborne or both on the ground: a frozen copy keeps its fly state
  and would fall from the air.

## Hits

All hits judge in the attacker's world and apply in the victim's, through
[Damage](damage.md#shared-enemies)'s capture and application. Every hit, either
way, is a share of the [reference health](damage.md#units) at the enemy's
`SharedActorInfo.level`, so neither side's version of the other matters.

- **Member on enemy:** the member's melee hit, arrow, or spell on a stand-in is
  captured with `target_enemy_id`. The member keeps its skill XP, sees its
  effects on the stand-in, and is fed by its absorb effects
  ([Shown effects](damage.md#shown-effects)). The leader applies it to the real
  enemy with the member's stand-in as the aggressor and the enemy's own armor,
  block, resistances, and perks. The enemy staggers, turns on the member's
  stand-in, and may die, a kill that counts as the leader's in its questing
  mode ([Kill credit](remote-actor.md#kill-credit)).
- **Enemy on member:** in the leader's world a shared enemy judges a member's
  stand-in, or its companion's, as it judges the leader, and hears it by the
  member's movement state
  ([Combat isolation](remote-actor.md#combat-isolation),
  [Detection](remote-actor.md#detection)). Its melee hits, arrows, and spell
  effects are captured with `attacker_enemy_id`, whatever friendly fire says,
  and the member applies them with the enemy's stand-in as the aggressor.
- **Enemy shouts** act natively and whole in the member's own world
  (`GameplayPolicy::MayAffectWorld`), and the leader's world sends no hit for
  them: a breath is a few rays that stop at the first body, so the two worlds'
  breaths often strike different players, and a hit from the leader's would
  come without the breath the member sees. The damage is the member's own
  version of the shout. Besides the member it reaches only its
  [companions](companions.md#hits).
- **Pause:** a member drops its hits while the leader is paused, and each side
  drops hits that waited out its own pause ([Damage](damage.md#application)).
- **Double counting:** a member's native remote spell never harms a shared
  enemy in the leader's world (`GameplayPolicy::MayReach`), nor an enemy
  stand-in's spell the member; `PartySpellHealth` cuts the health loss of a
  member's weapon enchantment or poison, which the hit's effects carry.

## Health scaling

Goal: an enemy lasts longer the more members there are to fight it, by an
amount the leader sets. Non-goals: scaling the enemies' damage, and counting
companions.

- **Factor:** 1 + (connected members − 1) × `PartyState.enemy_health` / 100
  (`Multiplayer::GetEnemyHealthFactor`), so at the default of 50 an enemy has
  1.5 times its health with two members and 3 times with five, which stays a
  little easier for more players. Every connected member counts, wherever it
  is. The factor is 1 while the party does not share enemies.
- **How:** the damage an enemy takes is divided by the factor in the leader's
  world, where all of it lands. Members scale nothing, since stand-ins follow
  the enemy's health share. Raising the maximum health instead would be saved
  by Skyrim, would move an enemy's health as members come and go, and would
  show other values to scripts that compare points; cutting each player's
  outgoing hits would need its own handling for each kind of hit.
- **Whose:** the actors the leader shares or would share by the same rules,
  since it has no roster while no member is near.
- **Where:** an entry detour of `Actor::DoDamage` (ID 37335, SE 36345). Skyrim
  predicts a lethal hit apart from it, through ID 37506 (SE 36506); its calls
  for a hit's fatal flag (ID 44017, SE 42845), a killing spell (ID 34416, SE
  33638), and the projectile kill camera (ID 44283, SE 43088 and 43118) are
  detoured to scale too.
- `PartySync` sets the factor with each party view it publishes, 1 for anyone
  but the leader.

## Engine assumptions

Checked by disassembly on 1.7.104 unless noted.

1. The collision filter (ID 78553) skips a body with the no-collision bit for
   body pairs and for every ray layer but 44, which no crosshair, swing, or
   projectile pick uses.
2. The enemy meter reads `Actor::IsCombatTarget` (ID 38571, SE 37618) only in
   its target message (ID 51672, SE 50777) and update (ID 51671, SE 50776), and
   the compass markers come only from `actorsToDisplayOnTheHUDArray`, which ID
   41240 (SE 40237) refills each combat update. Another caller of
   `IsCombatTarget` may read the combat group after a true result, so its entry
   is not hooked. Also on 1.5.97.
3. The check for hostile actors near the player (ID 41402) counts an actor
   within `fHostileActorInteriorDistance` or `fHostileActorExteriorDistance`
   that the hostility decision (IDs 37533 and 37534) finds hostile.
4. `Actor::KillImpl` (ID 37896) with a killer and `a_sendEvent` set kills a
   loaded actor as Papyrus `Kill` does. Without a killer it puts an essential
   or protected actor into its bleedout: the handler lets only the player kill
   a protected actor and nobody an essential one (ID 37229). It only queues the
   death's action, `ActionRagdollInstant` or `ActionDeathWait`, and until the
   ragdoll takes over the graph's pre-physics step (ID 63587) drives the
   bodies. That a frozen, culled actor's bleedout event reaches its scripts was
   not checked.
5. An enemy loses health to hits, magic effects, and falls only through
   ID 37335. Also on 1.5.97.
6. The melee hit frame (ID 38603) picks the closest loaded actor in reach and
   angle (ID 38608), ghosts included, and takes the weapon's reach cast (ID
   38628), which strikes objects too, when that actor is a ghost
   (`Actor::IsGhost`, ID 37275). Projectile impacts and the actor hit (ID
   38627) check it too. Papyrus `SetGhost` runs ID 37276. Also on 1.5.97.
7. The hostility decision of a commanded actor, and of a teammate, is true only
   for a target in combat that has the actor or its commander as combat target;
   a commanded target is judged as its commander.
8. A spell cast by any actor but the player launches along the caster's heading
   and `data.angle.x`, or along its fire node for a race with
   `kSpellsAlignWithMagicNode`, as `DragonRace` has; only in combat does the
   combat controller's aim replace that (IDs 34410 and 34450). A flame
   projectile of such a race turns to its fire node before its pick (ID 43894),
   whatever the launch angles were.
9. A flame projectile picks once (ID 43895): one ray along its axis and three
   on the rim of a cone 0.9 times as wide as its particle emitter's (ID 44156),
   each ending at the first body it may strike (ID 44166). Nothing between them
   is struck, however the flame looks. A ghost is never struck (ID 44202).
10. `Actor::ProcessTracking` (vfunc 0x122, ID 38009) turns a dragon's head to
    the highest of the high process's head targets with every animation update.
    The combat target is set and cleared only by a combat controller (IDs 38565
    and 38566), so one set on a stand-in stays. `dragonbehavior.hkx` turns the
    neck within 80 degrees while cruising, 90 while hovering, and 120 in a
    perch's shout.
11. `dragonbehavior.hkx`'s `BSPassByTargetTriggerModifier` sends
    `DragonPassByEffect` once as a dragon starts to move away within 4000 units
    of the local camera (IDs 43662 and 43663), so a stand-in's flyby follows
    the local player.
12. The script engine reads a call's arguments before the call returns and
    never frees them (IDs 104802 and 104804), and binds an actor again when one
    is passed to it after its scripts were unbound.

## Acceptance criteria

1. A member near the leader sees each of the leader's loaded hostile humanoids
   and creatures where the leader's game has them, looking as the member's own
   copy does when it is loaded, alive, and has the same behavior graph, else as
   the leader's enemy. It sees none of its own hostile, dormant, or listed
   actors anywhere while in a party, and its crosshair, hits, arrows, and
   spells pass through them.
2. A base from a plugin the member lacks shows as another enemy of the same
   race, and one whose race it lacks too as a storm atronach that moves,
   strikes when its enemy strikes, takes hits, and dies.
3. Enemy movement, attacks, blocks, bow draws, casts, shouts, and lasting
   effects show on the stand-ins in step with the leader's enemies, effects
   also when the member did not see the cast.
4. A member's melee hit, arrow, or spell on a stand-in damages, staggers,
   aggroes, and can kill the real enemy; the member sees and hears its hit
   natively and gains skill XP. The damage depends on the leader's version of
   the enemy, not on the member's.
5. A leader's enemy notices a member who walks or runs near it as it would the
   leader, and a sneaking one less readily, and attacks a member it notices.
   Its hits land with the member's armor, block, and resistances, and a lethal
   one downs the member ([Damage](damage.md#down)).
6. An enemy's shout damages, pushes, ragdolls, or staggers each member it
   strikes natively, with its health damage and other effects together.
7. The leader's followers never attack members' stand-ins; local actors that
   are neither shared enemies nor companions never fight any remote actor.
8. A stand-in whose enemy is in combat shows on the enemy meter under the
   crosshair and as an enemy marker on the compass, blocks the member, and
   stops its arrows.
9. While the leader's game is paused, stand-ins stand still and members' hits
   do nothing.
10. Leaving the party, the party ending, sharing turned off, or a disconnect
    returns the member's own actors, standing on the ground: in questing mode
    each living copy of a shared enemy where its stand-in was, every other
    where it was held. A save made in a party has no held or spawned actor in a
    changed state, and loading it at once leaves no stand-in behind.
11. In questing mode, an enemy that dies in the leader's world, by anyone's
    hand, or an actor the leader's side killed that was never hostile, dies in
    the member's world where its stand-in fell, the corpse continuing from the
    stand-in's pose and motion. The member can loot its own corpse, its quests
    that need the enemy dead or worn down advance, and a cleared location is
    cleared for it too. An essential or protected copy stays alive. With the
    setting off, the member's copies return alive.
12. A copy in play as the leader's actor is first shared shows until its
    stand-in appears, at most 2 s, and both never show together.
13. A member sees Arvel the Swift hang in his web while the leader's does and
    run where the leader's runs once cut free, whether or not anyone has hit
    him. Swings and spells at him break the web, and hit him once the leader's
    can. A line in a file of `PlayerHub/shared-actors/` shares another base's
    actors the same way after a restart.
14. A member sees the leader's draugr lie in their coffins and alcoves and the
    spider in its ceiling hole, and sees each get out as the leader's does. A
    stand-in never stands inside or beside the furniture its enemy lies in, and
    one killed in it falls from its pose.
15. A member sees the leader's dragon circle, hover, land, perch, take off,
    roar, and breathe where the leader's does, also when the member arrives
    meanwhile. Its head follows the player or companion the leader's dragon
    fights, and a breath at a member burns that member.
16. A shared dragon's corpse burns once the member is near it. In questing mode
    the member absorbs one soul from it; otherwise its souls stay as they were.
17. A creature the leader's enemy conjures and a corpse it raises fight, die,
    and vanish as in the leader's world, also while they fight only a member. A
    summon of the leader never shows as an enemy.
18. With two members and enemy health at 100, every hit, burn, poison, and
    companion's hit takes half as much of an enemy's health as at 0, while
    staggers and damage to the leader's side and prey stay the same. A member
    connecting or disconnecting changes the damage at once, without a jump in
    the enemy's health.
19. 64 shared enemies add no measurable frame time on the leader or a member
    beyond the stand-ins' own rendering.

## Known limitations

- A member sees and hits enemies farther out than the two players see each
  other (`interest.enter_radius`): anywhere in one interior, and up to
  `enemies.share_distance` outdoors. The leader's game has no stand-in of the
  member there, so it drops the hits (`Dropped member hit`, `standIn=false`).
  This is intended.
- A member's hit lowers a stand-in's health on the enemy meter only a round
  trip after the impact.
- A flat heal of an enemy restores as many points as ever, so it undoes more
  hits the higher the [factor](#health-scaling). Damage a script or mod writes
  to the health directly is not scaled.
- An effect on an enemy, such as a burn, shows only to whoever dealt it, and a
  member's spell on it not even to the leader. A member's control effects,
  Dragonrend included, do nothing to a shared enemy.
- An enemy's shout the member's game lacks shows as Unrelenting Force and does
  no health damage.
- The leader's enemies detect a member's stand-in with its own Sneak skill and
  perks, not the member's.
- A member's stand-in does not wake the leader's dormant ambushers, whose boxes
  compare the entering actor with `Game.GetPlayer()`. A member's own box still
  activates its held copy, which then returns awake after the party.
- A member far from the leader has an enemy-free world it can loot, and does
  not see listed actors at all: Arvel's web hangs empty until the leader's
  Arvel is shared. An enemy the roster removes stays held until the party ends.
- An actor that is not hostile and not listed is shared only from the player's
  side's first hit on it. One the leader only hits, such as a brawl opponent,
  stays shared while it is loaded, and if it dies, the member's copy dies as
  the local player's kill, which may count as a crime there.
- Quest-scripted enemy behavior runs only in the leader's world. A held copy
  that its quest has act once it is beaten, such as by a scene, does so only
  after it is released.
- A quest marker on a held copy points where it was held, and a swing near that
  spot may pick the hidden copy and hit only what the weapon's narrower reach
  cast strikes.
- An enemy that was dead when the audience began, or that the leader's game
  created at run time, has no local kill.
- A quest script that reads the health only in its `OnHit` event does not
  advance from a [copy's health](#copy-health), since nothing hits the copy:
  Stig's brawl and most dungeon bosses' phases are such. A threshold the enemy
  passed only between two states is missed.
- A copy takes only its stand-in's place and heading: it stands where the enemy
  sat, and starts a fight only once its own AI does. A copy whose cell detached
  while its enemy moved on was released there.
- A handoff matches only who shows, not the pose, so differing positions or
  poses still jump. A copy of another skeleton stands alive in the stand-in's
  place for 2 passes before it dies its own death.
- A stand-in made from its copy keeps the copy's armor when the leader's enemy
  changes its own, and hits carry the leader's weapon's enchantment, so a plain
  blade may burn the member. A leveled copy whose pick takes its traits from a
  leveled list may show another face than its stand-in.
- A necromancer's raised corpse may show beside the member's own dead copy in
  questing mode.
- A breath is aimed at one player or companion; another in its flames is struck
  only by a ray on the cone's rim. A dragon that looks at an actor outside the
  party holds its stand-in's head straight and its breath unaimed.
- A dragon's stand-in shakes no camera, applies no screen effect, knocks no one
  down, does not cry out when hit, and stands level on a slope. One over 1 s
  behind its enemy's takeoff misses a roar right after it.
- In questing mode, a soul comes from the member's own copy only once that copy
  is loaded and dies; one that flew off to another cell may give none before
  the party ends. Miraak does not steal the soul of a dragon without a copy.
