# Shared actors

## Status

A stand-in made from another base than its source's
([Missing base](#missing-base)) has not run in game.

## Scope

A shared actor is an actor one party member's game runs and shows to the
members near it, who see it as a stand-in. There are two kinds of roster
(`Multiplayer::RosterKind`):

| Kind | Owner | Actors | At most |
| --- | --- | --- | --- |
| `ENEMIES` | The party leader, while the party shares enemies | [Shared enemies](shared-enemies.md) | 64 (`kMaximumSharedActors`) |
| `COMPANIONS` | Every member, always | [Companions](companions.md): its summons and followers | 16 (`kMaximumCompanions`) |

This system owns what both kinds share: who receives a roster, its epochs, how
an owner describes and streams its actors, and the stand-in with its graph
event replay. Which actors a kind picks, whom they fight, and what a member
does with its own actors belong to the kind's spec. The messages and their
validation are in [Network](network.md#shared-actors), their order in
[Interest and delivery](interest-and-delivery.md#ordering), hits in
[Damage](damage.md#shared-enemies), and the stand-in's actor layer in
[Remote actor](remote-actor.md#shared-actor-stand-ins).

A stand-in's **source** is the actor it shows, in its owner's world.

## Components

| Module | Responsibility |
| --- | --- |
| `server/internal/hub/rosters.go` | Audiences, scopes, and epochs per owner and kind, each roster with its actors' last positions, relaying, and hits between enemies, members, and companions |
| `server/internal/validate/shared_actor.go` | The owner's messages: roster limits, graph event names, health, flags, scale |
| `src/protocol/SharedActorState.h` | Plain values: kinds, IDs, epochs, flags, info, states, actions, scope |
| `sync/sharedactors/SharedActorPublisher` | The owner's side: `Roster`, which a kind derives from to choose its actors (`Keeps`, `Collect`), tracks them, and sends infos, removals, states, and actions |
| `actor/SharedActorGraphCapture` | The graph input events the tracked actors accept and the shots they fire, a queue per kind |
| `sync/sharedactors/SharedActorCopy` | One stand-in: spawn, motion, furniture, health, death, graph event replay, shots, arrival, and departure. `State::kind` says which kind it shows |
| `sync/sharedactors/SharedActorBase` | The base a stand-in is spawned from ([Missing base](#missing-base)) |
| `actor/SummonPortals` | The portals a conjured creature comes and goes through |

## Audience and scope

The server decides who receives a roster from the party, its settings, and the
players' last checkpoints (`Hub.updateRosters`, run on every interest update
and at once when a party changes, the leader changes a setting, or a member
changes space or leaves the world):

- A member is near an owner when both are placed in the same space and,
  outdoors, within `enemies.share_distance` (12288 game units, about the loaded
  5 × 5 cell grid) of it; one already receiving leaves at 1.2 times that
  distance (`scopeHysteresis`). In one interior cell any distance counts.
- While at least one member is near, the owner has an audience for the kind
  with an epoch, a server-wide counter that is never 0, so an epoch alone names
  one roster of one owner. The owner is told with
  `SharedActorAudience{epoch, kind}`, with epoch 0 when the last member leaves.
  A new audience starts with an empty roster on the server, so the owner sends
  every actor again.
- Each near member gets `SharedActorScope{owner, epoch, kind}` and, at once,
  every `SharedActorInfo` the server holds for that epoch; a member leaving
  gets the owner and kind with epoch 0. A member is in the scope of one
  leader's enemies and of up to four members' companions at a time.
- Every owner message carries the epoch; one with an epoch other than a current
  audience's of its sender is dropped without an error, so messages sent before
  a change never reach the next audience.
- Leaving the party and the party ending end every roster of and to the player.
  A disconnected player is not told.

## Owner

`SharedActorPublisher::Roster` runs while the server names an audience for its
kind:

- **Scan**, every 0.5 s: tracked actors that are gone (disabled, deleted,
  without loaded 3D, or outside the player's space) or that the kind no longer
  keeps are removed with `SharedActorRemove`, and new ones the kind collects
  are added, nearest to the player first, up to the kind's limit.
- **Identity:** `id` is the reference's FormID in the owner's game, an
  identifier only. `reference` is its form reference, unset for one created at
  run time (random encounters, summons). `base` is the actor base, or for a
  leveled actor the leveled list's pick (`GetTemplateBase`). `flies` is set for
  a race with `kFlies`, which only dragons have in vanilla. `summoned` is
  `Actor::IsSummoned`. An actor whose base or race cannot be referenced is
  rejected for the rest of the audience.
- **Info:** race, sex, level, scale, and equipment
  (`EquipmentSync::CaptureActorEquipment`: worn armor, hands, ammunition).
  After a `TESEquipEvent` on a tracked actor, the next scan captures again and
  sends a new `SharedActorInfo` when the items differ.
- **Furniture:** an actor is in furniture
  (`ActorFurniture::IsInLocalFurniture`) while its sit/sleep state is not
  Normal. Its occupied furniture alone does not count, since Skyrim records it
  before the walk there and keeps it when a fight interrupts that walk
  ([assumption 17](native-interactions.md#engine-assumptions)). A dragon counts
  by the record too: its perch is recorded before its pose sets the sitting
  state.
  - A living actor in furniture is added only while that is a placed reference
    (`MayShareFurniture`) and not during its stand-up or wake, so its stand-in
    starts in the furniture or out of it, never from an exit it would have
    missed.
  - `SharedActorInfo.furniture` is the placed furniture the actor occupies,
    unset from its stand-up or wake on and once it is dead. It is sent before
    the states batch, so a member has the cleared furniture before the exit
    event. Once cleared, the same furniture stays unset until the actor is out
    of it (`Tracked::leavingFurniture`): Arvel leaves WantToStand within 50 ms
    of being cut out of his web, which holds him for the rest of the exit.
- **Effects:** the actor's presented effects
  ([Active effects](combat-presentation.md#active-effects)), polled every 0.1 s
  and sent with a new `SharedActorInfo` when they change, at most 8 a second
  with a burst of 16, which leaves room in the server's rate for equipment and
  new actors. The poll resumes at the actor the budget ran out on, so none is
  starved. The info carries them rather than the states, so a member that
  arrives later gets the effects of casts it never saw.
- **States:** every 0.05 s for actors in combat, or that moved 1 unit or turned
  a heading step, and for the rest every 0.2 s or on a change. They carry
  position and heading as a checkpoint does, the graph's `Speed` and
  `Direction` (`SampleLocomotion`; the speed is measured from the motion for a
  graph without them, such as the ice wraith's), health per mille, and flags
  for the stance, combat, casts, shout, furniture, and ghost state. Casts and
  shouts are read as a player's are ([Spells](combat-presentation.md#spells),
  [Shout and power capture](combat-presentation.md#shout-and-power-capture)). A
  dragon's states also carry its flight and whom its head follows
  ([Dragons](shared-enemies.md#dragons)).
- **Actions:** `SharedActorGraphCapture` queues each graph input event a
  tracked actor's graph accepted (from the `AnimationFirewall` Character hook)
  and each arrow or bolt it fires (from
  [`ShotCapture`](combat-presentation.md#shots)). The hooks run on AI worker
  threads, so the queues (2048 entries) are locked, and an atomic flag keeps
  the hooks off the lock while nothing is tracked. After each states batch the
  publisher sends the events and shots with the pass's sample time, at most 16
  events and 4 shots per actor per message, the rest carried to the next in
  order.
- **Pause:** a game paused in a menu skips the sync pass, so
  `SyncCoordinator::OnPausedFrame` sends the last states with `paused` set and
  `speed` 0 on entry and every 0.5 s while paused, not in the main menu or a
  loading screen. The first advancing pass sends every actor unpaused.

## Stand-in

`SharedActorCopy` shows an actor of either kind the same way, except:

| | Enemy | Companion |
| --- | --- | --- |
| Registry | `ActorRegistry::SetEnemy` | `ActorRegistry::SetCompanion` |
| Look | The member's own copy of the reference, if any ([Look](shared-enemies.md#look)) | The owner's base, scale, and gear |
| The member's own copy | Held; dies or returns in the stand-in's place | Left in play |
| Collision | [Solid](remote-actor.md#solid-remote-actors) | Solid, but the local player walks through it |
| Its shouts | Act on the local player and its companions | Act on nothing |
| Meter, compass | `EnemyHUD` | None |

`ActorRegistry::IsSharedActor` answers for both where only the look or the
replay is asked, and `IsEnemy` or `IsCompanion` where reach or hostility is.

- **Spawn:** at the latest state's position once its cell is loaded, taking a
  share of `[Advanced] SpawnsPerSecond` (`ActorLifecycle::TakeSpawnAllowance`);
  a failed spawn retries after 1 s. Its Papyrus scripts are unbound once it is
  ready (`ActorSpawner::DetachScripts`).
- **Equipment:** a stand-in of a playable race wears its source's equipment
  through `EquipmentSync`, and so does a creature whose source holds a weapon
  or wears armor (`UpdateWearsEquipment`), since draugr, falmer, and skeletons
  would otherwise roll their own at spawn. It keeps wearing it until it
  respawns, and its own inventory is removed
  ([Reconciliation](appearance-and-equipment.md#reconciliation)). Other
  creatures, dragons, and the [substitute](#missing-base) use their own.
- **Motion:** each state is played from where the stand-in is shown toward the
  new position over the time since the previous state, between 0.05 and 0.3 s,
  at that motion's own speed (`State::pathSpeed`), so it neither falls behind
  nor jumps. Placement goes through `ActorMovement` with the ground probe,
  after the peers in the pass, whose probe budget it shares; a source in
  furniture keeps its own height. A state over 500 units away that no actor
  walks (over 2000 units per second), such as a follower catching up with its
  player, is taken at once (`IsJump`), except for a dragon, which covers that
  between late states.
- **Gait:** the legs play the source's graph `Speed` and `Direction`, eased
  between states as a peer's are ([Graph state](locomotion.md#graph-state)),
  never the ground covered: a swing, stagger, or taunt moves an actor whose
  legs do not walk, and one circling faces another way than it goes. The
  stand-in stands below 5 (`kMinimumMovingGraphSpeed`, Skyrim's own threshold,
  [assumption 3](#engine-assumptions)), runs from 200, and walks again
  under 150. A speed more than 0.3 s past its motion counts as 0, so a stream
  that ends leaves no stand-in walking on the spot.
- **Stance:** it draws and sheathes with `WEAPON_DRAWN`. A wearer's first draw
  waits for its hands; a drawn one stays drawn while new hand objects are
  equipped, so a swap in combat happens in place. A creature's graph refuses
  attacks until it is drawn, and its draw completes on the engine's weapon
  state ([Beast graphs](locomotion.md#beast-graphs)).
- **Casts:** its hands cast through their casters from the source's cast flags
  while it is drawn, as a remote player's do
  ([Spells](combat-presentation.md#spells)). A creature that wears nothing has
  its spells equipped by `EquipmentSync::EquipHandSpells` on each new info,
  since its base equips them only when its own AI fights; a spell that has not
  reached its hand is tried again every 0.5 s, up to 4 times.
- **Shouts:** it shouts natively from the source's shout bits ([Shout and power
  receiver](combat-presentation.md#shout-and-power-receiver)). While it holds a
  shout, conditions find it in combat, so a creature's combat-only voice idles
  play. A shout the member's game lacks becomes Unrelenting Force.
- **Effects:** it shows its source's effects through `EffectSync` as a remote
  player's, at once rather than after a hold. `[Gameplay] ShowSpellEffects` and
  `ShowShoutEffects` do not hide a stand-in's effects and shouts. Two rules
  differ from a remote player's ([Spell world
  isolation](combat-presentation.md#spell-world-isolation)): it keeps the
  hostile effects it casts on itself, such as an atronach's cloak, and its
  abilities' scripted effects, since some creatures' look comes from those
  scripts, such as the atronachs' storm and flame trail.
- **Ghost:** it is a ghost exactly while its source is
  (`CombatIsolation::SetGhost`), so swings and projectiles pass through it.
  Scripts make an actor a ghost to keep hits off it, as Arvel's package does
  while his web holds him, so that a swing at both cuts the web, and the
  stand-in runs neither the scripts nor the package.
- **Health:** the source's share is held on the stand-in
  (`ActorHealth::Target`); local hits never lower it. A drop within 2 s
  (`kMeterHitSeconds`) of a hit the member sent applies at once and points the
  enemy meter at it, since the engine's own health callback never runs for it.
- **Death:** `DEAD` kills a ready stand-in (`ActorDeath::Kill`), one in
  furniture only after it has left it ([Death](native-interactions.md#death)),
  and leaves the body to the engine. A corpse cannot be looted or activated. No
  stand-in is spawned while the newest state has `DEAD`, so an actor that died
  before the member came near stays absent; a later state without `DEAD` spawns
  it again.
- **Removal:** a new scope or `SharedActorRemove` removes it, and so do a
  loading screen and a pass out of the world, after which later states spawn it
  again. At a save load it is only forgotten (`ActorSpawner::Forget`) and the
  load destroys it: a `Disable` queued there would run after the load has
  released its form ID and crash ([assumption 4](#engine-assumptions)).
  `Forget` first gives it a change record, without which the load would leave
  it in the world as a local actor ([Saves](sync-pipeline.md#saves)). Around a
  save, stand-ins are left out of it.

### Missing base

`SharedActorBase::Choose` picks the base: the member's copy's, else the
owner's, else, when the member's game has neither:

1. **A base of the source's race**, since most modded actors are new bases of a
   vanilla race. The graph is the source's, so everything replays as from its
   own base. The game's bases are indexed by race once, without dynamic bases,
   face presets, ghosts, invulnerable actors, and bases whose traits come from
   a template. Among a race's bases the order is: not unique, essential, or
   protected; of the source's sex; aggressive; respawning; nearest to its
   level. The source's ID picks among equals, so several differ and each keeps
   its look when it respawns.
2. **`EncDragon01FireNoScript`** (Skyrim.esm `0x0F8115`) for a dragon, since
   every vanilla dragon race uses `DragonProject.hkx` and so takes the source's
   events.
3. **The substitute**, a storm atronach (`EncAtronachStorm`, Skyrim.esm
   `0x023AA8`): its hits read clearly both ways, it can cast, and it is rare
   enough to be taken for a placeholder. Its graph is not its source's, so
   `GetSubstituteEvent` turns attack, bow, and bash starts into its swipe,
   power attacks into its forward power attack, and recoils into its own, keeps
   staggers, and drops every other event. It wears none of the source's
   equipment, plays no shouts, and sits in no furniture. The flame atronach was
   not chosen because its death explosion would harm the member.

### Furniture

`SharedActorCopy` resolves `SharedActorInfo.furniture` in the member's game and
drives `ActorFurniture` with it as `FurnitureSync` does for a remote player
([Furniture](native-interactions.md#furniture)):

- **Linked reference:** the furniture is set as the stand-in's linked reference
  without a keyword, and the last stays for the exit. Every placed ambusher
  links to its furniture this way, and the coffin, alcove, ceiling hole, and
  web idles check that reference ([assumption 5](#engine-assumptions)).
- **Seat:** a stand-in spawned while its source has furniture resumes in it
  with the native instant entry at the marker nearest the source ([Stand-in
  seats](native-interactions.md#enemy-stand-in-seats)). Until it is seated it
  is concealed (`IsConcealed`: culled, not solid, no hit target), so one whose
  seat fails shows only once its source is out of furniture or dead, never
  standing beside it. The substitute waits the same way.
- **Later furniture** is entered with the transition entry once the stand-in's
  locomotion has settled, as a remote player's.
- **Events:** the source's graph events are skipped while it has furniture, and
  wait while the stand-in plays a transition after that.
- **Exit:** when `furniture` clears while the stand-in is seated, the first
  waiting event that names a furniture exit idle (`Idle…Exit…`,
  `IsFurnitureExitEvent`) is sent through `ActorFurniture::StartExitWithEvent`,
  and the events before it are dropped. The stand-in's own get-up would pick by
  the exit idles' conditions, which one without scripts may fail, such as
  Arvel's web exits. With none taken within 0.5 s (`kExitEventWaitSeconds`),
  its own get-up runs, then the forced exit.

### Replay

The source's graph events are replayed raw through
`AnimationFirewall::NotifyNetworkAnimationGraph`: a stand-in has its source's
vanilla graph, and isolation keeps its swings and spells harmless. `IsReplayed`
leaves out what the stand-in's own state already drives:

- locomotion and turns, which its movement state sends; a replayed canned turn
  also holds a wolf's graph in a state that refuses the movement state's
  events;
- death, `Ragdoll`, kill move, and paired events;
- draw, equip, and combat stance events, which `WEAPON_DRAWN` and equipment
  drive;
- cast and voice events (`IsCastAnimationEvent`, `IsVoiceAnimationEvent`),
  which its casters send.

Each event is sent with the stand-in's `kAttackingDisabled` and
`kCastingDisabled` cleared for that call only, since its graph would refuse an
attack while they are set. Events reach only a ready, living stand-in, in
arrival order, at most 48 waiting (the oldest dropped).

- **Stale events:** each event keeps the sample time of its
  `SharedActorActions`. One more than 1 s older than the owner's newest batch
  is dropped unplayed: a stalled connection delivers its backlog in one pass,
  and the stand-in would play seconds of attacks long after its source did.
- **Refused events** hold the events behind them while they are retried.
  Attacks, `blockStart`, a dragon's flight events, and its `roarStart` wait up
  to 1 s, since the stand-in's previous swing, shout, or landing may end later
  than its source's. A stop event (but a flight event) and a raised block's
  reactions are dropped at once, since the graph is not in the state they apply
  to. Any other event is retried for 0.25 s.
- **Swings:** an accepted swing or bash owns the graph until its attack state
  ends, as a peer's does (`AttackDispatch::Own`,
  [Dispatch](combat-presentation.md#dispatch)). Meanwhile the stand-in stops
  and starts walking without `moveStart` and `moveStop`, which a swing's states
  do not take ([assumption 6](#engine-assumptions)). A dragon's attacks are
  left out, since an owned attack holds back its breath.
- **Translation:** a stand-in never waits for its graph to take a locomotion
  edge before it moves ([Translation](locomotion.md#translation)): a graph that
  refuses one plays a clip of the source's, whose motion the states carry.
- **Shots** go to `ArrowPresentation` after the replay
  ([Shots](combat-presentation.md#shots)), under the same 1 s limit.
- Staggers and recoils play out;
  [graph recovery](remote-actor.md#graph-recovery) does not revert them.

Refused and late-taken events are logged, and `EnemyMirror`'s 5 s summary
counts replayed, skipped, dropped, and stale ones.

### Arrival and departure

A stand-in is an ordinary actor, so the engine's conjure effect, which places
the portals, never runs for it. For an actor with `summoned` set:

- one added to a roster that already streams spawns with
  `SummonTargetFXActivator` (`Skyrim.esm` `0x07CD55`) placed on it, if it
  spawns within 2 s. The infos sent as an audience starts come before its first
  states, so creatures summoned earlier appear without a portal;
- one the owner removes while its stand-in shows leaves
  `BanishTargetFXActivator` (`0x0C9ED4`) where it was. The end of a scope, a
  loading screen, and a disconnect remove stand-ins without one.

Both activators' script disables and deletes the reference a few seconds later,
so the plugin does not track it.

## Engine assumptions

1. Every graph input event of an NPC, AI actions included, reaches the base
   graph notify (ID 32901) through the vfunc 1 thunk ID 38048 that `Character`
   and `PlayerCharacter` share, mostly on worker threads (checked by
   disassembly and a capture on 1.7.104).
2. The summoned mark (`MiddleHighProcessData::summonedCreature`) is set by the
   conjure effect alone (`SummonCreatureEffect`, ID 34992 through 38796) and
   never cleared; a raised corpse gets only a commander (`CommandEffect`, ID
   34256). Either effect's end clears the commander (ID 38800). Checked by
   disassembly on 1.7.104.
3. Skyrim writes every actor's graph `Speed` and `Direction` with each
   animation update (IDs 42767 and 42777) and starts and stops its movement as
   `Speed` crosses 5. While `MovementTweenerAgentAnimationDriven` moves the
   actor (IDs 42238 and 42239), both keep their last values (checked by
   disassembly on 1.7.104). That an actor its owner does not look at still
   updates both was not checked.
4. `TESObjectREFR::Disable` (ID 37267) only queues a task, and a save load runs
   its queued tasks (ID 36890) after it has torn down the world, so a created
   reference disabled at `kPreLoadGame` is disabled (ID 19801) with form ID 0
   and its new movement controller finds no actor (ID 41702).
5. In `Skyrim.esm`, the instant entry and exit idles of the coffin, alcove,
   ceiling hole, and web furniture check `GetIsID` of the furniture's base on
   the actor's linked reference without a keyword. Arvel's web exits also need
   `Variable03` (actor value `0x46`) at 5, which his web's script sets.
6. No state that an attack or bash start enters holds a `moveStart` or
   `moveStop` transition in the vanilla actor behaviors, but the intro of a
   one-handed sneak attack; a drawn bow's lower body does. Every attack state
   sends `attackStop` as it is left, or a human's as the ready state is entered
   (read from the files).
7. `1hm_behavior.hkx` weighs swing clips by `SpeedDamped`: standing up to 25,
   walking at 82, running at 288 forward. Its attack states ease it toward
   `Speed` (gain 0.1), and the executable does not name it (read from the
   files).
8. Every creature's cast and voice events match `IsCastAnimationEvent` and
   `IsVoiceAnimationEvent`, as the vanilla ones read so far do; the firewall
   blocks those with other names, so such a creature would show no cast or
   shout.
9. `AtronachStormBehavior.hkx` takes the substitute's swipe and power attack
   from its combat idle state, `recoilStart` only during a swing, and
   `staggerStart` from any state (read from the file).

## Known limitations

- An actor the owner's scan has not seen yet, up to 0.5 s after a summon, is
  missing for the members, so its portal and stand-in come that much later.
- A conjured creature the owner removes for another reason than its end, such
  as one that unloads far from its player, also leaves through a portal.
- A refused or lost `SharedActorInfo` leaves that actor without a stand-in
  until the next audience.
- A stand-in made from another base has that base's name and look. A storm
  atronach strikes in melee for its source's bow shots and shows no blocks or
  shouts.
- A stand-in whose furniture the member's game lacks or the local player
  occupies stays out of sight until its source stands. An actor in furniture
  created at run time is not shared until it gets up.
- An actor that starts to get up and settles back without leaving its furniture
  shows out of it until it next leaves.
- An exit event that arrives over 0.5 s after the cleared furniture is missed;
  the stand-in's own get-up may then choose another exit, or a forced exit cuts
  the animation.
- Replay has no catch-up: a late stand-in plays an attack at normal speed, and
  events dropped as stale are not made up for, so a lasting state that started
  during a stall shows only once a later event or state brings it.
- A creature whose spell the member's game lacks does not cast, and a cast
  carries no target or aim pitch.
- A concealed stand-in still makes the sounds of what it casts or shouts.
