# Combat Presentation

## Status

Not run in game: dual casts ([Spells](#spells)), a peer that starts or stops
walking during its swing ([Dispatch](#dispatch)),
[active effects](#active-effects), powers and a remote actor's shouted words
([Shouts and powers](#shouts-and-powers)), the `[Gameplay]` settings'
non-default values, a party member's spells and shouts acting on the
local world ([Reach](#reach)), a Target Actor spell aimed at its cast
target ([Spells](#spells)), arrows leaving from their source's height along
its launch velocity ([Shots](#shots)), and shouts aimed at the source's
[strike point](#strike-point).

## Scope

A remote actor shows its source's weapon stance, melee and bow attacks,
bashes, power attacks, blocking, bow draws, crossbow shots and reloads, spell
and staff casts, shouts, and powers, standing or moving. Only animations and
hand effects play, except a spell or staff enchantment the receiver also has:
it casts natively, so its projectiles and beams show in flight in the
receiver's world, and its self effects apply to the remote actor
([Spells](#spells)). Shouts and powers
always cast natively ([Shouts and powers](#shouts-and-powers)). The lasting
effects that show on the source's actor, such as invisibility, follow the
source's active effects rather than the casts a peer sees
([Active effects](#active-effects)).
Nothing is hit, staggered, damaged, pushed, spent, summoned, or targeted
([Spell world isolation](#spell-world-isolation)); the arrows and bolts that a
party member's and a shared actor's stand-in launches are for show
([Shots](#shots)).

The wire fields are in [Network](network.md#checkpoint-and-context) and
[Network](network.md#actions); the synchronized weapons, spell hands, and
ammo, and the equipped shout are in
[Appearance and equipment](appearance-and-equipment.md#equipment);
isolation of hits is in [Remote actor](remote-actor.md#combat-isolation).

Graph event names, transitions, and conditions come from the vanilla
`Skyrim - Animations.bsa` behavior files (`0_master.hkx`, `1hm_behavior.hkx`,
`blockbehavior.hkx`, `bashbehavior.hkx`, `WerewolfBehavior.hkx`,
`VampireLord.hkx`) and the `Skyrim.esm` and `Dawnguard.esm` idle, race, and
attack data records.

## Components

| Module | Responsibility |
| --- | --- |
| `sync/combat/CombatSync` | Source attack and hand-presentation capture; receiver action queue, dispatch gating, and hand presentation stage; publishing the player's shots in a party and handing a member's to its stand-in |
| `sync/animation/AnimationSync` | Weapon stance as part of the presentable state; graph epoch |
| `actor/AttackDispatch` | Attack gating (`CanStart`, `CanChain`, `CanPowerUp`), `Dispatch`, and attack ownership (`Own`, `Advance`), also of the attacks [replayed on a stand-in](shared-enemies.md#replay) |
| `actor/HandPresentation` | `ApplyBlock`, `ApplyBowDraw`, `ApplySpellCast`, and their ownership of the graph |
| `actor/ShotCapture` | The launch hook in a weapon's fire: the player's [shots](#shots), and the shared actors', passed to `SharedActorGraphCapture` |
| `actor/ArrowPresentation` | The harmless arrow or bolt a stand-in launches for each of its source's shots, and refusing its pickup |
| `actor/AimPresentation` | The aim target hook that points a remote actor's bow draw and aimed casts along the source's look pitch |
| `actor/AimCapture` | Where the local player's aimed spell or shout would strike ([Strike point](#strike-point)) |
| `actor/ProjectileAim` | Aims the projectiles of a stand-in's spells and shouts at the source's strike point, and a dragon stand-in's breath ([Dragons](shared-enemies.md#dragons)) |
| `actor/WeaponTransition` | The native draw and sheathe request and its completion ([Locomotion](locomotion.md#components)) |
| `actor/ActorAnimation` | `GetCombatReadyState`, the graph and stance test every attack and hand presentation start shares |
| `sync/equipment/SpellStandIn` | Spell hand and staff look capture, resolution, and the stand-in spells |
| `actor/StaffSpell` | What a staff in a hand casts (the actor's selection for that hand), and selecting it |
| `actor/SpellIsolation` | Spell fire and cast hooks, and the hooks that keep a remote actor's magic, projectiles, explosions, and hazards from acting on the local world |
| `actor/SelfEffects` | Which of a remote actor's own effects may stay on it (the self allowlist, `kActorScriptEffects`, `kIgnoredEffects`, effects a sync stage owns) and which are presented from the source's active effects (`IsPresented`) |
| `sync/effects/EffectSync` | Source capture and publishing of the presented active effects; receiver hold, resolution, and reconciliation |
| `actor/EffectPresentation` | The runtime spells that carry presented effects, and their application to and removal from a remote actor |
| `actor/GameplayPolicy` | The `[Gameplay]` values for hooks on any thread, the source classification, `MayAffectWorld`, and `MayReach` ([Reach](#reach)), and the killer a kill counts for ([Remote actor](remote-actor.md#kill-credit)) |
| `sync/voice/VoiceSync` | Source shout and power capture and publishing; receiver power queue and the shout stage |
| `actor/VoicePresentation` | `ApplyShout`, `CastPower`, `Release`: the actor's native shout and power casts and their ownership of the voice graph events |
| `actor/AnimationEvents.h` | Event names and `GetPowerAttackEventDirection` |
| `actor/BeastActions` | The beast action vocabulary and its graph events |
| `actor/ActorShapeshift` | Beast action dispatch, vampire lord levitation and cast requests |
| `runtime/PlayerGraphEventHook` | The local player's graph input events |
| `sync/shapeshift/ShapeshiftSync` | Beast action capture and publishing; receiver queue and dispatch gating |

## State or action

- **Checkpoint state** for what lasts: `weaponDrawn`, `bowDrawn`,
  `castingLeft`, `castingRight`, `blocking`, and `shouting`. Each lasts longer than the
  0.05 s interval, a late joiner sees it, and a lost end cannot leave an actor
  drawing or blocking forever.
- **Ordered actions** for what is short and can repeat faster than the interval:
  swings, bashes, power attacks, and powers. A latest-wins field would lose
  them.

Hand presentation fields live in `Network::PlayerTransform::handPresentation`
(`Multiplayer::HandPresentation`), not in `AnimationState`, because a change to
`AnimationState` restages locomotion.

## Weapon stance

The source publishes `weaponDrawn` as the direction of its weapon clip: true
from `Drawing` through `WantToSheathe`, false from `Sheathing` through
`WantToDraw`. `ActorState::IsWeaponDrawn` changes only when a clip ends, which
would start every peer's draw or sheathe a whole clip late, so a jump right
after a sheathe would cut into the peer's sheathe. On the receiver, the actor compares it with
Skyrim's weapon state and, when a transition is needed and none is in progress,
invokes Skyrim's native draw or sheathe. `WantToDraw` and `WantToSheathe` only
mean a request is outstanding, so the request is retried until the actor reaches
`Drawing` or `Sheathing`. The firewall admits the native equip events
([Remote actor](remote-actor.md#animation-firewall)).

- The clip owns the graph until the matching `WeapEquip_Out[Moving]` or
  `Unequip_Out[Moving]` annotation, plus one graph update for its worker-thread
  exit. Readied spell hands draw through the magic equip branch, and
  `Magic_Equip_Out[Moving]` and `Magic_Unequip_Out[Moving]` complete it the same
  way; without them the draw never reached `kDrawn`.
- After the base checkpoint settles, a draw or sheathe is requested and retried
  until it animates. The equip graph picks its standing or moving branch at
  entry from `iSyncIdleLocomotion`, which the receiver holds at the dispatched
  movement ([Locomotion](locomotion.md#standing-re-entry)).
- After an unequip, when graph and actor are both sheathed,
  `IdleForceDefaultState` is forced before locomotion and jump are replayed. It
  is never forced after an equip, which would split the graph's sheathed state
  from the actor's drawn state; `weaponDraw` and `weaponSheathe` only mark the
  attachment and do not close the clip branch. The replay stays pending if the
  transition began idle, so movement that starts after the clip is restored.
- A fallback sends the equip or unequip exit event when a custom graph omits
  the annotation, 2.5 s after the clip starts (a one-handed sword draw takes
  about 1.4 s). A request that flips while the opposite clip still plays
  restarts the wait once the requested clip starts, since timing out mid-sheathe
  resets the graph before its `weaponSheathe` annotation and leaves the weapon
  in hand. For the same reason the wait restarts while a jump or its landing
  owns the graph: a takeoff interrupts the clip while `WEAPON_STATE` still
  reports it, and the landing exit plays the clip again from its start.
  Recovery never holds newer checkpoints or translation.
- A draw waits, at most 1 s, until equipment has reconciled the hands, so the
  actor does not draw fists and then pop the weapon in.

## Action stream

Every action carries `actionSequence`, `graphEpoch`, `checkpointSequence`, a
`family`/`action` from a fixed vocabulary, `power` and `direction` (one
`Attack.direction` on the wire, `NONE` unless a power attack,
[Network](network.md#actions)), and the `weaponDrawn` prerequisite. The graph epoch advances whenever the source graph
is rebuilt or loses continuity, so actions from an old graph are never
dispatched into a new one. The checkpoint sequence names a checkpoint published
before the action, which makes the prerequisites reconstructable while
transforms stay latest-wins. Beast actions and
[idle events](idle-presentation.md#state-and-actions) share the stream and its
sequence.

### Capture

`CombatSync::CaptureLocalAttack` watches the player's melee `ATTACK_STATE_ENUM`
every pass, downstream of input mapping:

- An attack starts when the attack window opens, on any change into `kDraw`,
  on entering `kBash` from any state, and on a change into `kSwing` from
  `kNextAttack`, `kFollowThrough`, `kBash` (the bash state accepts
  `attackStart`), or `kHit`.
- An accepted attack event and the swing it starts are one attack. After an
  attack starts at `kDraw`, neither `kDraw` nor `kSwing` starts another until
  the attack state has been `kSwing`: a vanilla graph accepts the next attack
  right after the hit and swings only after `attackWinStart`, so that swing belongs to the attack already captured.
- The engine writes `kDraw` (or `kBash` for bash data) each time the graph
  accepts an attack event, while annotations only advance a swing:
  `weaponSwing`/`weaponLeftSwing` write `kSwing` from any state, `HitFrame`
  writes `kHit` only from `kSwing`, then `attackWinStart`, `attackWinEnd`, and
  `attackStop` (read from the 1.7.104 executable). A pass can see a chained
  swing only as `kSwing`, so a swing after a hit counts as well: every vanilla
  plain attack clip swings and hits once (`animationdatasinglefile.txt`), and
  attack replacers whose clips have no `attackWinStart` chain from `kHit`.
- Changes into `kSwing` do not count while the attack data is bash data, since
  the dual-wield bash clips (`DW1HM1HMBlockBash`, `DW1HM1HMBlockBashPower`)
  fire `weaponSwing` at their first frame; nor does `kHit` to `kSwing` during a
  power attack, since the vanilla dual-wield special, two-handed three-slash,
  and unarmed forward power attacks swing again after a hit.
- With a bow or crossbow in the right hand only bashes count, since a shot
  passes through `kNextAttack` and `kFollowThrough` too.
- Captured actions keep their order in a bounded queue (32). A captured attack
  flushes equipment first, then the next checkpoint is published and the action
  after it, anchored to that checkpoint and its epoch. A graph epoch change,
  a disconnect, or leaving the world discards captured actions.

The action is chosen from the high process's current `BGSAttackData`, the
race's entry for the graph event that started the attack:

1. `kBash`, or attack data with the bash flag, is `bash`.
2. An event containing `DualWield` is `dual`; one ending in `LeftHand` or
   `H2HLeft` is `left`. `attackPowerStartLeft` is a right-hand power attack
   toward the left, so only these suffixes count.
3. Otherwise the left-attack flag (`BGSAttackData::IsLeftAttack`) selects
   `left`, and anything else, including missing data, is `normal`.

`power` is the attack data's power flag. `attackPowerStartH2HCombo` is `dual`.
The direction comes from the event name: without the `LeftHand` or `RightHand`
suffix, a name containing `Forward` or `Sprint` is `forward`, `Back` is
`backward`, one ending in `Left` or `Right` is that side, and anything else,
including a modded event, is `standing`. `dual` and `bash` are always
`standing`. A bash found from `kBash` is a power bash only if the attack data is
bash data; data left over from a power swing does not count.

### Power attacks on the source

The player never starts a power attack directly. The attack button starts the
plain swing. If the button is still held after `AttackBlockHandler`'s
`initialPowerAttackDelay` (or `subsequentPowerAttackDelay` in a combo), the
engine sends the power event into the playing swing and replaces the attack
data, without a new edge. So while the same attack window stays active, data
that turns into a power attack is captured once more as a power attack, never
again until the next edge and never during a bash. A held attack is therefore a
plain action followed by a power action of the same hand, which keeps plain
attacks as responsive as a click.

The log lines `observed local attack state edge` and
`observed local power attack of the playing swing` show the action, power, direction, and event;
the edge line also shows the attack state it left (`previousState`).

### Receiver queue

Actions for a player are accepted only in order, with a matching epoch and a
known checkpoint, into a bounded FIFO (32). The front action waits until:

- its checkpoint has played ([Sync pipeline](sync-pipeline.md#checkpoint-playout))
  and its epoch matches the played checkpoint;
- the graph and the applied locomotion state have settled;
- no jump, landing, draw, equip, recovery, or furniture owns the graph;
- `ActorState` reports the weapon fully drawn;
- the hands have reconciled the latest equipment revision;
- no bow draw or cast plays, and a held or lowering block allows only `bash`;
- the preceding attack has completed or its swing has hit.

A queued action times out after 3 s, a dispatch is retried at most four times,
and a furniture checkpoint discards the queue. Late join, graph replacement,
respawn, and hit recovery first restore the current checkpoint; historical
attacks are never replayed.

### Catching up

A peer's replaced attack animations (for example player-only replacers) can
play faster than the vanilla NPC clips a remote actor plays, so its swings
arrive before the playing attack reaches its combo window. Chained swings
waited 0.5–1.2 s with more queued behind them, and behind power attacks of
1.5–3.3 s a queued attack reached the 3 s timeout.

- Each queued action counts how long it has been due (`dueElapsed`, from the
  pass its anchor checkpoint played).
- While an attack plays and the front action is due, the actor's weapon speed
  is scaled by `1 + 0.5 × min(due / 0.5 s, 1)`, up to 1.5×, through
  `ActorRegistry::SetAttackSpeedScale`, which the weapon speed channels apply
  ([Remote actor](remote-actor.md#graph-channels)). The vanilla behavior files
  bind the `playbackSpeed` of 110 attack clips, power and NPC variants
  included, to `weaponSpeedMult` and 24 left-hand and dual-wield clips to
  `leftWeaponSpeedMult`, so the swing and its combo window both arrive
  sooner. The scale returns to 1 as soon as nothing waits.
- A plain swing (not power, not a bash) still due after 1 s behind a playing
  attack is dropped, so the actions behind it keep pace; power attacks and
  bashes still only time out.
- Clearing the queue resets the scale; while the actor rides, the rider's scale
  is set back to 1 every pass.
- Logs: `attack catch-up started`, `attack catch-up ended` with the peak speed,
  and `dropped lagging queued attack` with the wait.

### Dispatch

The chosen event goes through the firewall bypass with `kAttackingDisabled`
cleared only for that synchronous call. The receiver does not send `moveStop`,
zero the speed, or pause translation, so Skyrim picks its walking or running
attack branch, and the swing goes on standing, walking, or running with its
source ([Graph state](locomotion.md#graph-state)). While an attack owns the
graph, jumps and equip changes wait, so they cannot cut it off. Ownership ends
when the actor's melee attack state returns to `None`, or on the bounded start
(1.25 s) and playback (4 s) fallbacks; grounded locomotion is then reasserted.

| Action | Plain event | Power event by the actor's hands |
| --- | --- | --- |
| `normal` | `attackStart` | right hand holds something: `attackPowerStart{InPlace,Forward,Backward,Left,Right}` by direction; empty: `attackPowerStartForwardH2HRightHand` |
| `left` | `attackStartLeftHand`, or `AttackStartH2HLeft` with an empty left hand | left hand holds something: `attackPowerStart{InPlace,Forward,Back,Left,Right}LeftHand`; empty: `attackPowerStartForwardH2HLeftHand` |
| `dual` | `attackStartDualWield`, falling back to `attackStart` in the same call | either hand holds something: `attackPowerStartDualWield`; both empty: `attackPowerStartH2HCombo` |
| `bash` | `bashStart` | `bashPowerStart` |

- `normal`, `left`, and `dual` chain into a playing attack whose swing has hit
  (`kHit`, `kNextAttack`, or `kFollowThrough`); the graph decides when it takes
  the event, and a rejected chain is sent again on the next pass. A vanilla
  graph accepts it after the hit and swings after `attackWinStart`, while
  MCO-style graphs, whose clips have no `attackWinStart`, never report
  `kNextAttack` or `kFollowThrough`. Only one chain waits at a time: the next
  may follow once the attack state reaches `kSwing` (or `kDraw`) again. A
  `bash` never chains.
- The actor's attack state changes while an attack is owned are logged
  (`remote attack state changed`, with the chain rejections so far), and the
  completion line counts the chains, rejections, and a chain still waiting
  for its swing.
- A power attack of the same hand as the playing network attack powers it up
  (`AttackDispatch::CanPowerUp`) unless that is a bash or already powered. It does not wait
  for the actor's attack state, which a remote actor reports well into the
  swing, so waiting would show most of the plain swing first. A graph not yet in its attack state
  rejects it and the action is retried. The attack stays owned, and its playback
  timer and attack state observation restart. A rejected power-up has no plain
  fallback, since the plain swing already plays.
- When a plain attack and its power attack are both queued before the plain one
  starts, the plain one is dropped, so the beginning is not shown twice.
- A new power attack rejected outside a combo window is sent again as the plain
  attack of its hand in the same call, including its dual fallback, and logged
  as `presentedAsPlain`. One rejected in a combo window waits for the playing
  attack to finish and then starts.
- A bash also ends on its `bashExit` annotation: a remote actor's attack state
  does not report bashes, so every bash would otherwise hold the
  1.25 s start fallback. Exits seen before the bash was dispatched are ignored.
- Every dispatched power attack is logged with its event, fallbacks, and the
  actor's stamina (`stamina=`).

### Vanilla graph

`1HM_Behavior`, which also hosts the two-handed, bow, and unarmed stances; `IsNPC`
is 1 on a remote actor:

| From | Event | Condition | To |
| --- | --- | --- | --- |
| Ready | `blockStart` | `IsNPC == 1` (another transition covers players) | Block |
| Ready | `attackStartLeftHand` | none | Attack |
| Ready | `AttackStartH2HLeft` | left hand empty, right not a one-handed weapon | Attack |
| Ready | `attackStartDualWield` | both hand types one-handed weapons (1..4) | Attack |
| Ready | `bashStart` | `IsNPC == 1`, or a bow or crossbow in the right hand | Bash |
| Block | `blockStop` | none (two variants on `iBlockState`) | Ready |
| Block | `bashStart`, `bashPowerStart` | `IsNPC == 1` | Bash |
| Bash | `bashExit` (annotation) | `iWantBlock == 1` / `0` | Block / Ready |

`bashStart` plays the whole bash; `BlockBashIntro` and `bashRelease` belong to
the failed-bash branch and are unused. The spell-in-right-hand graph
(`MRh_Shield_OR_Torch_BehaviorGraph`) enters a bash only from its block state,
which is also how the source reached it, and its left weapon graph
(`MRh_1HM_Behavior`) takes `attackStartLeftHand`.

Power attack conditions in the ready state (the sprint variants are not taken):

| Event | Condition |
| --- | --- |
| `attackPowerStart{InPlace,Forward,Backward,Left,Right}` | `iRightHandType > 0` |
| `attackPowerStart{...}LeftHand` | left hand a one-handed weapon (1..4) or a torch (11) |
| `attackPowerStartForwardH2HRightHand` | `iRightHandType == 0`, `bWantCastLeft == 0` |
| `attackPowerStartForwardH2HLeftHand` | `iLeftHandType == 0`, right not a one-handed weapon |
| `attackPowerStartH2HCombo` | both hand types 0 |
| `attackPowerStartDualWield` | both hands weapons other than two-handed, bow, staff, magic, shield, torch |
| `bashPowerStart` | none |

The attack states of `1HM_AttackBehavior` also take their hand's power attacks,
so a power attack can follow a swing in its combo window; power attack states
take no further attack. Each power machine (`AttackPowerFwdBehavior` and the
others) has an NPC and a player variant, and a remote actor plays the NPC one. A
raised block takes only some power attacks, which does not matter, because the
receiver lowers the block before any attack but a bash.

The player race's attack data (`ATKD`/`ATKE`) uses flags `2` (bash), `4`
(power), and `8` (left). Its power events are the table's, plus the sprint
variants `attackPowerStart_Sprint`, `attackPowerStart_2HMSprint`,
`attackPowerStart_2HWSprint`, and `attackPowerStart_SprintLeftHand`.

## Hand presentation

### Capture

Each pass, before equipment capture, `CombatSync::CaptureLocalHandPresentation`
reads the player. Everything is false unless the weapon is drawn:

- `bowDrawn`: a bow in the right hand and `ATTACK_STATE_ENUM` `kBowDraw`,
  `kBowAttached`, or `kBowDrawn`; `kBowReleasing` and later are a release.
  With a crossbow, the graph variable `bBowDrawn`, which the crossbow aim
  holds from `crossbowAttackStart` until the release. The attack state cannot
  tell a crossbow's aim from its reload: `ArrowAttachHandler` (ID 42857)
  writes `kBowAttached` for a crossbow loaded with bolts, and the release and
  reload clips both attach the next bolt.
- `castingLeft`/`castingRight`: a spell or scroll in that hand, or a staff
  that casts ([Staves](#staves)), and a `MagicCaster::state` from the cast
  request through release (`kUnk01` to `kUnk07`); `kNone` is a readied hand
  that is not casting. The release and dual cast fields are in
  [Spells](#spells).
- `blocking`: `Actor::IsBlocking()` without a bow or crossbow in the right hand
  (with a bow the block button zooms, and `BowZoom` sends `blockStart`). `IsBlocking()` is false while a bash plays,
  even from a held block, so during `kBash` the player's
  `iWantBlock`, which the vanilla `bashExit` uses to return to the block,
  decides instead, or `ActorState::wantBlocking` without that variable.

Fields are ORed across passes until the next checkpoint samples and clears them,
so a presentation shorter than the interval still reaches peers once. While
disconnected, `DiscardLocalCombat` resets them to the current pass's values each
pass, so the first checkpoint after connecting carries no presentation that
ended offline. A field
turning on flushes equipment first, so a new spell or bow arrives before its use.

### Receiver stage

`CombatSync::SyncHandPresentation` runs after `SyncCombat` and not while
furniture owns the actor. Each desired state is the checkpoint field while it is
drawn, grounded, and not in furniture. A new block, draw, or cast also needs
settled hands and no melee attack playing, and starts only with a stable graph:
a settled revision, no weapon transition, recovery, attack, locomotion
reassert, or bow shot, a fully drawn `WEAPON_STATE`, and the right object in the
hand. `ApplyBlock` runs before the bow and casts, and a block excludes both.
Starts and rejected events retry at most every 0.1 s. Bow and block events go
through the bypass with `kAttackingDisabled` and `kCastingDisabled` cleared only
for that call. All presentation state is cleared when the graph is invalidated.

While any presentation plays, `AnimationSync` holds the actor's current
`weaponDrawn` and `jumping` while locomotion keeps following the checkpoint, so
a sheathe or jump in the same checkpoint first ends the presentation. A normal
attack cannot start and furniture entry waits.

### Blocking

- **Raise:** `SetBlockRequest(true)` sets `ActorState::wantBlocking` and the
  graph's `iWantBlock`, then `blockStart` is sent. A rejected start clears the
  request.
- **Hold:** the request is set again every pass, so a bash's `bashExit` returns
  to the block.
- **Lower:** the request is cleared and `blockStop` sent. A playing bash rejects
  it and then exits to ready by itself. A block that rejected it is asked again
  every 0.1 s while no attack plays. It is lowered once `IsBlocking` is false, or
  on the accepted event when the graph lacks that variable. After 1.5 s,
  `blockStopInstant` drops it. A request left on the actor after a reset is
  cleared on the next pass.

### Bow and crossbow

`bowDrawn` presents both; the receiver picks the start event by the weapon in
its actor's right hand: `bowAttackStart` for a bow, `crossbowAttackStart` for a
crossbow (`HandPresentation::GetLauncher`). The draw or aim is held while the
desired state stays on; a held draw is never dropped without an exit event.
When it clears, `attackRelease` is sent. An early release is rejected until
the arrow is drawn and is retried; after 1.5 s of rejections, `attackStop`
then `bowReset` cancel instead.

- **Bow shot:** owns the graph for 0.5 s, and while the attack state still
  reports a bow attack, at most 2 s. A remote actor's `ATTACK_STATE_ENUM` does
  not follow its graph, so nothing depends on it entering the bow states.
- **Crossbow shot and reload:** on the source, the engine sends `attackStop`
  and `reloadStart` (the event of `Dawnguard.esm`'s reload idle) at the
  release clip's `arrowRelease` annotation, 0.13 s into the clip, which moves
  the graph from the release state to the reload state
  (`CrossBow_ReloadState`, about 2.5 s). The firewall blocks any the engine
  sends a remote actor, as it blocks the `reloadStart` sent when bolts are
  equipped, so the receiver sends `attackStop` then `reloadStart` itself once
  the actor's output sink sees the release clip's `arrowRelease`
  (`ActorRegistry::ConsumeArrowReleases`, cleared at the release, since the
  reload clip has its own), or 0.75 s after the release was accepted. A
  rejected reload is retried every 0.1 s until 1.5 s after the release. The
  shot owns the graph until the reload starts or that bound; the reload clip
  then plays on under ordinary locomotion, as on the source, and the next aim
  retries until the graph takes it. The log line
  `completed crossbow shot ownership` shows the actor's attack state.

### Shots

Goal: in a party, a member sees the arrows and bolts of the other members, of
the [shared enemies](shared-enemies.md), and of the
[companions](companions.md) leave the bow, fly, and land, while each still
harms only through its source's [hits](damage.md). Non-goals: arrows of players
outside the party, since only a party acts in each other's worlds; damage of
any kind by the arrow shown, objects included, which follow the source's
[destruction stages](remote-actor.md#destruction-stages).

A shot is `Multiplayer::Shot`: the projectile's direction (`pitch`, `heading`),
`power`, the share of a full draw that scales its speed, and `origin`, where it
left from the shooter's position. It is sent rather than derived from the end of
`bowDrawn`, which a cancelled draw ends too.

- **Capture:** a weapon's fire (ID 18102, SE 17693) launches its projectile
  through one call to `Projectile::Launch` (ID 44108, SE 42928), which
  `ShotCapture` detours; spells, traps' own launches, and stand-ins' arrows do
  not pass it. An NPC's launch data holds its final aim, spread included. The
  player's does not: the projectile's initialization (ID 44222), after its 3D
  has loaded, aims it from the camera (ID 44200) and adds the player's own level
  velocity to its arrow's alone (ID 44184). The same call then updates the
  projectile for the first time (ID 44122), so its `data.angle` already has the
  drop of at least one frame. The player's shots therefore wait up to 0.25 s for
  a `livingTime` above 0 and send the direction of the projectile's
  `linearVelocity` with the gravity of that time (`GetGravity` × 686.379) added
  back, and fall back to the launch data when the projectile is gone or later
  still. The origin is the launch data's for both, which the initialization
  keeps for an arrow.
- **Players:** `CombatSync::QueueLocalShots` takes the player's shots each pass
  and drops them outside a party. They are published as
  [actions](network.md#actions) after the checkpoint they are anchored to, or
  dropped when it is sheathed or in furniture. The receiver keeps them apart
  from the attacks (`RemoteState::pendingShots`, at most 8, 3 s), so a shot does
  not wait behind a swing, clears them with the attacks, and hands each to
  `ArrowPresentation` once its checkpoint has played. A stand-in that is not a
  party member's launches none.
- **Shared actors:** the shots travel with the actor's graph events
  ([Shared actors](shared-actors.md#owner)).
- **Launch:** `ArrowPresentation::Update` launches the oldest shot with the
  stand-in's own `arrowRelease` annotation
  (`ActorRegistry::ConsumeShotReleases`), which may come up to 0.5 s before the
  shot; without one, 1 s after the shot arrived. It leaves from the shot's
  `origin`, so it flies the source's path: from the stand-in's own bow it would
  fly beside it at every range, since a player's arrow leaves the first-person
  bow in first person. An offset rather than a place keeps a late one at a
  moving stand-in. It counts from the source's height
  (`ActorMovement::GetSourcePosition`), not from the stand-in's, which its
  [ground offset](locomotion.md#ground-offset) moves: that would land the arrow
  as much too low or high at every range. Weapon and ammo are the ones it holds and wears, else any
  launcher and ammo in its inventory, since a creature's suppressed AI may leave
  them unequipped; without either it launches nothing. The weapon's
  `attackSound` plays, which the weapon's fire would play: the vanilla crossbows
  have one, and a bow's sound is in its clip.
- **Harmless:** the launch has no enchantment, poison, or ammo source, and its
  `weaponDamage` is cleared, with which `Projectile::ProcessImpacts` (ID 44123,
  SE 42943) skips the hit, the damage to objects, and their events. The impact's
  art, decal, and sound stay ([Spell world isolation](#spell-world-isolation)).
  Without an ammo source, an arrow that strikes an actor is not added to its
  inventory (ID 44031).
- **Landing log:** `ArrowPresentation::LogLanding` logs where the player's
  arrows and the stand-ins' strike (`Arrow landed`, from the impact effects hook),
  so the logs of two peers show how far apart one shot landed.
- **Pickup:** activating a landed arrow reads its ammo source without a check,
  so `BGSProjectile::Activate` (vfunc 0x37, ID 17143, SE 16760) and
  `GetActivateText` (vfunc 0x4C, ID 17144, SE 16761) refuse an `ArrowProjectile`
  without one. That also holds after its shooter is gone and after a save and
  load.

### Spells

Goal: a peer sees the native cast of the source's spell: its charge, held
ready, release, or concentration loop for its casting type and delivery, a
ward, telekinesis, or ritual clip, and a dual cast. When the peer has the
spell, it also sees what the spell does when it fires, as a native NPC cast:
its self effects on the caster, and its projectiles, beams, and sprays in
flight. None of it acts on or marks the peer's world
([Spell world isolation](#spell-world-isolation)).
A [shared enemy](shared-enemies.md#stand-ins) stand-in casts through the same
path from its enemy's cast flags.

While the remote player's spells show (`[Gameplay] ShowSpellEffects`, or
always for a party member: [Hidden effects](#spell-world-isolation)), a hand
holding a fire-and-forget
or concentration `SpellItem` that the receiver has holds the receiver's own
version of that spell (a native hand),
whose own data picks the clips and whose fire runs natively. Any other spell
or scroll hand, and every hand of a vampire lord, holds a stand-in, a runtime
copy of Healing Hands (`Skyrim.esm` `0x04D3F2`) carrying the source spell's
look ([Spell look](#spell-look)) and cast shape, whose fire stays suppressed
([Isolation](#isolation)). The cast clips come from the
vanilla idle records: `StartChargeImpl` performs the hand's attack action
(`ActionLeftAttack`/`ActionRightAttack`), whose children under
`AttackMagicLeftRoot`/`AttackMagicRightRoot` test `GetCurrentCastingType`,
`GetCurrentDeliveryType`, `SpellHasKeyword` (`MagicWard`, `MagicTelekinesis`,
`RitualSpellEffect`, `RitualSpellIllusion`), and `IsDualCasting`, and send the
charge event (for example `MRh_SpellAimedStart`, `MLh_WardStart`,
`DualMagic_SpellSelfStart`, `RitualSpellStart`). `StartReadyImpl` performs the
ready action and `StartCastImpl` the release action
(`MLh_SpellRelease_Event`/`MRh_SpellRelease_Event`). So the held spell's
casting type, delivery, charge time, and effect keywords pick the clips
natively. `SpellHasKeyword` reads the keywords of the spell's effects, since
vanilla spell records carry none of their own. A two-handed (ritual) spell
casts on the left caster alone, and the left root's ritual branch tests the
right hand's keyword (`SpellHasKeyword` with hand 1), which the right hand's
spell satisfies, so the left cast plays `RitualSpellStart` or
`RitualSpellAimConcentrationStart`.

- **Capture.** Besides `castingLeft`/`castingRight`
  ([Capture](#capture)), `castReleasedLeft`/`castReleasedRight` are set while
  that caster is past `StartCast` (`kUnk04` through `kUnk07`): a
  fire-and-forget hold was released, or a concentration cast started its loop.
  `dualCasting` is the player's `Actor::IsDualCasting` while the left hand
  casts: `Actor::TryDualCast` (ID 38762) runs a dual cast, and a two-handed
  spell's cast, on the left caster. All three are ORed like the other fields.
- **Cast.** The hand's own `ActorMagicCaster` casts it, as NPC casting does:
  `SetCurrentSpell` if needed, then `RequestCastImpl`. The graph's cast events
  are not sent directly, because the magic graph emits `InterruptCast` for a
  cast its caster did not request and rejects a directly sent
  `M?h_SpellAimedConcentrationStart`. `RequestCastImpl` alone only sends
  `BeginCast*` and leaves the caster in `kNone`, so a start also moves an idle
  caster to `kUnk01`, as the engine's request does, and sets
  `bWantCastLeft`/`bWantCastRight`, which the magic graph needs to stay
  casting; the variable is set again every pass while held. A start also sets
  the caster's `kSkipCheckCast` (`SetSkipCheckCast`), so the receiver's copy of
  the source's magicka never ends a cast the source holds: the caster update
  (ID 34143) otherwise drains magicka over a fire-and-forget charge and a
  concentration cast, and interrupts a charge whose remaining cost exceeds the
  actor's magicka, and a runtime actor base has only its race's magicka, which
  a held ward drains. The engine then charges for the spell's charge time and
  readies. A concentration caster
  releases itself once ready. A native one then casts, firing from the caster
  update; a stand-in waits in `kUnk04`, because its fire is suppressed.
- **Dual cast.** A left cast with `dualCasting`, both hands holding the same
  spell, sets the high process `isDualCasting` and the caster's dual flag
  first, as `Actor::TryDualCast` and `MagicCaster::RequestCast` (ID 34401) do,
  so the attack action takes the `CastDualMagic` branch. Any other left cast
  clears both, since a graph reset can drop a cast without the
  `FinishCastImpl` that clears them.
- **Cast target.** While a hand casts a Target Actor spell, the source sends
  the checkpoint's `cast_target`: the session of the party member whose
  stand-in is the crosshair's target (`CrosshairPickData::target`, which
  `FindTargets`, ID 34410, takes for the player through ID 34457), found by
  `HitCapture::FindSession`, or none; the last one sampled since the previous
  checkpoint is kept. Each pass `CombatSync::SyncHandPresentation` resolves
  it to the local player or that member's stand-in
  (`PartyActors::Resolve`) and keeps it with `ActorRegistry::SetCastTarget`.
  The spell fire hook sets the caster's `desiredTarget` (+0x20) to it before a
  native Target Actor spell fires, empty without one: `FindTargets` aims at
  `desiredTarget`, and without one asks the actor's combat controller (ID
  34457), which a remote actor lacks, so the spell would land on nobody. The
  spell then launches its projectile at the target, and its impact applies
  the spell where [Reach](#reach) allows, such as a member's Healing Hands on
  the local player ([Damage](damage.md#heals)).
- **Release.** A fire-and-forget caster waits in `kReady` after its ready
  action. Once the checkpoint reports the hand released, the receiver does
  what `MagicCaster::StartCast` (ID 34445) does for the player's release and
  NPC combat: enters `kUnk04` and calls `StartCastImpl`. It stops setting the
  want-cast variable then. A release that arrives while the receiver still
  charges waits for its ready state, at most `kReleaseChargeWaitSeconds` (1 s),
  even after the source's cast ended, since the receiver's charge started later
  by its start's delay. The release clip's fire event reaches spell fire, which
  for a native hand fires and finishes the cast, and for a stand-in is
  suppressed by a hook that finishes the cast as native spell fire does; the
  caster returning to `kNone` ends the hand's cast without an interrupt. So
  does a fire-and-forget caster that returns to `kNone` by itself, as when the
  engine releases at once because the ready action was rejected. Whether the
  cast is fire-and-forget is read from the spell when the cast starts, since a
  native cast's finish clears the caster's `currentSpell`. After
  `kReleaseFinishFallbackSeconds` (3 s) without that, the cast is interrupted.
- **Stop.** A cast the source ended without a release, a concentration cast, or
  a hand that lost its spell is stopped: the variable is cleared and
  `InterruptCast(false)` performs the hand's interrupt action and finishes the
  cast. `FinishCast` alone would return the caster to `kNone` but leave the clip
  looping. So a charge the source cancels is cancelled.
- **Ending.** The stop or released cast completes once the caster is `kNone`
  and the hand's `IsCastingLeft` or `IsCastingRight` is false, or after 1 s; no
  new cast starts on that hand before. The last hand to stop also waits for the
  graph's `iState` to leave 10, the cast branch's tag (spell-ready locomotion
  reads 9): the graph keeps 10 briefly after both variables clear, and a
  `moveStart` sent then is taken by the exiting cast lower body, which returns
  to the standing spell-ready state, so the actor would slide until its next
  stop.
- **No repeat.** A fire-and-forget cast that ended, released or interrupted,
  while the checkpoint still reports the hand casting and released, is not
  started again; the next cast starts after a checkpoint reports the hand idle
  or casting without a release.
- While a cast is held or stopping, the registry marks cast ownership, and the
  firewall passes cast events, which the caster sends then and on later updates
  ([Remote actor](remote-actor.md#animation-firewall)): names starting with
  `MLh_`, `MRh_`, `DualMagic_`, `RitualSpell`, or a creature caster's
  `Spell_` (a flame atronach's `Spell_FireForget_LH`, `Spell_Ready`,
  `Spell_Release`, `Spell_Interrupt`), or containing `Cast`
  (`AnimationEvents::IsCastAnimationEvent`). Names are matched ignoring case:
  the left release idle sends `MLH_SpellRelease_event`.

### Staves

Goal: a peer sees the source's staff cast as it sees a spell hand's
([Spells](#spells)): the staff's charge, release, or concentration loop, and,
when the peer has the staff's enchantment, what it fires, isolated as a
native hand's. Non-goals: the staff's charge, which the source spends alone.

- **Selection.** A staff stays a weapon in its hand. Equipping an enchanted
  weapon selects its enchantment for that hand (`Actor::selectedSpells`,
  ID 38752 through `Actor::SelectSpell`, ID 38768), and the hand's caster
  casts the selection. `HasEquippedSpell` (condition function 570, ID 21554),
  which roots `AttackMagicLeftRoot` and `AttackMagicRightRoot`, accepts any
  selection but a weapon enchantment, so a staff enchantment casts from the
  staff and a sword's enchantment never does. `StaffSpell::GetSpell` is a
  held staff's selection unless it is none or a weapon enchantment.
- **Capture.** The staff is sent as its unenchanted template root
  ([Appearance and equipment](appearance-and-equipment.md#capture)), so its
  hand also carries `StaffSpell::GetSpell` as `enchantment`, with that
  enchantment's look as for a spell hand ([Spell look](#spell-look)). A staff
  that casts nothing carries neither. The cast and release fields come from
  the staff's caster as for a spell hand.
- **Resolution.** `SpellStandIn::ResolveStaff` resolves the enchantment as
  `Resolve` resolves a spell hand's spell: while the player's spells show, the
  receiver's version of a fire-and-forget or concentration staff enchantment
  casts natively; otherwise the staff casts a stand-in with that
  enchantment's look and cast shape, the sent look, or Healing Hands' look.
  A staff sent without an enchantment or a look has no spell.
- **Selection on the receiver.** Equipment reconciliation selects the
  resolved spell into the staff's hand
  ([Appearance and equipment](appearance-and-equipment.md#reconciliation)),
  since the staff the actor holds, the template root or a default outfit
  staff, selects nothing when equipped.
- **Cast.** The hand presentation treats the selection as the hand's spell
  and casts it as in [Spells](#spells). `kSkipCheckCast` also covers the
  staff's charge, which the remote actor's staff never has:
  `ActorMagicCaster::CheckCast` (ID 34145), which spell fire calls, passes at
  once while the flag is set. A stand-in's fire stays suppressed and a
  native enchantment fires natively, both as for a spell hand;
  `GameplayPolicy` classifies a staff enchantment as a spell.

### Spell look

Goal: a peer recognizes the source's spell in hand, or the spell a staff
casts, by its hand art, hand light, and hand sounds. A native hand has them as
its own; this section covers the stand-in, which also leaves out the release
and hit sounds, the projectile, the beam, and the hit effects.

The magic caster takes a hand's art (`castingArt`), light (`light`), and sounds
from the costliest effect of the hand's spell (`MagicItem::GetAVEffect`). A
stand-in is a runtime copy of Healing Hands whose effect is a runtime copy of
Healing Hands' effect with that art, light, and the draw/sheathe, charge, ready
loop, and cast loop sounds replaced; the release and hit sounds are left out.
It also carries a cast shape ([Spells](#spells)): the casting type
(concentration, or fire-and-forget for anything else, including a scroll's),
delivery, and charge time on the spell and its effect, and the keywords of all
the spell's effects on its effect. The charge time goes into the effect's
`spellmakingChargeTime` too, because `SpellItem::GetChargeTime` (ID 11496)
returns the largest of those for an auto-calculated spell such as Healing
Hands, whose effects have none, and the spell's own charge time only otherwise. Its equip slot and effect archetype stay
Healing Hands', so it equips in either hand and nothing an archetype does on
fire applies.

- **Capture.** A spell or scroll hand sends the spell's reference and, as a
  fallback, the costliest effect's casting art and casting light references
  ([Network](network.md#equipment)). An unreferenceable (dynamic) spell is sent
  without a form. If the art or light exists but cannot be referenced, neither
  is sent, since a partial look would read as a spell without that part.
- **Resolution** (`SpellStandIn::Resolve`), in order:
  1. Outside a vampire lord's hands, while the player's spells show
     ([Hidden effects](#spell-world-isolation)), the spell resolves to a
     `SpellItem` of type spell, fire-and-forget or concentration: the hand
     holds it, the receiver's version (`native`).
     `EquipmentSync::EnsureResolved` resolves the hands again when that
     differs from the value they were resolved with
     (`RemoteState::resolvedNativeSpells`), as when the setting changes or the
     player joins or leaves the party.
  2. It resolves to another `SpellItem` or a `ScrollItem`: a stand-in with its
     art, light, sounds, and cast shape, as the receiver's version, so the
     receiver's visual mods apply. A scroll keeps a stand-in because
     `EquipSpell` takes only a `SpellItem` and a scroll's cast consumes it.
  3. At least one of the art and light is sent and each sent one resolves
     (`BGSArtObject`, `TESObjectLIGH`): a stand-in with those, Healing Hands'
     sounds, and its cast shape; an unsent one is none. Many modded spells
     reuse vanilla art.
  4. Otherwise a stand-in with Healing Hands' look and shape, never Healing
     Hands itself, which would cast natively. If no stand-in can be created,
     the hand is empty.
- **Stand-ins** are created on the game thread with `DynamicForm::Create` and
  `TESForm::Copy` (`MagicItem::Copy` copies the data and effects, not the equip
  slot; `EffectSetting::Copy` neither the sounds nor the keywords), cached by
  the form IDs of the art, light, four sounds, and keywords, the casting type,
  delivery, and charge time, shared by every hand and peer with that look and
  shape, and never deleted. `Spell stand-in created` logs each one with its
  forms and shape. The stand-in's light is the look's
  [fake light](appearance-and-equipment.md#fake-lights) version.
- A spell change swaps the held spell through `EquipSpell`, like any hand swap
  ([Appearance and equipment](appearance-and-equipment.md#reconciliation)).

### Moving lower body

The lower bodies of the block (`Blocking_LowerBody_Behavior`), bow draw
(`Bow_Attack_LowerBodyBehavior`), and cast (`DefaultMagicCastingBehavior`) pick
their standing or moving start state from `iSyncIdleLocomotion`, which no
vanilla node writes, so on a remote actor a presentation started while moving
would enter the standing pose while translation continued.
The receiver holds it at the dispatched movement
([Locomotion](locomotion.md#standing-re-entry)), so the lower body starts in
the right state; later movement reaches it through ordinary locomotion events.

When a presentation ends (the bow after its shot, the block once lowered, the
cast once no hand still casts or stops), the graph returns to the base
locomotion, and a locomotion reassert sends whichever of `moveStart`,
`sneakStart`, and `SprintStart` the graph does not already hold, without
touching the stance. Without the hold the base locomotion re-enters standing,
the actor slides, and the graph then rejects the next `moveStop` until its
retries run out.

### Aim

Goal: a peer sees the source's drawn bow and aimed spells point up or down
where the source looks, and its spells and shouts strike where the source's do
([Strike point](#strike-point)). Non-goals: the pose's yaw apart from the body's
heading, and where the head looks.

The vanilla bow draw and aimed cast behaviors bend the upper body with a
`BSDirectAtModifier`, whose target comes from `BSDirectAtModifierInterface`
vfunc 1 (ID 43657, SE 42496). Its mode argument asks for a head-tracking
target (1) or an aim target (2, 3). For the player, the aim target is the
player's position plus 4000 units along Euler (`data.angle.x`, 0, heading). For
any other actor it is the aim target its movement controller holds from combat
(ID 37838), which a remote actor never has, so its aim would stay level. On foot
only an NPC's graph runs the bow's and the spells' modifier (`enable` is bound to
`IsNPC`).

- **Capture.** `MovementSync` samples the player's `data.angle.x`
  (`GetAngleX`, positive looking down), not the mount's, and
  `GetCheckpointLookPitch` publishes it as the checkpoint's `look_pitch`
  while `weaponDrawn` is set, and 0 otherwise: nothing else aims, and a
  sheathed player looking around would defeat the server's
  [idle suppression](interest-and-delivery.md#rate-classes-and-idle-suppression).
- **Receiver.** The pose interpolates the look pitch between checkpoints
  ([Sync pipeline](sync-pipeline.md#checkpoint-playout)), and each pass
  `MovementSync::SyncAim` hands it to
  `AimPresentation::SetLookPitch` for the player's own actor, never a mount.
  It is kept in the actor's `ActorRegistry` registration
  (`SetLookPitch`, `GetLookPitch`), since the modifier asks from animation
  workers.
- **Hook.** `AimPresentation`'s hook answers an aim mode for an actor whose
  registration has a look pitch with the player's formula, from the remote
  actor's heading and look pitch, but starting 91.2 units above its position:
  the modifier takes the angle from a chest bone at that height (`NPC Spine2`),
  so from the feet it would aim 1.3 degrees low. Head tracking, other actors,
  and a mount, which never has a look pitch, go to Skyrim. The modifier eases
  toward the target with a time constant of 0.33 s (`AimGainOn` 0.1), which
  shows only in the pose.

### Strike point

An NPC's projectile leaves along its graph's aim (`Actor::GetAimAngle`, ID
37930, `AimPitchCurrent`), and Skyrim aims the player's otherwise, so a stand-in
that only looks where its source looks misses what the source hits, mostly low.
The initialization of the player's projectile (ID 44200, SE 43009) raises it by
`f3PArrowTiltUpAngle` (2.5 degrees; `f1PArrowTiltUpAngle`, 2, in first person)
and turns it by up to `fAutoAimMaxDegrees3rdPerson` (1.5 degrees;
`fAutoAimMaxDegrees`, 1.2) toward the middle of the hostile actor nearest the
crosshair, or toward what the crosshair is on (ID 41248, SE 40245). Without
either, which in first person is any cast not near a hostile actor, it goes along
the view. So the source sends the point its cast would strike, and the stand-in
aims there from its own hand or mouth, wherever that is:

- **Capture.** While a hand casts or the player shouts, on foot,
  `CombatSync::SampleLocalAim` asks `AimCapture::FindStrikePoint` for each
  checkpoint: from the caster's node, along the angles Skyrim would launch at
  now, the first hit of a ray of 4096 units, or its end. A sustained cast and a
  flame go along the view, as their updates do. The ray has the layer
  (`kLineOfSight`) and the collision group of Skyrim's own crosshair pick, which
  has no result to reuse in first person. A spell that is not aimed
  (`Delivery::kAimed`) has no point. The shout's is taken first, then the right
  hand's: two hands that cast different spells share one point. It travels as
  the checkpoint's `aim_x`, `aim_y`, and `aim_z`, an offset, because it is
  needed before the stand-in fires, which no message about the source's own
  projectile could reach.
- **Receiver.** The pose interpolates the point in the world, and
  `ProjectileAim::SetPoint` keeps it in the actor's registration
  (`ActorRegistry::AimTarget`), read on the projectiles' threads. It holds the
  last one for 2 s without one, since a stand-in may fire after its source's
  cast has ended.
- **Launch.** `SpellLaunchHook` ([Spell world
  isolation](#spell-world-isolation)) gives an aimed spell's projectile the
  angles from its origin to the point (`ProjectileAim::AimLaunch`).
- **Beams and flames** read their caster's aim again in every update
  (`BeamProjectile`, ID 43749, SE 42586; `FlameProjectile`, ID 43894, SE 42727).
  A call detour in each replaces the rotation both take from ID 44212 (SE
  43021), and `ShouldUseDesiredTarget` (vfunc 0xC1) answers true for a steered
  one, without which only a race with `kSpellsAlignWithMagicNode` uses that
  rotation. A flame's answer turns false after its life of 1 s, past which true
  would keep it alive.

A point nearer than 32 units to the origin is left alone.

## Shouts and powers

Goal: a peer sees and hears the source's shout as a native NPC shout of the
same shout and word count: its charge, each word spoken and its clip, and the
release, with its breath, wave, or projectile in flight and its self effects,
such as Dragon Aspect, on the remote actor. A power the source casts applies
its self effects to the remote actor. None of it acts on the peer's world
([Spell world isolation](#spell-world-isolation)). A peer without the shout
sees Unrelenting Force of the same word count in its place.

Non-goals: shout recovery on the remote actor (the source decides when it can
shout), and a beast form's howls, which are [beast actions](#beast-actions).

### Voice state

A shout runs through the high process's `voiceState` (`RE::VOICE_STATE`,
read from 1.7.104):

- The shout key's button handler (`ShoutHandler`, ID 42430) starts the voice slot's
  shout with its first variation through the actor's shout start (ID 38804,
  SE 37850): it stores the shout and variation in the high process, enters
  `kRequest`, and requests the variation's spell from the voice caster
  (`CastingSource::kOther`). The caster's `BeginCastVoice` annotation
  (`VoiceSpellCastHandler`) enters `kStart`.
- The voice update (ID 38805) adds the frame time to `voiceTimeElapsed`. It
  leaves `kStart` at `fShoutTime1` (0.2) and `kContinue` at `fShoutTime2`
  (0.9), the player earlier once the key is up, and then reads the actor's
  shout level: for an NPC the high process's `currentShoutVariation` (ID
  38810), for the player the highest known variation while the key is held.
  Level 0 releases one word from `kStart`; any other enters `kContinue`,
  which releases that level.
- A release says the word's dialogue topic (subtypes
  `kVoicePowerStartShort`, `kVoicePowerStartLong`, `kVoicePowerEndShort`,
  `kVoicePowerEndLong`; `Skyrim.esm` `Shout01a`, `Shout01b`, `Shout02`,
  `Shout03` of the `VoicePowers` quest) through the process's say (ID 39337),
  which queues it in `queueofGreetings` while the actor is still speaking. The
  player's update always says a queued word once the actor is silent (ID 40447
  → 39338); another actor's process update does so only while it or the player
  is in combat, among cases a remote actor is never in (ID 39632). A player's
  responses are conditioned on `GetEquippedShout` (the actor's `selectedPower`,
  ID 38771, SE 37822) and on a voice type in `VoicesPlayer` (`0x068ACA`, the
  playable races' default voice types). It then performs the voice action, and starts the caster's cast, entering
  `kPrecast`. The release clip's `Voice_SpellFire_Event`
  (`VoiceSpellFireHandler`, ID 42818) fires through spell fire (ID 34407),
  enters `kPostcast`, and sets the recovery time. `kPostcast` returns to
  `kNone` once the actor is not speaking (`HighProcessData::unk467`, else an
  empty `queueofGreetings`), `kSoundFileDone` is set, the voice caster holds
  no spell, and the graph's `IsShouting` is false. `kRequest`, `kPrecast`,
  and a `kPostcast` that does not end time out at `fShoutTimeout` (8): the
  caster's `FinishCast`, then the voice reset (ID 39524, SE 38514).
- Spell fire checks the cast again in casting state 5, where the voice spell
  of a shout with `kTreatSpellsAsPowers` (ID 38812, SE 37858) fails with
  `kPowerUsed` while it is among the actor's used powers (ID 38742, SE
  37793). The fire's `ActorMagicCaster::SpellCast` (ID 34144) adds the
  shout's spells to them; the release's own cast check runs outside that
  state. A shout used today, such as Dragon Aspect, therefore speaks its
  word and plays its release clip, then fails: the fire handler resets the
  voice to `kFail`, and the next voice update to `kNone`.
- The voice idles' events are `shoutStart`, the release's
  `MT_BreathExhaleShort`, `CombatReady_BreathExhaleShort`,
  `shoutReleaseSlowTime`, or `ShoutSprint*Start`, and `shoutStop`.
- A power has no animation: the key's release fires it at once through the
  caster's cast without an animation (ID 34409, SE 33631).

### Shout and power capture

- `VoiceSync::CaptureLocalVoice` reads the player every pass. `shouting` is a
  `voiceState` from `kRequest` through `kPostcast` with a current shout;
  `shoutReleased` is `kPrecast` or `kPostcast`. `shoutFailed` is `kPrecast`
  with a fire that will fail: the current shout has `kTreatSpellsAsPowers`
  and the voice caster's spell is a used power. The words are 2 in
  `kContinue` and 1 in earlier states; once released, the released
  variation's. They are ORed, and the words maximized, until the next
  checkpoint samples them (`SampleLocalVoice`); while disconnected,
  `DiscardLocalVoice` resets them to the current pass's values, so a shout
  that ended offline is not published on connecting. A shout starting flushes
  equipment, so its shout arrives first. In a beast form nothing is captured.
- Equipment carries the voice slot's shout (`selectedPower` when it is a
  `TESShout`, [Appearance and equipment](appearance-and-equipment.md#capture)).
- A power travels as a `power` [action](network.md#actions).
  `SpellCastEventSink` queues each `TESSpellCastEvent` of the player, on any
  thread, at most 8; `QueueLocalPowers` keeps those whose spell is the voice
  slot's `selectedPower` and a power or lesser power, so a script's cast is
  not sent. `PublishLocalPowers` publishes them after the next checkpoint,
  anchored to it, unless it is in furniture or a beast form. A graph epoch
  change or a disconnect discards them.
- Logs: `Voice sync observed local shout` and
  `Voice sync observed local power cast`.

### Shout and power receiver

`VoiceSync::SyncVoice` runs after the hand presentation stage for a human
actor on foot and outside furniture; mounting, death, furniture, and a beast
form call `VoicePresentation::Release`, which interrupts a charging shout and
ends the ownership.

- **Shout.** `EquipmentSync::GetShout` resolves `shout` to a `TESShout` with
  a spell in at least one variation, else to Unrelenting Force (`Skyrim.esm`
  `0x013E07`), logged as an unresolved `shout` item. The variation is the
  highest up to the word count that has a spell, else the lowest above it.
- **Identity.** `VoiceSync::OnCheckpointPlayed` counts the source's shouts
  in `RemoteState::shoutID` on every played checkpoint, so a pass that plays
  several does not lose one: a `shouting` checkpoint after one that was not,
  or an unreleased one after a released one, starts the next shout.
- **Start.** A checkpoint `shouting` with a shout ID other than the one the
  actor last held starts a shout once the actor's
  `voiceState` is `kNone` and the actor is ready: a settled graph, no
  recovery, locomotion reassert, attack, idle, or weapon transition, not
  swimming, and the weapon fully drawn or sheathed. A dragon's stand-in in
  the air or on a perch does not wait for its weapon (`ignoresWeapon`,
  [Shared enemies](shared-enemies.md#dragons)). `ApplyShout` calls the
  shout start (ID 38804) with the shout in `selectedPower`, the voice
  ownership set, and `kCastingDisabled` cleared, at most every 0.25 s.
- **Charge.** While charging, `currentShoutVariation` follows the checkpoint's
  words. In `kStart` and `kContinue`, `voiceTimeElapsed` is set to 0 every
  pass until the source decides: a release, or two words or more in
  `kStart`. Then it is raised to `fShoutTime1` or `fShoutTime2` (read from
  the game settings), and the next voice update moves on with that level, so
  the receiver releases as the source did. A charge still undecided after
  `kChargeHoldFallbackSeconds` (2 s) moves on: the source decides within
  `fShoutTime2`.
- **Interrupt.** A checkpoint no longer `shouting` while the actor charges
  interrupts the voice caster (its interrupt action plays `shoutStop`) and
  clears the voice state, shout, variation, and elapsed time as the engine's
  reset (ID 39524) does before a release. From its release on, a shout plays
  out natively.
- **Ending.** The shout ends once `voiceState` is `kNone`, or is interrupted
  after `kShoutFallbackSeconds` (12 s), beyond the engine's own
  `fShoutTimeout` (8). A shout that ended while the source still reports it
  is not shouted again, and the next one starts even when it is already
  released. A released shout also ends, as the voice update's timeout ends
  it, once it outlasts the source's shout by `kOutlastSeconds` (1 s), or,
  outside `kPrecast`, as soon as the source starts its next shout: both are
  seen through the same playout delay. Otherwise a voice that lingers in
  `kPostcast` after its clip, caster, and sound ended would hold back the next
  shout. A release in `kPrecast` waits up to `kOutlastSeconds` for its fire. Either
  end waits until the graph's `IsShouting` is false: a shout started while
  the graph still plays the last one got no release clip and never fired.
- **Failed fire.** A `shoutFailed` checkpoint of the held shout sets the
  registry's voice fire suppression until the shout ends: the actor speaks
  its words and plays its release clip, and its fire is suppressed as a
  hidden shout's ([Isolation](#isolation)), so no effect shows that the
  source did not get.
- **Words.** The remote actor's base takes a voice type in `VoicesPlayer`
  ([Appearance and equipment](appearance-and-equipment.md#actor-base)), its
  `selectedPower` holds the shout from its start, and the dialogue hook
  passes the shout topics
  ([Remote actor](remote-actor.md#reaction-suppression)). While a shout is
  held, `SayQueuedWord` says a queued word through ID 39338 (SE 38355) once the
  actor is silent (ID 37266, SE 36277). Without it, a release within the start
  word's sound was never heard: a dragon's start word lasts 1.12 s and its
  combat releases 0.9 s after the start.
- **Hidden effects.** While the player's shouts are hidden
  (`[Gameplay] ShowShoutEffects` off, outside the party), the shout
  starts, charges, speaks its words, and plays its release clip as above,
  and its fire is suppressed ([Isolation](#isolation)); `CastPower` casts no
  power.
- **Ownership.** While a shout is held, the registry marks voice ownership:
  the firewall passes the voice events
  ([Remote actor](remote-actor.md#animation-firewall)), and the survival
  policy keeps `kCastingDisabled` clear.
- **Power.** `VoiceSync::AcceptRemoteAction` queues `power` actions, at most
  8, each dropped after 3 s. The front one waits for its checkpoint to play;
  one from another graph epoch, unresolved, or not a power or lesser power is
  dropped. `VoicePresentation::CastPower` casts it through ID 34409 on the
  voice caster, one per pass. A peer without the power sees nothing, as a
  power plays no animation.
- Logs: `Voice sync started shout`, `Voice sync said a queued shout word`,
  `Voice sync ended shout` (with
  `finished`, `interrupted`, `timed-out`, `superseded`, `outlasted`, or
  `released`), `Voice sync ending lingering shout` (the `kPostcast` end
  conditions), `Voice sync suppresses the fire of a shout that failed on its
  source`, and `Voice sync cast remote power`.
- A shared enemy's stand-in shouts through the same `ApplyShout`, from its
  enemy's states ([Shared enemies](shared-enemies.md#stand-ins)). While one
  holds voice ownership, the `IsInCombat` condition answers true for it:
  `VoicePresentation::InstallHooks` replaces the condition function in the
  `IsInCombat` script command (`SCRIPT_FUNCTION::conditionFunction`, which
  `TESConditionItem::IsTrue`, ID 29924, reads on each call) and keeps the
  previous one as the original, which answers `Actor::IsInCombat` (ID
  38562): a combat controller that has not stopped, which a stand-in never
  has. A creature's voice start idle may require combat (`DraugrVoiceStart`,
  `Skyrim.esm` `0x0C18FC`); without its start, the graph refuses the release
  idle and the shout fails unfired. A condition with a parameter, which asks
  about a combat state, is left to the original.

A shout's and a power's spells fire through spell fire as native spells, so
[spell world isolation](#spell-world-isolation) keeps them from the local
world. The magic firewall, which drops every voice power effect on a remote
actor, lets through the remote actor's own
([Remote actor](remote-actor.md#survival-and-ai-policy)).

## Beast actions

A player in a [beast form](appearance-and-equipment.md#shapeshifts) attacks,
howls, feeds, and casts through the beast's own vanilla graph, whose events
differ from the human ones. Peers replay the graph input events the source's
graph accepted, from a fixed vanilla vocabulary per graph, as the `beast`
value of an ordered `Action` ([Network](network.md#actions)). Only animations
and the sounds their clips annotate play: nothing is hit, summoned, fed on,
or drained.

### Vocabulary

`BeastActions` maps each value to one event, sent by the beasts' attack data
(race `ATKE`), IDLE records, and casts:

| Graph | Actions |
| --- | --- |
| werewolf (also the werebear) | the race's 14 attack events (`AttackStartRight`, `AttackStartLeft`, their power, side, running power, and sprinting variants, `AttackStartDual`, `AttackStartDualRunning`, `AttackStartDualSprinting`, `AttackStartBackHand`), `HowlStart`, `HowlRelease`, `HowlEnd`, `SpecialFeeding`, `pa_KillWerewolfPairedFeedingWithHuman` |
| vampire lord | `AttackStartRight`, `AttackStartLeft`, `AttackPowerStart_Right`, `AttackPowerStart_Left`, `BatSprintStart`, `batSprintStop`, `pa_KillMoveVampireLordFeedFront`, `pa_KillMoveVampireLordFeedBack`, and per hand `BeginCast*`, `M?h_SpellAimedStart`, `M?h_SpellAimedConcentrationStart`, `M?h_SpellReady_Event`, `M?h_SpellRelease_Event`, `M?h_Equipped_Event` (the interrupt idle) |

Locomotion, weapon stance, and levitation are state, not actions: the
checkpoint carries them. The werewolf's `AttackStartHowlExplode` attack data
has no transition in its graph and is left out.

### Capture

- `PlayerGraphEventHook` wraps `PlayerCharacter`'s
  `IAnimationGraphManagerHolder::NotifyAnimationGraph` (vtable 3, vfunc 1) and
  passes every accepted event to `ShapeshiftSync::ObserveLocalGraphEvent`, on
  whichever thread raised it. That returns at once unless the local form is a
  beast (an atomic the main loop sets), matches the event against the form's
  vocabulary by pooled `BSFixedString`, and queues it, at most 32.
- Each pass `QueueLocalActions` moves them to the publishing queue, cleared
  when the graph epoch changes; after the next checkpoint is published,
  `PublishLocalActions` publishes the ones of the checkpoint's form anchored to
  it, so an action never precedes its checkpoint. Leaving the world or the
  connection discards them.
- In a beast form, the human [attack capture](#capture) result is dropped.

### Receiver

`ShapeshiftSync::AgeRemoteActions` ages the queue every pass, also while the
actor respawns in the new form, and drops actions older than 3 s.
`ShapeshiftSync::SyncBeast` runs each pass for an on-foot beast actor outside
furniture:

- The front action waits for its epoch and anchor checkpoint to play. Then
  one for another graph than the played checkpoint's form is dropped; a graph
  epoch boundary drops the old epoch's.
- It waits for the actor to be ready in a form that plays its graph, then
  `ActorShapeshift::DispatchAction` sends its event past the firewall, with
  the replica policy's attacking and casting flags open for that call only, as
  for a human attack. One
  action per pass, so a burst never stacks edges in one graph update. A
  rejected event is retried at most 4 times, 0.25 s apart.
- An accepted attack (`Multiplayer::IsBeastAttack`: the werewolf attacks and
  the vampire lord's melee) owns the graph as a human attack's
  [dispatch](#dispatch) does (`AttackDispatch::Own`), so no locomotion edge is
  sent until its attack state ends, and locomotion is then reasserted. Without
  it, the werewolf graph's `CombatAttacks` state rejects `moveStart` and
  `moveStop` and holds translation.
- A beast actor runs none of the human attack queue or hand presentation.

### Levitation

The vampire lord hovers or stands, which `H2HBehavior` selects
(`Ground_State_Cam` or `LevitationBase_State`, toggled by `LevitationToggle`
through `Levitate_Start` and `Levitate_End`). The source publishes
`levitating` from its own graph's [levitation
selector](locomotion.md#beast-graphs). `ActorShapeshift::ReconcileLevitation`
reads the actor's selector every 0.1 s and, after 0.3 s of disagreement,
sends `LevitationToggle`, or `LevitationToggleMoving` while moving, as the
vampire lord's toggle idles do: at most 3 toggles per published change,
1.5 s apart. A late joiner thus starts in the source's stance.

### Vampire lord casts

The vampire lord's cast branch, like the human magic graph's, stays active
only while `bWantCastLeft` or `bWantCastRight` is set.
`ActorShapeshift::ApplyCastRequests` writes both from the checkpoint's
`castingLeft` and `castingRight` on every pass of a cast and once after it.
The relayed cast events start and stage the cast.

The actor holds stand-ins of the source's vampire lord spells, sent as
`beast_right_hand` and `beast_left_hand`
([Appearance and equipment](appearance-and-equipment.md#shapeshifts)), so
its hands show their art and light and play their hand sounds as a human
[spell look](#spell-look) does (the stand-ins' cast shape is not used: the
relayed events, not the caster, drive these casts); the magic caster attaches the art once the
hand has a selected spell, a casting art, and a magic node
(`ActorMagicCaster::CheckAttachCastingArt`, ID 34185, from its `Update`). The beam, projectile, and effects stay
behind the [isolation](#isolation) hooks.

### Mist Form and bats

Both are vanilla magic effects on the vampire lord, not graph events
(`Dawnguard.esm`): `DLC1MistformEffect` shows the hit shader
`DLC1VampireMistform01FXS` and the hit art `DLC1VampMistFormFX`, and its
scripts add `DLC1VampireMistform02FXS` and set the actor's alpha to 0.25;
`DLC1BatsEffect` shows `DLC1VampireBatsFXS` and `DLC1VampLordBatsFX`, and
the relayed `BatSprintStart` plays the dash. `Forms::ResolveBeastForms`
resolves these at `kDataLoaded`.

- The source sets `mistForm` and `bats` while an active effect of the
  player, neither inactive nor dispelled, has that base effect
  (`ShapeshiftSync::SampleLocalVampireLord`, once per checkpoint, only as a
  vampire lord).
- `ActorShapeshift::ApplyVampireLordPowers` applies the shaders
  (`ApplyEffectShader`) and art (`ApplyArtObject`) without a duration, and the
  Mist Form alpha (`Actor::SetAlpha`), when a flag rises on a ready, 3D-loaded
  vampire lord actor, and ends them when it falls. The engine owns the
  reference effects, so the end finds them again through `ProcessLists` by
  target handle and form and marks them finished. A change the actor cannot
  show yet is tried again on the next pass; a respawn starts without them.

## Active effects

Goal: a peer sees the lasting effects that show on the source player's actor
whenever it sees that actor, also as a late joiner and after either player
changes space or the actor respawns, not only after a cast the peer saw fire:
invisibility, an ethereal look, a light, and the shaders and art of a flesh
spell, a cloak, a potion, an ability, or a worn enchantment. Each is the
native effect, run by the remote actor's own magic system, and it ends when
the source's ends. Non-goals: effects with no look on another actor (a value
modifier without shaders or art, Night Eye, Muffle); a stand-in for an effect
the peer does not have, which shows nothing; hiding an invisible player's
nameplate or [player menu](ui-overlay.md#player-menu-in-the-world);
concentration effects, which last only while the cast that the
[cast replay](#spells) shows does; hostile and detrimental effects, which the
[magic firewall](remote-actor.md#survival-and-ai-policy) drops on a remote
actor; and spawned hazards, which are placed once when their effect starts.

- **Presented effects.** `SelfEffects::IsPresented`: a constant or
  fire-and-forget effect, neither hostile nor detrimental, of a self archetype
  or in `kActorScriptEffects`
  ([Spell world isolation](#spell-world-isolation)) other than `kSpawnHazard`,
  not one a sync stage owns, that shows: of archetype `kInvisibility`,
  `kLight`, or `kEtherealize`, or with a hit shader, enchant shader, hit effect
  art, or enchant effect art. Source and receiver apply the same test, each to
  its own records.
- **Capture.** `EffectSync::SyncLocalEffects` reads the player's active
  effects every `kCapturePollIntervalSeconds` (0.1 s), skipping inactive and
  dispelled ones, whatever cast them: a spell, potion, scroll, ability,
  enchantment, or another actor. Each is sent as its effect and magnitude
  rather than its item, because crafted potions and player enchantments are
  dynamic forms that cannot be referenced; a dynamic effect is skipped. One
  entry per effect, the strongest, ordered by reference, at most 32 (the rest
  are counted as skipped). A changed list is published as
  [`Effects`](network.md#effects) with a new revision, and the last one is
  republished on every new connection generation.
- **Hold.** A peer's first effects take effect at once. Later ones wait for
  the peer's playout delay (`CheckpointPlayout::GetDelay`, at most 1 s),
  because the source captures an effect after its cast fires and the peer
  plays that cast its playout delay after the checkpoint arrives, so the
  effect starts and ends with the replayed cast or attack. At most 8 wait; a
  ninth makes the oldest take effect.
- **Resolution.** Each effect resolves by its reference to the receiver's
  `EffectSetting`; one the receiver lacks or does not class as presented is
  skipped and logged. While the player's spells are hidden
  ([Hidden effects](#spell-world-isolation)) nothing resolves, so every
  applied effect is removed.
- **Application.** `EffectPresentation` keeps one runtime spell per effect, a
  copy of Candlelight (`Skyrim.esm` `0x043324`, one effect without conditions)
  whose effect entry and name are replaced by the effect's. Its casting type follows the effect's, so
  the effect runs as its record expects. A constant effect becomes an ability,
  added with `Actor::AddSpell` and ended with `RemoveSpell`; its magnitude is
  set on the shared spell before each add. A fire-and-forget effect becomes a
  self spell lasting `kTimedDurationSeconds` (24 h), cast on the actor by its
  instant caster through `CastSpellImmediate` with the source's magnitude as
  the override, and ended by dispelling that spell's active effects. The
  runtime spells are never deleted, and `IsPresentationSpell` recognizes them
  by pointer (engine assumption 12).
- **Reconciliation.** `EffectSync::SyncEffects`, once the actor is ready and
  its 3D is loaded (shaders and art attach to loaded 3D), runs when the
  resolved list changes and every `kCheckIntervalSeconds` (1 s): it removes
  applied effects the list dropped or whose magnitude changed, applies the
  missing ones, and reapplies an effect the engine ended while the list keeps
  it, as when the actor's own replayed action breaks its invisibility, at most
  `kMaximumReapplies` (3) times, one per check; a failed application counts
  as one. A new actor starts with
  nothing applied.
- **One owner.** While the player's spells show, the `AddTarget` hook drops a
  presented effect from any other source on a remote player's actor itself: a
  native spell's or power's fire, its race's abilities, and its worn
  enchantments, logging `Dropped remote actor effect that effect sync
  presents`. A [shared enemy's](shared-enemies.md#stand-ins) stand-in takes
  its enemy's effects from `SharedActorInfo` the same way, whatever the setting
  says, so the hook always drops them from its own sources. So an
  effect shows once and ends when the source's does, also when the receiver's
  copy of the spell lasts longer. The runtime spells pass the self allowlist
  as any self effect does, and the `CastSpellImmediate` hook lets them
  through.

## Isolation

Draw and cast clips natively run the release paths. These hooks keep a
registered actor from releasing anything but a native hand's spell; other
actors pass through. The arrow release hook is in `CombatIsolation`, the others
in `SpellIsolation`. The vtable hooks install on every runtime; the spell fire
entry detour is ID 34407 (SE 33629).

| Hook | Effect for a remote actor |
| --- | --- |
| `ArrowReleaseHandler::ExecuteHandler` (`arrowRelease`) | Returns handled without launching the arrow or spending ammo; `ArrowPresentation` launches a harmless one ([Shots](#shots)) |
| Spell fire (ID 34407, entry detour), from `MLh_SpellFire_Event`/`MRh_SpellFire_Event`, `Voice_SpellFire_Event`, and a casting caster's update | A native spell whose effects show (`GameplayPolicy::ShowsNativeFire`: always for a party member's and for a shared enemy's stand-in's shout, otherwise `ShowShoutEffects` for a shout's or power's spell and `ShowSpellEffects` for any other) runs the original: cost, application or launch, casting state 6 (`Remote actor native spell fire`, throttled), a Target Actor spell aimed at the source's [cast target](#spells). A stand-in, a native spell whose effects are hidden, or the voice spell of a shout under voice fire suppression ([Shouts and powers](#shout-and-power-receiver)) returns true without spending cost, applying or launching the spell, or entering casting state 6; a cast that is not concentration, running on a caster under cast or voice ownership ([Spells](#spells), [Shouts and powers](#shout-and-power-receiver)), is finished with `FinishCast`, as the skipped `FindTargets` (ID 34410) ends it. The voice caster's fire handler (ID 42818) then enters `kPostcast` as after a fired shout |
| `ActorMagicCaster::CastSpellImmediate` (vfunc 1) | Does not cast, except on the caster whose native spell fire is running on that thread (a `thread_local`), in case the fire applies a self spell through it, an [active effect](#active-effects) spell, and a [party hit's damage spell](damage.md#application) |
| `ActorMagicCaster::CheckCast` (vfunc 0xA) | Returns true with `kOK`, so magicka or the casting-disabled flag never interrupt |

The hooks tell the two apart by the caster's `currentSpell`: stand-ins are
dynamic forms, and nothing else gives a remote actor a dynamic spell, since a
dynamic spell is sent without a form and resolves to a stand-in. So the check
is `IsDynamicForm`, which needs no lock on the threads that run spell fire.

Spell fire itself is hooked, because hooking the `M?h_SpellFire_Event`
handlers does not stop the caster reaching state 6. Melee, bash, and
arrow hits are dropped by [combat isolation](remote-actor.md#combat-isolation).
The magic firewall keeps hostile and detrimental effects from local sources
off remote actors ([Remote actor](remote-actor.md#survival-and-ai-policy)),
but for those a captured hit [shows](damage.md#shown-effects).

### Spell world isolation

Goal: a native hand's spell, shout, or power shows its cast, its flight, and
its effects on the caster, and, unless it is a party member's while friendly
fire is on ([Reach](#reach)), leaves no trace in the receiver's world. Projectiles, beams, and sprays fly and vanish where they
strike, without an explosion, impact art, particles, decal, sound, or light;
a rune is never launched, and a wall
spell places no flames. Self effects that stay on the caster (a flesh spell's
shader, Candlelight, invisibility, a cloak's aura, a ward, and a hazard cast
around the caster, such as Blizzard or Circle of Protection) apply to the
remote actor. No local actor, the local player, or any object takes damage,
a hit, a stagger, an effect, a push, or destruction, except that a party
member's spell damages objects whatever friendly fire says
([Object damage](remote-actor.md#object-damage)); no creature is summoned
or reanimated, and no weapon is bound.

`SpellIsolation` drops each part where the engine applies it, so the fire,
launch, and flight stay native. A source is remote when it is a registered
actor, or a projectile, explosion, or hazard acting for one
(`SpellIsolation::FindSourceActor`): a projectile's `shooter`, an explosion's
or hazard's owner (`actorOwner`, `ownerActor`), or else the reference's
`GetActorCause`, which is a projectile's or explosion's `actorCause`.
`Hazard::SetActorCause` (ID 43966) stores its cause's actor as `ownerActor`,
so a hazard cast around the caster acts for it.

| Hook (1.7.104, SE) | Drops for a remote source |
| --- | --- |
| `MagicTarget::AddTarget` (vfunc 1) of `Character` and `PlayerCharacter` (both ID 38786, SE 37832, chained after the [magic firewall](remote-actor.md#survival-and-ai-policy)) and `NonActorMagicTarget` (vtable 1, its `MagicTarget` base at +0x10; vtable 0 is `BSExtraData`) | Any effect on another actor or an object, and on the caster itself any archetype but value modifiers (`kValueModifier`, `kDualValueModifier`, `kPeakValueModifier`, `kValueAndParts`, `kAccumulateMagnitude`), `kInvisibility`, `kLight`, `kNightEye`, `kEtherealize`, `kDisguise`, `kCloak`, `kSpawnHazard` (not for a shout or power), and the `kScript` effects in `kActorScriptEffects`, except an effect in `kIgnoredEffects`; on the caster also a presented effect from anything but its [active effect](#active-effects) spell. Returns false, as the magic firewall does |
| Projectile spell impact (ID 34412, SE 33634) `(caster, location, projectile, target, …)`, call detours in its callers: `Projectile::ProcessImpacts` (ID 44123, SE 42943), the beam, flame, and arrow impacts (ID 44206, SE 43015), and a lobber's detonation (ID 34411, SE 33633) | The spell where a projectile struck. Every impact casts through it with the shooter's own caster. This includes target-location summons |
| HitData processing (ID 38586, SE 37633) `(target, hitData)` | A hit whose `aggressor` is remote: damage, stagger, hit impulse, hit effects, `TESHitEvent`. Spell projectiles (ID 44123 + 0x269), beams (ID 44204 + 0x3AA), and explosions (ID 43849 + 0x412) reach it without the actor hit hook |
| `TaskQueueInterface::QueueUpdateDestructibleObject` (ID 36909, SE 35934), call detours in its callers: IDs 14168, 25818, 44123 (`ProcessImpacts`), and 56107 (SE 14069, 25298, 42943, 55578) | Destruction damage whose cause is a remote source, except a party member's on a reference that is not an actor ([Object damage](remote-actor.md#object-damage)), unless an applied destruction already counts it ([Destruction stages](remote-actor.md#destruction-stages)). `ProcessImpacts` passes the projectile's shooter as the cause. Every update first marks the local side's damage for [destruction stages](remote-actor.md#destruction-stages) |
| Projectile impact impulse (ID 44215, SE 43024), call detour in its only caller, `ProcessImpacts` | The push on the rigid body a projectile struck (`ScaleGameplayImpulseForce`, ID 26004, then the body's point impulse) |
| `ConeProjectile::HandleHits` (vfunc 0xBE, ID 43802, SE 42634; reached only through its vtable) | Everything a cone touches, such as Unrelenting Force or a breath shout: the push on each non-actor rigid body, which the cone applies itself (`SetLinearImpulse`/`SetAngularImpulse`, IDs 78091/78092) rather than through ID 44215, and its hits on references. Returns true, as the original does on its only exit |
| Explosion targets (ID 43849, SE 42677), call detour in its only caller, the explosion update (ID 43851, SE 42679) | Every reference the explosion found: actor cause, HitData, the enchantment, and the impulse (ID 39895). Sets `kTargetsProcessed`, as the original does first, so the update does not call it again |
| Explosion forces (ID 43850, SE 42678), call detour in the explosion update | The impulses on bodies in the radius (`SetLinearImpulse`/`SetAngularImpulse`, IDs 78091/78092). Sets `kForcesApplied`, as the original does |
| Spell projectile launch (ID 34452, SE 33672), call detours in its callers: `FindTargets` (ID 34410; SE's reaches it only through 33670) and the area and target-location casts (IDs 34450 and 34451, SE 33670 and 33671) | Returns true without launching when the current spell's projectile (`GetAVEffect`) has `kExplosionAltTrigger` and an `explosionProximity`: a rune. The callers only test the result, which the original always sets; `Projectile::Launch` (ID 44108) is not failed instead, because this caller uses the new projectile without a null check. The same hook turns a dragon stand-in's shout to its target ([Dragons](shared-enemies.md#dragons)) |
| Impact effects (ID 44213, SE 43022) `(projectile, target, impact, …)`, call detours in each caller: `ProcessImpacts` (ID 44123 + 0x407, SE 42943 + 0x410), and the beam and flame hits (ID 44205 + 0x18A, SE 43014 + 0x1EA) | The impact data set's art, particles, decal, sound, and light, the hit reference's actor cause, and the hazard an impact places (a wall's flames). The cone's own impact pass (ID 43806) also calls it, but is not detoured: a remote cone records no impacts there, because its `HandleHits` is skipped. An `ArrowProjectile`'s pass ([Shots](#shots)) |
| Explosion factory (ID 43829, SE 42657) call in the projectile update (ID 44216 + 0x3C8, SE 43025 + 0x39F, call detour) | Returns no explosion for a remote projectile, read from the creation record at +0x20, where the update stores it. A null explosion is an ordinary result there, and the projectile is killed as after one. One it lets through is remembered with its projectile's source (`GameplayPolicy::RememberSource`), which the explosion does not keep |

The explosion target and force hooks cover explosions a remote source creates
outside the projectile update, such as those of a hazard cast around the
caster. A rune's proximity detonation (ID 44217, and
`GrenadeProjectile::OnTriggerEnter`, ID 43933) is not hooked: a remote rune is
never launched, and any other remote projectile that detonates vanishes
without an explosion or a spell.

A party member's heal passes every hook above whatever friendly fire says,
onto the local player and remote actors alone ([Reach](#reach)). A party
member's spells and shouts while friendly fire is on pass every hook
above, so they act on local actors, the local player, and
objects as a local caster's would, runes, wall flames, and pushes included,
except summons and reanimations, which the `AddTarget` hook drops for every
source (`kSummonCreature`, `kReanimate`), and their scripted self effects
(below). On the local player their health damage is cut and their HitData
damage cleared, since the member's party hit carries it
([Damage](damage.md#native-spells)). The `AddTarget` hook also lets through the
damage spells that apply a member's hit onto the local player.

The local player's own spell on a member's stand-in hits it as any local spell
would, except that the HitData of a spell projectile or explosion is
neutralized as a captured melee hit's is ([Damage](damage.md#spells)).

Only spell fire and HitData processing are entry-detoured: they have eight
or more callers, which differ between runtimes (spell fire's caster update
call exists only on AE). Every other function is detoured at each of its
callers' calls, found by scanning the 1.5.97 and 1.7.104 executables for calls,
jumps, and pointers to it. `CodeDetour::WriteCalleeDetour` finds each site by
call target within the caller ([Detours](remote-actor.md#detours)), so a runtime whose
code layout differs from 1.7.104's (such as 1.6.1170) still finds them. Entry
detours are avoided because a plugin that hooks the same entry later by copying
its first bytes into a gateway copies this plugin's relative branch, which then
jumps elsewhere: PapyrusExtender does this for the impact effects at
`kDataLoaded`. Common combat and engine plugins (powerofthree's, Precision,
Valhalla Combat, MaxsuIFrame, TrueHUD, DodgeFramework, EngineFixes, Blade and
Blunt) patch calls inside spell fire and HitData processing or call them, but
none hooks their entries. Other plugins in larger load orders do: an entry
another plugin already branches away from, and an impact effects call another
plugin already detoured, are chained to that plugin's code
([Detours](remote-actor.md#detours)). Each impact effects caller carries its
call's argument setup bytes for this, the same on 1.5.97 and 1.7.104, and its
own hook instance, so each site calls on to what it called before.

Native casts depend on every detour above, but a detour can fail to install
(a prologue or call site another plugin changed), and that is only logged.
`SpellIsolation::IsolatesNativeCasts` is true only when both entry detours and
the call detour at every caller of each other function installed; the vtable
hooks cannot fail. Otherwise `InstallHooks` logs one error, every hand holds a stand-in
(`SpellStandIn::Resolve` ignores `a_allowNative`), and
`VoicePresentation::ApplyShout` and `CastPower` cast no shout or power, so a
remote actor releases nothing native.

Each hook logs `Suppressed remote spell world effect` with the path
and both form IDs, and the magic target hooks `Suppressed remote actor magic
effect` with the archetype, throttled.

The self archetypes are an allowlist rather than a list of world-changing
ones, so a modded archetype use defaults to dropped: a script effect
(`kScript`, such as Transmute), a summon, a bound weapon (equipment sync owns
the hands), telekinesis, or a transformation does nothing. A cloak's and a
spawned hazard's own spells reach targets through new `AddTarget` calls with
the remote actor or the hazard as their source, so the aura and the hazard
around the caster show while their effects are dropped. The allowlist applies to every effect
whose source is the remote actor itself, including its abilities and
equipment enchantments, except a [shared actor's](shared-actors.md#stand-in)
stand-in's abilities, whose scripted effects stay
([Shared enemies](shared-enemies.md#stand-ins)).

`kActorScriptEffects` lets through the vanilla `kScript` effects a player can
have that show and whose scripts act on the actor alone (in `Skyrim.esm`,
`Dragonborn.esm`, and USSEP): Philter of the Phantom's `AbGhostPotionEffect`
(`Skyrim.esm` `0x103647`), Shadowcloak of Nocturnal's shader effect, the
Blades potion's and the home-cooked meal's shader effects, and the Black Book
powers and abilities, the Tree Stone power, and the Apocrypha reward effect
(`magicSoundPlayIntroOutro`). Each entry must still be of `kScript`, so
a mod that changes its archetype falls back to the archetype allowlist.

A shout's or power's spawned hazard is dropped too
(`SelfEffects::IsSelfContained`), because the vanilla ones run scripts on the
caster that change the world: Storm Call's set the weather
(`magicSetWeatherScript`) and place lightning activators
(`magicProjectileStormScript`), and the Wind Stone power's places an activator
(`magicPlaceActivatorScript`). `kIgnoredEffects` drops effects whose scripts
reach past the caster: Become Ethereal's `VoiceMakeEthereal` (`Skyrim.esm`
`0x064D68`) runs `magicImodScript`, whose image space modifiers apply to the
local screen whichever actor has the effect. The engine's own `imageSpaceMod`
is triggered only for an effect on the player (ID 34144). The other vanilla
shout and power self effects the allowlist passes act on the caster alone:
Mist Form's alpha, Dragon Aspect's armor art
(`DLC2DragonbornAspectArtSCRIPT`, kept by
[equipment reconciliation](appearance-and-equipment.md#reconciliation)) and
shaders, and sounds. Slow Time's, Aura Whisper's, and Subterfuge's
`magicImodScript` effects are of archetypes the allowlist already drops.

### Reach

Goal: other players' spells and shouts leave the local world untouched,
except a party member's while friendly fire is on, which act on the local
player, on objects, and on local actors hostile to the local player as a local
caster's would, so party members fight together with their spells' full
effects, and a party member's heal, which acts on the local player whatever
friendly fire says, since it governs harm alone; each player decides whether
remote spell and shout effects show.
Non-goals: a setting for the reach, since a member's reach follows friendly
fire and nothing else needs it (the former `IsolateSpellEffects` and
`IsolateShoutEffects` were removed for that); a member's spells that reach the
local player alone; a member's spells on local actors that are not the local
player's enemies, such as followers and townspeople, harmful or beneficial,
so a member cannot hurt or provoke them, and its heals on any local actor; remote weapon attacks that land on an actor, which
[combat isolation](remote-actor.md#combat-isolation) always drops; and impact
effects shown for an isolated spell's projectile.

`GameplayPolicy` holds the `[Gameplay]` values
([Configuration](configuration.md#gameplay)) in atomics that `Update` writes
first in `SyncCoordinator::OnFrame` after the configuration revision changes,
so the hooks read them on any thread and a change applies from the next pass.

- **Source.** `GameplayPolicy::Classify` names what a remote effect or hit
  comes from. A magic item is a heal for a spell, staff, or scroll with a heal
  effect (`IsHealEffect`: a plain or dual value modifier on health, neither
  hostile nor detrimental) and no hostile or detrimental effect (`IsHeal`); a
  shout for a voice power, power, or lesser
  power; an attack for an enchantment or a poison (a weapon's, ammunition's,
  or exploding ammunition's explosion's); a spell otherwise, including a
  staff's enchantment, a scroll, and an ability. An arrow or bolt projectile
  is an attack; any other projectile goes by its `spell`. An explosion is an
  attack with a `weaponSource`, else what its projectile was (the last 64
  explosions of remote projectiles, by handle), else goes by its `magicCaster`'s
  current spell. A remote actor as a reference is an attack (a melee hit's
  destruction); a hazard and anything else is a spell. A HitData goes by its
  `sourceRef`, the projectile or explosion, and without one is an attack when
  it has a `weapon` or the melee or bash flag, else a spell.
- **Reach.** `MayAffectWorld(source, actor)` is true for a party member's
  remote actor (`ActorRegistry::IsPartyMember`): for a heal, and for any
  other spell or shout while it is one of `HitCapture`'s damage targets, the
  party members' stand-ins while friendly fire is on
  ([Damage](damage.md#capture)). A [shared enemy's](shared-enemies.md#hits)
  stand-in, also a damage target, reaches with its shouts and powers alone. It
  is never true for an attack, so a weapon's enchantment or poison and an arrow reach the
  local player only through the member's hit. The remote actor is the
  source's as [Spell world isolation](#spell-world-isolation) finds it
  (`SpellIsolation::GetRemoteSourceActor`), a HitData's `aggressor`, or the
  rune launch's caster.
- **Target.** `MayReach(source, caster, target)` passes a heal on the local player and
  remote actors alone, a stand-in for show only, since its health follows its
  member's. Anything else it passes on the local player, objects, and remote
  actors, and on a local actor only while `Actor::IsHostileToActor` (ID 37537)
  holds for it against the local player and it is not an enemy the local
  player shares as a party leader (`HitCapture::IsSharedEnemy`), which the
  member's hit already damages ([Shared enemies](shared-enemies.md#hits)). That also holds for an actor whose
  combat group targets the player, so a neutral actor the player fights is
  reached until the fight ends. It is read at each application, not cached.
  Whatever the source, a shared enemy's stand-in reaches no actor but the
  local player and its [companions](companions.md#hits): the enemy's allies and the
  party's stand-ins take its shout in their own worlds. A companion's stand-in
  reaches nothing.
  `AddTarget` on anything but the caster, HitData processing, the actor hit
  ([Combat isolation](remote-actor.md#combat-isolation)), and the impact
  effects drop a world-reaching source's effect, hit, or impact on a target
  it refuses. An explosion's targets pass applies its hits and enchantment
  through those hooks; `ExplosionTargetsHook` keeps the explosion's source on
  its thread for the pass, so the `KnockExplosion` hook drops the knock of a
  refused actor
  (`SpellIsolation::MayKnock`, path `ExplosionKnock`). The projectile spell
  impact is not gated by target, so an area spell striking a non-enemy still
  reaches enemies in its area.
- **Hooks.** The `SpellIsolation` hooks (`AddTarget` on anything but the
  caster, the projectile spell impact, HitData processing, destructible
  damage, impact effects, impact impulse, cone hits, explosion targets and
  forces, the rune launch, the explosion factory) drop what `MayAffectWorld`
  refuses for their source; the destructible damage hook first passes a party
  member's damage to an object ([Object damage](remote-actor.md#object-damage)).
  On the caster, `AddTarget` passes a self-contained effect as above and, while
  its source may affect the world, any other effect except two kinds. One is
  those a sync stage owns: bound weapons (equipment), werewolf and vampire
  lord transformations (shapeshifts), and `kIgnoredEffects`. The other is
  scripted ones (`SelfEffects::IsScripted`), whose scripts on the stand-in
  could change the local world or the local player: a `kScript` effect
  outside `kActorScriptEffects`, such as Transmute, and a shout's or power's
  spawned hazard, such as Storm Call's weather. HitData processing always
  drops a remote aggressor's hit on a remote actor.
- **Hidden effects.** The `[Gameplay]` show settings apply to remote players
  outside the local player's party; a party member's spells and shouts always
  show, whatever the settings and friendly fire, so in a party nothing is
  hidden, and so do a shared enemy's stand-in's shouts ([Shared
  enemies](shared-enemies.md#stand-ins)), which are not a player's, and a
  member's [companion's](companions.md) spells and shouts.
  `SyncCoordinator::SyncPeer` marks each peer's actor every pass
  (`ActorRegistry::SetPartyMember`, also kept on `RemoteActor::partyMember` for
  its next registration), and `GameplayPolicy::ShowsSpellEffects` and
  `ShowsShoutEffects` take the actor or its membership. For anyone else,
  `ShowSpellEffects` off makes every hand a stand-in ([Spell
  look](#spell-look)), the spell fire hook suppresses a native hand's fire until
  the hands are resolved again, and no [active effect](#active-effects) is
  applied; `ShowShoutEffects` off suppresses a shout's fire and casts no power
  ([Shout and power receiver](#shout-and-power-receiver)).

Native casts still need every detour (`IsolatesNativeCasts`), whatever the
reach, since the stand-in suppression and the cast finish live
in the same hooks.

## Engine assumptions

Not confirmed in game. Engine IDs were read from the 1.7.104 disassembly and,
where an SE ID is named, matched against 1.5.97.

Attacks and hand presentation:

1. `high->attackData` holds the starting attack's data when the attack state
   first changes, and turns into the power data within the same window, for
   every hand, dual, unarmed, and sprint attack. A chained held swing is a new
   edge with plain data followed by power data.
2. The attack state enters `kBash` for shield, weapon, torch, bow, and power
   bashes. `iWantBlock` stays 1 during a bash from a held block and 0 otherwise.
3. `IsBlocking()` is true for the whole hold and false during a bow zoom. A
   remote actor accepts `blockStart` for shields, one- and two-handed weapons,
   torches, and fists, its block follows walking and running, and its
   `IsBlocking` variable follows the block state.
4. `bashStart` from a raised block returns to the block with `wantBlocking` and
   `iWantBlock` set; a bow bash plays from ready; the output sink sees `bashExit`
   for every bash (`Observed actor bash exit marker`).
5. `attackStartLeftHand`, `AttackStartH2HLeft`, `attackStartDualWield`, and every
   power event are accepted with matching hands, including a left weapon with a
   spell in the right hand, standing and moving, chain in the combo window, and
   play the NPC variant (`poweredUpPlayingAttack=true` for power-ups).
   A remote actor's vanilla NPC graph holds an `attackStart` sent at `kHit`
   until `attackWinStart` instead of cutting the swing short, and an MCO-style
   graph rejects it outside its combo window and swings when it accepts it.
6. A power attack's attack state returns to `kNone` before the 4 s fallback, an
   actor without stamina still plays it, a power bash returns to the block, the
   forward power attack stands in acceptably for a sprinting one, and the clip's
   own motion does not fight the network translation during a lunge.
7. `MagicCaster::state` is `kNone` while a spell hand is readied and stays in
   `kUnk01..kUnk07` for the whole hold of concentration and fire-and-forget
   spells (`observed local hand presentation`), in `kUnk04..kUnk07` from a
   fire-and-forget release or a concentration loop's start until the cast
   ends, and the player's `IsDualCasting` stays true for a dual cast's hold.
8. `UnequipSpell` empties only the given hand and lowers it through
   `ActionForceEquip` (`WeapOutRightReplaceForceEquip`, `WeapSoloEquip`, or
   `Magic_Solo_Equip`). `DrawWeaponMagicHands(true)` readies spell hands without
   other blocked `Magic*` or `M?h_*` events.
9. The cast works from the left hand and while walking or running. A stand-in
   shows no beam or heal; if one appears, extend suppression to
   `MagicCaster::FindTargets`.
10. The graph takes `attackRelease` and locomotion events during a draw, the
    release clip ends within 0.5 s, `ArrowReleaseHandler` is the only launch path,
    and the release clip's own annotations still remove the nocked arrow.
    A remote actor's attack state, `kBowReleasing` when a crossbow's reload
    starts, returns to `kNone` before a later bash, which
    `AttackDispatch::CanStart` requires.
11. The hand art (ID 38784 via `GetAVEffect`), light
    (`ActorMagicCaster::CheckAttachCastingArt`), and sounds
    (`ActorMagicCaster::PrepareSound`, ID 34438) come only from the selected
    spell's `GetAVEffect` so a stand-in shows the source's
    look, and swapping stand-ins on a drawn hand replaces the art and light.
12. The runtime stand-in forms stay valid across save loads, as runtime actor
    bases do ([Appearance and equipment](appearance-and-equipment.md#actor-base)),
    but not their form IDs: the load gives a runtime form whose ID a record of
    the save uses a new one (ID 35588, called by the load at IDs 35566, 35600,
    and 35604). A runtime form kept across loads is therefore recognized by its
    pointer.
13. Setting the high process `isDualCasting` and the caster's dual flag before
    `RequestCastImpl` plays the `DualMagic_*` charge, release, and loop clips with
    both hands' art while the right caster stays idle, as on the source.

Native hands ([Spells](#spells)):

14. `EquipSpell` equips a remote actor's own `SpellItem` in the requested hand
    slot as it does a stand-in, a ritual spell (both-hands equip slot) in both,
    and the caster then attaches its hand art and light.
15. A remote actor's native spell fire, with no combat target, launches an
    aimed or concentration spell's projectile or beam, which
    [strike points](#strike-point) aim, applies a self spell to the actor, and finishes a fire-and-forget
    cast through `FindTargets`, so the cast state machine ends as with a
    stand-in. A concentration cast keeps firing at zero magicka, because
    `CheckCast` reports `kOK`.
16. `kSkipCheckCast`, set before `RequestCastImpl`, lasts until the cast's
    `FinishCastImpl` or `InterruptCastImpl` (IDs 34141, 34140) and makes the
    caster update (ID 34143) skip its magicka drain and charge interrupt
    (the SE caster is assumed to match). No other magicka
    check outside `CheckCast` ends a remote cast.

[Beast actions](#beast-actions):

17. Every vocabulary event reaches the player's graph through the holder's
    vfunc 1, called virtually, including the attack data events, idles
    (feeding, howls, bats, casts), and casts; the string pool folds case, so
    `attackStartRight` and `AttackStartRight` are one pooled string.
18. A remote beast accepts each event at the time its source's graph did:
    attacks once its claws are drawn, howls and feeding from the stance the
    source used. A paired feeding clip plays alone without the victim.
19. A shader or art applied without a duration stays until marked finished,
    follows the actor, and `SetAlpha` holds while the engine updates the
    actor; neither passes the remote actor's magic firewall, which only
    stops active effects.

[Spell world isolation](#spell-world-isolation):

20. A remote actor's touch spell and every spell a cloak or hazard applies
    reach `MagicTarget::AddTarget` with the remote actor, or a reference whose
    actor cause is the remote actor, as `AddTargetData::caster`.
21. Every spell, hit, impulse, and destruction a remote projectile or
    explosion causes passes through one of the hooked functions; in
    particular, a spell projectile's hit on an object reaches scripts
    (`OnHit`, `OnMagicEffectApply`) only through the spell impact (ID 34412)
    and `AddTarget`.
22. Every impact visual and impact-placed hazard of a projectile comes from
    the impact effects (ID 44213), and every explosion of a projectile from
    the projectile update's factory call (ID 44216), for missiles,
    lobbers, beams, flames, cones, and barriers. A cone records its impacts
    (`AddImpact`, vfunc 0xBD) only from its `HandleHits`, so a remote cone's
    impact pass (ID 43806) has nothing to process. A hazard cast around the
    caster (`kSpawnHazard`), and the projectiles and explosions it launches,
    such as a blizzard's, carry the remote actor as `ownerActor` or actor
    cause.
23. The spell projectile launch (ID 34452) is the only path that launches a
    rune for a remote actor's cast, and returning true without a projectile
    ends a fire-and-forget target-location cast as a launch does.

[Shouts and powers](#shouts-and-powers):

24. A remote actor's high process runs the voice update every frame, adding
    the frame time to `voiceTimeElapsed` before it compares it, so a value
    written on the main loop holds or ends the charge; its graph takes the
    voice idles' events and sends `BeginCastVoice` and
    `Voice_SpellFire_Event` to its voice caster.
25. A remote actor with a `VoicesPlayer` voice type and the shout in
    `selectedPower` speaks the shout topics through the dialogue response hook
    (ID 39643), with the voice files of that voice type, and the shout start
    succeeds while the actor is not staggered.
26. `TESSpellCastEvent` is sent for a power the shout key casts, from spell
    fire through ID 34409, and the player casts the voice slot's power only
    with the shout key.
27. A power cast through ID 34409 without a target applies a self power to
    the remote actor and fires an aimed one along its facing.

[Reach](#reach):

28. The voice fire handler (ID 42818) runs spell fire on the voice caster in
    `kPrecast` and enters `kPostcast` (ID 39526) when it returns true, resets
    the voice (ID 39524) when it returns false.
29. A ranged hit's HitData `sourceRef` is its projectile or explosion, an
    explosion from exploding ammunition keeps the `weaponSource`. An explosion
    of a projectile keeps neither the projectile nor its spell: its constructor
    (ID 43827, SE 42655) gives it a `magicCaster` of its own, which holds at most
    the explosion's enchantment (checked by disassembly).
30. `Actor::IsHostileToActor` against the local player is true for every
    actor that would attack the player, including one the player's crime or
    attack turned on it and one whose combat group (ID 38571) targets the
    player, and false for followers and neutral actors, also when called from
    a projectile, explosion, or magic thread. A remote explosion's knock of a
    living target reaches `KnockExplosion` directly from its targets pass
    (ID 43849 + 0x5A3) on the pass's thread.

[Active effects](#active-effects) (SE behavior not checked):

31. `Actor::AddSpell` (ID 38716, SE 37771) applies a permanent spell (an
    ability, disease, or addiction, ID 11290) through ID 34464, which runs the
    instant caster's `FindTargets` (ID 34410) without `CastSpellImmediate`, so
    an ability reaches `AddTarget` with the actor as caster and target.
32. `ActorMagicCaster::CastSpellImmediate` (ID 34404) stores its magnitude
    override at caster `+0x3C` while it runs `FindTargets` and then clears it.
33. An effect in a runtime ability or self spell looks as when its own item
    applies it: invisibility's refraction, a light, a shader for as long as
    the effect with `kFXPersist`, and its art. An ability's effect lasts until
    `RemoveSpell`, and dispelling a timed effect removes its shader and art.
34. `MagicItem::Copy` gives the copy its own effect entries, as the
    [spell stand-ins](#spell-look) also rely on.

[Aim](#aim):

35. The vanilla bow draw and aimed cast behaviors take their aim from a
    `BSDirectAtModifier` in modes 2 and 3, and the player's `data.angle.x`
    follows the camera's pitch in third person while the weapon is drawn.

[Staves](#staves):

36. Nothing replaces a selection on a remote actor's weapon hand but its
    equipment changes; reconciliation would select it again at its next
    check.

[Spells](#spells), cast target:

37. `FindTargets` (ID 34410) reads `MagicCaster::desiredTarget` for a Target
    Actor spell when the spell fires, nothing clears it between the spell fire
    hook and that read, and its projectile (`HealFakeProjectile` for the
    vanilla heals) applies the spell through the projectile spell impact
    (ID 34412) when it strikes the target.

[Shots](#shots):

38. A stand-in's launched arrow does not strike its own shooter, and the
    projectile manager first updates it after the pass that launched it, so the
    `weaponDamage` and `power` written right after the launch are what its
    flight and impact read.
39. The player's arrow keeps its launch velocity but for gravity until its shot
    is read, which its `livingTime` measures (IDs 44122 and 44197, checked by
    disassembly on 1.7.104 and 1.5.97).

[Strike point](#strike-point):

40. The player's magic node, `PlayerCharacter::autoAimActor`, and
    `bulletAutoAim` (the crosshair's hit, zero in first person) hold, in the
    sync pass, what the spell launch and the projectile's initialization of the
    same frame would read. The rules were read by disassembly on 1.7.104.
41. A ray with the crosshair pick's filter passes the player and stops at
    actors, stand-ins included.

## Acceptance criteria

1. A remote actor converges to the source's drawn or sheathed stance without
   local combat AI or local attack events, also when stance packets are dropped.
   A graph rebuild restores the stance before any queued action is dispatchable.
2. Every locally accepted swing, bash, and power attack plays once on peers in
   the source's order, with the same hand, power, and direction, standing or
   moving; one the peer's graph cannot play shows the plain attack of that hand.
3. An attack waits for jump, landing, and draw completion and cannot interrupt
   them; a later jump, equip, or attack does not interrupt an accepted attack.
   Moving actors keep locomotion and translation while attacking.
4. Blocking with a shield, a weapon, a torch, or fists raises the block for as
   long as the source holds it; a bash from a held block returns to it; a swing
   right after lowering plays after the block is lowered. A bow zoom is not a
   block.
5. Drawing, holding, and releasing a bow plays the same on peers with the
   source's arrows in the quiver, and aiming, holding, and shooting a
   crossbow plays its aim, release, and reload; no ammo is spent. In a party,
   each shot of a member, a shared enemy, or a companion shows one arrow or bolt
   leaving with the release along the source's aim, slower from a partial draw
   and none for a cancelled one. It lands with its impact's sound and decal,
   harms no actor or object, and cannot be picked up. Outside a party none is
   seen.
6. A spell or scroll hand shows the source spell's hand art and light while
   drawn and plays its draw, charge, and loop sounds; a peer without the spell
   shows its art and light if it has those, and Healing Hands' look otherwise.
7. A cast plays the source spell's native clips in that hand: a
   fire-and-forget spell charges, holds ready for as long as the source holds
   it, and plays its release when the source releases; a charge the source
   cancels is cancelled; a concentration spell loops for as long as the source
   casts; self, aimed, ward, telekinesis, ritual, and dual casts play their own
   clips. A peer without the spell plays Healing Hands' cast, and no
   projectile, beam, effect, or release sound appears; a peer with it sees the
   spell's native release, self effects, and projectiles, beams, and sprays
   in flight, which vanish where they strike.
8. Sheathing, jumping, or sitting ends a draw, cast, or block first. A late
   joiner sees an ongoing draw, cast, or block.
9. Except for a party member's spells and shouts while friendly fire is on
   on the local player, objects, and local actors hostile to the local player
   or fighting them, and its heals on the local player whatever friendly fire
   says ([Reach](#reach)), and a party member's spells damaging objects
   whatever friendly fire says
   ([Object damage](remote-actor.md#object-damage)), nothing is hit,
   staggered, damaged, pushed, or destroyed, and no local actor, object, or the local player receives an
   effect, including from a
   native hand's projectiles, beams, sprays, cloaks, and hazards. A native
   projectile leaves no explosion, impact effect, decal, or wall flames, and a
   rune is not launched. A native summon, reanimation, bound weapon, or
   scripted effect does nothing.
10. A werewolf or werebear peer's claw swings, power, side, running, and
    sprinting attacks, howls, and feeding play on its remote actor in order;
    a vampire lord peer's melee attacks, bats, feeding, and casts play too, and
    its actor hovers or stands as the source does, including for a late
    joiner. Its Mist Form shows the mist and a faded body for as long as the
    source's lasts, and its bats show the swarm for the dash.
11. A shout plays on peers with the source's shout and word count: the charge
    for as long as the source charges, each word spoken, the release clip, its
    breath, wave, or projectile in flight, and its self effects on the actor.
    A charge the source drops is interrupted. A peer without the shout sees
    Unrelenting Force of that many words. A cast power applies its self
    effects to the actor. No shout or power changes the peer's weather,
    time, or screen, staggers, pushes, or affects a local actor or object, or
    summons anything. Dragon Aspect's armor art stays on the actor for as long
    as the effect lasts.
12. A staff cast plays on peers as a spell cast of the staff's enchantment,
    from the staff in that hand: its charge, hold, release, or loop, its hand
    art and light, and, for a peer with the enchantment, its projectiles,
    beams, and sprays in flight, isolated as in 9. A peer without it sees the
    cast with the enchantment's look or Healing Hands'. A staff that casts
    nothing and any other weapon never cast.
13. A bow drawn or a spell aimed while the source looks up or down points
    the same way on peers, follows as the source looks around, and returns
    level when the source looks level. Looking around with the weapon
    sheathed while standing still sends no checkpoints. An aimed spell, staff, or
    shout strikes within a few units of where the source's does, at any range up
    to 4096 units, in first and third person, also while the source turns or
    looks up and down.
14. A peer that sees the source's actor sees the source's invisibility,
    ethereal look, light, and the shaders and art of its flesh spells,
    cloaks, potions, abilities, and worn enchantments, once each and for as
    long as the source's last: also as a late joiner, after either player
    changes space, and after the actor respawns. An effect ends on peers when
    the source's ends, including invisibility that an attack breaks. A peer
    without the effect shows nothing for it, and `ShowSpellEffects` off shows
    none for a player outside the party.
15. A party member's Healing Hands or Heal Other aimed at the local player's
    stand-in lands on the local player with its native projectile and shader,
    and one aimed at another member's stand-in shows on that member's actor,
    whatever friendly fire says; aimed at anything else it lands on nobody in
    the local world.

## Known limitations

- Shouts whose effects are scripts, summons, or world changes show only
  the shout itself: Storm Call's storm and lightning, Clear Skies, Slow Time,
  Whirlwind Sprint's dash (the actor follows the source's checkpoints
  instead), Aura Whisper, Kyne's Peace, Animal Allegiance, Call Dragon, Call
  of Valor, and Throw Voice.
- The shouted words are the voice of the actor's race and sex, or the
  even-toned voice of its sex, not the source's: voice types are not
  synchronized.
- A remote Become Ethereal shows no ethereal look
  ([Spell world isolation](#spell-world-isolation)). A modded self effect
  whose script acts on the local player, such as its screen, is not in
  `kIgnoredEffects` and still runs.
- A power the peer does not have shows nothing.
- A staff whose enchantment is dynamic, as a mod may create, casts nothing
  on peers unless its look can be referenced, and then casts a stand-in.
- A lasting look made by a script, such as Dragon Aspect's armor or Mist
  Form's alpha, or by an archetype outside the self allowlist and
  `kActorScriptEffects` shows only from a cast the peer sees, not as an
  [active effect](#active-effects).
- An active effect applied from state, for a late joiner or a respawned
  actor, starts again: its shader's fade-in and its sounds play then, and its
  remaining duration is not shown.
- Turning `ShowSpellEffects` on keeps the presented effects that the remote
  actor's own abilities and enchantments added while it was off, beside the
  applied copies, until the actor respawns.
- An ability the engine reapplies by itself takes the magnitude last set on
  its shared runtime spell, which may be another peer's; no look depends on
  it.
- A riding source's casts, aim, shouts, and powers are not shown: hand
  presentation, the look pitch, and the voice stage apply only to an actor on
  foot.
- A native hand's spell, a shout, and an arrow go to where the source's target
  stood, so one that moves may be missed by as far as it went since: the
  playout delay of what the source aimed at, and that of the source.
- What a native hand's spell strikes shows nothing, unless it is a party member's
  while friendly fire is on, and its hit art and shaders on local targets do not
  show, since its effects never attach there.
- An arrow or a bolt whose projectile's speed or gravity a mod changes for one of
  the two players drops differently on the way. One shot on the move keeps its
  direction, but not the few percent of speed the player's own adds or takes.
- A mounted source's arrow leaves from the rider's local height, its mount's
  ground offset included.
- A remote actor's self effects with an archetype outside the allowlist
  ([Spell world isolation](#spell-world-isolation)) do not show at all, and
  scripts attached to an allowed self effect still run on the remote actor.
- Non-goals: showing a peer's reanimated thralls or bound weapons, or the summons
  of a player outside the party. Each would be a local actor or item with its own
  synchronization; a summon or thrall cast here would be a local actor under the
  stand-in's command, not the peer's creature, so none is created, also for a
  party member whose spells reach the local world. A party member's summons show
  as its [companions](companions.md).
- A local enemy a party member's spells or shouts harm never turns hostile to
  the stand-in: [combat isolation](remote-actor.md#combat-isolation) keeps its
  hostility hooks whatever the reach.
- A party member's spells and shouts change the local world (local enemies'
  health and deaths, pushed clutter, runes, wall flames), which the member
  does not see: worlds stay unsynchronized. Whether an actor is an enemy is
  each player's own world's answer, so a member may strike an actor that is
  hostile to the member but untouched on a peer.
- A member's explosion or projectile still pushes the dead body of a local
  actor that is not the player's enemy, as it pushes clutter: the targets
  pass's impulse on a dead actor is not gated.
- A native hand's light is the spell's own, not its
  [fake light](appearance-and-equipment.md#fake-lights) version, so a spell
  whose hand light casts shadows takes a shadow-casting light slot.
- Scrolls and a vampire lord's spells keep stand-ins: their casts show no
  effects.
- A peer without the spell plays Healing Hands' cast clips and sounds with the
  fallback art: the wire carries no cast shape.
- A fire-and-forget release that the receiver's charge cannot reach within
  `kReleaseChargeWaitSeconds` shows as a cancelled charge. A second
  fire-and-forget cast started so soon after a release that no checkpoint sees
  the hand idle or charging in between is not shown.
- A spell whose casting type or delivery differs between the source's and the
  receiver's plugins plays the receiver's version's clips.
- Shield charge (`BlockBashSprint`), block hit
  reactions, bash failures, sprint power attacks as their own animation (they
  start from idle records with perk conditions,
  `AttackRightForwardSprinting_2hand` and its children, which the action stream
  does not replicate), and creature attacks are not replicated. Kill moves
  show through [pose windows](remote-actor.md#source-window), not the action
  stream.
- Beast actions are animations only: a howl's fear or summon, Raise Dead's
  thrall, Vampiric Grip, the drain beam, and the feeding victim are not
  shown. A vampire lord's spell hands show the spell's hand look, not its
  casting type or delivery. Werewolf and vampire lord kill moves are not
  relayed.
- The source is invisible inside its bats (`DLC1BatsInvisEffect`); the remote
  vampire lord stays visible inside the swarm: fading the actor is expected to
  fade the bat art attached to its 3D as well. Mist Form's start and end sounds,
  image space, and end shader, and the bats' reform shaders, come from the
  effects' scripts and are not shown.
- A cancelled bow draw or crossbow aim shows as a release, without an arrow.
- A [shot](#shots) starts at the stand-in's bow, not the source's, in another
  world, so it may land elsewhere or be stopped by an actor only this world has.
  Its source's hit comes on its own and may show before the arrow arrives.
- A stand-in's arrow shows no blood or impact sound on an actor, stays attached
  to it, and does not push clutter. The noise of its landing is its shooter's,
  so nearby NPCs may look for it.
- Explosive ammunition vanishes where it strikes, without its explosion.
- A mounted member's shots are not shown, since its stand-in draws no bow while
  riding ([Mounts](native-interactions.md#mounts)).
- Arrows a mod launches past the weapon's fire, such as extra arrows of a
  multishot perk, are not shown.
- A crossbow shot always shows the reload, also the source's last bolt,
  after which the source's graph stays in its release state.
- A replacer clip that swings again after a hit in a plain attack is captured
  as a chained attack, and a chained replacer swing that writes `kSwing`
  without a hit in between, with no pass seeing `kDraw`, is not captured.
- A graph that accepts an attack event and never swings it suppresses the
  capture of later accepted events until a swing; that swing is then captured
  once, so one attack can be missing.
- A receiver graph that accepts a chained event but drops it shows one swing
  fewer; the completion line reports it as `chainPending=true`.
- Stamina, perks, power attack slow motion, damage, and targeting are out of
  scope.
