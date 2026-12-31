# Native Interactions

## Status

Not confirmed in game: the dragon's `PitchDelta`
[flight channel](#dragon-flight), so its bending may not match the source's,
and the [death](#death) of a remote player in furniture, unlike that of an
enemy stand-in.

## Scope

Some things the actor does are Skyrim's to perform: sitting in furniture,
riding, and dying. For these the receiver hands the actor to a native engine
path and takes it back afterwards. No animation, idle, or event name of the
interaction crosses the wire, only reconstructable checkpoint state:
`furniture`, `mounted`, `flyingMount` with the mount's fly state, and `dead`
([Network](network.md#checkpoint-and-context)).

While an interaction owns the actor, it owns its graph and placement:
translation, heading, locomotion, stance, and attacks wait, the firewall admits
Skyrim's own graph events, and Skyrim places the actor
([Remote actor](remote-actor.md#placement-ownership)). Combat, damage, magic,
targeting, and survival policies stay enforced.

## Components

| Module | Responsibility |
| --- | --- |
| `sync/furniture/FurnitureSync` | Source occupancy sample; receiver target, entry gating, shared-furniture yield |
| `actor/ActorFurniture` | The native sit/sleep lifecycle on the actor |
| `runtime/FurnitureActivationHook` | The local player's furniture activation on its worker thread |
| `sync/mount/MountSync` | Source mount sample; receiver mount spawn, seat, and gait |
| `actor/ActorMount` | Mount base, seat construction and checks, gait |
| `actor/ActorFlight` | A remote dragon's flight graph, driven from the source's fly state |
| `sync/death/DeathSync`, `actor/ActorDeath` | Source life state; receiver kill |

## Furniture

A remote player enters, uses, and leaves the same world furniture as its
source, with Skyrim's native entry point, entry, furniture, and exit idles. A
remote actor must never keep the local player out of furniture nor stack on a
marker another actor uses. Several players can use one reference at once, each
in their own world; where they would collide locally, the remote actor is
hidden instead.

### Source

`furniture` is the [form reference](network.md#form-references) of
`Actor::GetOccupiedFurniture()`, which Skyrim sets on activation, before the
walk to the entry point and the entry idle. It is published as none once the
sit/sleep state is WantToStand or WantToWake: the occupancy clears only when
the exit clip ends, and peers start their own exit only when the furniture
leaves the checkpoint. The server rejects attacks whose context has furniture,
and a furniture checkpoint discards queued attacks. The idle events Skyrim
sends around furniture are not relayed as idles
([Idle presentation](idle-presentation.md#capture)).

`FurnitureSync::OnCheckpointPlayed` resolves the reference once per change
(`FormLookup::ResolveFormID`), without a lookup, so one in a cell not yet
loaded resolves and entry waits for it. A reference whose plugin is not loaded
resolves to zero and is logged once per change: the actor stands at its
source's seat, while combat still treats the source as seated.

### Entry

`TESFurniture::Activate` refuses every activator but the player, so the
receiver uses the NPC path. It waits until:

- the reference resolves to a loaded `TESFurniture` in the actor's space;
- the actor has been ready for 1.5 s, since an entry before its AI process has
  settled is torn down by the engine and leaves the marker reserved. A resuming
  actor (below) waits only one update;
- its locomotion has settled and no attack, weapon, presentation, idle, or
  recovery transition is pending;
- the actor is within 24 units of its pose;
- the furniture has an available marker (ID 20162) and any of its markers is
  within 96 units;
- the local player does not occupy the reference; such an actor is hidden
  instead ([Shared furniture](#shared-furniture)).

The receiver then calls the entry NPC Sit procedures use (ID 37330), which
records the occupied reference, picks an entry point (ID 39923), and reserves
the marker. Without an entry point the occupancy is cleared and entry retried
after 1 s. With a weapon drawn, ID 39923 only requests a sheathe, so the entry
repeats every second. Before each repeat the receiver releases its reservations
and returns the actor to Normal, since Skyrim may already have set WantToSit
without a marker ([assumption 8](#engine-assumptions)), and a later entry would
then sit in the air. ID 37330 sometimes reports success without recording an
occupancy, so an entry is confirmed when the actor is seen occupying the target
on a later pass, and retried after 1.5 s otherwise.

**Resuming.** An actor spawned while its source already uses furniture resumes
it seated, as after coming into view, an appearance change, or returning from
being hidden. It follows Skyrim's reseat path for an actor whose 3D loads in
furniture: record the occupancy (ID 39955), choose an entry point, and pass the
marker to the quick entry (ID 37324), which reserves it, plays the
`Idle*EnterInstant` record, and snaps the actor onto it. A refusal releases
what it recorded and falls back to the transition entry.

### Use

While occupied, the receiver runs Skyrim's per-frame sit/sleep state machine
(ID 37332) itself, since Skyrim reaches it only from package branches the
do-nothing package never takes. It plays the entry idle, and the graph
completes IsSitting. Any package other than do-nothing is taken back
([Remote actor](remote-actor.md#package-takeover)).

A hit makes Skyrim stand up any actor that sits or lies. For a remote actor
that call is skipped
([Reaction suppression](remote-actor.md#reaction-suppression)), so it stays
seated until its source leaves the furniture.

### Exit

When the checkpoint changes to zero or another reference:

- **Seated actor:** the receiver calls the get-up procedure (ID 39865), which
  performs `ActionActivate` on the furniture, so Skyrim picks the exit idle
  from the receiver's own idle records, then sets WantToStand or WantToWake.
  Setting the state directly would skip that selection. The exit completes once
  the furniture is released and `bAnimationDriven` is clear, or 2 s after the
  release, since a table's clip still drives the actor for a moment. If the
  actor is then more than 32 units from its network target, the source has
  moved on: the receiver forces `IdleForceDefaultState` and completes the exit
  at once. An exit runs to completion before the actor enters any furniture
  again.
- **Forced exit:** when the get-up is refused, or the furniture is not released
  within 5 s of WantToStand or 12 s of WantToWake, the receiver sends
  `IdleFurnitureExit`, which leaves the furniture node without an exit clip,
  retrying once per second. Creature graphs lack it, so `forceFurnExit` or
  `ReturnToDefault` follow, the first the graph takes
  (`ForceFurnitureExitGraph`). No get-up package is installed:
  `InitiateGetUpPackage`'s run-once package can never finish once the actor has
  left the furniture, and it outranks the do-nothing package.
- **Entry idle still playing:** an exit lets the entry finish, at most 10 s,
  then starts the native exit; cancelling it would snap the actor upright.
- **Entry not yet seated:** the receiver releases marker reservations, clears
  the occupancy, returns to Normal, and forces `IdleForceDefaultState`, without
  which the entry idle would still reach its seated node.
- **Seated without occupancy:** a sit or sleep state other than Normal with no
  occupancy, request, or target is unwound through the forced exit, unless a
  network [idle](idle-presentation.md#ownership) owns the graph.
- **Completion:** the receiver clears any leftover occupancy, restores the
  do-nothing package, and rebuilds the latest locomotion checkpoint.
- **Stuck exit:** 10 s after the exit starts, or after a native exit gives way
  to the forced exit, the receiver completes it regardless. Target changes
  during an exit do not reset this timer.

Changing directly between references exits the old one first. A started entry
Skyrim drops holds ownership at most 10 s before it is released and retried.

### Enemy stand-in seats

A [shared actor's stand-in](shared-actors.md#furniture) uses the same receiver
with these differences:

- **Quick entry without an entry point:** a coffin, an alcove, a ceiling hole,
  or a web has only `Idle*EnterInstant` entries, which ID 39923 never chooses.
  So when a stand-in resumes and no entry point is offered, the nearest marker
  goes to the quick entry directly, as Skyrim's own reseat (ID 29122) does.
- **Seat over the member's copy** (enemies only): when it resumes and the
  marker probe finds none available, it still enters unless the local player
  occupies the furniture: the member's own held copy may lie on the marker, and
  the quick entry seats over its reservation.
- **Exit with the source's event:** `ActorFurniture::StartExitWithEvent` sends
  a seated stand-in its source's exit idle event in place of the get-up, then
  continues as a native exit.

The receiver writes every sit or sleep state it sets itself through
`SetActorSitSleepState`, which also resumes the graph of an actor leaving
IsSleeping, since Skyrim stops it soon after the actor lies down
([assumption 11](#engine-assumptions)). A graph left stopped accepts the exit
event but stays in the lying pose.

### Shared furniture

When a remote actor would block the local player or share a marker, it is
hidden locally: retired like any respawn while its source keeps using the
furniture. Its player stays audible from the seat
([Voice chat](voice-chat.md#playback)).

- **Local player activation:** Skyrim runs `TESFurniture::Activate` (vfunc
  0x37) on a worker thread. A hook there refuses the activation when a remote
  actor holds the reference, so no "in use" message shows, and queues it for
  the start of the next pass. There, unless the player already occupies the
  reference, every remote actor holding it is hidden while the probe (ID 20162)
  finds no free marker, and the reference is activated again through
  `ActivateRef` with default processing only, since its scripts already ran. On
  a bench with a free marker nobody is hidden.
- **Remote entry:** a remote actor is hidden if the local player occupies the
  checkpoint's reference, or if its last entry attempt found no free marker and
  another live actor reserves the reference.
- **Return:** a hidden actor spawns again, seated, when its checkpoint leaves
  the reference or when the reference is vacated locally.

### Ordering

- A playing attack finishes before furniture entry; furniture exit finishes
  before newer locomotion or attacks apply.
- Respawns and coordinate-space changes discard local furniture progress and
  reconstruct from the played checkpoint.
- Shared-furniture resolution runs after coordinate-space and fast-travel
  retirement and before the actor update; local activations resolve before the
  local checkpoint is sampled.

## Mounts

A riding player appears on peers seated on a horse that follows its path at a
matching gait, or on a dragon that flies its path. The mount exists only while
the player rides and is removed with its rider in every case.

### Mount source

`MountSync::SampleLocalMount` reads the mount once per checkpoint; position,
heading, speed, `Direction`, swimming, and `pitch` are then sampled from it.
The player counts as mounted for the whole interaction, including its
animations.

A mount whose race has `kFlies` is a flying mount: the checkpoint sets
`flyingMount` and carries its fly state, with speed measured along the flight
([Locomotion](locomotion.md#source-capture)). While it cruises, the checkpoint
also carries its [wing stroke](#wing-strokes).

### Mount receiver

`MountSync::SyncMount` runs after the death and stranded-actor checks and
before every on-foot stage:

1. While the played checkpoint rides, a mount is spawned at the checkpoint
   through `ActorSpawner`, registered and isolated like a remote actor, with
   activation blocked, so it cannot be ridden or stolen.
   `ActorMount::PickMountBase` gives a flying mount `EncDragon01FireNoScript`
   (`Skyrim.esm:0F8115`), a generic fire dragon without scripts, and every
   other one of the five generic saddled vanilla horses at random. The pick is
   local and per spawn.
2. The mount takes each checkpoint as its target. `ActorRuntime::UpdateMount`
   drives its [gait](#gait) or [flight](#dragon-flight) and translates it,
   including the [ground offset](locomotion.md#ground-offset).
3. Once both are ready, `ActorMount::Seat` seats the actor instantly, retrying
   every 0.5 s. From then on the mount carries it, and
   `ActorRuntime::UpdateRider` keeps its policy, equipment, appearance, and
   [weapon](#weapon); queued attacks are dropped.
4. The seat is checked every 0.5 s, and a rider found off its mount is seated
   again.
5. When the checkpoint no longer rides, changes between a horse and a dragon,
   or the mount's handle is lost, actor and mount are retired together, rider
   first while still seated, and the actor respawns. A riding player who dies
   is retired the same way and killed on foot where it stands.

A dragon's rider needs two marks that the source's dragon gets from its quest:

- Its idle requires the dragon to carry Dragonborn's `DLC2DragonMountKeyword`.
  `ActorMount` hooks `Character`'s `HasKeywordHelper` (vfunc 0x48) and reports
  the keyword only for the dragon being seated, on the main thread, during the
  start; adding it to the base would let the ride activation perk match local
  dragons.
- The dragon must carry `kIsAMount`, which Skyrim derives from the mount
  keywords only at initialization. Without it Skyrim treats the dragon as a
  rider of its own interaction, and the mount-chain walk (ID 41381) recurses
  until the stack overflows. `ActorMount::AssertFlyingMount` sets it before the
  seat and on every mount update.

Transitions are instant. Skyrim's paired `HorseEnter` and `HorseExit` clips are
not played, since they link both graphs, so every removal, halt, and retry
around them would need its own handling. Skyrim's dismount (ID 38705) is never
used: even in its quick mode it starts a paired clip, and removing both actors
in that pass crashes.

### Weapon

A rider draws and sheathes with the checkpoint's `weaponDrawn`, through the
riding graph's mounted draw and sheathe
(`WeaponTransition::ApplyRiderWeaponState`), requested every update until the
transition animates. A first draw waits for `IsReadyForWeaponDraw` (at most 1
s), and a drawn weapon stays drawn while new hand objects are reconciled.

### Gait

The mount's gait comes from the checkpoint's ground speed. Vanilla horses walk
at 125, run at 450, and sprint at 600.

- The mount stops once the speed stays below 20 for 0.2 s and starts at once.
  The gallop (`SprintStart`, `SprintStop`) starts after the speed stays at 560
  or more for 0.3 s and stops once below 490 for 0.5 s. Ground speed and the
  holds keep slope landings and single slow samples from flapping the gait.
- Every 0.25 s the graph's `IsMoving` and gallop state are compared with the
  request, and a mismatch sends the missing event
  (`Corrected remote … graph gait`). A running remote mount always reads
  `IsMoving` false, for an unknown reason, so while moving this sends a
  rejected `moveStart` every 0.25 s.
- The horse's blends read `HorseSpeedSampled`, which
  `BSSpeedSamplerModifier::Update` samples from `Speed`, and an unknown writer
  zeroes a moving mount's graph `Speed` several times a second.
  `AnimationFirewall` therefore hooks that update and sets its goal to the gait
  speed for a mount or rider; rewriting `Speed` from the sync pass comes too
  late.
- The mount's `Speed` channel reports the network speed
  ([Graph channels](remote-actor.md#graph-channels)). The rider's own graph
  blends the same way and follows the mount's speed and gallop. It rejects
  `moveStart` and `moveStop`, so it gets no locomotion events.
- For a mount the firewall blocks Skyrim's gait events and passes its other
  native events. A seated rider's registration admits every native event.

### Dragon flight

A dragon is driven through its own vanilla `dragonbehavior.hkx`, so peers see
their own dragon animations. `ActorFlight::Apply` takes the played checkpoint's
fly state in place of the gait and, on each change, sends the matching vanilla
flight idle's event:

| New state | From | Event |
| --- | --- | --- |
| `takeOff` | any | `TakeOff` |
| `cruising`, `action` | `hovering` | `HoverStop` |
| `cruising`, `action` | `none`, `landing`, `perching`, first update | `FlyStartCruise` |
| `hovering` | `takeOff`, `cruising`, `action` | `HoverStart` |
| `hovering` | `none`, `landing`, `perching`, first update | `FlyStartHover` |
| `landing` | any | `FlyStopDefault` |
| `none`, `perching` | `cruising`, `hovering`, `action` | `FlyStopDefault` |

- A takeoff continues into flight and a landing onto the ground by themselves.
  The first update treats the previous state as `none`, so a dragon spawned
  mid-flight starts flying.
- A rejected event is resent every 0.25 s until the graph takes it, its state
  already matches, or the fly state changes: a takeoff refuses `FlyStopDefault`
  until airborne, so a short hop's landing waits for it.
- Once a state has held 1.5 s with no event pending, the graph's `iState` is
  compared with it every 0.25 s, and a mismatch is corrected
  (`Corrected remote flight graph`). `takeOff` and `landing` are never
  corrected, since their clips last seconds.
- The graph reads its flight inputs from channels that poll the AI process,
  which never flies a remote dragon, so `ActorFlight` publishes them
  ([Graph channels](remote-actor.md#graph-channels)): `TargetSpeed` from the
  checkpoint speed and [wing stroke](#wing-strokes), `TurnDelta` the network
  heading rate in degrees per second with its sign reversed, which banks the
  flight clips, and `PitchDelta` the network pitch rate smoothed over 0.2 s.
- Flight events the local AI sends are blocked. The dragon is network-placed
  like a horse. Its controller takes the checkpoint's pitch, and while flying
  `data.angle.x` takes it too, from which Skyrim builds the graph's
  `MovementDirection` (ID 39548), by whose height the climb and dive clips
  blend.

A shared dragon's stand-in flies through the same module, but its transitions
come from replayed events (`Flight::replaysEvents`,
[Dragons](shared-enemies.md#dragons)).

#### Wing strokes

The graph picks its stroke itself: `Flap` while `Speed` is below
`TargetSpeedDamped` × `TargetSpeedThresholdMin` (0.9), `Feather` above
`TargetSpeedThresholdMax` (1.1) × it, `Glide` between. A remote dragon fed the
measured speed as both would only glide, so the source's stroke is sent, and
while cruising the receiver sets `TargetSpeed` so the ratio falls inside the
stroke's band, from its own graph's thresholds.

### Terrain pitch

A horse leans to its slope: the actor's 3D update builds the body rotation from
the controller's `pitchAngle`, and a seated rider tilts with it. The angle
comes from the ground only in the movement update, which network placement
skips. So the source samples its carrier's pitch per checkpoint, and the mount
update eases its controller's pitch toward it with a 0.1 s time constant, only
on a controller with `kCanPitch`, as in Skyrim. Roll is not synchronized: the
vanilla horse does not roll.

### Rider placement

Skyrim places a seated rider from its mount in a movement update that runs
before the sync pass, so the rider would trail the mount by one step. After the
mount is moved, `ActorMount::CarryRider` moves a seated rider by the mount's
step and turn.

### Collision

The rider is left to Skyrim's movement update, which carries it, with its
character body out of every collision while seated
([Remote actor](remote-actor.md#world-isolation)). Its bone and weapon bodies
hang at the mount's flanks, where they would block the local player, whose
movement update therefore ignores every remote body its phantom overlaps, and
overlap the mount's body, so they get the no-collision bit too, reasserted
every 0.5 s and cleared once off the mount or dead.

## Death

When a player dies, peers see the actor die like a vanilla NPC: it collapses
into a ragdoll. Vanilla death ends in a load, whose world exit removes the
body, so peers see it for the death camera's few seconds. In a party the player
goes [down](damage.md#down) instead.

`DeathSync::SampleLocalDeath` reads `ACTOR_LIFE_STATE` per checkpoint: `kDying`
and `kDead` publish `dead`; every other state, bleedouts included, publishes
alive. `dead` is checkpoint state, so a peer that joins during the death camera
still sees a body.

`DeathSync::SyncDeath` runs after the coordinate-space checks and before every
stage that drives the actor:

1. A live actor whose played checkpoint is dead is killed once ready; queued
   attacks are dropped.
2. A killed actor is left alone: only its handle is watched and its appearance
   presentation kept.
3. A killed actor whose checkpoint is alive again (console `resurrect`, a
   reviving mod) is retired and respawned standing.

An actor that occupies furniture leaves it alive first:
`ActorDeath::PrepareKill` ends the occupancy through the engine's own state
change ([assumption 15](#engine-assumptions)) and holds the kill for 2 engine
update passes (`kFurnitureEndPasses`). The change sends the graph no event, so
the actor keeps its pose and its ragdoll starts from there.

`ActorDeath::Kill` then releases any furniture request and the network
placement, marks the registration dead, so the damage and kill guards let calls
through and the firewall admits every graph event, clears `kEssential` and
`kProtected`, and calls `Actor::KillImpl(nullptr, 0, false, true)`: with no
attacker and no death event, no local quest, script, crime, or statistic
observes it.

The body offers no interaction ([Spawn](remote-actor.md#spawn)). The
registration is per reference, so a respawned actor starts protected again.

## Engine assumptions

Traced in the 1.7.104 binary unless noted.

1. A rider and mount are linked by an `ExtraInteraction` on the rider holding a
   `MountInteraction`. Skyrim's quick mount branch (ID 38704) only restarts an
   existing one, so `ActorMount::Seat` allocates 0x38 bytes with `RE::malloc`,
   constructs the interaction with ID 40345 (rider, mount), and starts it quick
   with ID 41530. It is reference counted at offset 8 and freed by the engine's
   deleting destructor. On SE: constructor 39266, start 40525.
2. Removing a seated pair together is safe: seated riding has no paired clip,
   and Skyrim itself drops a rider whose mount is gone.
3. A proxy controller's rigid body is what other characters bump; its world
   collision is a separate phantom. The contact pass (ID 79130) records one
   bumped body per controller, so the pass-through hook frees a mover from only
   one of two overlapping bodies per update.
4. `KillImpl` with `a_sendEvent = false` still performs the full death: life
   state, ragdoll, stopped AI. The player's life state passes `kDying` or
   `kDead` on a vanilla death before the load opens.
5. The controller's pitch moves toward its target only inside `Actor::Move`;
   `SetPosition` and `SetHeading` leave it alone.
6. ID 39865 is `bool(AIProcess*, Actor*)`. From IsSitting or IsSleeping it
   processes `ActionActivate` on the occupied furniture and, if accepted, sets
   WantToStand or WantToWake through ID 39912.
7. The exit clip handlers return an actor to Normal and clear its occupancy (ID
   39912 with no furniture).
8. With a weapon drawn, ID 39923 calls the actor's sheathe and returns true
   without an entry point, so ID 37330 reports success with marker -1. ID 39861
   then sets WantToSit and reserves the process's marker without checking one
   was chosen.
9. `AIProcess::ClearFurniture` (ID 39798, SE 38773) given the actor releases
   its marker on the occupied reference before clearing the occupancy; without
   it the reservation stays.
10. The quick entry (ID 37324) reserves the marker (ID 20159) without the owner
    check and ignores the result, so it seats an actor on a marker another
    actor holds.
11. An actor's graph advances only while `kShouldAnimGraphUpdate` is set. ID
    39912 starts a 5 s timer when it sets IsSleeping, after which ID 39942
    clears the flag, and sets it again when it leaves IsSleeping;
    `ActorState::DoSetSitSleepState` writes only the state. A graph that is not
    advanced still accepts events.
12. The SE 1.5.97 counterparts, matched by instruction sequence and callees:
    19767 (20162), 36340 (37330), 38909 (39955), 38882 (39923), 36334 (37324),
    36342 (37332), 38835 (39865), 36960 (37985), 38871 (39912), 38896 (39942).
13. `dragonbehavior.hkx` derives the wing state as in
    [Wing strokes](#wing-strokes), banks from `TurnDelta`, and bends from
    `PitchDelta`, both rates. `PitchDelta` does not follow the source's 2 s
    pitch rate, so it may be an angle to a target. Its flight notifications set
    the fly state through Skyrim's handlers, and a network-placed dragon needs
    nothing else to stay airborne.
14. `BSSpeedSamplerModifier::Update` (ID 63306) reads `goalSpeed` at 0x58 and
    writes `speedOut` at 0x5C. The same layout is assumed on SE.
15. Entering furniture (ID 40063) puts the actor's bone bodies on the
    `kBipedNoCC` layer. On the way to Normal, ID 39912 undoes it for a living
    actor through queued tasks and resets its ragdoll; writing Normal directly
    before a kill skips them, and the corpse gets no proper ragdoll.
16. The quick mount start fails when the idle tree yields no idle; under
    `DragonEvents` the quick branch picks `DragonMountInstant`, whose
    `HasKeyword` condition calls vfunc 0x48.
17. The Sit procedure's ID 37330 records the occupied furniture (ID 39955) and
    an entry point without changing the sit state, and ID 39861 sets WantToSit
    only with no weapon drawn. So an actor that starts a fight first keeps the
    record with a Normal state, for a whole fight.

## Acceptance criteria

Furniture:

1. Entering a resolvable reference makes the actor use the same reference with
   its native entry idle, starting close to the source's entry; leaving plays
   the native exit and returns to the latest locomotion.
2. Dropped snapshots and late joins converge to the newest reference or none; a
   player already in furniture appears in it without an entry idle.
3. Furniture use pauses translation and cannot overlap an attack, jump, or
   weapon transition. Unresolved, non-furniture, and cross-space references,
   missing markers, and stuck transitions are bounded, logged, and retried.
4. The local player can use furniture a remote actor holds without an "in use"
   message; the actor is hidden while its source stays or the player keeps the
   last free marker, and returns seated once vacated. Two actors never stack on
   one marker. A remote actor still uses furniture after being hit.
5. Peers whose load orders differ but that load the furniture's plugin see each
   other use it, including furniture a light plugin adds.

Mounts:

6. A mounting player appears seated on every peer, also for late joiners. The
   horse follows its path and walks, runs, and gallops with its speed, and
   leans on a slope with its rider.
7. A dismount removes the horse and leaves the actor standing where the player
   got off. Death, leaving the world, disconnecting, or timing out removes both
   without a crash.
8. The horse cannot be ridden, looted, or harmed locally, and no local actor
   treats it as hostile. The local player walks through a rider and its horse,
   unless the rider is in its [party](party.md#collision).
9. A rider draws and sheathes when the source does on horseback, whatever it
   was seated with.
10. A player riding a dragon appears seated on a dragon on every peer, also
    when joining mid-flight. The dragon takes off, flies, hovers, and lands
    when the source's does, banks into turns, and flaps, glides, or feathers
    with its speed.

Death:

11. Outside a party, a player killed by an enemy collapses into a ragdoll on
    every peer, and the body disappears when its game loads; a peer entering
    the cell during the death camera sees it collapse where the player died.
12. The body cannot be looted, shows no activation prompt, and opens no player
    menu. The local player gains no kill, bounty, or quest progress.
13. A player revived with `resurrect` stands up as a fresh actor; one in
    bleedout (essential) stays standing.

## Known limitations

- The gallop is inferred from speed, whose dips the 0.5 s stop hold is meant to
  bridge. Publishing the source mount's sprint state would remove the guess.
- A native furniture exit plays its full clip while the source may already be
  walking away; the actor then catches up along the network path.
- Crafting, sleep and wait UI, ownership and crime, containers, scripted
  furniture, and paired idles are not synchronized, and doors and levers only
  in a party ([Shared mechanisms](shared-mechanisms.md)). A peer without the
  furniture's plugin shows the actor standing.
- The source's mount appearance (a random vanilla horse stands in, and one
  vanilla dragon for every dragon), mount and dismount animations, combat on
  horseback, horse jumps, and a mount left standing after a dismount are not
  shown. A modded mount that is neither a horse nor a dragon shows a horse.
- A ridden dragon's breath, its rider's spells and shouts, flight kills, and
  perching (shown as a landing) are not shown.
- The killer, death animations, and where the body comes to rest are not shown.
