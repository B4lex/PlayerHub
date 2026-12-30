# Combat Presentation

## Status

Not confirmed in game: dual casts ([Spells](#spells)), powers
([Shouts and powers](#shouts-and-powers)), and a peer that starts or stops
walking during its swing ([Dispatch](#dispatch)).

## Scope

A remote actor shows its source's weapon stance, melee and bow attacks, bashes,
power attacks, blocking, bow draws, crossbow shots and reloads, spell and staff
casts, shouts, and powers, standing or moving. Animations and hand effects
play, and a spell, staff enchantment, shout, or power the receiver also has
casts natively, so its projectiles show in flight and its self effects apply to
the remote actor. The lasting effects that show on the source's actor, such as
invisibility, follow the source's active effects rather than the casts a peer
sees ([Active effects](#active-effects)). None of it hits, pushes, summons, or
spends anything in the receiver's world
([Spell world isolation](#spell-world-isolation)), but for a party member's
spells and shouts ([Reach](#reach)).

The wire fields are in [Network](network.md#checkpoint-and-context) and
[Network](network.md#actions); the synchronized weapons, spell hands, ammo, and
shout are in [Appearance and equipment](appearance-and-equipment.md#equipment);
isolation of hits is in [Remote actor](remote-actor.md#combat-isolation), and
party damage in [Damage](damage.md).

Graph event names, transitions, and conditions come from the vanilla
`Skyrim - Animations.bsa` behavior files and the `Skyrim.esm` and
`Dawnguard.esm` idle, race, and attack data records.

## Components

| Module | Responsibility |
| --- | --- |
| `sync/combat/CombatSync` | Source attack, hand presentation, and shot capture; receiver action queue, dispatch gating, and hand presentation stage |
| `sync/animation/AnimationSync` | Weapon stance as part of the presentable state; graph epoch |
| `actor/AttackDispatch` | Attack gating (`CanStart`, `CanChain`, `CanPowerUp`), `Dispatch`, and attack ownership (`Own`, `Advance`), also of the attacks [replayed on a stand-in](shared-actors.md#replay) |
| `actor/HandPresentation` | `ApplyBlock`, `ApplyBowDraw`, `ApplySpellCast`, and their ownership of the graph |
| `actor/ShotCapture`, `actor/ArrowPresentation` | The [shots](#shots) fired here, and the harmless arrow a stand-in launches for each of its source's |
| `actor/AimPresentation` | The aim target hook that points a remote actor's bow draw and aimed casts along the source's look pitch |
| `actor/AimCapture`, `actor/ProjectileAim` | Where the local player's aimed spell or shout would strike, and a stand-in's projectiles aimed there ([Strike point](#strike-point)) |
| `actor/WeaponTransition` | The native draw and sheathe request and its completion ([Locomotion](locomotion.md#components)) |
| `actor/ActorAnimation` | `GetCombatReadyState`, the graph and stance test every attack and hand presentation start shares |
| `sync/equipment/SpellStandIn` | Spell hand and staff look capture, resolution, and the stand-in spells |
| `actor/StaffSpell` | What a staff in a hand casts, and selecting it |
| `actor/SpellIsolation` | Spell fire and cast hooks, and the hooks that keep a remote actor's magic from acting on the local world |
| `actor/SelfEffects` | Which of a remote actor's own effects may stay on it, and which are presented from the source's active effects (`IsPresented`) |
| `sync/effects/EffectSync`, `actor/EffectPresentation` | Capture, hold, and reconciliation of the presented active effects; the runtime spells that carry them |
| `actor/GameplayPolicy` | The `[Gameplay]` values for hooks on any thread, the source classification, `MayAffectWorld`, and `MayReach` ([Reach](#reach)) |
| `sync/voice/VoiceSync`, `actor/VoicePresentation` | Shout and power capture and the receiver's shout stage; the actor's native shout and power casts |
| `actor/AnimationEvents.h` | Event names and their classification |
| `sync/shapeshift/ShapeshiftSync`, `actor/BeastActions`, `actor/ActorShapeshift` | Beast action capture, queue, and gating; the vocabulary; dispatch, levitation, and vampire lord casts |
| `runtime/PlayerGraphEventHook` | The local player's graph input events |

## State or action

- **Checkpoint state** for what lasts: `weaponDrawn`, `bowDrawn`,
  `castingLeft`, `castingRight`, `blocking`, and `shouting`. A late joiner sees
  it, and a lost end cannot leave an actor drawing or blocking forever.
- **Ordered actions** for what is short and can repeat faster than the 0.05 s
  interval: swings, bashes, power attacks, and powers. A latest-wins field
  would lose them.

Hand presentation fields live in `Multiplayer::HandPresentation`, not in
`AnimationState`, because a change to `AnimationState` restages locomotion.

## Weapon stance

The source publishes `weaponDrawn` as the direction of its weapon clip: true
from `Drawing` through `WantToSheathe`, false from `Sheathing` through
`WantToDraw`. `ActorState::IsWeaponDrawn` changes only when a clip ends, which
would start every peer's draw or sheathe a whole clip late. On the receiver,
the actor compares it with Skyrim's weapon state and invokes the native draw or
sheathe, retried until the actor reaches `Drawing` or `Sheathing`. The firewall
admits the native equip events
([Remote actor](remote-actor.md#animation-firewall)).

- The clip owns the graph until its `WeapEquip_Out`, `Unequip_Out`,
  `Magic_Equip_Out`, or `Magic_Unequip_Out` annotation, plus one graph update.
  The equip graph picks its standing or moving branch from
  `iSyncIdleLocomotion`, which the receiver holds at the dispatched movement
  ([Locomotion](locomotion.md#standing-re-entry)).
- After an unequip, `IdleForceDefaultState` is forced before locomotion and
  jump are replayed. It is never forced after an equip, which would split the
  graph's sheathed state from the actor's drawn state.
- A fallback sends the exit event 2.5 s after the clip starts, for a custom
  graph that omits the annotation. The wait restarts when the request flips
  while the opposite clip still plays and while a jump or landing owns the
  graph: timing out mid-sheathe would leave the weapon in hand.
- A draw waits, at most 1 s, until equipment has reconciled the hands, so the
  actor does not draw fists and then pop the weapon in.

## Action stream

Every action carries `actionSequence`, `graphEpoch`, `checkpointSequence`, a
`family`/`action` from a fixed vocabulary, `power` and `direction`, and the
`weaponDrawn` prerequisite. The graph epoch advances whenever the source graph
is rebuilt, so actions from an old graph are never dispatched into a new one.
The checkpoint sequence names a checkpoint published before the action, which
makes the prerequisites reconstructable while transforms stay latest-wins.
Beast actions and [idle events](idle-presentation.md#state-and-actions) share
the stream and its sequence.

### Capture

`CombatSync::CaptureLocalAttack` watches the player's melee `ATTACK_STATE_ENUM`
every pass, downstream of input mapping:

- An attack starts when the attack window opens, on any change into `kDraw`, on
  entering `kBash`, and on a change into `kSwing` from `kNextAttack`,
  `kFollowThrough`, `kBash`, or `kHit`. The last covers attack replacers whose
  clips have no `attackWinStart`, and a chained swing a pass sees only as
  `kSwing`.
- An accepted attack event and the swing it starts are one attack: after one
  starts at `kDraw`, no other starts until the state has been `kSwing`, since a
  vanilla graph accepts the next attack right after the hit and swings only
  after `attackWinStart`.
- `kSwing` does not count while the attack data is bash data (dual-wield bash
  clips fire `weaponSwing` at their first frame), nor `kHit` to `kSwing` during
  a power attack, some of which swing twice. With a bow or crossbow only bashes
  count, since a shot passes through the same states.
- A captured attack flushes equipment first, then the next checkpoint is
  published and the action after it, anchored to that checkpoint and its epoch.
  A graph epoch change, a disconnect, or leaving the world discards the queue
  (32).

The action is chosen from the high process's current `BGSAttackData`: `bash`
for `kBash` or bash data; `dual` for an event containing `DualWield` and for
`attackPowerStartH2HCombo`; `left` for one ending in `LeftHand` or `H2HLeft` or
with the left-attack flag; otherwise `normal`. `attackPowerStartLeft` is a
right-hand power attack toward the left. `power` is the data's power flag, and
the direction comes from the event name, `standing` for anything unknown.

### Power attacks on the source

The attack button starts the plain swing, and if it is still held after the
initial power attack delay, the engine sends the power event into the playing
swing and replaces the attack data, without a new edge. So data that turns into
a power attack within the same attack window is captured once more. A held
attack is therefore a plain action followed by a power action of the same hand,
which keeps plain attacks as responsive as a click.

### Receiver queue

Actions are accepted only in order, with a matching epoch and a known
checkpoint, into a bounded FIFO (32). The front action waits until:

- its checkpoint has played
  ([Sync pipeline](sync-pipeline.md#checkpoint-playout));
- the graph and the applied locomotion state have settled, and no jump,
  landing, draw, equip, recovery, or furniture owns the graph;
- the weapon is fully drawn and the hands have reconciled the latest equipment;
- no bow draw or cast plays, and a held or lowering block allows only `bash`;
- the preceding attack has completed or its swing has hit.

A queued action times out after 3 s, a dispatch is retried at most four times,
and a furniture checkpoint discards the queue. Late join, graph replacement,
respawn, and hit recovery restore the current checkpoint; historical attacks
are never replayed.

### Catching up

A peer's replaced attack animations can play faster than the vanilla NPC clips
a remote actor plays, so queued swings would wait up to the timeout. While an
attack plays and the front action is due, the actor's weapon speed is scaled by
`1 + 0.5 × min(due / 0.5 s, 1)` through `ActorRegistry::SetAttackSpeedScale`
([Graph channels](remote-actor.md#graph-channels)), which the vanilla clips'
`playbackSpeed` follows. A plain swing still due after 1 s behind a playing
attack is dropped, so the actions behind it keep pace; power attacks and bashes
only time out.

### Dispatch

The chosen event goes through the firewall bypass with `kAttackingDisabled`
cleared only for that synchronous call. The receiver does not stop the actor or
pause translation, so the swing goes on standing, walking, or running with its
source ([Graph state](locomotion.md#graph-state)). While an attack owns the
graph, jumps and equip changes wait. Ownership ends when the actor's melee
attack state returns to `None`, or on the bounded start (1.25 s) and playback
(4 s) fallbacks; grounded locomotion is then reasserted.

| Action | Plain event | Power event by the actor's hands |
| --- | --- | --- |
| `normal` | `attackStart` | right hand holds something: `attackPowerStart{InPlace,Forward,Backward,Left,Right}` by direction; empty: `attackPowerStartForwardH2HRightHand` |
| `left` | `attackStartLeftHand`, or `AttackStartH2HLeft` with an empty left hand | left hand holds something: `attackPowerStart{InPlace,Forward,Back,Left,Right}LeftHand`; empty: `attackPowerStartForwardH2HLeftHand` |
| `dual` | `attackStartDualWield`, falling back to `attackStart` in the same call | either hand holds something: `attackPowerStartDualWield`; both empty: `attackPowerStartH2HCombo` |
| `bash` | `bashStart` | `bashPowerStart` |

- **Chaining:** `normal`, `left`, and `dual` chain into a playing attack whose
  swing has hit; the graph decides when it takes the event, and a rejected
  chain is sent again on the next pass. MCO-style graphs never report
  `kNextAttack` or `kFollowThrough`, so `kHit` counts. Only one chain waits at
  a time. A `bash` never chains.
- **Powering up:** a power attack of the same hand as the playing attack powers
  it up unless that is a bash or already powered, without waiting for the
  actor's attack state, which would show most of the plain swing first. When
  both are queued before the plain one starts, the plain one is dropped.
- A new power attack rejected outside a combo window is sent again as the plain
  attack of its hand in the same call. One rejected in a combo window waits for
  the playing attack to finish.
- A bash also ends on its `bashExit` annotation, since a remote actor's attack
  state does not report bashes.

### Vanilla graph

What a remote actor (`IsNPC` 1) accepts in `1HM_Behavior`, which also hosts the
two-handed, bow, and unarmed stances:

| From | Event | Condition | To |
| --- | --- | --- | --- |
| Ready | `blockStart` | `IsNPC == 1` | Block |
| Ready | `attackStartLeftHand` | none | Attack |
| Ready | `AttackStartH2HLeft` | left hand empty, right not a one-handed weapon | Attack |
| Ready | `attackStartDualWield` | both hands one-handed weapons (1..4) | Attack |
| Ready | `bashStart` | `IsNPC == 1`, or a bow or crossbow in the right hand | Bash |
| Ready | `attackPowerStart{...}` | `iRightHandType > 0` | Attack |
| Ready | `attackPowerStart{...}LeftHand` | left hand a one-handed weapon or a torch (11) | Attack |
| Ready | `attackPowerStartForwardH2HRightHand` | right hand empty, `bWantCastLeft == 0` | Attack |
| Ready | `attackPowerStartForwardH2HLeftHand` | left hand empty, right not a one-handed weapon | Attack |
| Ready | `attackPowerStartH2HCombo` | both hands empty | Attack |
| Ready | `attackPowerStartDualWield` | both hands one-handed weapons | Attack |
| Block | `blockStop` | none | Ready |
| Block | `bashStart`, `bashPowerStart` | `IsNPC == 1` | Bash |
| Bash | `bashExit` (annotation) | `iWantBlock == 1` / `0` | Block / Ready |

The attack states also take their hand's power attacks, so one can follow a
swing in its combo window; power attack states take no further attack.

## Hand presentation

`CombatSync::CaptureLocalHandPresentation` reads the player each pass, before
equipment capture. Everything is false unless the weapon is drawn:

- `bowDrawn`: a bow in the right hand and an attack state from `kBowDraw`
  through `kBowDrawn`, or a crossbow and the graph's `bBowDrawn`, since the
  attack state cannot tell a crossbow's aim from its reload.
- `castingLeft`/`castingRight`: a spell, scroll, or casting [staff](#staves) in
  that hand, and a `MagicCaster::state` from the cast request through release.
- `blocking`: `Actor::IsBlocking()` without a bow or crossbow, whose zoom sends
  `blockStart`. It is false while a bash plays, even from a held block, so
  `iWantBlock` decides then.

Fields are ORed across passes until the next checkpoint samples them, so a
presentation shorter than the interval still reaches peers once. A field
turning on flushes equipment first, so a new spell or bow arrives before its
use.

On the receiver, `CombatSync::SyncHandPresentation` runs after the attacks and
not while furniture owns the actor. A new block, draw, or cast needs a stable
graph, a fully drawn weapon, settled hands, the right object in the hand, and
no attack playing; a block excludes the others. Starts and rejected events
retry at most every 0.1 s. While any presentation plays, `AnimationSync` holds
the actor's `weaponDrawn` and `jumping` while locomotion keeps following the
checkpoint, so a sheathe or jump in the same checkpoint first ends the
presentation.

The lower bodies of the block, bow draw, and cast pick their standing or moving
start state from `iSyncIdleLocomotion`, which the receiver holds
([Locomotion](locomotion.md#standing-re-entry)). When a presentation ends, a
locomotion reassert sends whichever of `moveStart`, `sneakStart`, and
`SprintStart` the graph does not already hold; without it the base locomotion
re-enters standing and the actor slides.

### Blocking

`SetBlockRequest(true)` sets `ActorState::wantBlocking` and the graph's
`iWantBlock` every pass while the block is held, so a bash's `bashExit` returns
to it; `blockStart` raises it and `blockStop` lowers it. A block that rejects
`blockStop`, as during a bash, is asked again every 0.1 s, and after 1.5 s
`blockStopInstant` drops it.

### Bow and crossbow

The receiver picks the start event by the weapon in its actor's right hand:
`bowAttackStart` or `crossbowAttackStart`. When `bowDrawn` clears,
`attackRelease` is sent, retried until the arrow is drawn; after 1.5 s of
rejections, `attackStop` then `bowReset` cancel instead.

- A bow shot owns the graph for 0.5 s, and while the attack state still reports
  a bow attack, at most 2 s.
- On the source, the engine sends a crossbow's `attackStop` and `reloadStart`
  at the release clip's `arrowRelease` annotation. The firewall blocks the
  engine's on a remote actor, so the receiver sends both itself once its
  actor's annotation comes, or 0.75 s after the release. A rejected reload is
  retried until 1.5 s after the release.

### Shots

Goal: in a party, a member sees the arrows and bolts of the other members, of
the [shared enemies](shared-enemies.md), and of the [companions](companions.md)
leave the bow, fly, and land, while each still harms only through its source's
[hits](damage.md). Non-goals: arrows of players outside the party, and damage
of any kind by the arrow shown.

A shot is `Multiplayer::Shot`: the projectile's direction (`pitch`, `heading`),
`power`, the share of a full draw that scales its speed, and `origin`, where it
left from the shooter's position. It is sent rather than derived from the end
of `bowDrawn`, which a cancelled draw ends too.

- **Capture:** a weapon's fire (ID 18102, SE 17693) launches its projectile
  through one call to `Projectile::Launch` (ID 44108, SE 42928), which
  `ShotCapture` detours. An NPC's launch data holds its final aim. The player's
  does not: the projectile's initialization aims it from the camera after its
  3D has loaded. The player's shots therefore wait up to 0.25 s and send the
  direction of the projectile's velocity with gravity's part added back, or
  fall back to the launch data.
- **Transport:** the player's shots are [actions](network.md#actions) anchored
  to a checkpoint, kept apart from the attacks on the receiver, so a shot does
  not wait behind a swing. Shared actors' travel with their graph events
  ([Owner](shared-actors.md#owner)).
- **Launch:** `ArrowPresentation::Update` launches the oldest shot with the
  stand-in's own `arrowRelease` annotation, or 1 s after it arrived without
  one. It leaves from the shot's `origin`, relative to the source's height
  rather than the stand-in's [ground-offset](locomotion.md#ground-offset) one,
  so it flies the source's path. Weapon and ammo are the ones the stand-in
  holds, else any in its inventory; without either it launches nothing.
- **Harmless:** the launch has no enchantment, poison, or ammo source, and its
  `weaponDamage` is cleared, with which `Projectile::ProcessImpacts` (ID 44123,
  SE 42943) skips the hit and the damage to objects. The impact's art, decal,
  and sound stay. Without an ammo source, an arrow that strikes an actor is not
  added to its inventory.
- **Pickup:** activating a landed arrow reads its ammo source without a check,
  so `BGSProjectile`'s `Activate` and `GetActivateText` refuse an
  `ArrowProjectile` without one, also after a save and load.
- `Arrow landed` logs where the player's arrows and the stand-ins' strike, so
  the logs of two peers show how far apart one shot landed.

### Spells

Goal: a peer sees the native cast of the source's spell: its charge, held
ready, release, or concentration loop for its casting type and delivery, a
ward, telekinesis, or ritual clip, and a dual cast. When the peer has the
spell, it also sees what the spell does when it fires, as a native NPC cast.
None of it acts on the peer's world but as [Reach](#reach) allows.

A hand holding a fire-and-forget or concentration `SpellItem` that the receiver
has holds the receiver's own version of that spell (a native hand), whose own
data picks the clips and whose fire runs natively, while the player's spells
show ([Hidden effects](#reach)). Any other spell or scroll hand, and every hand
of a vampire lord, holds a stand-in carrying the source spell's
[look](#spell-look) and cast shape, whose fire is suppressed
([Isolation](#isolation)). The cast clips come from the vanilla idle records,
whose conditions read the held spell's casting type, delivery, charge time, and
effect keywords (`MagicWard`, `MagicTelekinesis`, `RitualSpell*`).

- **Capture:** `castReleasedLeft`/`castReleasedRight` are set while that caster
  is past `StartCast`: a fire-and-forget hold was released, or a concentration
  cast started its loop. `dualCasting` is the player's `Actor::IsDualCasting`
  while the left hand casts, which runs dual and two-handed casts.
- **Cast:** the hand's own `ActorMagicCaster` casts it, as NPC casting does
  (`RequestCastImpl`), since the magic graph interrupts a cast its caster did
  not request. A start also moves an idle caster to `kUnk01`, sets
  `bWantCastLeft`/`bWantCastRight`, held every pass, which the graph needs to
  stay casting, and sets `kSkipCheckCast`, so the receiver's copy of the
  source's magicka never ends a cast the source holds.
- **Dual cast:** a left cast with `dualCasting`, both hands holding the same
  spell, sets the high process `isDualCasting` and the caster's dual flag
  first, as `MagicCaster::RequestCast` (ID 34401) does. Any other left cast
  clears both.
- **Cast target:** while a hand casts a Target Actor spell, the source sends
  the checkpoint's `cast_target`: the party member whose stand-in is the
  crosshair's target. The receiver resolves it to the local player or that
  member's stand-in, and the spell fire hook sets the caster's `desiredTarget`
  to it, since `FindTargets` (ID 34410) would otherwise ask a combat
  controller, which a remote actor lacks, and land on nobody.
- **Release:** once the checkpoint reports the hand released, the receiver
  enters `kUnk04` and calls `StartCastImpl`, as `MagicCaster::StartCast` (ID
  34445) does. A release that arrives while the receiver still charges waits
  for its ready state, at most 1 s (`kReleaseChargeWaitSeconds`). A cast that
  does not finish within 3 s (`kReleaseFinishFallbackSeconds`) is interrupted.
- **Stop:** a cast the source ended without a release, a concentration cast, or
  a hand that lost its spell is stopped through `InterruptCast(false)`, which
  performs the hand's interrupt action; `FinishCast` alone would leave the clip
  looping.
- **Ending:** the cast completes once the caster is `kNone` and the hand's
  `IsCastingLeft`/`IsCastingRight` is false, or after 1 s. The last hand to
  stop also waits for the graph's `iState` to leave 10, the cast branch's tag:
  a `moveStart` sent before is taken by the exiting cast lower body, and the
  actor would slide.
- **No repeat:** a fire-and-forget cast that ended while the checkpoint still
  reports the hand casting and released is not started again.
- While a cast is held or stopping, the registry marks cast ownership and the
  firewall passes cast events (`AnimationEvents::IsCastAnimationEvent`).

### Staves

Goal: a peer sees the source's staff cast as it sees a spell hand's. Non-goal:
the staff's charge, which the source spends alone.

- A staff stays a weapon in its hand. Equipping an enchanted weapon selects its
  enchantment for that hand (`Actor::selectedSpells`), and the hand's caster
  casts the selection unless it is a weapon enchantment. `StaffSpell::GetSpell`
  is that selection.
- The staff is sent as its unenchanted template root ([Appearance and
  equipment](appearance-and-equipment.md#capture)), so its hand also carries
  the selection as `enchantment`, with its look. `SpellStandIn::ResolveStaff`
  resolves it as a spell hand's spell, and reconciliation selects the result
  into the staff's hand, since the staff the actor holds selects nothing when
  equipped. A staff sent without an enchantment or a look casts nothing.
- The hand presentation then treats the selection as the hand's spell.
  `kSkipCheckCast` also covers the staff's charge.

### Spell look

Goal: a peer recognizes the source's spell in hand, or the spell a staff casts,
by its hand art, hand light, and hand sounds. A native hand has them as its
own; this section covers the stand-in.

A stand-in is a runtime copy of Healing Hands (`Skyrim.esm` `0x04D3F2`) whose
effect has the source spell's casting art, light, and draw, charge, ready, and
cast loop sounds, taken from the costliest effect as the magic caster does. It
leaves out the release and hit sounds, the projectile, and the hit effects. It
also carries a cast shape: casting type, delivery, charge time, and effect
keywords. Its equip slot and effect archetype stay Healing Hands', so it equips
in either hand and nothing an archetype does on fire applies.

- **Capture:** a hand sends the spell's reference and, as a fallback, the
  costliest effect's casting art and light references
  ([Network](network.md#equipment)). If either exists but cannot be referenced,
  neither is sent.
- **Resolution** (`SpellStandIn::Resolve`), in order: the receiver's own
  fire-and-forget or concentration spell, held natively; a stand-in of any
  other `SpellItem` or `ScrollItem` as the receiver's version, so its visual
  mods apply; a stand-in with the sent art and light and Healing Hands' sounds
  and shape; a stand-in with Healing Hands' look, never Healing Hands itself,
  which would cast natively. The hands are resolved again when whether the
  player's spells show changes.
- Stand-ins are cached by their look and shape, shared by every hand and peer,
  and never deleted (`Spell stand-in created`). Their light is the look's
  [fake light](appearance-and-equipment.md#fake-lights) version.

### Aim

Goal: a peer sees the source's drawn bow and aimed spells point up or down
where the source looks, and its spells and shouts strike where the source's do.
Non-goals: the pose's yaw apart from the body's heading, and where the head
looks.

The vanilla bow draw and aimed cast behaviors bend the upper body with a
`BSDirectAtModifier`, whose aim target (`BSDirectAtModifierInterface` vfunc 1,
ID 43657, SE 42496) follows the camera for the player and a combat controller
for anyone else, which a remote actor never has.

- **Capture:** the player's `data.angle.x` is published as the checkpoint's
  `look_pitch` while `weaponDrawn` is set, and 0 otherwise: a sheathed player
  looking around would defeat the server's [idle
  suppression](interest-and-delivery.md#rate-classes-and-idle-suppression).
- **Receiver:** the pose interpolates the look pitch, and `AimPresentation`'s
  hook answers an aim mode for a remote actor with the player's formula, 4000
  units along its heading and look pitch, but starting 91.2 units above its
  position, where the modifier's chest bone is.

### Strike point

An NPC's projectile leaves along its graph's aim, and Skyrim aims the player's
otherwise: tilted up (`f3PArrowTiltUpAngle`) and turned toward the hostile
actor nearest the crosshair (`fAutoAimMaxDegrees3rdPerson`), or in first person
along the view (ID 44200, SE 43009). So the source sends the point its cast
would strike, and the stand-in aims there from its own hand or mouth.

- **Capture:** while a hand casts or the player shouts, on foot,
  `AimCapture::FindStrikePoint` casts a ray of 4096 units from the caster's
  node along the angles Skyrim would launch at now, with the filter of its
  crosshair pick. A spell that is not aimed has no point, and two hands that
  cast different spells share one, the shout's first, then the right hand's. It
  travels as the checkpoint's `aim_x`, `aim_y`, and `aim_z`, because it is
  needed before the stand-in fires.
- **Receiver:** `ProjectileAim::SetPoint` keeps the interpolated point in the
  actor's registration, read on the projectiles' threads, for 2 s without a
  newer one, since a stand-in may fire after its source's cast has ended. A
  point nearer than 32 units to the origin is left alone.
- **Launch:** `SpellLaunchHook` gives an aimed spell's projectile the angles
  from its origin to the point. Beams and flames read their caster's aim again
  in every update (`BeamProjectile`, ID 43749, SE 42586; `FlameProjectile`, ID
  43894, SE 42727), so a call detour in each replaces the rotation both take
  from ID 44212 (SE 43021), and `ShouldUseDesiredTarget` (vfunc 0xC1) answers
  true for a steered one during its life.

## Shouts and powers

Goal: a peer sees and hears the source's shout as a native NPC shout of the
same shout and word count: its charge, each word, and the release, with its
breath, wave, or projectile in flight and its self effects. A power the source
casts applies its self effects to the remote actor. None of it acts on the
peer's world but as [Reach](#reach) allows. A peer without the shout sees
Unrelenting Force of the same word count.

Non-goals: shout recovery on the remote actor, and a beast form's howls, which
are [beast actions](#beast-actions).

### Voice state

A shout runs through the high process's `voiceState` (`RE::VOICE_STATE`):

- The actor's shout start (ID 38804, SE 37850) stores the shout and variation,
  enters `kRequest`, and requests the variation's spell from the voice caster.
  Its `BeginCastVoice` annotation enters `kStart`.
- The voice update (ID 38805) leaves `kStart` at `fShoutTime1` (0.2) and
  `kContinue` at `fShoutTime2` (0.9), and then reads the shout level: for an
  NPC `currentShoutVariation`, for the player the highest known variation while
  the key is held.
- A release says the word's dialogue topic, which is queued while the actor is
  still speaking, and starts the caster's cast (`kPrecast`). The player's
  update always says a queued word once the actor is silent; another actor's
  does so only in combat. The responses are conditioned on the equipped shout
  and on a voice type in `VoicesPlayer`.
- The release clip's `Voice_SpellFire_Event` fires through spell fire (ID
  34407) and enters `kPostcast`, which returns to `kNone` once the actor is
  silent, the caster holds no spell, and the graph's `IsShouting` is false.
  States that do not end time out at `fShoutTimeout` (8).
- A shout with `kTreatSpellsAsPowers` that was used today, such as Dragon
  Aspect, speaks its word and plays its release clip, then fails in spell fire.
- A power has no animation: the key's release fires it at once through the
  caster's cast without an animation (ID 34409, SE 33631).

### Shout and power capture

- `VoiceSync::CaptureLocalVoice` reads the player every pass. `shouting` is a
  `voiceState` from `kRequest` through `kPostcast` with a current shout;
  `shoutReleased` is `kPrecast` or `kPostcast`; `shoutFailed` is `kPrecast`
  with a fire that will fail. The words are 2 in `kContinue` and 1 before, and
  once released the released variation's. They are kept until the next
  checkpoint samples them. A shout starting flushes equipment, so its shout
  arrives first. In a beast form nothing is captured.
- A power travels as a `power` [action](network.md#actions).
  `TESSpellCastEvent`s of the player whose spell is the voice slot's
  `selectedPower` and a power or lesser power are queued, so a script's cast is
  not sent.

### Shout and power receiver

`VoiceSync::SyncVoice` runs after the hand presentation stage for a human actor
on foot and outside furniture; mounting, death, furniture, and a beast form
interrupt a charging shout.

- **Start:** `VoiceSync::OnCheckpointPlayed` counts the source's shouts
  (`shoutID`) on every played checkpoint, so a pass that plays several does not
  lose one. A new ID starts a shout once the actor's `voiceState` is `kNone`
  and the actor is ready, on its weapon fully drawn or sheathed, but for a
  dragon off its feet (`ignoresWeapon`, [Dragons](shared-enemies.md#dragons)).
  The variation is the highest up to the word count that has a spell.
- **Charge:** `voiceTimeElapsed` is held at 0 until the source decides, a
  release or a second word, and then raised to the matching game setting, so
  the receiver releases as the source did. A charge still undecided after 2 s
  (`kChargeHoldFallbackSeconds`) moves on.
- **Interrupt:** a checkpoint no longer `shouting` while the actor charges
  interrupts the caster. From its release on, a shout plays out natively.
- **Ending:** the shout ends once `voiceState` is `kNone`, or is interrupted
  after 12 s (`kShoutFallbackSeconds`). A released one that outlasts the
  source's by 1 s (`kOutlastSeconds`), or whose source starts its next, ends
  too, since a voice lingering in `kPostcast` would hold back the next shout.
  Either waits until the graph's `IsShouting` is false: a shout started while
  the graph still plays the last one gets no release clip and never fires.
- **Failed fire:** a `shoutFailed` checkpoint suppresses the fire until the
  shout ends, so no effect shows that the source did not get.
- **Words:** the remote actor's base takes a voice type in `VoicesPlayer`
  ([Actor base](appearance-and-equipment.md#actor-base)), and the dialogue hook
  passes the shout topics
  ([Remote actor](remote-actor.md#reaction-suppression)). `SayQueuedWord` says
  a queued word (ID 39338, SE 38355) once the actor is silent, as only a
  player's update would.
- **Power:** `power` actions wait for their checkpoint, at most 8 for 3 s, and
  `VoicePresentation::CastPower` casts each through ID 34409, one per pass. A
  peer without the power sees nothing.
- **Combat condition:** a creature's voice start idle may require combat
  (`DraugrVoiceStart`), which a stand-in never is in. While a shared enemy's
  stand-in holds a shout, the replaced `IsInCombat` condition function answers
  true for it.
- While a shout is held, the registry marks voice ownership: the firewall
  passes the voice events, and `kCastingDisabled` stays clear.

## Beast actions

A player in a [beast form](appearance-and-equipment.md#shapeshifts) attacks,
howls, feeds, and casts through the beast's own vanilla graph. Peers replay the
graph input events the source's graph accepted, from a fixed vanilla vocabulary
per graph (`BeastActions`), as the `beast` value of an ordered `Action`
([Network](network.md#actions)). Only animations and the sounds their clips
annotate play: nothing is hit, summoned, fed on, or drained.

The werewolf's vocabulary (also the werebear's) is its race's 14 attack events,
howls, and feeding; the vampire lord's is its melee attacks, bats, feeding, and
per hand the cast events. Locomotion, weapon stance, and levitation are
checkpoint state.

- **Capture:** `PlayerGraphEventHook` passes every accepted event to
  `ShapeshiftSync::ObserveLocalGraphEvent`, on whichever thread raised it,
  which returns at once unless the local form is a beast. Matching events are
  published after the next checkpoint, anchored to it. In a beast form, the
  human attack capture is dropped.
- **Receiver:** `ShapeshiftSync::SyncBeast` dispatches the front action once
  its anchor checkpoint has played and the actor plays the form's graph, one
  per pass, retried at most 4 times 0.25 s apart. Actions older than 3 s are
  dropped, also while the actor respawns in the new form. An accepted attack
  owns the graph as a human attack's [dispatch](#dispatch) does. A beast actor
  runs none of the human attack queue or hand presentation.

### Levitation

The source publishes `levitating` from its own graph's
[levitation selector](locomotion.md#beast-graphs).
`ActorShapeshift::ReconcileLevitation` reads the actor's selector every 0.1 s
and, after 0.3 s of disagreement, sends `LevitationToggle`, or
`LevitationToggleMoving` while moving, at most 3 times per change, 1.5 s apart.
A late joiner thus starts in the source's stance.

### Vampire lord casts

The vampire lord's cast branch stays active only while `bWantCastLeft` or
`bWantCastRight` is set. `ActorShapeshift::ApplyCastRequests` writes both from
the checkpoint; the relayed cast events start and stage the cast. The actor
holds stand-ins of the source's vampire lord spells
([Shapeshifts](appearance-and-equipment.md#shapeshifts)), so its hands show
their art, light, and sounds.

### Mist Form and bats

Both are magic effects on the vampire lord, not graph events. The source sets
`mistForm` and `bats` while an active effect of the player has
`DLC1MistformEffect` or `DLC1BatsEffect`.
`ActorShapeshift::ApplyVampireLordPowers` applies their shaders, art, and the
Mist Form alpha without a duration when a flag rises, and ends them when it
falls.

## Active effects

Goal: a peer sees the lasting effects that show on the source player's actor
whenever it sees that actor, also as a late joiner and after either player
changes space: invisibility, an ethereal look, a light, and the shaders and art
of a flesh spell, a cloak, a potion, an ability, or a worn enchantment. Each is
the native effect, run by the remote actor's own magic system, and it ends when
the source's ends.

Non-goals: effects with no look on another actor (Night Eye, Muffle); a
stand-in for an effect the peer does not have; hiding an invisible player's
nameplate or menu; concentration effects, which last only while the
[cast](#spells) shows; hostile and detrimental effects; and spawned hazards,
which are placed once when their effect starts.

- **Presented effects** (`SelfEffects::IsPresented`): a constant or
  fire-and-forget effect, neither hostile nor detrimental, of a self archetype
  or in `kActorScriptEffects`, that shows: invisibility, light, or etherealize,
  or with a shader or art. Source and receiver apply the same test, each to its
  own records.
- **Capture:** `EffectSync::SyncLocalEffects` reads the player's active effects
  every 0.1 s, whatever cast them. Each is sent as its effect and magnitude
  rather than its item, because crafted potions and player enchantments are
  dynamic forms. One entry per effect, the strongest, at most 32. A changed
  list is published as [`Effects`](network.md#effects) with a new revision.
- **Hold:** a peer's first effects take effect at once; later ones wait for the
  peer's playout delay, at most 1 s, so the effect starts and ends with the
  replayed cast or attack.
- **Application:** `EffectPresentation` keeps one runtime spell per effect, a
  copy of Candlelight with that effect. A constant effect becomes an ability; a
  fire-and-forget one a self spell lasting 24 h (`kTimedDurationSeconds`), cast
  by the actor's instant caster and ended by dispelling it. The runtime spells
  are never deleted and are recognized by pointer
  ([assumption 1](#engine-assumptions)).
- **Reconciliation:** `EffectSync::SyncEffects`, on a change and every 1 s,
  removes effects the list dropped, applies the missing ones, and reapplies one
  the engine ended while the list keeps it, as when the actor's own replayed
  action breaks its invisibility, at most 3 times (`kMaximumReapplies`).
- **One owner:** the `AddTarget` hook drops a presented effect from any other
  source on the actor itself (its native fire, race abilities, and worn
  enchantments), so an effect shows once and ends when the source's does.

## Isolation

Draw and cast clips natively run the release paths. These hooks keep a
registered actor from releasing anything but a native hand's spell; other
actors pass through:

| Hook | Effect for a remote actor |
| --- | --- |
| `ArrowReleaseHandler::ExecuteHandler` (`arrowRelease`) | Returns handled without launching the arrow; `ArrowPresentation` launches a harmless one |
| Spell fire (ID 34407, SE 33629, entry detour) | A native spell whose effects show (`GameplayPolicy::ShowsNativeFire`) runs the original. A stand-in, a hidden spell, or a failed shout returns true without spending, applying, or launching; a cast that is not concentration is finished with `FinishCast` |
| `ActorMagicCaster::CastSpellImmediate` (vfunc 1) | Does not cast, except inside a native spell fire on that thread, an [active effect](#active-effects) spell, and a [party hit's spell](damage.md#application) |
| `ActorMagicCaster::CheckCast` (vfunc 0xA) | Returns true, so magicka or the casting-disabled flag never interrupt |

Stand-ins are told apart by `IsDynamicForm`, since nothing else gives a remote
actor a dynamic spell; the check needs no lock on the threads that run spell
fire.

### Spell world isolation

Goal: a native hand's spell, shout, or power shows its cast, its flight, and
its effects on the caster and leaves no trace in the receiver's world, but
where [Reach](#reach) allows it. Projectiles vanish where they strike, without
an explosion, impact art, or sound; a rune is never launched, and a wall spell
places no flames. No local actor or object takes damage, a hit, an effect, or a
push, except that a party member's spell damages objects
([Object damage](remote-actor.md#object-damage)); nothing is summoned or
reanimated, and no weapon is bound.

`SpellIsolation` drops each part where the engine applies it, so the fire,
launch, and flight stay native. A source is remote when it is a registered
actor, or a projectile, explosion, or hazard acting for one
(`FindSourceActor`).

| Hook (1.7.104, SE) | Drops for a remote source |
| --- | --- |
| `MagicTarget::AddTarget` (vfunc 1) of `Character` and `PlayerCharacter` (ID 38786, SE 37832), chained after the [magic firewall](remote-actor.md#survival-and-ai-policy), and of `NonActorMagicTarget` | Any effect on another actor or an object; on the caster itself anything outside the self allowlist (below), and a presented effect from anything but its [active effect](#active-effects) spell |
| Projectile spell impact (ID 34412, SE 33634), call detours in its callers | The spell where a projectile struck, target-location summons included |
| HitData processing (ID 38586, SE 37633), entry detour | A hit whose `aggressor` is remote. Spell projectiles, beams, and explosions reach it without the actor hit hook |
| `TaskQueueInterface::QueueUpdateDestructibleObject` (ID 36909, SE 35934), call detours in its callers | Destruction damage, except a party member's on a reference that is not an actor, unless an applied destruction already counts it ([Destruction stages](remote-actor.md#destruction-stages)) |
| Projectile impact impulse (ID 44215, SE 43024) in `ProcessImpacts` | The push on the body a projectile struck |
| `ConeProjectile::HandleHits` (vfunc 0xBE, ID 43802, SE 42634) | Everything a cone touches, such as Unrelenting Force: its pushes, which the cone applies itself, and its hits |
| Explosion targets (ID 43849, SE 42677) and forces (ID 43850, SE 42678) in the explosion update (ID 43851, SE 42679) | Every reference and body the explosion found |
| Spell projectile launch (ID 34452, SE 33672), call detours in its callers | A rune (`kExplosionAltTrigger` with an `explosionProximity`), returning true, which the callers only test. The same hook aims [strike points](#strike-point) and dragon stand-ins' breath |
| Impact effects (ID 44213, SE 43022), call detours in each caller | The impact data set's art, decal, sound, and light, and the hazard an impact places. A stand-in's arrow passes |
| Explosion factory (ID 43829, SE 42657) in the projectile update (ID 44216, SE 43025) | A remote projectile's explosion. One it lets through is remembered with its projectile's source |

Only spell fire and HitData processing are entry-detoured, since they have
eight or more callers that differ between runtimes. Every other function is
detoured at each of its callers' calls, because a plugin that hooks the same
entry later by copying its first bytes would copy this plugin's relative
branch; PapyrusExtender does this for the impact effects. Sites another plugin
detoured first are chained ([Detours](remote-actor.md#detours)).

Native casts depend on every detour above. When one fails to install,
`SpellIsolation::IsolatesNativeCasts` is false: every hand holds a stand-in,
and no shout or power is cast.

**Self allowlist.** On the caster itself, an effect passes only when its
archetype is a value modifier, invisibility, light, night eye, etherealize,
disguise, cloak, or spawned hazard, so a modded archetype use defaults to
dropped: a script effect, a summon, a bound weapon (equipment sync owns the
hands), telekinesis, or a transformation does nothing. A cloak's and a hazard's
own spells reach targets through new `AddTarget` calls, so the aura shows while
its effects are dropped. Exceptions:

- `kActorScriptEffects` lets through the vanilla script effects a player can
  have that show and whose scripts act on the actor alone, such as Philter of
  the Phantom's.
- A shared actor's stand-in keeps its abilities' scripted effects
  ([Stand-in](shared-actors.md#stand-in)).
- A shout's or power's spawned hazard is dropped, because the vanilla ones run
  scripts that change the world, such as Storm Call's weather.
- `kIgnoredEffects` drops effects whose scripts reach past the caster, such as
  Become Ethereal's, whose image space modifiers apply to the local screen.

### Reach

Goal: other players' spells and shouts leave the local world untouched, except
a party member's while friendly fire is on, which act on the local player, on
objects, and on local actors hostile to the local player as a local caster's
would, and a party member's heal, which acts on the local player whatever
friendly fire says. Each player decides whether remote spell and shout effects
show.

Non-goals: a setting for the reach; a member's spells on local actors that are
not the local player's enemies, such as followers and townspeople, so a member
cannot hurt or provoke them; and impact effects shown for an isolated spell's
projectile.

`GameplayPolicy` holds the `[Gameplay]` values
([Configuration](configuration.md#gameplay)) in atomics that hooks read on any
thread.

- **Source** (`Classify`): a magic item is a heal (`IsHeal`: it heals health
  and has no hostile or detrimental effect), a shout for a voice power, power,
  or lesser power, an attack for a weapon's enchantment or a poison, and a
  spell otherwise, staff enchantments, scrolls, and abilities included. An
  arrow or bolt is an attack; any other projectile goes by its spell, and an
  explosion by its projectile or weapon.
- **`MayAffectWorld(source, actor)`** is true for a party member's heal, for
  its other spells and shouts while friendly fire is on, and for a
  [shared enemy's](shared-enemies.md#hits) stand-in's shouts. It is never true
  for an attack: a weapon's enchantment and an arrow reach the local player
  only through the member's hit.
- **`MayReach(source, caster, target)`** passes a heal on the local player and
  remote actors alone. Anything else passes on the local player, objects, and
  remote actors, and on a local actor only while it is hostile to the local
  player (`Actor::IsHostileToActor`, also while its combat group targets the
  player) and not an enemy the local player shares as a leader, which the
  member's hit already damages. A shared enemy's stand-in reaches only the
  local player and its companions, and a companion's nothing. The projectile
  spell impact is not gated by target, so an area spell striking a non-enemy
  still reaches enemies in its area.
- **On the local player,** a member's health damage is cut, since its party hit
  carries it ([Native spells](damage.md#native-spells)).
- **On the caster,** a source that may affect the world also keeps effects
  outside the self allowlist, except summons and reanimations, those a sync
  stage owns (bound weapons, transformations), and scripted ones, which could
  change the local world.
- **Hidden effects:** the `[Gameplay]` show settings apply to remote players
  outside the party; a party member's, its companion's, and a shared enemy's
  stand-in's spells and shouts always show. `ShowSpellEffects` off makes every
  hand a stand-in and applies no [active effect](#active-effects);
  `ShowShoutEffects` off suppresses a shout's fire and casts no power.

## Engine assumptions

Read from the 1.7.104 disassembly and, where an SE ID is named, matched against
1.5.97.

1. Runtime forms stay valid across save loads but not their form IDs: the load
   gives a runtime form whose ID a record of the save uses a new one (ID
   35588). A runtime form kept across loads is therefore recognized by its
   pointer.
2. The engine writes `kDraw` (or `kBash` for bash data) each time the graph
   accepts an attack event, while annotations only advance a swing:
   `weaponSwing` writes `kSwing` from any state, `HitFrame` writes `kHit` only
   from `kSwing`, then `attackWinStart`, `attackWinEnd`, and `attackStop`.
3. `high->attackData` holds the starting attack's data when the attack state
   first changes, and turns into the power data within the same window.
4. A power attack's attack state returns to `kNone` before the 4 s fallback,
   and an actor without stamina still plays it.
5. Setting the high process `isDualCasting` and the caster's dual flag before
   `RequestCastImpl` plays the `DualMagic_*` clips with both hands' art while
   the right caster stays idle. Not confirmed in game.
6. `kSkipCheckCast` lasts until the cast's `FinishCastImpl` or
   `InterruptCastImpl` and makes the caster update (ID 34143) skip its magicka
   drain and charge interrupt. The SE caster is assumed to match.
7. Every spell, hit, impulse, and destruction a remote projectile or explosion
   causes passes through one of the hooked functions, with the remote actor, or
   a reference whose actor cause it is, as its source. `Hazard::SetActorCause`
   (ID 43966) stores its cause's actor as `ownerActor`.
8. A cone records its impacts only from its `HandleHits`, so a remote cone's
   impact pass (ID 43806) has nothing to process. An explosion keeps neither
   its projectile nor its spell.
9. `Actor::AddSpell` (ID 38716, SE 37771) applies a permanent spell through the
   instant caster's `FindTargets` without `CastSpellImmediate`.
   `CastSpellImmediate` (ID 34404) stores its magnitude override at caster
   `+0x3C` while it runs. The SE behavior of [active effects](#active-effects)
   was not checked.
10. The player's magic node, `autoAimActor`, and `bulletAutoAim` hold, in the
    sync pass, what the spell launch and the projectile's initialization of the
    same frame would read.
11. The projectile manager first updates a launched arrow after the pass that
    launched it, so the `weaponDamage` and `power` written right after the
    launch are what its flight and impact read. An arrow keeps its launch
    velocity but for gravity until its shot is read.
12. Nothing replaces a selection on a remote actor's weapon hand but its
    equipment changes.

## Acceptance criteria

1. A remote actor converges to the source's drawn or sheathed stance, also when
   stance packets are dropped, and after a graph rebuild before any queued
   action is dispatched.
2. Every locally accepted swing, bash, and power attack plays once on peers in
   the source's order, with the same hand, power, and direction, standing or
   moving; one the peer's graph cannot play shows the plain attack of that
   hand.
3. An attack waits for jump, landing, and draw completion and cannot interrupt
   them; a later jump, equip, or attack does not interrupt an accepted attack.
4. Blocking with a shield, a weapon, a torch, or fists raises the block for as
   long as the source holds it, and a bash from a held block returns to it. A
   bow zoom is not a block.
5. Drawing, holding, and releasing a bow plays the same on peers, and a
   crossbow plays its aim, release, and reload; no ammo is spent.
6. In a party, each shot of a member, a shared enemy, or a companion shows one
   arrow or bolt leaving with the release along the source's path, slower from
   a partial draw and none for a cancelled one. It lands with its impact's
   sound and decal, harms nothing, and cannot be picked up. Outside a party
   none is seen.
7. A spell, scroll, or staff hand shows the source spell's hand art and light
   and plays its hand sounds; a peer without the spell shows its art and light
   if it has those, and Healing Hands' look otherwise.
8. A cast plays the source spell's native clips in that hand for as long as the
   source charges, holds, or loops it; a charge the source cancels is
   cancelled; ward, telekinesis, ritual, and dual casts play their own clips. A
   peer with the spell sees its release, self effects, and projectiles in
   flight, which vanish where they strike; one without it sees none.
9. Sheathing, jumping, or sitting ends a draw, cast, or block first. A late
   joiner sees an ongoing one.
10. Except as [Reach](#reach) allows, nothing local is hit, damaged, pushed, or
    destroyed, and no local actor, object, or the local player receives an
    effect. A native summon, reanimation, bound weapon, or scripted effect does
    nothing.
11. A party member's Healing Hands or Heal Other aimed at the local player's
    stand-in lands on the local player with its native projectile and shader;
    aimed at anything but a member it lands on nobody in the local world.
12. A bow drawn or a spell aimed while the source looks up or down points the
    same way on peers. An aimed spell, staff, or shout strikes within a few
    units of where the source's does, up to 4096 units, in first and third
    person, also while the source turns.
13. A shout plays on peers with the source's shout and word count: the charge
    for as long as the source charges, each word spoken, the release, its
    effect in flight, and its self effects on the actor. A charge the source
    drops is interrupted. No shout or power changes the peer's weather, time,
    or screen.
14. A werewolf or werebear peer's attacks, howls, and feeding play on its
    remote actor in order; a vampire lord peer's melee attacks, bats, feeding,
    and casts play too, and its actor hovers or stands as the source does,
    including for a late joiner.
15. A peer sees the source's invisibility, ethereal look, light, and the
    shaders and art of its spells, potions, abilities, and worn enchantments,
    once each and for as long as the source's last, also as a late joiner and
    after a respawn. `ShowSpellEffects` off shows none for a player outside the
    party.

## Known limitations

- Shouts whose effects are scripts, summons, or world changes show only the
  shout itself, such as Storm Call, Clear Skies, Slow Time, and Call Dragon;
  Whirlwind Sprint's dash follows the source's checkpoints. A remote Become
  Ethereal shows no ethereal look. A modded self effect whose script acts on
  the local player's screen still runs.
- The shouted words are the voice of the actor's race and sex, not the
  source's: voice types are not synchronized.
- A power or an active effect the peer does not have shows nothing. A staff
  whose enchantment is dynamic casts nothing on peers unless its look can be
  referenced.
- A lasting look made by a script, such as Dragon Aspect's armor, shows only
  from a cast the peer sees. An active effect applied for a late joiner starts
  again, with its fade-in and sounds.
- Turning `ShowSpellEffects` on keeps the presented effects the remote actor's
  own abilities added while it was off until the actor respawns.
- A riding source's casts, aim, shouts, powers, and shots are not shown.
- A native spell, a shout, and an arrow go to where the source's target stood,
  so one that moves may be missed. In another world an arrow may land elsewhere
  or be stopped by an actor only this world has, and its source's hit may show
  before it arrives.
- What a native hand's spell strikes shows nothing unless [Reach](#reach)
  allows it.
- A stand-in's arrow shows no blood on an actor and does not push clutter;
  nearby NPCs may look for its noise. Explosive ammunition vanishes where it
  strikes. Arrows a mod launches past the weapon's fire, such as a multishot
  perk's, are not shown.
- Non-goals: showing a peer's reanimated thralls or bound weapons, or the
  summons of a player outside the party. A party member's summons show as its
  [companions](companions.md).
- A party member's spells change the local world, which the member does not
  see, and a local enemy they harm never turns hostile to the stand-in. Whether
  an actor is an enemy is each world's own answer. A member's explosion still
  pushes a dead body.
- A native hand's light is the spell's own, not its
  [fake light](appearance-and-equipment.md#fake-lights) version, so it may take
  a shadow-casting light slot.
- Scrolls and a vampire lord's spells keep stand-ins: their casts show no
  effects. A peer without the spell plays Healing Hands' clips, since the wire
  carries no cast shape.
- A release the receiver's charge cannot reach within 1 s shows as a cancelled
  charge. A second fire-and-forget cast started before a checkpoint sees the
  hand idle is not shown.
- Shield charge, block hit reactions, bash failures, and sprint power attacks
  as their own animation are not replicated. Kill moves show through
  [pose windows](remote-actor.md#source-window).
- Beast actions are animations only: a howl's fear, Vampiric Grip, the drain
  beam, and the feeding victim are not shown, nor are beast kill moves. A
  vampire lord stays visible inside its bats.
- A cancelled bow draw or crossbow aim shows as a release, without an arrow. A
  crossbow shot always shows the reload, also the source's last bolt.
- A replacer clip that swings again after a hit is captured as a chained
  attack. A graph that accepts an attack event and never swings it suppresses
  later captures until a swing, and a receiver graph that drops an accepted
  chain shows one swing fewer.
