# Locomotion

## Scope

Locomotion presents where a player is and how it moves: the transform, the
movement state, jumps, and swimming. It samples them on the source, and on the
receiver drives the actor's behavior graph and its direct translation.

It shares the graph with [Combat presentation](combat-presentation.md), which
owns weapon stance, attacks, and hand presentation, and hands the actor to
[Native interactions](native-interactions.md) while furniture, a mount, or
death owns it. Placement isolation is in
[Remote actor](remote-actor.md#world-isolation); checkpoint fields in
[Network](network.md#checkpoint-and-context).

The source's graph state is authoritative: the receiver never infers an
animation from speed or distance, and does not validate a transition against
its previous local state. Vanilla humanoid and beast graphs
([Beast graphs](#beast-graphs)) are the baseline; custom graphs may slide or
miss transitions.

## Components

| Module | Responsibility |
| --- | --- |
| `sync/movement/MovementSync` | Source transform sample; receiver transform target and coordinate-space checks |
| `sync/animation/AnimationSync` | Source movement state, jump, stance, graph epoch; receiver staging and the presentable state |
| `actor/ActorMovement` | Direct translation and heading, and the ground offset |
| `actor/GroundProbe` | The Havok rays that find walkable ground below a point, and whether a way is clear for a [teleport](party.md#teleport) |
| `actor/ActorAnimation` | The actor's graph state and per-pass update: observation, landing, swim, locomotion edges and variables, retries, direction cross-blend, stance reconciliation, translation mode |
| `actor/WeaponTransition` | Draw and sheathe completion, the locomotion replay after them, the native draw or sheathe request, on foot and riding |
| `actor/GraphStance` | Sneak, standing/moving, and sprint selector states, the idle reading ([Idle presentation](idle-presentation.md#graph-reading)), and the sneak and `iState` variable reads |
| `actor/GraphProbe` | Debug builds: dump of active states, clips, and variables |
| `actor/BehaviorGraphLayout` | Havok layout reads: state names, current state, active behavior |
| `actor/JumpSound` | Distance attenuation of the actor's jump footstep sounds |

`ActorAnimation::State`, held by the `RemoteActor`, composes the tracking of
one graph instance, reset together ([Graph state](#graph-state)); graph
recovery ([Remote actor](remote-actor.md#graph-recovery)) and the translation
hold outlive it. `ApplyAnimationUpdate` runs each pass, in order: graph
observation, landing, idle ownership, weapon transition, swim, the locomotion
dispatch (plan, stop edges, variables, start edges), direction cross-blend,
native draw or sheathe request, stance reconciliation, and the debug
[graph probe](#graph-probe). A step can end the pass early to give the graph an
update.

## Source capture

At each checkpoint, from the carrier (the player, or its mount while riding):

- **Position** and **heading**: heading is the body angle, so backpedalling or
  strafing keeps facing the same way. Heading zero faces +Y.
- **Speed** of a moving checkpoint on foot is the player graph's `Speed`
  (`MovementSync::GetCheckpointSpeed`), so the receiver's legs play at the
  source's pace: on stairs it keeps the full walk pace, where a measured speed
  played too slowly. An idle checkpoint, a graph without `Speed`, and a mount
  carry the speed measured from the previous sample: horizontal, or 3D while
  swimming or flying
  ([Native interactions](native-interactions.md#dragon-flight)). Idle uses the
  measured value so a `Speed` still easing to zero does not defeat the server's
  idle suppression. A move of more than 4096 units is a relocation, not a speed
  sample.
- **Direction** is travel relative to heading in graph `Direction` units
  `[0, 1]` (0 forward, 0.25 right, 0.5 backward, 0.75 left), from the source
  graph's `Direction`, or from horizontal travel when a graph lacks it.
- **Movement state**: `idle`, `walking`, `running`, `sprinting`, and the three
  sneaking states, from `ActorState`. A change from moving to idle is published
  only once the movement bits have been clear for 0.06 s of clamped frame time
  (`ObserveLocalMovement`), because direction-key changes and chained attacks
  clear them for a few milliseconds, which peers would play as a stop and
  restart. Every other change is published at once.
- **Arrival hold**: after a load the player keeps the movement bits it had
  going through a door or fast travel until they clear by themselves. A sample
  without a comparable previous one (`LocalSample::relocated`) that reads a
  moving state therefore publishes the standing state until a sample reads
  standing or the carrier moved more than 8 horizontal units from where it
  arrived (`kArrivalMoveDistance`).
- **Jumping**: `bInJumpState` gives the takeoff edge (physical jump or midair
  state when the graph lacks it). Once airborne, ground contact is the landing,
  since the flag stays set through landing cleanup; a stale true is then
  ignored until it resets. Leaving the ground again after a published landing
  is a new jump, since Skyrim accepts a takeoff from its landing branch. A
  takeoff cancelled before leaving the ground is released. No jump is
  published while swimming, where jumping only swims upward.
- **Swimming** from the carrier's `ActorState`.
- **Grounded**: the carrier's controller state (`context.currentState`) is
  `kOnGround` and it is not ragdolled (a ragdoll carries the reference off the
  ground while the controller still reports `kOnGround`), for the
  [ground offset](#ground-offset).
- **Graph epoch**: observed every pass, advanced when the graph manager is
  replaced or unavailable
  ([Combat presentation](combat-presentation.md#action-stream)).

## Receiver

### Coalescing

Locomotion and jump phase are current state. Movement state and jump phase
apply from the played checkpoint ([Sync pipeline](sync-pipeline.md#checkpoint-playout)),
the last one when several play in a pass; replaying skipped states would make
the graph traverse obsolete states. Position, heading, pitch, and the graph's
speed and direction follow the interpolated pose, so they never run ahead of
the movement state and do not step at 20 Hz. Takeoff and landing events are
derived only when the applied checkpoint changes jump phase.

### Graph state

- `Speed`, `SpeedSampled`, `Direction`, `TurnDelta`, `IsSprinting`,
  `iSyncSprintState`, and `iSyncIdleLocomotion` are written every pass, before
  translation. Speed and direction are the pose's `sampledSpeed` and
  `direction`, which the speed and direction channels also report
  ([Remote actor](remote-actor.md#graph-channels)). An invalid or zero sample
  while moving keeps the last `Speed` for 0.25 s (`kZeroSpeedHoldSeconds`),
  since a held stop's last moving checkpoint can carry speed 0, then falls back
  to the actor's walk or run speed. `SpeedDamped`, by which swings blend from
  standing to walking and running clips, is left to the graph: written each
  pass it would switch the clips in the middle of a swing
  ([assumption 7](shared-actors.md#engine-assumptions)).
- Compound changes are staged one graph update apart:
  `idle -> running -> sprinting` and back; sneak movement after sneak idle;
  takeoff after grounded locomotion.
- Stop events are sent before clearing their variables and start events after
  setting them; `moveStop` and `SprintStop` are rejected after `Speed` is
  zeroed or `IsSprinting` cleared.
- A state is latched once its variables and events are accepted. A rejected
  edge gets at least four attempts over at least 0.75 s, since Skyrim also
  returns false while an edge is active or transitioning; then convergence
  continues. An edge into the state the graph already holds is skipped, and a
  wrong stance left latched is repaired by
  [stance reconciliation](#stance-reconciliation).
- While an attack owns the graph no edge is sent, since the states it plays in
  take none ([assumption 6](shared-actors.md#engine-assumptions)), and a new
  state is latched at once with its variables, so the legs of a swing follow
  the source and the attack's exit enters standing or moving by
  `iSyncIdleLocomotion`. A peer only stands, walks, or runs then
  (`GetAttackTarget`); its jump, sneak, sprint, and weapon changes wait for the
  attack to end.
- The reassert that follows an attack also asserts a stop the attack withheld
  (`Dispatch::moveStopWithheld`), since a graph without `iSyncIdleLocomotion`
  may leave it walking: for a peer as any other `moveStop`, and once without a
  retry for a [stand-in](shared-actors.md#replay), whose graph may already
  stand.
- A graph that appears, is replaced, or becomes unavailable drops all dispatch
  tracking through `InvalidateAnimationDispatch`, as recovery, furniture exit,
  and mounting do, and the next update asserts the current state in full.
- `graph dispatch` lines report the result and each axis's edge (`move`,
  `sneak`, `sprint`, `jump`).

### Translation

- `ActorAnimation::GetTranslationMode` decides each pass, after the graph
  update and a deferred furniture entry, whether and how the actor translates,
  since translating while the graph request is unavailable or rejected is
  sliding. A [shared actor's stand-in](shared-actors.md#replay) never holds.
  For a peer:
  - it holds while the graph revision matching the checkpoint is unsettled, at
    most 0.15 s, then follows the pose with the graph state reached so far;
  - it follows the target state when that matches the presentable state
    (`AnimationSync::GetPresentableState`) or jumps, and the presentable state
    while a network attack plays;
  - it holds while the target is a staged step toward the presentable state, or
    while furniture owns the actor, except that a landing waiting for
    `JumpLandEnd` follows the target.
  The mode is airborne for a jumping state, attack while a network attack
  plays, otherwise moving or standing. While a
  [skeleton pose](remote-actor.md#receiver) has weight
  (`ActorMovement::State::poseWeight`, set by `SkeletonSync` the previous
  pass), the mode is posed, even where it would hold.
- A played checkpoint opens its revision in `ApplyAnimationUpdate`, just before
  the variable write that settles it (`RequestCheckpointUpdate`), not when it
  plays; otherwise every pass with a played checkpoint would read as unsettled.
- Position approaches the pose (`ActorMovement::SetTargetTransform`) plus the
  [ground offset](#ground-offset) (`ActorMovement::GetPlacementTarget`) at the
  pose's path speed plus the remaining distance over about 0.5 s, so an actor on
  the path follows it exactly and one held behind catches up without a snap.
  `deltaTime` is clamped and a step never overshoots. While moving there is no
  arrival tolerance, since a slow walk at a high frame rate advances less than a
  unit per pass.
- Idle players drift slowly, so once the idle state settles an idle actor
  follows the pose like a moving one, draining a backlog over about 0.2 s. It
  snaps only a backlog needing more than 150 units per second, and is left
  alone within the 1-unit stopping distance only while the pose is at rest.
- Airborne, a bounded catch-up from the positional error over 0.2 s is added.
- While a network attack owns the graph, an idle checkpoint never snaps; the
  actor moves at the greater of the path speed and the remaining distance over
  0.2 s, since a power attack's lunge is clip motion the source publishes as
  slow `running` and then `idle`.
- Posed, the actor stands at the pose's position plus the ground offset every
  pass without a drain, and at full weight takes the pose's heading exactly,
  since the pose was sampled with that transform. Below full weight the heading
  eases, since a heading snap starts `NPC_Turn` transitions that only a full
  pose hides.
- Heading follows the pose at its `headingRate` plus the remaining turn over
  0.15 s, at most one turn per second, so a pose step is eased rather than
  snapped.

### Ground offset

Peers with different landscape mods have different ground heights, so an
actor at its source's exact height floats or sinks. The receiver keeps a
per-actor height offset (`ActorMovement::GroundOffset`) added to every network
placement and distance: translation, landing approach and alignment, furniture
entry alignment and exit check. A mount takes the same offset through its own
translation and carries its rider. `ActorMovement::GetSourcePosition` takes it
out again for what aims at the source's world, such as its
[arrows](combat-presentation.md#shots).

- **Probe.** While the played checkpoint says `grounded` and not `swimming`,
  `GroundProbe::FindSupport` casts a ray down at the checkpoint's position
  (not the pose's, which ahead of a takeoff is already rising) from 96 units
  above to 128 below, in the actor's cell's physics world, taking the first hit
  on a layer a character stands on. The target is the hit's height minus the
  checkpoint's; without a hit it is 0, since the source stands on something
  this world lacks, such as a modded bridge.
- **Edges.** A capsule rests on an edge its center has passed, so on a raised
  deck the center ray can fall to the floor below. When it misses or hits more
  than `kSupportTolerance` (8) below the checkpoint, 8 more rays at
  `kSupportRadius` (24) around it are cast and the hit nearest the checkpoint's
  height is taken. Where the local ground really is lower, the ring finds it
  lower too.
- **When.** A probe is due on the first pass, after 0.1 s once the source moved
  8 horizontal units since the last, and every 1 s regardless. After the first,
  it also waits until the source has been grounded for 0.25 s
  (`kGroundSettleSeconds`), since a controller reports `kOnGround` as soon as
  its capsule catches a ledge. A pass casts at most 24 rays
  (`kMaximumGroundRaysPerPass`); an actor over the budget stays due for a later
  pass.
- **Hold.** While the source is off the ground and until it settles, the target
  holds, so jumps keep their arc. A played checkpoint with a
  [skeleton pose](remote-actor.md#receiver) holds it too, since a climb keeps
  its controller grounded while rising. Climbs start at a wall and end at a
  lip, where edge rings misread the ground, so edge readings from the 0.5 s
  before a pose (`kPosedEdgeLeadSeconds`) are taken back, and the first probe
  after it waits 0.5 s (`kPosedGroundSettleSeconds`). While swimming the target
  is 0, since water levels match between load orders far more often than
  ground.
- **Smoothing.** The offset eases toward its target with a 0.15 s time
  constant; the first probe sets it at once. A checkpoint more than 256 units
  from the previous one clears the offset and its probe state.
- `Remote actor ground offset target changed` logs large changes with the hit
  layer.

### Direction

Vanilla locomotion selects forward, backward, and strafe clips only through
`Direction` (`BSCyclicBlendTransitionGenerator.fBlendParameter` over
`*_Direction_Blend`); there is no backward event. Skyrim copies an actor's own
movement direction into `Direction` through `ActorDirectionChannel` after
main-loop writes, always forward for a remote actor, so the channel reports the
network direction instead. As Skyrim does for the player, a change of at least
1/8 turn is cross-blended with `CyclicFreeze`, then `CyclicCrossBlend` one graph
update later, at most once per 0.25 s so the 0.2 s blend is not restarted
while the source's `Direction` ramps. Smaller changes interpolate with the
pose; larger ones step at the played checkpoint under the cross-blend.

- `Direction` keeps the network value while standing, since the source's graph
  keeps its last `Direction` when it stops and the directional blend generator
  stays active while standing. A start in another direction is therefore
  cross-blended like a change while moving.
- The first move after a spawn, a jump, or a graph invalidation only records
  its direction.

### Turning

Remote actors never turn in place; heading comes from the network. Their AI
still asks to face a package or combat target, sending turn events and
recording the request in `iSyncTurnState`. The firewall blocks the events, but
every vanilla idle turn machine binds its start state to `iSyncTurnState` (0
right, 1 standing, 2 left), and would enter a turn clip it leaves only on the
blocked `turnStop`. So `iSyncTurnState` is held at 1 before each graph update,
with a network `turnStop` whenever the AI changed it, and
`ActorTurnDeltaChannel` reports 0.

### Standing re-entry

Every vanilla standing/moving machine (the base locomotion of each stance,
swimming, and the block, bow, cast, equip, and unequip lower bodies) binds its
start state to `iSyncIdleLocomotion` (0 standing, 1 moving). No vanilla node
writes it, so on a remote actor every such machine entered while moving would
start standing. The receiver writes it every pass: 1 while the dispatched state
moves, 0 otherwise. So no one-shot `moveStart` follows a sneak edge, a block,
bow draw, or cast started while moving, or a weapon transition.

- The locomotion, sneak, jump, and landing machines start in the sprint or
  non-sprint state stored in `iSyncSprintState`, which a sprinting takeoff
  leaves at sprint, so the receiver writes it from the replicated state.
- When a landing completes, an attack, bow shot, cast, or block ends, or
  swimming stops, the next dispatch asserts the target's locomotion edges once
  no attack or [idle](idle-presentation.md#ownership) plays and the actor no
  longer swims. A pending reassert counts as owning the graph for hand
  presentation starts, attack dispatch, and stance reconciliation.
- Other standing re-entries, such as a force equip's standing branch, are
  repaired by [stance reconciliation](#stance-reconciliation).

### Stance reconciliation

A sneak or move edge that ran out of retries is latched whether or not the
graph took it, and a branch entered standing leaves the graph standing under a
moving latch, so the graph could keep a wrong stance until the source changes
state again.

- `GraphStance::ReadStanceSelectors` reads three axes in one walk of the active
  nodes: default or sneak, standing or moving, and locomotion or sprint. In the
  vanilla third-person behaviors every transition of these events belongs to a
  two-state selector machine whose current state switches when the event is
  taken. Machines that blend, linger, or choose only on entry are left out.
  Each axis reads on or off when every active selector agrees, mixed when they
  disagree, none when none is active.
- `GraphStance::ReadSneak` falls back to variables when no sneak selector is
  active: sneaking when `IsSneaking` is true or `iState` is 2, not sneaking
  only when both are readable, neither holds, and nothing else owns the graph.
  Standing, moving, and sprinting have no variable fallback, so without a
  selector their edges are always sent.
- The dispatch reads the selectors once before sending any event of the pass
  and skips an edge into the state the graph holds, since Skyrim rejects it for
  the whole retry window. A `sneakStop` is skipped by selectors only, never by
  variables.
- `ReconcileGraphStance` samples every 0.1 s while the dispatch is latched on
  the target and nothing else owns the graph. A sneak disagreement held 0.5 s
  re-latches the opposite sneak variant, and standing selectors under a moving
  target for 0.2 s re-latch the standing variant; the next dispatch then sends
  the missing edge, at most three times per axis and target state. Moving
  selectors under an idle target are left alone, since `moveStop` is rejected
  once `Speed` is zeroed.
- Dispatch logs carry the pre-event `graphMoving` and `graphSneak`; corrections
  log `graph sneak disagrees with the latched state` or
  `graph stands while the latched state moves`.

### Beast graphs

A [beast form](appearance-and-equipment.md#shapeshifts) plays
`WerewolfBehavior.hkx` (also the werebear's) or `VampireLord.hkx`, whose
locomotion inputs match the human ones, so the same dispatch drives them.

- Neither graph has `SneakStart`: `SetAnimationState` maps a beast's sneaking
  target to its walking, running, or idle variant.
- `GraphStance` also lists the beast selectors, and a fourth axis reads the
  vampire lord's levitation from its `H2HBehavior`, so a toggle counts as soon
  as it is taken ([Combat presentation](combat-presentation.md#levitation)).
- A beast's draw and sheathe have no clip exit annotation, so the transition
  completes when Skyrim's weapon state reaches drawn or sheathed, or at the 2.5
  s bound; `IdleForceDefaultState`, which the beast graphs lack, is never sent.
  A [shared actor's stand-in](remote-actor.md#shared-actor-stand-ins) of a race
  that is not playable (`RemoteActor::creature`) is treated the same way.

### Graph probe

A debug-build diagnostic (without `NDEBUG`) for telling standing from moving in
every stance, which no variable does but the active state names below the
stance root do. `Animation graph probe` lines carry the latched state and
`GraphProbe::Describe`: every active state machine with its current state,
every active clip's animation, and the root graph's variables changed since the
previous probe. It logs once a changed state, a reassert, or a weapon
transition's replay has stayed settled for 0.5 s, and at once when translation
resumes unsettled. It builds several kilobytes per probe, which does not scale.

It reads `hkbBehaviorGraph::activeNodes` and `variableValueSet` under the
manager's `updateLock`, with two Havok 2010 layouts CommonLib leaves unnamed:
the value set's word array right after `hkReferencedObject`, and a state info's
name at 0x60 and ID at 0x68. The stance read walks the same nodes.

### Jumps

- Takeoff restores `bInJumpState` and the jump sample's variables, then sends
  `JumpStandingStart` or `JumpDirectionalStart`.
- Landing waits for the airborne actor to reach the landing checkpoint's
  position (`ActorMovement::State::checkpointPosition` plus the
  [ground offset](#ground-offset)), at most 0.25 s (then it lands on the pose),
  aligns it there, restores `bInJumpState=false` and the locomotion variables,
  and only then sends `JumpLand`.
- The applied jump value is reasserted immediately before and after the actor
  update, so the locally grounded controller cannot overwrite it.
- A graph output-event sink watches for the `JumpLandEnd` annotation. The
  landing completes when it is seen, or after a 2 s fallback that sends
  `JumpLandEnd` itself; every active grounded axis is then reasserted, so the
  actor cannot leave the branch in a sliding idle pose. Translation continues
  meanwhile; locomotion edges are held, since the jump branch rejects them.
- No jump starts while the actor swims: interpolation can put it at swim depth
  while its source still wades.

### Jump sounds

The vanilla jump states emit `JumpUp` and `JumpDown`, which Skyrim plays as
footstep sounds of the actor's set by ground material. Every takeoff and the
stone-like landing sounds use `SOMMono01400Player1st`, a fixed-speaker output
model that does not attenuate, so every remote jump would be heard at full
volume anywhere.

`JumpSound` fixes this for remote actors only:

- The footstep sink (ID 36209) marks a registered actor's `JumpUp` or
  `JumpDown` for the dispatching thread.
- Its call to `PlayImpactDataSounds` (ID 36212) scales the volume of a sound
  whose output model lacks `kAttenuatesWithDistance` by the distance from the
  listener, with the curve of vanilla NPC landings on soft ground: full to 150
  units, silent beyond 1800.
- The pool's call to `BSSoundHandle::Play` (ID 36208) sets that volume
  just before play.

The play hook is installed first and the others only if it succeeded, so a jump
is never routed without its volume.

### Swimming

Skyrim manages the swim transitions locally; the firewall admits `SwimStart`
and `swimStop` ([Remote actor](remote-actor.md#swimming) keeps controller
support consistent with the source).

- `Swim_Behavior` enters `SwimIdle` or `SwimLocomotion` from
  `iSyncIdleLocomotion` and leaves `SwimIdle` only on `moveStart`. When
  `SwimStart` is accepted while dispatched and target locomotion both move, the
  pass waits two main-loop passes for the swim branch, then sends `moveStart`
  unless the selectors already read moving, until accepted, the actor stops or
  leaves the water, or 0.5 s pass.
- After `swimStop` is accepted and the actor leaves the swimming state, the
  locomotion events are reasserted.
- `SwimStart`, `JumpLand`, and `JumpLandEnd` are wildcard transitions of the
  root machine, and `JumpLandEnd` leads to land locomotion from `Swim_State`
  too. A jump into water arrives as a landing at the surface followed by
  `SwimStart`, so the landing clip never emits `JumpLandEnd`. While the actor
  swims, a pending landing ends without its fallback or reassert, and a landing
  arriving after `SwimStart` sends no `JumpLand`; otherwise the actor would walk
  on the riverbed.

## Engine assumptions

Read from the 1.7.104 executable, `Skyrim.esm`, and the vanilla behavior files:

1. The footstep sink plays a non-player actor's impact sound through
   `ImpactSoundData::pool` and its first sound only. `BSSoundHandle::SetVolume`
   before `Play` scales a non-attenuating sound.
2. A `BSIsActiveModifier` output returns to its inverted value when its branch
   deactivates, so a true `IsSneaking` means a sneak branch is active.
3. A stance selector's `currentStateID` changes as soon as the graph takes the
   transition, before the blend completes, and a sneak selector entered later
   starts in the variant matching the actor's stance. Every `hkbStateMachine`
   in `activeNodes` has exactly that vtable.
4. A state machine reads its bound `startStateId` on entry, and nothing in the
   engine writes `iSyncIdleLocomotion` for an unpaired actor.
5. `bhkWorld::PickObject` (vfunc 0x33, ID 77860) takes the world's read lock
   itself, and a non-zero `bhkPickData::ray` replaces `to` with `from + ray`.
6. The ray's layer `L_CHARCONTROLLER` (30) meets what a character stands on:
   per the COLL records it collides with every layer `GroundProbe` accepts and
   is the only layer colliding with `L_STAIRHELPER` (31).
7. A horse's rigid-body controller reports `kOnGround` on the ground as the
   player's proxy controller does, briefly leaving it on steps and slopes.
8. The graph probe's value-set and state-info offsets come from the Havok 2010
   class layouts, unchecked against the executable.

## Acceptance criteria

1. A remote actor follows its source's path, walking, running, sprinting, and
   sneaking with the source's clips and speed, without sliding in an idle pose.
2. Backpedalling and strafing play directional clips while facing the source's
   heading; the actor never turns in place.
3. Standing, directional, and repeated jumps take off and land where the source
   did and return to the right gait, also after a sprinting jump.
4. Swimming, leaving the water, and jumping into water play swim and land
   locomotion without walking on the riverbed.
5. Dropped intermediate checkpoints converge to the newest state.
6. With a 20 Hz server tick, a moving actor keeps an even pace along its
   source's path without periodic stops or surges, at 30 and 144 fps.
7. A remote jump is heard near the actor, fades with distance, and is silent
   beyond about 1800 units on any ground; the local player's jump sounds are
   unchanged.
8. A remote actor that draws while sneaking and then stands up is not left
   crouching, and one that sneaks during a draw does not stay standing.
9. A remote werewolf, werebear, or vampire lord walks, runs, sprints, jumps, and
   swims with its own clips without sliding and draws and sheathes its claws; a
   vampire lord also while hovering.
10. A player who runs through a door or fast travels appears standing in the
    new space until it moves there.
11. Where the peers' ground differs by up to about 96 units up or 128 down, a
    remote actor or mount walks, stands, and lands on the local ground, and its
    jumps keep their arc.

## Known limitations

- Head look independent of the body is not replicated; aim pitch is
  ([Combat presentation](combat-presentation.md#aim)).
- Jitter beyond the playout delay leaves nothing to interpolate toward: the
  actor stops at the played checkpoint and catches up once the next one plays.
- A graph mismatch between peers is not detected, only logged as missing
  variables and rejected or timed-out events.
- Stance selectors are recognized by vanilla machine and state names. A graph
  that renames them falls back to the sneak variables, with their lag after
  `SneakStop`, and without `IsSneaking` or `iState` 2 a timed-out sneak edge
  stays latched; it gets no move skips or standing correction.
- A graph left moving under an idle target is not corrected.
- The hold for a staged step has no bound: an intermediate step the graph keeps
  rejecting holds translation for the locomotion retry window, up to 0.75 s.
- An attenuated jump sound keeps its fixed-speaker output: it fades but has no
  direction.
- The [ground offset](#ground-offset) leaves a source standing on something
  missing locally at its own height rather than on the ground below (a riverbed
  under a bridge, the inside of a building), and does not correct differences
  beyond the probe window. Clutter counts as ground where it lies locally.
