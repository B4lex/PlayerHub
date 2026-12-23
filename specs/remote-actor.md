# Remote Actor

## Status

Not run in game: [face](#face) blinks; the server's
[skeleton pose](#skeleton-pose) limit with more posed players than
`interest.max_posed`; dropping edge probes before a window;
[reaction windows](#source-window) for staggers and kill moves (a paralysis
knockdown has run); [knock isolation](#knockdowns); sending
[destruction stages](#destruction-stages) from 1.7.104;
[solid remote actors](#solid-remote-actors); [kill credit](#kill-credit);
[detection](#detection) of a
remote actor's movement and sneaking.

## Scope

A remote actor is a local `RE::Actor` that stands in for a player who lives in
another world. This system owns what makes it one: spawning and registration,
readiness, the per-actor engine update, the animation firewall, graph recovery,
survival, isolation from the local world in both directions, the budget of
scene lights its torches and spells take, showing its player's custom
animations through the [skeleton pose](#skeleton-pose) and [face](#face), and
the engine side of
its [voice](#voice). The local world neither fights, moves, nor is moved by a
remote actor, and the actor's own AI does not react to the local world.

A party leader's shared enemy is shown on a member as the same kind of actor,
spawned from the enemy's base ([Shared actor stand-ins](#shared-actor-stand-ins)),
as another member's summons and followers are ([Companions](companions.md)),
and a member's own hostile actors are held out of play by
`HeldActors` ([Shared enemies](shared-enemies.md#hold)), which the combat
isolation treats like remote actors.

What the actor presents comes from [Locomotion](locomotion.md),
[Combat presentation](combat-presentation.md),
[Appearance and equipment](appearance-and-equipment.md), and
[Native interactions](native-interactions.md). When it is spawned and retired
is decided by the [sync pipeline](sync-pipeline.md#actor-lifecycle).

## Components

| Module | Responsibility |
| --- | --- |
| `actor/ActorSpawner` | Create, remove, and save-exclude a remote actor reference |
| `actor/ActorRuntime` | Readiness and the fixed per-actor engine update, for actors, riders, and mounts |
| `actor/RemoteActor.h` | The replicated instance: handle, readiness, `ActorMovement`, `ActorAnimation`, `ActorFurniture` state |
| `actor/ActorRegistry` | Registered identity and per-actor flags, queried under a lock by hooks on any thread |
| `actor/AnimationFirewall` | Rejects locally injected graph events; network dispatch bypasses it |
| `actor/GraphRecovery` | Detects a local hit reaction and reverts the graph or resets 3D |
| `actor/SurvivalPolicy` | Actor flags, combat sanitization, package takeover, damage, kill, and magic guards |
| `actor/CombatIsolation` | Hostility, combat start, melee and actor hit, knock, and arrow release hooks, and the kill move condition in a party |
| `actor/SpellIsolation` | Spell fire and cast hooks ([Combat presentation](combat-presentation.md#isolation)) |
| `actor/DestructionStages` | Marks objects the local player's side damages, queues their stage rises, reads and applies an object's destruction health ([Destruction stages](#destruction-stages)) |
| `sync/destruction/DestructionSync` | Sends the local side's stage rises to the party and applies the members' |
| `actor/PrecisionIsolation` | Excludes remote actors from Precision through its interface |
| `actor/RaceMenuOverlays` | Applies and releases a peer's RaceMenu overlays ([Appearance and equipment](appearance-and-equipment.md#overlays)) |
| `actor/RaceMenuBodyMorphs` | Replaces a remote actor's body morphs with the peer's, keeps them after a 3D rebuild, and releases them ([Appearance and equipment](appearance-and-equipment.md#body-morphs)) |
| `actor/ReactionSuppression` | Dialogue, flee, detection, and hit stand-up hooks |
| `actor/DetectionPresentation` | The movement and sneaking local detection hears from a remote actor ([Detection](#detection)) |
| `actor/ScenePackageSuppression` | Scene package action hooks |
| `actor/RemoteCollision` | Placement ownership, the skipped movement update, collision, support, controller step time, Speed channel |
| `actor/RemoteLights` | Keeps the configured number of remote actors' scene lights lit and culls the rest |
| `actor/ActorLipSync`, `actor/VoiceOcclusion` | Mouth openness and head-to-head occlusion rays ([Voice](#voice)) |
| `runtime/RemoteActorActivation` | The local player's activation of a remote actor: the dead body's prompt and the player menu request |
| `actor/ActorSkeleton` | Reads the local player's third-person bone rotations; blends a remote actor's network pose over its graph's output |
| `actor/ActorFace` | Reads the local player's face weights; blends a remote actor's network face over its head's own ([Face](#face)) |
| `actor/ModdedGraph` | Reads the local player's graph layout and its active modded states |
| `actor/GraphVocabulary`, `actor/VanillaGraphNames.h` | The vanilla event prefix and the generated vanilla machine, state, and event name hashes ([Source window](#source-window)) |
| `sync/skeleton/PoseWindow` | Opens, holds, and closes the local player's pose window |
| `sync/skeleton/SkeletonSync` | Samples the local pose and face inside a window; interpolates and blends a remote actor's pose and face |
| `runtime/CodeDetour` | Entry and call-site detours ([Detours](#detours)) |

## Spawn

`ActorSpawner::Spawn` creates the reference with `CreateReferenceAtLocation`
at the target position and heading, in the loaded exterior cell containing it
or the local player's interior, as a persistent reference so it survives
exterior cell unloads within one worldspace.

- The base is the runtime `TESNPC` from
  [Appearance and equipment](appearance-and-equipment.md#actor-base).
  `PlayerBase` (`00000007`) is refused: its reference never completes actor and
  3D initialization.
- Activation is blocked, so Skyrim starts no dialogue or interaction and a dead
  body opens no container. Activating a live actor still sends
  `TESActivateEvent`, which opens its player's menu
  ([UI overlay](ui-overlay.md#player-menu-in-the-world)).
- A [dead](native-interactions.md#death) actor shows no activation prompt:
  `RemoteActorActivation` replaces `TESNPC`'s `GetActivateText` (vfunc 0x4C) and
  returns false for a reference `ActorRegistry::IsDead` reports, and for another
  member's [companion](companions.md), which would offer to talk.
- AI stays enabled for the actor's whole life: graph and controller only
  finish initializing and keep updating in Skyrim's normal processing, and
  disabling AI clears `kProcessMe`, zeroes controller velocity, and can stop
  initialization.
- It is registered with `ActorRegistry` right after creation, before any hook
  can see it, and unregistered before the reference is deleted; its
  [Precision exclusion](#precision) follows the same span.
- The reference must not carry `kCollisionsDisabled` (the `TCL` flag).
- The update loop never calls `MoveTo(player)`: an exterior actor may occupy
  another parent cell than the local player.

An actor is ready once its 3D, character controller, and graph manager exist.
`AssertDoNothingPackage` then installs the do-nothing package as its run-once
package ([Package takeover](#package-takeover)).

## Update order

`ActorRuntime::Update` runs once per pass for an on-foot actor:

1. validate the handle (a lost one is reported to the lifecycle);
2. advance a playing network attack (`AttackDispatch::Advance`);
3. `ApplyRemoteReplicaPolicy`, then `SanitizeRemoteCombatState`;
4. recover the graph if a recovery is pending (`GraphRecovery::Recover`);
5. wait for readiness;
6. enable the animation firewall once 3D is loaded;
7. advance an active native furniture interaction, which then owns placement,
   or place the actor by the network ([Placement ownership](#placement-ownership));
8. hold the idle turn state and apply the staged graph state
   (`ActorAnimation::ApplyAnimationUpdate`);
9. attempt a deferred furniture entry, which then owns placement;
10. choose the translation mode ([Locomotion](locomotion.md#translation)), posed
    while a [skeleton pose](#receiver) has weight, and unless it holds, apply
    heading and translation (`ActorMovement::ApplyTranslation`).

A rider and a mount have their own updates (`UpdateRider`, `UpdateMount`,
[Native interactions](native-interactions.md#mounts)).

## Registry

`ActorRegistry` is the only remote-actor state hooks on worker threads read.
Each operation keeps one lock scope; event-name classification in the graph
input hook runs outside it. Hooks on hot engine paths skip the lock when an
atomic count says no actor needs them (gait speed, network-placed actors,
native furniture exits, flying mounts, attack speed scaling).

The lock is a `std::shared_mutex`. Registrations are inserted and erased only
on the main loop, so that thread reads registrations and the fields only it
writes without the lock (`LockUnlessMainThread`, `LockSharedUnlessMainThread`)
and locks exclusively to write a field other threads read (`LockForWrite`).
Other threads lock shared to read main-loop fields or raise an atomic count,
and exclusively to change anything else. Per actor it holds:

- identity and graph holder, indexed by actor, by handle (so AI threads never
  resolve a handle), and by `MagicTarget` and `ActorValueOwner`, so damage and
  magic hooks, which see every actor, find a remote actor without scanning;
- ownership flags that open the firewall: furniture, cast, voice, mounted
  rider, dead;
- `partyMember`, and `enemy` for a [shared enemy's
  stand-in](#shared-actor-stand-ins), each stored on the `RemoteActor` too so a
  new registration keeps it;
- `networkPlaced`, the published graph Speed, mount gait speed, flight
  channels, attack speed scale;
- the furniture each actor holds, for the local activation hook
  ([Native interactions](native-interactions.md#shared-furniture)).

## Animation firewall

A hook on `Character`'s `IAnimationGraphManagerHolder::NotifyAnimationGraph`
rejects every graph event local gameplay, AI, or mods send to a registered
actor, logging rejections per event name, throttled. Network presentation calls
the saved graph function directly.

- The firewall is enabled once the graph accepts its initial network state, so
  graph construction is not filtered; it opens while a replacement graph
  initializes and closes once the network state is restored.
- Some native transitions are admitted because Skyrim must run them:

| Admitted | Why | Owner |
| --- | --- | --- |
| `WeapEquip`, `WeapUnequip`, `Equip`, `Unequip` | Native draw and sheathe | [Combat presentation](combat-presentation.md#weapon-stance) |
| `Magic_Equip`, `MagicForceEquip`, `MagicWeap_ForceEquip`, `MagicForceEquipRight`, `MagicForceEquipLeft`, `WeapSoloEquip`, `Magic_Solo_Equip` | Spell hand draw and single-hand swaps | [Combat presentation](combat-presentation.md#spells) |
| `MLh_*`, `MRh_*`, `DualMagic_*`, `RitualSpell*`, names containing `Cast` | While a cast is owned | [Combat presentation](combat-presentation.md#spells) |
| Names containing `shout` or `BreathExhale` | While a shout is owned | [Combat presentation](combat-presentation.md#shouts-and-powers) |
| `SwimStart`, `swimStop` | Skyrim manages swimming locally | [Locomotion](locomotion.md#swimming) |
| `WeapOutRightReplaceForceEquip`, `WeapOutLeftReplaceForceEquip` | Equipping over a drawn weapon | [Combat presentation](combat-presentation.md#weapon-stance) |
| `torchEquip`, `torchUnequip` | A carried torch's arm | [Appearance and equipment](appearance-and-equipment.md#equipment) |
| `combatStanceStart`, `combatStanceStop` | A creature stand-in's native draw and sheathe | [Shared enemy stand-ins](#shared-actor-stand-ins) |
| every event | While furniture, a mount, or death owns the actor | [Native interactions](native-interactions.md) |

- Names compare case-insensitively, as graph events do: the string pool keeps
  the first spelling it interned, and the beast idles spell the sheathe
  differently (`weapUnequip`, `WeapUnEquip`).
- On a mount, Skyrim's gait events are blocked instead, and on a flying mount
  its flight events ([Native interactions](native-interactions.md#mounts)).
- Local attack, hit, cast, combat-target, and AI events, idles the actor's own
  AI or packages request included, never take graph ownership. Network idles go
  through the bypass ([Idle presentation](idle-presentation.md#queue)).
- `ForceDefaultGraphState` sends `IdleForceDefaultState` past the filter, then
  raises a carried torch again, since the reset drops the torch arm layer.

### Graph channels

Skyrim copies each actor's own movement into graph variables during every
animation update, after main-loop writes. For a registered actor the hooks
report network values instead: `ActorDirectionChannel` the network direction,
`ActorTurnDeltaChannel` 0, and `ActorSpeedChannel` the graph Speed
`ActorAnimation` published, or a mount's, rider's, or airborne stand-in's speed
([Graph speed](#graph-speed)).

A flying mount's or an airborne dragon stand-in's `ActorTurnDeltaChannel` reports its turn rate, and
`ActorTargetSpeedChannel` and `ActorPitchDeltaChannel` its target speed and
pitch rate (`ActorRegistry::GetFlightChannels`,
[Native interactions](native-interactions.md#dragon-flight)); for other
actors these two keep Skyrim's value. They share the weapon speed channels'
layout (vfunc 1, IDs 38331 and 38328, SE vtables 260607 and 260612).

`ActorWeaponSpeedChannel` and `ActorLeftWeaponSpeedChannel` keep the actor's
own value multiplied by its attack speed scale while attacks catch up
([Combat presentation](combat-presentation.md#catching-up)). Their Actor is at
0x20 with no cached value, and vfunc 1 rewrites the value at 0x18 on every poll,
so the hook scales it in place. On SE the layout is not checked; a different
offset would only make the pointer-comparing registry lookup find nothing.

### Graph recovery

Some hit reactions enter the graph below `NotifyAnimationGraph`. A
`TESHitEvent` for a registered actor, or stagger or recoil state seen by
polling, queues a recovery; the hit callback never touches the actor. On the
next update the firewall opens and `RevertAnimationGraphManager` (ID 32883,
SE 32139) resets the whole graph; `DoReset3D(false)` is the fallback when the
revert fails or the graph is not ready within 2 s. A recovery, or a detected
graph manager replacement, invalidates all dispatch bookkeeping. Translation
pauses until graph and controller have been ready for two consecutive passes;
then the newest checkpoint is replayed and a held idle re-entered
([Idle presentation](idle-presentation.md#re-entry)).

An enemy stand-in recovers only from ragdoll, knock state, or paralysis: its
stagger and recoil variables are set by the leader's replayed reaction
([Shared enemies](shared-enemies.md#replay)), and a revert would leave its
graph in the sheathed default state while `ActorState` stays drawn, so the
graph would refuse every later attack.

## Survival and AI policy

- `ApplyRemoteReplicaPolicy`, every update, clears `kPlayerTeammate`,
  `kCanDoFavor`, `kCanSpeak`, `kAttackOnSight`, and `kAngryWithPlayer`, and
  disables attacking and casting. Presentation clears `kAttackingDisabled` or
  `kCastingDisabled` only for one synchronous dispatch; a held cast or shout
  keeps `kCastingDisabled` clear. It also marks the AI process as ignoring
  combat and any combat controller inactive, while Skyrim's actor update still
  runs.
- `SanitizeRemoteCombatState`, once per pass, stops combat, clears flee flags,
  stops alarms, resets a fear emotion, takes back any engine-selected package
  ([Package takeover](#package-takeover)), and clears the do-nothing
  procedure's target ([Do-nothing procedure target](#do-nothing-procedure-target)).
- Guards on `KillImpl`, `KillDying`, `HandleHealthDamage`, health
  `ModActorValue`, and `DoDamage`'s health write keep the actor alive.
  `Actor::DoDamage` (ID 37335, SE 36345), which a hit's health damage goes
  through, writes it with a direct call to the actor value modifier write
  (ID 38468, SE 37523) that the `ActorValueOwner` vtable hook never sees, and
  `HandleHealthDamage` only follows that write; a call detour there drops a
  health loss of a living registered actor or a held actor, so a local hit
  never lowers a stand-in's health, not even for a moment. Each update also
  holds its health at `RemoteActor::health` through
  `ActorHealth::HoldTarget`: full health of the
  base record's maximum, or a party member's own health and maximum
  ([Damage](damage.md#member-health)).
  Raising it back counts as an intervention; a drop to the share, such as
  after regeneration, does not. A magic firewall,
  `MagicTarget::AddTarget` on `Character`, refuses a hostile or detrimental
  effect, and any shout's (`kVoicePower`) effect unless the actor cast it on
  itself, since effects through projectiles or explosions do not always keep
  their caster. A shared actor's stand-in keeps the hostile and detrimental
  effects it casts on itself, such as its base's abilities
  ([Shared enemies](shared-enemies.md#stand-ins)). An effect of the local player's spell, staff, or shout that it
  refuses on a party member's stand-in is measured as a party hit first
  ([Damage](damage.md#spells)), and one that only changes values attaches to the
  stand-in of a captured hit for show, its changes cut
  ([Shown effects](damage.md#shown-effects)). Each update dispels an effect the
  hook missed by the same rule, but for those harmless ones
  (`Dispelling magic effect that bypassed the remote actor firewall`). A dead
  registration lets these through and stops reasserting the policy
  ([Native interactions](native-interactions.md#death)).

## Combat isolation

Local actors never become hostile to a remote actor, target it, or start combat
with it. Its replicated weapon attacks hit no actor, and only a party
member's swings and spells damage objects ([Object damage](#object-damage)). The local
player's attacks on it do not land, whatever the `[Gameplay]` settings, except
a party hit: with friendly fire on, the local player's melee hit or arrow on
a party member's stand-in runs the native actor hit, made harmless to the stand-in, its spell
damage on the stand-in is measured at the magic firewall, and the member's hit
on the local player runs the actor hit with the stand-in as aggressor or, for a
spell, only the stand-in's damage spells ([Damage](damage.md#capture)); at any
friendly fire, a member's heal is measured on the stand-in and cast on the
local player as a heal spell ([Damage](damage.md#heals)). Nothing local staggers or
knocks it down ([Knockdowns](#knockdowns)). Its native spells show their
projectiles but act on nothing beyond the damage above
([Combat presentation](combat-presentation.md#spell-world-isolation)), except a
party member's while friendly fire is on, which act on the local player,
objects, and local actors hostile to the player, and a party member's heal,
which acts on the local player whatever friendly fire says
([Reach](combat-presentation.md#reach)), their health change on the local
player cut, since the member's hit or heal carries it
([Damage](damage.md#native-spells)).

Three exceptions for [shared enemies](shared-enemies.md#hits): on a party
leader, a shared enemy and a party member's or its companion's stand-in
(`HitCapture::IsEnemyEngagement`) pass the hostility and `StartCombat` hooks, so
the enemy fights the stand-in and its hits are captured for the member; the
leader's followers and other local actors stay isolated. The enemy's hostility
toward the stand-in is the engine's answer about the local player: the
stand-in's runtime base has no faction, so the engine would judge it a neutral
stranger, which only a very aggressive actor attacks on sight. For a commanded
enemy, the answer about its commander counts too, since the engine finds a
commanded actor hostile only to one already fighting it or its commander. The
stand-in's own hostility toward the enemy and `StartCombat` between them are the
engine's. On a member, an actor `HeldActors` holds is treated like a remote
actor in those hooks, so nothing fights it and it fights nothing, and the actor
hit, swing, and knock hooks drop any hit with a held actor on either side
([Hold](shared-enemies.md#hold)). A shared enemy's stand-in on a member
(`ActorRegistry::IsEnemy`) is isolated like any remote actor, except that the
hostility decision and `IsHostileToActor` answer true between it and the local
player, in either order, without asking the engine; `StartCombat` still refuses
it. The member's hits on it are captured as on a party member's stand-in
([Damage](damage.md#shared-enemies)). Between it and one of the member's own
[companions](companions.md#combat-start) both answer true too, while the
stand-in is engaged (`HitCapture::IsCompanionEngagement`), and the companion's
`StartCombat` runs the original; the stand-in's is refused.

In 1.7.104 the hostility decision (ID 37534) replaces a `kPlayerTeammate`
target with the player, so with the flag every actor hostile to the player
would be hostile to every remote actor, and its wrapper ID 37532 returns true
for a teammate outright. The policy clears the flag, but very aggressive
actors attack neutral targets too, so hooks decide.

### Hooks

Hooked at their entry, so every caller, AI threads included, sees the same
answer:

| ID | Function | Moved entry bytes | A remote actor on either side |
| --- | --- | --- | --- |
| 37534 | Hostility decision `(actor, target, aggression, mode)` | `mov [rsp+20h], r9b` | returns false; true for a shared enemy's stand-in and the local player, or an own companion it is engaged with; for a shared enemy asking about a party member's stand-in, the original with the local player as target, also asked of a commanded enemy's commander |
| 37537 | `Actor::IsHostileToActor` (faction-reaction path) | `mov [rsp+10h], rbx` | returns false; true for a shared enemy's stand-in and the local player, or an own companion it is engaged with; for a shared enemy asking about a party member's stand-in, the original with the local player as target, also asked of a commanded enemy's commander |
| 38561 | `Actor::StartCombat` (also reached from hits) | `mov r11, rsp; push rbp; push rsi` | returns false, unless a shared enemy or an own companion starts it on a stand-in it fights |

The wrappers 37532 and 37533 tail-call 37534, which also holds the frenzy
check, so frenzied actors ignore remote actors.

Remote attack animations play natively, so their `HitFrame` annotations run the
local hit pipeline. Three more hooks drop hits, and a fourth makes a swing pass
a held actor by:

| ID | Function | Hook | Drops when |
| --- | --- | --- | --- |
| 38603 | Melee hit frame `(attacker, leftHand, hitsTarget)`: the power attack's stamina, then with `hitsTarget` the swing's target, the actor hit (38627) for each actor the sweep perk reaches and for the target, or 38620 when there is no target. The target is 38608's (one the attacker's extra data names, else the closest loaded actor within reach and angle, ID 47272, whatever its collision), or 38628's when 38608 finds none or ID 37275 holds for its find | entry, `mov rax, rsp; mov [rax+10h], dl` | the attacker is remote; returns without sweeping. A party member's swing with `hitsTarget` runs 38628's original alone ([Object damage](#object-damage)) |
| 38628 | Swing hit target `(attacker)` (Precision's `CalculateCurrentHitTargetForWeaponSwing`): casts the weapon's reach, returns an actor it strikes, and handles any other reference itself | entry, `mov rax, rsp; mov [rax+8], rcx` | the same; returns null |
| 38627 | Actor hit `(aggressor, target, projectile, leftHand)`: damage, stagger, hit effects, `TESHitEvent` | at +9, `mov rax, rsp; mov [rax+8], rcx` | the target is remote, or the aggressor is and the hit has no projectile, `GameplayPolicy::MayAffectWorld` refuses its source, or `GameplayPolicy::MayReach` refuses the target ([Reach](combat-presentation.md#reach)); never for `HitApplication::IsNetworkHit` or a hit `HitCapture::Begin` takes, which run the original ([Damage](damage.md)) |
| 37275 | `Actor::IsGhost` as the melee hit frame (38603) first asks it, about 38608's find | call detour in 38603 | returns true for a held actor, so the frame uses 38628's reach cast, as for a ghost |

The melee hook also covers the queued path (ID 36915 defers to task ID 36991,
which calls 38603 again); bashes and power attacks reach the same hit frame.
The actor hit is filtered at its entry because combat mods call it directly
(Precision calls 38628 and 38627 without 38603); its callers in the executable
are 38603 and the projectile impact (ID 44218 + 0x90), so a local arrow
striking a remote actor is dropped too. 38627 opens with a `test rdx, rdx; je`
guard whose relative jump cannot move into a gateway, so the detour sits after
it.

### Kill moves

While the local player is in a party, no kill move starts in the local world
([Party](party.md#kill-moves)). `CombatIsolation::SetInParty` holds the
membership in an atomic, which `PartySync` sets.

- Every vanilla kill move root idle (`KillMoveFrontSideRoot`,
  `KillMoveBackSideRoot`, and the dragon, werewolf, vampire lord, and
  Dragonborn ones) requires the `ShouldAttackKill` condition on the attacker,
  with the victim as its parameter; the condition (ID 21744 on 1.7.104) asks
  ID 38559 whether the attack would kill. `CombatIsolation` replaces the
  condition's function in the script command table
  (`SCRIPT_FUNCTION::LocateScriptCommand`), keeping the previous one as the
  original, and answers 0 in a party. It runs on any thread, as condition
  evaluation does. ID 38559's other callers (IDs 44284 and 48846) are left
  alone.
- The front and back roots do not check the victim's `IsEssential`, so the
  essential flag the survival policy keeps on a remote actor does not keep it
  out. The bleedout kill moves (`KillMoveBleedOutRoot`) have no
  `ShouldAttackKill` and require a victim that is not essential, and a
  remote actor and the local player in a party are.
- Outside a party, the [animation firewall](#animation-firewall) rejects a
  kill move's pair on a remote actor's graph, as it rejects every event the
  engine sends there, so that swing lands nothing.

### Object damage

Goal: a party member's actions break and damage objects in the local world as
the local player's would, and a destruction stage a member's world reaches is
reached in every member's world, so object scripts react and quests advance in
each player's own world from what the members do there, without quest state on
the network. The Bleak Falls Barrow web (`MS13FXspiderWebKitDestructible`), whose
`MS13WebDestructibleSCRIPT` sets the quest stage from
`OnDestructionStageChanged`, breaks when a member cuts or burns it.
Non-goals: a setting for it, or gating by friendly fire, which governs harm to
players; damage to objects from a remote player outside the party or from a
shared enemy's stand-in; quest state sent over the network; the health an
object loses short of its next stage, and stage recovery (a reset cell,
`ClearDestruction`), since only a rise changes what players and scripts see.

`GameplayPolicy::MayDamageObjects` is true for a party member's remote actor
(`ActorRegistry::IsPartyMember`), on any thread.

- **Melee.** The weapon swing hook runs, for a party member's swing with
  `hitsTarget`, only the original swing hit target (38628), which handles a
  struck reference that is not an actor itself: the impulse on its body,
  `TESHitEvent` with the stand-in as cause, the impact effects, and its
  `DamageObject` (vfunc 0x42). The actor it returns is dropped, and the rest
  of the hit frame (the power attack's stamina, the actor hits) does not run.
  The hit frame runs on animation job threads; where
  `TaskQueueInterface::ShouldUseTaskQueue` (ID 39033) holds, the hook calls the
  original hit frame, which only queues itself as a task (ID 36915) that calls
  it again on a thread that may run it. Bashes reach objects the same way.
  With [Precision](#precision), a stand-in still takes this vanilla path: an
  excluded one has no attack collision, and a hittable one's own Precision
  hits, on objects too, are dropped by the pre-hit callback, so an object takes
  one hit per swing, decided by the vanilla reach cast.
- **Spells.** The destructible damage hook
  ([Spell world isolation](combat-presentation.md#spell-world-isolation))
  passes a party member's damage to a reference that is not an actor, whatever
  friendly fire says; `Projectile::ProcessImpacts` passes the shooter, not the
  projectile, as the cause, so the decision goes by the actor alone. Damage to
  an actor through it (the task runs `Actor::DoDamage`) keeps the
  `MayAffectWorld` decision. Each passed damage logs `Remote party member
  damaged object` and each object-only swing `Remote party member swing hit
  objects only`, throttled.

#### Destruction stages

Each world decides a member's object hit on its own: the stand-in's vanilla
reach cast at an interpolated position, or a spell's own path, can miss what
the member's world hit. So a stage the member's world reaches through its own
side is also sent, and every member's world follows it. `DestructionSync` runs
each pass after `DamageSync` ([Frame sequence](sync-pipeline.md#frame-sequence));
the message is `ObjectDestruction` ([Network](network.md#party)).

- **Marks.** While the local player is in the world and in a party,
  `DestructionStages` watches (`SetWatching`). Damage is the local side's when
  its cause, or the owner of the projectile, explosion, or hazard that caused
  it (`SpellIsolation::FindSourceActor`), is on the player's side
  (`EnemyRules::IsPlayerSide`: the player, its followers, and the actors
  either commands).
  Two sources report it, either may fire off the main-loop thread: a
  `TESHitEvent` sink, which melee (ID 38628, before its `DamageObject`),
  projectile impacts, and explosions send, and `DestructibleHook` for queued
  destructible updates (`NoteDamage`). Each marks the object, a reference that
  is not an actor and whose base has destruction data with health, for 5 s
  (`kDamageMarkTime`), at most 32 at once.
- **Capture.** A `TESDestructionStageChangedEvent` sink queues a marked object
  whose stage rose, at most 64 between passes (`Local side moved object`). A
  stand-in's replayed hit is not on the player's side, so the stages it causes
  stay in that world. `DestructionSync` sends each queued object with its form
  reference, unless it has none (created at run time), and its health:
  `ExtraObjectHealth` as per mille of `DestructibleObjectData::health`, rounded
  down but 1 while any is left, so a receiver passes every stage the object
  passed (`DestructionStages::ReadHealth`, `Sent object destruction`).
- **Apply.** Each member applies a received destruction in the pass that drains
  it. One from a player who is no longer a member, or while the local player is
  out of the party or the world, is dropped. It resolves the reference. If it
  is enabled, not deleted, has its 3D, and is above the health,
  `DestructionStages::Apply` damages it through `DamageObject` (vfunc 0x42)
  until its health is at most the target: half a per mille below the received
  share of the local maximum, or 0 for 0. The engine enters the stages, swaps
  the model, plays the stage's explosion and debris, and sends
  `OnDestructionStageChanged`, as for the local player's damage. The second
  argument is true, so a stage the member's world allowed is not refused by the
  reference flag or a next stage's `kIgnoreExternalDamage`. A capping stage
  (`kCapDamage`) stops one call at its threshold, so the call repeats, at most
  16 times, and stops when one takes no health. The stage events it causes are
  not queued. Each logs `Applied party object destruction` with the result
  (`applied`, `reached`, `not destructible`, `not loaded`, `refused`); a
  dropped one and one for a reference the local game lacks log a debug line.
- **Replay.** The message arrives about one playout delay before the sender's
  stand-in replays the same moment, whose own hit or projectile would count it
  again and could push the object a stage past the member's world. So once the
  object was applied or already at the health, a spawned stand-in's damage to
  it is ignored for that peer's playout delay (`CheckpointPlayout::GetDelay`)
  plus 0.3 s (`kReplayMarginSeconds`), counted by the clamped frame delta
  (`DestructionStages::IgnoreDamage`, `Ignored replayed object damage`).
  `DestructibleHook` drops its queued updates; for melee, whose `DamageObject`
  call names no attacker, `DamageObjectHook` (`actor/CombatIsolation`) goes by
  the stand-in whose swing the thread is running. The swing still shows its
  impact effects.
- A share carries over modlists with other health values; with another stage
  table the object stops at the same share, which may be another stage.

### Kill credit

Goal: a kill a remote player's stand-in makes in the local world counts for
the local player's quests, since vanilla quests and statistics know one player
and ignore a kill by anyone else. While `[Gameplay] QuestingMode` is on
([Configuration](configuration.md#gameplay)), the `KillImpl` hook on
`Character` passes the local player as the killer in place of a registered
actor that is not a shared enemy's stand-in
(`GameplayPolicy::GetCountedKiller`), whatever dealt the damage: a party
member's hit on the leader's shared enemy
([Damage](damage.md#shared-enemies)), its effects, or a native spell on a local
hostile actor.

- Skyrim credits followers the same way: the kill handler (ID 37896, SE 36872)
  starts by replacing a killer that has `kPlayerTeammate` with the player, and
  only then stores `myKiller`, sends the death and kill events and the story
  manager's kill event, applies the player's perks on a death, and checks for a
  murder. A stand-in's teammate flag is kept clear
  ([Survival and AI policy](#survival-and-ai-policy)), so the hook does it.
- Damage reaches the hook with its killer: `Actor::Kill` (ID 37316) stores the
  attacker in `myKiller`, and the queued kill task (ID 36991) passes it to
  `KillImpl` (both checked by disassembly on 1.7.104).
- The handler lets only the player kill a protected actor (ID 37229), so a
  member's killing blow on one passes that check too.
- Only the death changes: the enemy's aggression, the hit events, and the
  damage keep the stand-in as their source.
- Logged as `Counted remote player's kill for the local player`.

### Knockdowns

`AIProcess::KnockExplosion` (ID 39895, SE 38858), which staggers or ragdolls an
actor away from a point, is hooked at its entry (`mov [rsp+18h], rbx`) and
returns without acting for any registered remote actor, alive or dead, rider or
mount (`Suppressed knock of remote actor`), and for a local actor a party
member's explosion may not reach (`SpellIsolation::MayKnock`,
[Reach](combat-presentation.md#reach)). Its callers include Papyrus
`PushActorAway` (ID 56213), explosions (IDs 43849, 43853), hit processing
(ID 38586), and the deferred task processor (ID 36991). Push mods such as Get
Out of My Way pass the [magic firewall](#survival-and-ai-policy), and a local
ragdoll fights the network placement every pass. The source's own knockdowns
reach peers through [pose windows](#source-window).

A call from a thread that may not knock (a Papyrus VM thread) is queued as a
task (ID 36917) that comes back through `KnockExplosion`, so the thunk may run
off the main thread; it only reads the registry, shared.

### Precision

Precision replaces melee hit detection with weapon collision bodies and applies
its own hit stop, impulses, and reactions before calling the actor hit.
`PrecisionIsolation` takes remote actors out of it, so they fall back to the
vanilla hit frame, which the hooks drop:

- `Initialize` at `kDataLoaded` calls `Precision.dll`'s `RequestPluginAPI` with
  `InterfaceVersion::V3`, keeps `ToggleDisableActor` (virtual slot 23), and
  registers a pre-hit callback (`AddPreHitCallback`, slot 0). Without the
  module nothing else runs; without V3 a warning is logged and the actor hit
  hook is the only guard.
- `ActorSpawner::Spawn` excludes each remote actor and mount, and `Remove`
  or `Forget` releases it; a disabled actor is never added to Precision's world, so it gets
  neither attack collisions nor bodies Precision's weapons can hit.
- Party hit targets are the exception: while a member's stand-in is one of
  [`HitCapture`'s damage targets](damage.md#capture), `DamageSync` passes it to
  `SetHittable` and it stays in Precision's world. A Precision player's weapon
  never reaches the vanilla hit frame against an actor, so without this it could
  not hit a party member at all. Such a stand-in also gets attack collisions
  from its replayed swings; the pre-hit callback drops every Precision hit with
  a remote actor on either side, except the local player's hit on a `HitCapture`
  target and the hit of a shared enemy or the player's companion on a stand-in
  it may land on (`HitCapture::MayLand`), before Precision's hit stop, impulse,
  and hit events. A shared enemy's stand-in on a member is hittable as a target,
  and every party member's and companion's stand-in on a leader sharing enemies.
  It also drops every hit with a [held actor](shared-enemies.md#hold) on either
  side. If Precision refuses the callback, no stand-in is made hittable.
- Precision processes a contact after the physics step that found it, so a
  stand-in removed in between is still its attacker or target, though no longer
  registered. The callback therefore first drops a stale hit
  (`CombatIsolation::IsStaleHit`): a deleted attacker or target, or an attacker
  without a process, which 38628 reads unchecked. An enemy that dies during its
  own swing reaches this: its local copy is released into Precision's world
  where the stand-in still swings, just before the stand-in goes
  ([Ragdoll transfer](shared-enemies.md#ragdoll-transfer)). The 38628 and
  38627 hooks drop the same hits, the latter only without a projectile, which
  may outlive its shooter.
- Precision clears its disabled actors when the player's `bhkWorld` changes and
  re-adds actors after `fWorldChangedWaitTime` (0.4 s), so
  `PrecisionIsolation::Update` reasserts every exclusion except the hittable
  ones each pass for 1 s after the player cell's world changes.

### Detours

`CodeDetour` copies the first entry bytes, ending at an instruction boundary
and position independent, into an SKSE trampoline gateway that jumps back, then
writes a 5-byte branch to the thunk; an offset moves the detour past an entry
guard that only returns. The bytes are compared first. When another plugin's
branch (`jmp rel32` or `jmp [rip+disp32]`) sits there instead, the detour
replaces it and chains to its destination; any other difference skips the hook
with an error that lists the bytes found. A plugin that later hooks the same
entry by copying its first bytes breaks, so a function with few callers is
detoured at its call sites instead
([Spell world isolation](combat-presentation.md#spell-world-isolation)); a
call-site detour chains to whatever the call pointed to. `WriteCalleeDetour`
finds the site as the caller's first call to the callee, scanning to the end of
the caller's code as `RtlLookupFunctionEntry` reports it, including following
`.pdata` chunks chained to it (`UNW_FLAG_CHAININFO`; ID 34451's launch call is
in one). A site another plugin detoured first no longer calls the callee. A
caller given its call's argument setup bytes then finds the site by them, when
they are followed by a call exactly once in the caller and that call leads out
of the game image, and the detour chains to the other plugin's code; the
caller's hook then keeps its own original. Otherwise the hook is skipped with
an error, followed by the calls in that caller that lead out of the game.

Every chained or failed hook names where the other plugin's code is, as
`module+offset` after following up to four trampoline jumps, so the log
identifies the conflicting plugin. Startup logs the game runtime version and
which hooks were installed; suppressions are logged with path, form IDs, and a
count, throttled.

## Reaction suppression

A remote actor keeps full actor processing, so its AI still evaluates the local
world. Flags reasserted from the main loop remove a reaction only after the
engine chose it, and some paths ignore them (a hit remote actor spoke hit lines
with `kCanSpeak` cleared), so four functions are hooked where the reaction is
decided:

| ID | Function | Hook | Registered remote actor |
| --- | --- | --- | --- |
| 39643 | AI process dialogue response `(process, DialogueItem by value, speaker, listener, flag)` | `mov rax, rsp; mov [rax+10h], rdx` | as speaker: returns without starting it and releases the item, except a shouted word ([Combat presentation](combat-presentation.md#voice-state)): subtypes `kVoicePowerStartShort`, `kVoicePowerStartLong`, `kVoicePowerEndShort`, `kVoicePowerEndLong` |
| 37577 | `Actor::IsFleeing` | `push rbx; sub rsp, 20h` | returns false |
| 42704 | `ActorKnowledge::SetDetectionState(state)` | `push rbx; sub rsp, 20h` | as knowledge owner: returns without storing or notifying |
| 38697 | `Actor::StopInteractingQuick(instant)` as the hit reaction (ID 38626) calls it | call detour in 38626 | returns without standing the actor up |

- The dialogue thunk forwards all five arguments. The item is a by-value copy
  the caller (ID 39642) took a reference for, so a blocked call releases it
  through the engine destructor (ID 35221) and sized delete (ID 109588);
  CommonLib's defaulted destructor would not free the responses. The log names
  speaker, listener, topic, and topic info.
- `IsFleeing` calls the original and logs only calls that would return true.
- 42704 takes its own reference to the state, so skipping releases nothing.
  The owner is compared by handle; the remote actor detects no one.
- The hit reaction calls 38697 without `instant` for any actor that sits or
  lies. It sets WantToStand or WantToWake (ID 39912) before it tries an exit
  idle through `ActionActivate`, and keeps that state when no idle passes its
  conditions. The actor would then no longer count as seated, and its source's
  exit would be forced instead of played. Its other callers are not hooked.

`ApplyRemoteReplicaPolicy` and the combat sanitization stay beside these hooks:
each flag they clear also guards paths the hooks do not touch.

### Package takeover

A hit makes the engine select `DefaultMasterPackage` (`0003EAB9`, type 18),
which wants a sheathed weapon while the network holds it drawn, so the two
would fight every update. `SanitizeRemoteCombatState` therefore restores the
do-nothing package whenever the actor runs any other, once ready
(`a_mayResetPackage`), furniture included: furniture runs on the do-nothing
package, and installing it neither reaches `ClearFurniture` (ID 39798) through
`PutCreatedPackage` or `SetRunOncePackage` nor runs `PutCreatedPackage`'s
sit-state handling for that type. Each takeover logs `Took back local actor
package` with type and form.

A package the engine reselects every pass would never converge, as with the
bard audience quest's alias packages, which also stole furniture occupancy:

- `Actor::CheckForCurrentAliasPackage` (vfunc `0x49`) returns null for a
  registered actor: a remote actor is never a participant in a local quest.
- `AssertDoNothingPackage` installs the do-nothing package as the run-once
  package, which outranks quest and scene packages and survives reselection;
  every path handing the actor back to synchronization uses it instead of
  `InitiateDoNothingPackage`.

### Do-nothing procedure target

The do-nothing package's procedure (ID 39268) requests a sheathe whenever the
weapon is out, and once sheathed, with an `AIProcess::target`, faces it and
requests a `kActionIdle` whose event the firewall blocks
(`MotionDrivenIdle`), so the procedure never completes. Its sheathe request
then fails mid-equip, leaving `kWantToSheathe`, and the weapon transition draws
again, looping the equip clip. `SanitizeRemoteCombatState` clears
`AIProcess::target` whenever the current package is the do-nothing type;
nothing in the plugin relies on it. Debug logs, throttled:

- `Cleared local AI target from remote actor` names the target, weapon state,
  and current idle.
- `Remote actor weapon state opposes the network` fires when `ActorState` heads
  away from the authoritative state (`kWantToSheathe` or `kSheathing` while
  drawn is wanted, `kWantToDraw` or `kDrawing` while sheathed is), naming the
  package type, process target, and idle. `WeaponTransition` only requests the
  network's state, so these come from local AI or a sheathe still playing.

### Scene packages

A scene's package action also installs packages on the alias's actor, outside
package evaluation. On 1.7.104:

- `BGSSceneActionPackage` vfunc `0x10` (ID 24244) starts the action, resolving
  the alias's actor (ID 25066); with no actor it marks the action started and
  ends it through vfunc `0x11` (ID 24245).
- ID 24252 reinstalls the package whenever the actor runs another, called from
  ID 24130 + `0x9A` and ID 24173 + `0x61`. ID 24253 installs the same way but
  has no reference and is not hooked.

On SE the start is ID 23792, the end 23793, and the install ID 23800, called at
ID 23709 + `0xB0`, ID 23704 + `0x61`, and by the start action itself.
`ScenePackageSuppression` refuses both for a registered actor (`Refused local
scene package`, with scene, quest, alias, and package); the start hook resolves
the alias through `TESQuest::GetAliasedRef` and treats a remote actor like an
alias without an actor.

## Detection

Local detection measures a target's movement noise from its movement
controller and its sneaking from its `ActorState`. A network-placed remote
actor is moved by its transform, so it would always be heard as standing still
and never sneaking, and a leader's enemy would not hear a member approach.
`DetectionPresentation` detours three calls in the detection
calculation (ID 37774, SE 36758), the target's `Actor::IsMoving` (ID 37953),
`Actor::IsRunning` (ID 37234), and its sneak check (ID 24917, SE 19632), and
answers them for a living network-placed remote actor from its source's
movement state (`ActorRegistry::GetMovementState`, set with each animation
state): moving unless standing, running when running, sprinting, or running
while sneaking, and sneaking in the sneaking states. Other actors keep the
engine's answer. Its sight, light, and line of sight are the engine's.

## World isolation

The network transform is the only thing that places a remote actor. If each
update integrated its character controller from where the network put it, root
motion would add, the controller would push out of overlaps and push local
bodies, and the next pass would move it back, so it would shake.

### Placement ownership

`ActorRuntime` decides every update who places the actor, and `RemoteCollision`
publishes it (`networkPlaced`):

- an on-foot actor is network-placed once ready, except while native furniture
  owns it;
- a mount is network-placed once ready;
- a rider is left to Skyrim, which carries it on its mount;
- a dead actor is left to Skyrim's death and ragdoll; `ActorDeath::Kill`
  releases it (`owner=death`), and the registry's `dead` overrides
  `networkPlaced`.

`Remote actor placement owner changed` logs each change.

### Skipped movement update

The hook on the movement update call (ID 37350 + 0xFB, the only call of
ID 37356; SE 36359 + 0xF0 calling 36365) skips it for a network-placed actor
and for a frozen held local actor
([Shared enemies](shared-enemies.md#hold)), and passes through for any other
actor. The movement job (ID 41306) queues every actor of the high process list,
and neither it nor the update checks `kProcessMe`, so disabled AI does not stop
it (checked by disassembly on 1.7.104). ID 37356:

1. reads root motion and the movement controller's output through
   `ModifyMovementData` (vfunc 0x11A) and stores the process movement speed
   (`high + 0x2A8`, ID 39873);
2. applies the heading change (`SetHeading`, ID 37230);
3. calls `Actor::Move(delta, translation)` (vfunc 0xC8, ID 37507), which
   integrates the controller, or with TCL adds the translation through
   `SetPosition`;
4. unless the actor flies, feeds requested against actual motion into the
   graph (vfuncs 0x11D/0x11E).

Skipping only `Move` would leave step 4 measuring zero motion; skipping the
whole update removes the second writer of position and heading.

### Frame order

The main-loop hook wraps the call at ID 36564 + 0x6E (ID 40438), which reaches
the per-frame actor movement job list (ID 41306, job callback ID 41444, calling
ID 37350), so Skyrim's movement update runs before the pass and the network
transform is the last write before render. The movement update runs on job
threads, so `IsNetworkPlaced` locks shared, skipped by an atomic count when no
actor is network-placed.

### Graph speed

The Speed channel (ID 38330 → 42767) reads `Actor::GetMovementSpeed`
(ID 37957 → 39872), which step 1 stores and a network-placed actor no longer
updates, so `ActorAnimation` publishes the Speed it writes and the channel hook
reports it for a living network-placed actor. The hooks replace only the polled
value at `channel + 0x18`. The Speed channel divides every polled speed by the
actor's scale kept at `+0x24` (set by its reset, vfunc 2, ID 42768, falling
back to 1.0); the hooks leave it alone, since a network speed written there
would divide later engine-driven speeds by it (0 for an idle actor).

### Swimming

`Character::Update` (vfunc 0xAD, ID 37348) decides swimming from the submerged
fraction (ID 37448), which follows the network position: at 0.7 or deeper it
starts swimming (ID 37946) and requests controller state 5; below 0.7 it stops
only when the controller's `kSupport` (`controller + 0x218`, bit 8) is set or
its state (`context + 0x20`) is in-air. These requests (`wantState`,
`controller + 0x21C`) apply only inside `Move`, so with `Move` skipped an actor
would keep swimming on land. `RemoteCollision::PlaceByNetwork` sets `kSupport`
whenever the checkpoint's `swimming` is false and clears it while true, so the
engine's own exit ends swimming once the actor is shallower than 0.7 and its
source stopped. An actor deeper than 0.7 in local water keeps swimming.
`Remote actor controller support changed` logs each change.

### Character body

Skyrim gives every non-player actor a rigid-body controller (ID 37171 builds
`bhkCharProxyController` only for the player or on request), whose character
body (`GetRigidBody`, ID 79189, `+0x350`) is simulated whether or not the
movement update runs, so it collides with and pushes local bodies and triggers
local volumes.

`RemoteCollision` sets Havok's no-collision filter bit (14) on that body while
the network or a mount places the actor, and clears it whenever Skyrim moves the
actor, so a seated or dying actor still stands on the world. Each pass
reasserts it, since a rebuilt controller collides again. The filter core
(ID 78553) rejects any pair where either side has the bit, unless the first
side's layer is 0x2C. The bit is set without `updateCollisionFilterOnEntity`,
so it applies to new contacts and queries; a held local actor's release does
update them ([Shared enemies](shared-enemies.md#release)). `Remote actor character body
collision disabled` and `restored` log each change.

### Body write-back

Every physics step, the controller's post-simulation callback (ID 79185, second
vtable) sends the controller position (ID 79194) through the move-finish event
source (`controller + 0x10`, ID 38322) to the actor's sink (`actor + 0xD8`),
which places the actor there, unless `kNoSim` (bit 17 of `controller + 0x218`)
is set; a body left tumbling after a dismount would carry the actor in circles.
`RemoteCollision` sets `kNoSim` while the network places the actor and clears it
when handing the actor to Skyrim, death included. Skyrim's temporary uses
(IDs 37314, 37652) save and restore it, and the next pass reasserts it after the
AI procedure that clears it (ID 32797). `Remote actor character body places the
actor` and `no longer places the actor` log each change.

### Solid remote actors

Goal: a network-placed remote actor or mount whose player is in the local
player's [party](party.md#collision), and every
[shared actor's stand-in](#shared-actor-stand-ins), collides as a local NPC
does: it blocks the local player and NPCs, stops arrows and spells, pushes
clutter, and sets off local traps, pressure plates, and trigger volumes, an
exception to world isolation that party play brings. Every other remote actor
is passable.
Non-goal: colliding with only the player and arrows, which would need a detour
at each of the collision comparison's seven callers and a per-group registry.

- `RemoteCollision::SetSolid` keeps the actor's `State::solid` and the
  registry's copy, which `ActorRegistry::IsPassable` gives the movement hook on
  any thread. A new actor starts passable. Another member's
  [companion](companions.md) is solid but `IsPassableForPlayer`, which the
  movement hook asks for the local player alone.
- `RemoteCollision::PlaceByNetwork` clears the no-collision bit on a solid
  network-placed actor's body and sets it on a passable one's. A rider stays
  isolated; furniture and dead actors are Skyrim's.
- The body still does not place the actor (`kNoSim`), and `SetPosition` warps
  it to the network position on each pass that moves the actor, so a push
  moves only the body until the actor moves again.
- The player's arrows stop on the actor through that body (`L_PROJECTILE`
  collides with `L_CHARCONTROLLER`, not a live actor's `L_BIPED` bones), and
  the actor hit hook drops their hit ([Hooks](#hooks)).
- `RemoteCollision::PlaceByNetwork` writes the frame delta, clamped with
  `FrameTime::Clamp`, to the controller's `stepInfo.deltaTime` and
  `invDeltaTime`, which only the skipped movement update writes otherwise; a
  paused pass keeps the last value. Havok's
  `hkpCharacterRigidBody::setLinearVelocity` (`0xB99710` on 1.7.104), called
  from the controller's `SetLinearVelocityImpl` (`0x109B1C0`), stores the
  body's `acceleration` as the velocity change over that delta, and
  `hkpCharacterRigidBodyListener::considerCollisionEntryForMassModification`
  (`0x10E0580`) scales the character's inverse mass in a contact with a dynamic
  body by the other body's mass times `acceleration` · normal over `maxForce`
  (1000) when that ratio exceeds 1. A delta of 0 made both infinite, after
  which nearly every awake body nearby, touched or not, kept drifting at one
  shared velocity. A `maxForce` of 0 would avoid the factor but makes Havok give
  the other body a zero inverse-mass factor, so clutter stops the character
  instead of moving.
- The body has no velocity of its own, since `SetPosition` moves it, so it
  pushes clutter only by overlap and more weakly than the local player does.

### Pass-through for the local player

Every remote character and skeleton body the local player's proxy phantom
overlaps is ignored for the player's own movement update, which also lets the
player walk through a seated rider's legs
([Native interactions](native-interactions.md#collision)), and the character
body any moving controller bumped is ignored for that update when either side
is a passable remote actor. A solid actor's character body is left out of
both, unless it is a companion's and the player moves; its skeleton bodies are
still passed through for the player.

## Shared actor stand-ins

`SharedActorCopy` spawns a [shared actor](shared-actors.md), a party leader's
enemy or another member's companion, through `ActorSpawner` from its resolved
base, or for a base the game lacks one of the same race or a substitute
([Missing base](shared-enemies.md#missing-base)), and runs it through
`ActorRuntime::Update` like a remote player's actor: readiness, the firewall,
survival, collision placement, and `ActorMovement`. It differs in that:

- the registry marks it `enemy` (`ActorRegistry::SetEnemy`) or `companion`
  (`SetCompanion`), either of which `IsSharedActor` answers for, and its
  `ActorHealth::Target` holds the owner's health share. The marks decide reach
  and hostility; the look and the replay are the same;
- it is [solid](#solid-remote-actors) from its spawn
  (`RemoteCollision::SetSolid`), so the member bumps into it and its arrows
  stop on it as on a local enemy, though the player walks through a companion's,
  except while it is hidden or awaits its seat
  ([Furniture](shared-enemies.md#furniture)) or while the
  member's own copy's corpse takes its ragdoll, when it is passable and its
  bone bodies lose collision (`RemoteCollision::SetSkeletonIsolated`,
  [Ragdoll transfer](shared-enemies.md#ragdoll-transfer));
- its base's Papyrus scripts are unbound once it is ready
  (`ActorSpawner::DetachScripts`, `RemoveAllBoundObjects` on its handle, as the
  engine does for a deleted reference), so that no save keeps them. The script
  engine saves every bound script under its actor's form ID without asking
  whether the actor is saved (`SaveFileHandleReaderWriter::SaveHandle`, ID
  53522), while the stand-in itself is left out of saves, and no check that the
  actor exists was found where scripts are loaded (disassembly on 1.7.104): a
  script left bound could attach to whatever the loaded game creates under that
  ID. What a script shows is replayed instead, as for
  [dragons](shared-enemies.md#dragons);
- its movement state comes from the speed between the leader's samples, its
  weapon stance from the leader's `WEAPON_DRAWN` (a creature's as well as a
  humanoid's), its spell casts from the leader's cast flags through
  `HandPresentation::ApplySpellCast`, and the rest of its graph from the
  leader's raw graph events, through
  `AnimationFirewall::NotifyNetworkAnimationGraph`
  ([Shared enemies](shared-enemies.md#replay));
- a stand-in of a race that is not playable is marked `creature`, so its
  weapon transitions complete as a
  [beast's](locomotion.md#beast-graphs) do, and the firewall admits the
  `combatStanceStart` and `combatStanceStop` its native draw and sheathe send
  before `weaponDraw` and `weaponSheathe`: the frostbite spider's graph leaves
  its `NonCombatState` only on `combatStanceStart`, and its attacks need the
  `iCombatStance` it sets;
- its furniture comes from `SharedActorInfo.furniture` and links to it as its
  linked reference, which the furniture's idles check, and it resumes there
  through the quick entry without an entry point
  ([Enemy stand-in seats](native-interactions.md#enemy-stand-in-seats));
- a dragon's flies its own graph in the leader's fly state, and takes no
  furniture ([Dragons](shared-enemies.md#dragons)).

## Light budget

Skyrim lights each geometry with a few dynamic lights only, so many remote
players carrying torches or spells make the world's lights flicker or drop out.
`[Advanced] LightsLimit` ([Configuration](configuration.md#advanced), default
0, `0..8`) caps how many of their lights light the scene. A culled light loses
only its light; flames, hand art, and sounds stay. Shadow-casting torches and
hand lights are already [fake lights](appearance-and-equipment.md#fake-lights).

`RemoteLights::Update` runs at the end of `SyncCoordinator::OnFrame` with the
world camera's position, returning at once while there are no peers and nothing
is culled. Under the scene's `lightQueueLock` it:

1. walks `ShadowSceneNode` `activeLights` and `activeShadowLights`, counting a
   light when its `NiLight`'s `GetUserData` is a registered remote actor (so
   torches, hand lights, and lights in modded meshes or art all count). A light
   the engine already keeps dark (app-culled, or fade below 0.05) takes no slot
   unless this module culled it;
2. ranks the counted lights by squared camera distance, a lit light's scaled by
   `kLitRankScale` (0.64), so it keeps its slot until an unlit one is a fifth
   closer;
3. keeps the nearest `LightsLimit` lit (`std::nth_element`) and app-culls the
   rest's `NiLight`, re-setting the flag every pass; a culled light now kept
   gets the flag cleared;
4. clears and forgets every culled light not counted this pass, so no light
   stays dark untracked.

A culled light is held as `NiPointer<BSLight>`, never its `NiLight`: the engine
drops a light once its `BSLight` holds the last reference to the `NiLight`, so
an extra one would leave it behind after its torch or spell is gone. `Remote
light budget` logs the limit and counts whenever they change.

## Voice

[Voice chat](voice-chat.md) calls these on the game thread
(`GameThread::Require`) from `VoiceChatSync::UpdatePeers`, and `ActorLipSync`
also on the player from `VoiceChatSync::UpdateLocal`:

- `ActorLipSync::Apply` takes a speech level from 0 to 1, scales it by 1.2 to
  an openness clamped to 1, and writes `Aah` (0.8 of it) and `BigAah` (0.5 of
  its square) in the actor's
  `BSFaceGenAnimationData::phenomeKeyFrame` under its `lock`, as the console's
  `mfg phoneme` does; 0 closes the mouth. An actor without face data, or a
  keyframe with fewer phonemes, is left alone.
- `VoiceOcclusion::IsBlocked` casts one `bhkWorld::PickObject` ray between two
  points in the player's cell's Havok world on the character controller layer,
  keeping the closest static, animated static, terrain, ground, or prop hit and
  passing characters, water, and clutter.

## Skeleton pose

A remote actor shows animations its player's game plays that the vanilla
reproduction does not cover by taking the bone pose its player's game animated:
new graph states from mods such as Paraglider or SkyParkour, modded idles, and
the reactions the reproduction leaves out (staggers, the player's own kill
moves, knockdowns with ragdoll and get-up). Poses travel only during such an
animation (a pose window), or while another plugin holds one open through the
[plugin API](plugin-api.md#pose-window-holds) for an animation it plays, so
everything the reproduction covers keeps syncing through the graph and a
viewer's replacers apply. Viewers with and without the
mod see the same pose. The graph keeps running the vanilla reproduction
underneath, so weapon draws, sounds, footsteps, and spell art still come from
it, and bones the pose leaves out keep the graph's output. Positions stay on
checkpoints. The head shows the source's [face](#face) with the pose, for
animations that drive facial expressions.

Non-goals:

- Replacers of vanilla clips (OAR and DAR variants) never open a window; they
  sync natively. A replacer of a reaction's clip shows through that reaction's
  window as the source played it.
- Detecting modded behavior entered by vanilla events under modded conditions
  (MCO and SCAR attack chains) and modded idle forms played through vanilla
  events; a plugin that plays them can hold a window.
- Other vanilla states the reproduction leaves out: bleedout, attack recoils,
  ritual spells, non-lethal paired animations; flinches and block hit reactions
  layer over locomotion and fire too often for a whole-body pose.
- A clip's side effects: AnimObjects (Paraglider's glider), `SoundPlay.*`
  annotations, contrails.
- Beast forms, furniture, mounts, and death keep the graph. A player killed by
  a kill move ragdolls on peers like any death, since its paired death belongs
  to an attacker only in its own world.
- Replaying modded behavior natively on viewers whose graph has it, which would
  show the viewer's variant and side effects at the cost of per-mod state.

### Source window

`sync/skeleton/PoseWindow` decides when the local player's checkpoints carry a
pose; `SkeletonSync::SampleLocalPose` returns an empty pose outside a
window. Every client shares its windows; the server bounds what each recipient
is sent ([Interest and delivery](interest-and-delivery.md#skeleton-poses)).

- **Modded event.** An accepted event no vanilla behavior lists is modded
  (`PoseWindow::IsModdedEvent` looks up its `GraphVocabulary::HashName` in the
  generated vanilla event names, on the graph input hook's thread). Windows
  open only in a third-person graph (`BSAnimationGraphManager::graphs[0]`) with
  the vanilla prefix (`GraphVocabulary::HasVanillaPrefix`: the last vanilla
  event and variable are `SoundPlay.NPCKillDLC2HeartStone` at 1216 and
  `iWantMountedWeaponAnims` at 229), read whenever that graph changes (`Pose
  window observed local graph`).
- **Open.** The graph input hook passes each accepted event to
  `PoseWindow::ObserveLocalGraphEvent`, which keeps the first modded name and a
  count until the next pass. `PoseWindow::Update`, before idles and the
  checkpoint, opens a window on a pass that saw one (`Pose window opened`),
  unless the client is disconnected or the player is in a beast form,
  furniture, mounted, or dead; any of these closes an open window. Repeated
  modded events extend nothing on their own (Paraglider sends `StartPara`
  every frame).
- **Reactions.** On a pass without a window, a reaction also opens one
  (`reaction=` and the life state): `kill-move` while `Actor::IsInKillMove`
  (the dead block limits it to the attacker), `knockdown` while the knock state
  is not `kNormal` or the actor is ragdolled (`IsInRagdollState`, also set by
  paralysis and a [party member's down](damage.md#down)), `stagger` while `ActorState::IsStaggered` or the graph's
  `IsStaggering` holds (a script's `staggerStart` sets the latter), `bleedout`
  while the life state is `kEssentialDown` or `kBleedout`, as for a
  quest-essential player, since a remote actor shows no bleedout of its own; essential-down is not dead, so the dead block leaves it. A reaction
  holds the window like a modded state, without the 1 s minimum, and its end
  closes it after the tail (`reaction-ended`); a modded window entering a
  reaction logs `Pose window entered reaction`.
- **Plugin holds.** `PoseWindow::AcquireHold` and `ReleaseHold`, called from
  any thread by the [plugin API](plugin-api.md#pose-window-holds), keep up to
  64 holds under a mutex, each with its caller's owner name; at the limit a
  hold is refused (`Pose window hold refused at the limit`, logged once until a
  release). On a pass without a window and without a reaction, a held window
  opens (`hold=` and its owner, trigger `hold:<owner>`). Any hold keeps a
  window open like a modded state, without the 1 s minimum, whatever opened it,
  and the last release closes it after the tail (`hold-released`). A block
  above closes a held window and keeps the holds, so it reopens once the block
  lifts, a disconnect included. `PoseWindow::ReleaseHolds` drops every hold on
  SKSE's `kNewGame` and `kPreLoadGame` (`Pose window holds released`), since
  the plugin's animation belonged to the previous game. A hold has no timeout.
- **Hold.** Every 0.1 s of clamped frame time,
  `ModdedGraph::ReadModdedState` reads the active state machines under the
  manager's `updateLock`: a machine whose name is not vanilla, or a vanilla
  machine in a non-vanilla state, is modded (`Pose window entered modded
  state`). The window holds while one is active, a reaction is, or a plugin
  hold remains, and one opened
  by a modded event holds at least 1 s, since a machine switches on the graph
  update after the event and a modded event can play through vanilla states.
- **Close.** After 0.25 s past that without a modded state, reaction, or plugin
  hold, the window closes (`Pose window closed` with `graph-vanilla`,
  `reaction-ended`, `hold-released`, or `graph-unobserved`), so the last poses show the vanilla state the receiver
  reproduces. It also closes on an epoch or graph change, a block above, a
  disconnect, or leaving the world, never on a modded exit event (Paraglider's
  landing leaves on the vanilla `JumpLandEnd`).
- **Vanilla names.** `actor/VanillaGraphNames.h` holds the sorted FNV-1a 64
  hashes of the ASCII-lowercased machine, state, and event names of the vanilla
  character behaviors (1056 machine, 3246 state, 1984 event names; `0_master`
  lists 1217 events), looked up by binary search.
  `scripts/generate_vanilla_graph_names.py` generates it from every `.hkx` under
  `actors\character\behaviors` and `actors\character\_1stperson\behaviors` of
  the vanilla `Skyrim - Animations.bsa` (v105, LZ4) or an extracted directory,
  parsing each hk_2010.2.0-r1 packfile: virtual fixups give each object's
  class, and the local fixups of `hkbStateMachine::name` (0x38),
  `StateInfo::name` (0x60), and `hkbBehaviorGraphStringData::eventNames` (0x10)
  the names. It checks each `0_master`'s 1217 events end in
  `SoundPlay.NPCKillDLC2HeartStone` and fails on a hash collision. Run
  `python3 scripts/generate_vanilla_graph_names.py "<Data>/Skyrim -
  Animations.bsa"` (needs `lz4`).
- **Always-active machines.** Outside windows,
  `ModdedGraph::CollectModdedMachines` samples every 0.1 s, and a modded machine
  active in every sample for 2 s counts as vanilla for that graph from then on
  (`Pose window treats an always active modded machine as ordinary`), so a
  patch's always-on machine does not hold every window.
- **Idles.** A modded `Idle*` event opens a window instead of reaching
  [idle sync](idle-presentation.md#capture), and an opening window ends the
  held vanilla idle.

### Receiver

- **Posed peers.** A peer is posed while its played checkpoint carries a pose in
  its human form. The client poses every such peer; the server limits them to
  the nearest `interest.max_posed` within its near distance
  ([Interest and delivery](interest-and-delivery.md#skeleton-poses)). A
  hand-over at the limit can show one more for the interpolation delay.
- **Blend.** A posed peer blends from the graph's output to its pose over
  0.2 s (`Remote skeleton pose blending in`) and back over 0.2 s, holding the
  last pose, once poses stop, then releases the actor (`Remote skeleton pose
  released to the graph`). The weight follows clamped frame time; turning it on
  mid-way continues from the current weight.
- **Ownership.** After `ActorRuntime::Update`, `SyncSkeleton` poses a ready
  actor on foot in its human form outside furniture. At death and on a mount,
  `ReleaseSkeleton` clears the pose at once, as `ActorRegistry::Unregister`
  does; a respawned actor starts from weight 0.
- **Interpolation.** The pose moves from the played checkpoint's toward
  `RemoteFrame.next`'s at `RemotePose.fraction`
  ([Sync pipeline](sync-pipeline.md#checkpoint-playout)), normalized-linear per
  bone present in both (`Network::NlerpRotation`). `SkeletonSync::RemoteState`
  keeps both decoded poses by sequence, so a checkpoint decodes once.
- **Placement.** While the pose has weight, the actor stands at the
  interpolated network position and, at full weight, heading
  ([Locomotion](locomotion.md#translation)), without the holds and catch-up
  built for the vanilla reproduction.
- **Ground.** A posed checkpoint holds the
  [ground offset](locomotion.md#ground-offset), since a climb keeps its source's
  controller grounded while rising a ledge.
- The [animation firewall](#animation-firewall) keeps rejecting modded events
  local mods send to the remote actor.

### Pose

- **Bones.** `Network::kSkeletonBoneNames`: 63 bones of the vanilla human
  skeleton (COM, pelvis, legs and toes, spine, neck, head, arms with twist
  bones, all 30 finger bones, `Weapon`, `Shield`). `NPC Root`, skirt, camera,
  look, magic, `AnimObject`, sheath, physics, and modded bones are left out.
  Only COM's translation travels, so the receiver's bone lengths stay.
- **Matching.** Bones match by name in the graph's Havok skeleton
  (`characterInstance.setup->animationSkeleton`), whose indices are
  `boneNodes` indices; a bone either side lacks is skipped. The mapping is
  rebuilt when the graph, skeleton, or bone count changes (`Remote skeleton
  pose mapped a graph`, `Local skeleton pose mapped the third-person graph`).
- **Source.** `ActorSkeleton::ReadThirdPersonPose` takes the graph whose
  `rootNode` is `Get3D(false)`, under `updateLock`, and reads each mapped
  bone's local rotation in the pass that publishes the checkpoint. In first
  person the third-person graph keeps copying its pose and is driven by the
  same events.
- **Ragdoll.** While the player is ragdolled (`IsInRagdollState`), Skyrim
  moves the reference with the body while COM's local stays nearly fixed, so
  bone locals alone carry neither tilt nor fall. `SampleLocalPose` then
  reads COM in `ActorSkeleton::RootSpace::kReference`: its world transform
  relative to an upright frame at the actor's position and heading, translation
  divided by its parent's world scale. The receiver applies it as COM's local
  under its upright root at the same position and heading. Outside a ragdoll COM
  keeps its local (`kParent`); upright, both read the same. A change logs `Local
  skeleton pose root space`. The source also clears `grounded` while ragdolled
  ([Locomotion](locomotion.md#source-capture)).
- **Hook.** The pose copy of `BShkbAnimationGraph` (ID 63589, SE 62644) writes
  the generated pose into `boneNodes`' local transforms through ID 63856
  (SE 62933). `ActorSkeleton` wraps its calls at ID 63358 + 0x319 (SE 62416 +
  0x267), the manager update, which calls it for every graph under
  `updateLock`, and at ID 63359 + 0x77 (SE 62417 + 0x66). After the copy, a
  posed holder's present bones get their rotations, and COM its translation,
  written over (below weight 1, blended from the copied locals), before Skyrim
  derives world transforms. A bone entry's local transform is found as ID 63856
  finds it: a nonnegative index at +0x08 selects a 0x80-byte slot in the array
  at the node's +0x130, whose object at +0x70, or the slot itself, holds it. The
  slot is a `BSFlattenedBoneTree::BoneEntry`, whose world transform at +0x34
  the reference root space reads.
- **Ragdoll copy.** While a graph's ragdoll is in the physics world (ID 63564),
  ID 63589 skips the copy; ID 63587 queues the graph, and after the physics step
  ID 63563 runs the ragdoll driver, copies into the locals through ID 63856, and
  applies its world-from-model (ID 63569).
- **Threads.** The hook runs on the graph's update thread. Poses and weights
  live in a map keyed like `ActorRegistry` under a shared mutex the hook takes
  shared, skipped by an atomic count while no actor has a pose; the main loop
  replaces an actor's pose each pass exclusively.

### Face

Animations that drive the face through `BSFaceGenAnimationData` (expression,
modifier, and phoneme keyframes, as MFG console functions set them) show on a
posed peer's head during its window, blinks included, and phonemes combine
with its [voice](voice-chat.md#speaking-levels-and-lip-sync) lip sync.

Non-goals: eye direction outside the look modifiers (`eyesHeading`,
`eyesPitch`), faces outside pose windows, and beast heads, which hold no
window.

- **Source.** `SkeletonSync::SampleLocalPose` reads the player's final
  keyframes (`expression3`, `modifier3`, `phoneme3`) under the face data's
  `lock` through `ActorFace::ReadFace`, with each posed checkpoint, and sends
  them as [face weights](network.md#face-weights). While the player's own lip sync holds its mouth open
  (`VoiceChatSync::IsLocalMouthOpen`), `Aah` and `BigAah` are sent as 0, since
  viewers lip-sync the voice themselves; otherwise the viewer's mouth would
  follow two copies of the speech, the received one behind by the checkpoint
  delay. A player without face data sends none.
- **Receiver.** `SkeletonSync` decodes the face with the pose by sequence,
  interpolates each weight linearly toward the next checkpoint's at
  `RemotePose.fraction` when both carry one, and passes it to
  `ActorFace::SetFace` with the pose's blend weight, so the face blends in and
  out with the skeleton. A posed checkpoint without a face, and the pose's
  release, call `ActorFace::ClearFace`.
- **Blend.** Over the head's own finals, each weight moves toward the received
  one by the blend weight; a phoneme moves toward the larger of the two, so
  voice lip sync shows through. A final the engine marks unset (outside
  (0, 1], such as `FLT_MAX`) counts as 0. The blinks are modifiers like the
  others, so a fully shown face blinks only with its source; a blink lasts
  about 0.37 s (`fBlinkDownTime` 0.2 plus `fBlinkUpTime` 0.17), several
  checkpoints.
- **Hook.** `ActorFace` wraps the face update (ID 26598, SE 25983) at its only
  call, ID 26998 + 0xAD (SE 26417 + 0xAD), `BSFaceGenNiNode`'s update, which
  queues the head's morph update when the call returns true. Skyrim copies an
  input keyframe into its final only while one of the input's values is in
  (0, 1], so a final otherwise keeps whatever was last written. A shown face
  therefore restores the head's own finals, saved after the previous update,
  before calling the update, saves them again after it, then writes the
  blended finals and returns true while they changed. A cleared face restores
  them once more on its next update before its slot goes; `ForgetFace`, from
  `ActorRegistry::Unregister`, drops it at once.
- **Threads.** Slots keyed like `ActorRegistry` and by the face data's address
  (compared only) live under a mutex the hook takes briefly before and after
  the update, skipped by an atomic count while no face is shown; the hook holds
  the face data's recursive `lock` across the restore, the update, and the
  write. A rebuilt head (a new face data address) starts without saved finals.

### Budget

A whole pose is 211 B and a [change](network.md#pose-changes) averaged 87 B on
a recorded window, so a posed pair costs about 1.8 KB/s at 20 Hz, only during
windows. A face adds two bytes for an unchanged face and one per changed
weight. At the default `max_posed` of 32 a client receives about 56 KB/s of
poses at most (135 KB/s were every pose whole), however many players pose
around it.

## Engine assumptions

1. IDs 37534, 37537, and 38561 have the entry bytes above and take `this` in
   `rcx` and the target in `rdx`; 38561 returns in `al` and false on its own
   early rejects.
2. ID 38603 takes the attacker in `rcx`, is the only caller of 38628, treats a
   null result as no target, and calls 38627 twice. Where ID 39033 holds it
   only queues itself (ID 36915) and returns. ID 38628 returns at once with an
   actor it strikes and otherwise applies the object hit itself (`DamageObject`
   at ID 38628 + 0x1234, SE 37674 + 0xF9F), and nothing in it needs the rest of
   the hit frame to have run. A remote swing reaches objects through no other
   function. ID 38627 takes aggressor,
   target, and optional projectile in `rcx`, `rdx`, `r8`; its callers are 38603
   and 44218 (the actor resolved from the shooter). Its first 9 bytes return on
   a null target, and no branch targets bytes +9 to +0x10.
3. ID 39643 has one caller, ID 39642 + 0x32C, which passes the item for the
   speaker in `r8`; it stores it at `middleHigh+0x360` and releases `*rdx`.
   Every hit on a remote actor reaches it.
4. ID 37577 takes the actor in `rcx` and returns in `al`. ID 42704 has one
   caller, takes the knowledge in `rcx` and a `DetectionState` in `rdx`.
5. `TESObjectREFR::ActivateRef` (ID 19796) sends `TESActivateEvent` through
   `ScriptEventSourceHolder` (+0x58) before testing blocked activation, except
   for default processing only; for the player it returns earlier without the
   event when the base's full name is empty and the reference is neither water
   nor a door (`PlayerLabel::Format` never leaves a base unnamed; the vanilla
   horse is named). The blocked test (`ExtraFlags` bit 0) skips the base's
   `Activate` (vfunc 0x37) unless it is the player's own occupied furniture.
   The crosshair update (ID 40621, SE 39535) calls the base's
   `GetActivateText` (vfunc 0x4C; `TESNPC`'s is ID 24716, SE 24212) and shows
   no prompt when it returns false. The local player's crosshair Activate on a
   remote actor or mount reaches ID 19796 with the player as activator.
6. Precision's patches inside ID 38628 (its point collector cast and hit data
   populate calls) change nothing for a call made outside its own pending hit,
   when its cached attack data is clear. Precision's update fills that data on
   the main thread, so a stand-in's swing that runs 38628 on a job thread at
   that moment can skip its cast and hit nothing.
7. With its movement update skipped and `kNoSim` set, a network-placed actor
   stays exactly where `SetPosition(..., true)` puts it, with no other writer.
8. No combat path adds a remote actor to a local combat group's targets without
   passing 37532/37534 or `StartCombat`, and clearing `kPlayerTeammate` starts
   no crime or assault reaction (the runtime base has no factions).
9. Bashes and unarmed attacks land through 38603.
10. Every other bark starts through 39642/39643; otherwise voice playback
   (ID 37542) is the fallback.
11. Suppressing detection has no visible side effect, such as missing head
    tracking.
12. A graph driven by the published Speed plays at the speed the actor's own
    movement would drive; `kSupport` set outside `Move` is not overwritten while
    `Move` is skipped; trigger volumes detect actors only through the character
    body.
13. The death items path (ID 37198) needs no guard. `Actor::DoDamage` (ID
    37335, SE 36345) changes health only through its one call to ID 38468 (SE
    37523), with the modifier, actor value, negated damage, and attacker
    (checked by disassembly on 1.7.104 and 1.5.97).
14. Precision (read from its source): `RequestPluginAPI` returns the same
    `IVPrecision4` object for V3; its interfaces declare no virtual destructor,
    so `AddPreHitCallback` is slot 0 and `ToggleDisableActor` slot 23; a
    disabled actor gets no attack collisions and no hittable bodies; the
    disabled set clears only on a player world change; pre-hit callbacks run
    on the main thread, and the callback's `std::function` and returned
    `std::vector` match across the two DLLs (both MSVC STL, no iterator
    debugging).
15. The SE 1.5.97 counterparts, matched by instruction sequence and callees:
    combat 36534 (37534), 36537 (37537), 37608 (38561), 37650 (38603), 37674
    (38628), 37673 (38627), 38858 (39895); spell fire 33629 (34407); reactions
    38612 (39643), 34414 (35221), 102158 (109588), 36575 (37577), 41626 (42704),
    37672 (38626) calling 37752 (38697); ghosts 36286 (37275), which 37650 calls
    first about its target too, and 36287 (37276).
    Hostility, IsHostileToActor, spell fire, the swing target, and the reaction
    detours have the same entry bytes on SE; StartCombat and the hit frame open
    with `mov r11/rax, rsp; push rsi; push rdi` (5 bytes), the actor hit with
    `mov rax, rsp; push rdi; push r12` (6 bytes) after the same 9-byte guard,
    and the knock with `mov rax, rsp; push rbp; push rdi` (5 bytes). No branch
    targets the interior of a replaced SE prologue. On SE the hit frame calls
    the actor hit once (+0x38B).
16. [Light budget](#light-budget), 1.7.104: `ShadowSceneNode`'s light update
    (ID 106342, for each light queued by ID 106335) and per-pass dynamic point
    light update (ID 106392) detach a light from every geometry (ID 108285)
    while its `NiLight` has `kHidden` (flags +0xF4 bit 0) or fade (+0x134)
    below 0.05, and light it again once cleared. ID 106392 removes a light whose
    `NiLight` reference count is 1. ID 106335 adds queued lights under
    `lightQueueLock` (+0x1A8). A spell's hand light is
    `TESObjectLIGH::GenDynamic` (ID 17610) on the caster's magic node with
    forced dynamic (ID 34151), stored in `ActorMagicCaster::light`.
17. A torch's light, like the hand light, is an `NiLight` under the actor's 3D,
    whose first `userData` above is the actor, updated every pass as a dynamic
    point light; the engine never app-culls an actor's `NiLight` itself; SE
    treats the flag and fade the same way.
18. [Skeleton pose](#skeleton-pose): Pandora, Nemesis, and FNIS never reorder
    or remove the first 1217 events of the vanilla `0_master` list; a patch
    names its machines and states differently from every vanilla one (a modded
    behavior in a vanilla-named state holds a window only its first second);
    `kIsInKillMove` is set on attacker and victim, and the victim is `kDying`
    from the clip's start.
19. [Solid remote actors](#solid-remote-actors), read from both executables: a
    controller colliding with a remote character body is blocked as by a local
    NPC's, and the warped body does not drift; an arrow's collision with an
    actor pairs its `kProjectile` body with the actor's `kCharController` body
    (`L_PROJECTILE` collides with `L_CHARCONTROLLER` and `L_BIPED_NO_CC`, not
    `L_BIPED`).
20. [Do-nothing procedure target](#do-nothing-procedure-target), 1.7.104: the
    procedure update (ID 39637) picks the procedure per package type, the
    do-nothing type's only entry being ID 39268. It calls
    `DrawWeaponMagicHands(false)` and returns while `WEAPON_STATE` is not
    `kSheathed`; otherwise it resolves `AIProcess::target` (+0x114): empty, it
    runs ID 39799 (sets one only for a package with target data, Sandbox, or
    Patrol) and advances the procedure (ID 39158); set, it requests
    `kActionIdle` (`SetupSpecialIdle`, ID 39256). `DrawWeaponMagicHands`
    (ID 37279) leaves `kWantToSheathe` when the sheathe is refused and turns it
    into `kDrawn` on a draw request. SE is assumed to share this procedure.

21. [Face](#face): the face update (ID 26598, SE 25983) takes the face data
    in `rcx`, the frame delta in `xmm1`, and whether to blink in `r8b`, holds
    the data's `lock` itself, and returns in `al` whether the finals changed.
    It writes the blink into `modifier3`'s values 0 and 1 before copying the
    inputs. Its only call is at ID 26998 + 0xAD (SE 26417 + 0xAD), which queues
    the morph update on true and skips the call while bit 2 of the node's
    +0x160 flags is clear. In first person the player's third-person head keeps
    updating its finals.

22. [Detection](#detection): the detection calculation (ID 37774, SE 36758)
    reads the target's movement and sneaking only through its single calls to
    ID 37953 (SE 36928), ID 37234 (SE 36252), and the first call to ID 24917
    (SE 19632), which pass the target and feed the sneak formula (ID 26365);
    the later sneak check passes the detector. `IsMoving` and `IsRunning` ask
    the movement controller (+0x150), which never moves a network-placed
    actor, and the sneak check reads the `ActorState` sneaking bit, which
    nothing sets on a remote actor (checked by disassembly on 1.7.104 and
    1.5.97).

23. [Destruction stages](#destruction-stages): the destructible damage function
    (ID 14158) stores `ExtraObjectHealth`, then sends
    `TESDestructionStageChangedEvent` `{NiPointer<TESObjectREFR> target @0,
    uint32 oldStage @8, uint32 newStage @0xC}` once per call that raises the
    stage, whatever the number of stages crossed, on the calling thread. It
    enters a stage when the rounded-up percent of the health left is at most
    the stage's `healthPercentage`, reaches 0 only when the damage covers the
    whole health, returns at once for a disabled or deleted reference, one
    without 3D (vfunc 0x70), zero damage, or no health left, and stops at a
    `kCapDamage` stage. Without `ExtraObjectHealth` the health is
    `DestructibleObjectData::health`. `DamageObject` (ID 19526, not overridden
    by `Actor`) passes its second argument to it, where true skips the next
    stage's `kIgnoreExternalDamage` stop, and itself skips a reference with
    flag bit 23 unless it is true. The swing's hit target calls it through the
    vtable (38628 + 0x1234, SE 37674 + 0xF9F). Melee sends `TESHitEvent`
    (ID 38668) at ID 38628 + 0x79D, before its `DamageObject`; projectile
    impacts (ID 44207) and explosions (ID 43849) send it too (checked by
    disassembly on 1.7.104).

## Acceptance criteria

1. Bandits, draugr, and predators never detect, draw on, or attack a remote
   actor. Guards and townsfolk raise no alarm and do not flee because of it.
   Followers do not attack it, except a shared enemy's stand-in
   ([Companions](companions.md#fighting)).
2. A local actor hit by a remote swing does not enter combat with it. A remote
   melee, bash, unarmed attack, or arrow deals no damage, stagger, hit reaction,
   or impulse to any actor, also with Precision installed (`Precision
   interface V3 found`), nor, unless it is a party member's, to any object.
3. A party member who cuts or burns the Bleak Falls Barrow web breaks it in
   the local world too, and the local game sets the quest stage and plays
   Arvel's scene; whatever friendly fire says, its swing at a barrel or a
   destructible object damages it, while a local actor it strikes takes
   nothing. A remote player outside the party breaks nothing.
4. Combat between local actors and the local player is otherwise unchanged.
5. Hitting a remote actor produces no hit line or grunt; near a fight, crime,
   or sneaking player it speaks no combat, alarm, or detection line, and never
   flees or cowers.
6. Local NPCs still greet, look at, and detect remote actors.
7. Hitting a drawn remote actor does not replay its equip animation; the actor
   stays on the do-nothing package (27) and still uses furniture.
8. A remote actor walking through NPCs, a doorway, or clutter, or idling inside
   an object, moves without shaking, also after a dismount. Outside the party,
   the local player walks through it on foot and riding, and nothing local is
   pushed.
9. A swimming remote actor swims (`supported=false`) and leaves swimming when
   its player wades out (`supported=true`), also up a shallow shore.
10. Placement owners log `owner=furniture`, `owner=mount`, `owner=death`, and
   `owner=network` around each interaction; a dying actor ragdolls onto the
   ground. A remote actor outside the party on a pressure plate does not
   trigger it.
11. With more remote torches or flame spells than `[Advanced] LightsLimit`,
    only that many nearest the camera light their surroundings, the rest still
    show their flames, and players at about the same distance do not trade the
    light. At `0` none lights anything; a freed slot goes to the next light. The
    world's own lights stop flickering.
12. A source gliding with Paraglider and climbing with SkyParkour shows its
    glide and climb on viewers with and without the mods: the actor blends into
    the pose, follows the source's positions without sinking under a climb, and
    blends back after landing. Between windows, checkpoints carry no pose.
13. A modded emote held by the source shows on a viewer who joins during it.
14. With more posed players than `interest.max_posed`, the nearest that many
    show their poses and the others their vanilla reproduction, without
    trading places.
15. Sitting, mounting, dying, and transforming during a window hand the actor
    back to its graph without a lasting wrong pose.
16. A source in first person shows its climb on peers as in third person.
17. A staggered source shows its stagger on peers, and the JellyFish SnowAngel
    power shows on viewers with and without the mod; each window closes with
    `reaction-ended`.
18. A source's kill move shows the source's side on peers; a source killed by a
    kill move ragdolls on peers as soon as it dies.
19. A source knocked down by Unrelenting Force or a giant shows the fall,
    ragdoll, and get-up on peers.
20. Solid or passable, a remote actor's swing, bash, and bow shot do nothing
    locally (an arrow it launches is for show,
    [Shots](combat-presentation.md#shots)), and the local player's attacks on it
    show no damage, sound, blood, stagger, or reaction, unless friendly fire
    lets a party hit land ([Damage](damage.md)). The player's arrow stops on a
    solid remote actor.
21. A standing party member's actor blocks the player and a walking NPC, stops
    arrows and spells, and sets off a pressure plate; through any other remote
    actor all pass. Joining or leaving the party applies on the actor's next
    pass.
22. A remote actor that shouts, then draws and attacks or casts, draws once and
    plays every attack and cast, without `MotionDrivenIdle` blocked every pass
    or repeated `Remote actor weapon state opposes the network` lines.
23. Pushing a remote actor or its mount with Get Out of My Way, or catching it
    in a local explosion, neither staggers nor ragdolls it (`Suppressed knock of
    remote actor`); local NPCs are still pushed.
24. A source whose animation or MFG console call sets an expression, brows, or
    mouth shapes during a pose window shows them on viewers with and without
    the animation mod, blended in and out with the pose; the viewer's actor
    blinks with the source, speaks over the mouth shapes while its player
    talks, and returns to its own face after the window.
25. A party member whose swing, arrow, or spell moves a destructible object to
    a new stage in its world moves the local copy to that stage while it is
    loaded, also where the stand-in's replayed swing missed, and the object's
    script reacts as to the local player; the local player's hits do the same
    in the members' worlds. The object changes when the message
    arrives, before the stand-in's swing, and that swing does not move it
    further. A stage only a stand-in's replay caused is not sent
    back, and a destruction from a player outside the party changes nothing.
26. With `[Gameplay] QuestingMode` on, an enemy a party member finishes in the
    leader's world advances the leader's quests and kill statistics as the
    leader's own kill would; with it off, the kill is the stand-in's.

## Known limitations

- A solid remote actor pushes clutter more weakly than the local player
  ([Solid remote actors](#solid-remote-actors)).
- The skeleton pose's COM translation is the source skeleton's, so an actor of
  another height, race, or skeleton stands slightly too high or low during a
  window. A kill move shows only the source's side; a reaction shows the
  source's clip, not a viewer's replacer. A window shows the source's variant
  of a modded animation without its props, sounds, or contrails.
- Weapon hits between the local player and a remote actor show nothing, not
  even impact sound or blood. The arrows and bolts a member's stand-in
  launches damage nothing ([Shots](combat-presentation.md#shots)), so its shots
  reach objects only through its [destruction stages](#destruction-stages).
- Each world decides a member's object hit on its own (with Precision, the
  source's by the weapon's collision and the others by the stand-in's vanilla
  reach cast), so a stand-in's replay can damage an object more or less than
  the member did. A stage the member's world reaches follows on the others; a
  stage only the replay reached, and health lost short of a stage, stay in
  that world. A replayed hit that trails its checkpoint by more than the 0.3 s
  margin, such as a slow projectile's, lands after the destruction and counts
  that hit's damage twice.
- An object changes one playout delay (at most 0.5 s) before the member's
  stand-in is seen to strike it.
- A destruction reaches only members whose copy of the object is loaded: one
  that loads it later, or another space, keeps it as it was, and no stage is
  sent again.
- A member's actions advance a quest only where the object's script does not
  test the player: a trigger that compares its actor with `Game.GetPlayer()`,
  such as the web's `SpiderWebAnimationsSCRIPT`, ignores a stand-in. A member's
  spell explosion breaks nothing beyond what its projectile strikes while
  friendly fire is off, since a remote projectile then makes no explosion
  ([Spell world isolation](combat-presentation.md#spell-world-isolation)).
- [Solid remote actors](#solid-remote-actors) set off local traps, pressure
  plates, and trigger volumes, including quest and scene triggers, and push
  clutter, so a party member or a shared enemy stand-in can change the local
  world. An actor turned solid while overlapping a body collides with it only
  once they separate.
- A member's kill that Skyrim counts as a murder is the local player's murder
  while questing mode is on ([Kill credit](#kill-credit)). A kill whose
  stand-in is gone by then, such as by a burn that outlasts it, counts for
  nobody.
- Skeleton (bone) bodies are not isolated: local spells, melee, traps that test
  them, and the crosshair still find the actor. Isolating them would need the
  bit on every bone body, reapplied after a 3D rebuild and restored on death.
- The light budget counts only remote actors' lights under their 3D, not
  projectiles, impacts, or the local world's lights; a new remote light can show
  for one pass.
- Local actors' non-combat awareness (detection, head tracking, greetings,
  pathing) is not suppressed. Explosions and magic from sources other than the
  actor's own draws and casts are not isolated.
- Hooks considered and not adopted: voice playback (ID 37542), which mutes every
  voice line; package selection (IDs 39114, 38959), which would remove the frame
  a reaction package runs; engine position writes (ID 19790).
