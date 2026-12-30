# Remote Actor

## Status

Not confirmed in game: [face](#face) blinks, [reaction windows](#source-window)
for staggers and kill moves (a knockdown has run),
[knock isolation](#knockdowns), and more posed players than
`interest.max_posed`.

## Scope

A remote actor is a local `RE::Actor` that stands in for a player who lives in
another world. This system owns what makes it one: spawning and registration,
readiness, the per-actor engine update, the animation firewall, graph recovery,
survival, isolation from the local world in both directions, the budget of
scene lights its torches and spells take, showing its player's custom
animations through the [skeleton pose](#skeleton-pose) and [face](#face), and
the engine side of its [voice](#voice). The local world neither fights, moves,
nor is moved by a remote actor, and the actor's own AI does not react to the
local world; party play makes the exceptions named below.

A party leader's shared enemy and another member's companion are shown as the
same kind of actor ([Shared actor stand-ins](#shared-actor-stand-ins)), and a
member's own hostile actors held out of play ([Hold](shared-enemies.md#hold))
are isolated like remote actors.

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
| `actor/RemoteActor.h` | The replicated instance: handle, readiness, movement, animation, and furniture state |
| `actor/ActorRegistry` | Registered identity and per-actor flags, queried under a lock by hooks on any thread |
| `actor/AnimationFirewall` | Rejects locally injected graph events; network dispatch bypasses it |
| `actor/GraphRecovery` | Detects a local hit reaction and reverts the graph or resets 3D |
| `actor/SurvivalPolicy` | Actor flags, combat sanitization, package takeover, damage, kill, and magic guards |
| `actor/CombatIsolation` | Hostility, combat start, melee and actor hit, knock, and arrow release hooks, and the kill move condition in a party |
| `actor/SpellIsolation` | Spell fire and cast hooks ([Combat presentation](combat-presentation.md#isolation)) |
| `actor/DestructionStages`, `sync/destruction/DestructionSync` | Objects the local side damages and their stage rises, sent to the party, and the members' applied ([Destruction stages](#destruction-stages)) |
| `actor/PrecisionIsolation` | Excludes remote actors from Precision through its interface |
| `actor/RaceMenuOverlays`, `actor/RaceMenuBodyMorphs` | A peer's RaceMenu [overlays](appearance-and-equipment.md#overlays) and [body morphs](appearance-and-equipment.md#body-morphs) |
| `actor/ReactionSuppression`, `actor/ScenePackageSuppression` | Dialogue, flee, detection, hit stand-up, and scene package hooks |
| `actor/DetectionPresentation` | The movement and sneaking local detection hears from a remote actor |
| `actor/RemoteCollision` | Placement ownership, the skipped movement update, collision, support, controller step time, Speed channel |
| `actor/RemoteLights` | Keeps the configured number of remote actors' scene lights lit |
| `actor/ActorLipSync`, `actor/VoiceOcclusion` | Mouth openness and head-to-head occlusion rays |
| `runtime/RemoteActorActivation` | The local player's activation of a remote actor: the dead body's prompt and the player menu request |
| `sync/skeleton/PoseWindow`, `actor/ModdedGraph`, `actor/GraphVocabulary` | When the local player's checkpoints carry a pose: the window, the active modded graph states, and the vanilla names (`actor/VanillaGraphNames.h`) |
| `sync/skeleton/SkeletonSync`, `actor/ActorSkeleton`, `actor/ActorFace` | Sampling the local pose and face, and blending a remote actor's over its graph's output |
| `runtime/CodeDetour` | Entry and call-site detours |

## Spawn

`ActorSpawner::Spawn` creates the reference with `CreateReferenceAtLocation` at
the target position and heading, in the loaded exterior cell containing it or
the local player's interior, as a persistent reference so it survives exterior
cell unloads within one worldspace.

- The base is the runtime `TESNPC` from [Appearance and
  equipment](appearance-and-equipment.md#actor-base). `PlayerBase` (`00000007`)
  is refused: its reference never completes actor and 3D initialization.
- Activation is blocked, so Skyrim starts no dialogue and a dead body opens no
  container. Activating a live actor still sends `TESActivateEvent`, which
  opens its player's menu
  ([UI overlay](ui-overlay.md#player-menu-in-the-world)). A dead actor and
  another member's companion show no prompt: `RemoteActorActivation` replaces
  `TESNPC`'s `GetActivateText` (vfunc 0x4C).
- AI stays enabled for the actor's whole life: graph and controller only finish
  initializing and keep updating in Skyrim's normal processing.
- It is registered with `ActorRegistry` right after creation, before any hook
  can see it, and unregistered before the reference is deleted; its
  [Precision exclusion](#precision) follows the same span.
- The reference must not carry `kCollisionsDisabled`, and the update loop never
  calls `MoveTo(player)`, since an exterior actor may occupy another parent
  cell than the local player.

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
   or place the actor by the network
   ([Placement ownership](#placement-ownership));
8. hold the idle turn state and apply the staged graph state
   (`ActorAnimation::ApplyAnimationUpdate`);
9. attempt a deferred furniture entry, which then owns placement;
10. choose the translation mode ([Locomotion](locomotion.md#translation)),
    posed while a [skeleton pose](#receiver) has weight, and unless it holds,
    apply heading and translation (`ActorMovement::ApplyTranslation`).

A rider and a mount have their own updates (`UpdateRider`, `UpdateMount`,
[Native interactions](native-interactions.md#mounts)).

## Registry

`ActorRegistry` is the only remote-actor state hooks on worker threads read.
Hooks on hot engine paths skip its lock when an atomic count says no actor
needs them. The lock is a `std::shared_mutex`: registrations change only on the
main loop, so that thread reads them and the fields only it writes without the
lock, and locks exclusively to write a field other threads read. Per actor it
holds:

- identity and graph holder, indexed by actor, by handle (so AI threads never
  resolve one), and by `MagicTarget` and `ActorValueOwner`, so damage and magic
  hooks, which see every actor, find a remote actor without scanning;
- ownership flags that open the firewall: furniture, cast, voice, mounted
  rider, dead;
- `partyMember`, and `enemy` or `companion` for a
  [shared actor's stand-in](#shared-actor-stand-ins);
- `networkPlaced`, the published graph Speed, mount gait speed, flight
  channels, and attack speed scale;
- the furniture each actor holds, for the local activation hook ([Native
  interactions](native-interactions.md#shared-furniture)).

## Animation firewall

A hook on `Character`'s `IAnimationGraphManagerHolder::NotifyAnimationGraph`
rejects every graph event local gameplay, AI, or mods send to a registered
actor, logging rejections per event name, throttled. Network presentation calls
the saved graph function directly.

- The firewall is enabled once the graph accepts its initial network state; it
  opens while a replacement graph initializes and closes once the network state
  is restored.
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
| `combatStanceStart`, `combatStanceStop` | A creature stand-in's native draw and sheathe | [Shared actor stand-ins](#shared-actor-stand-ins) |
| Every event | While furniture, a mount, or death owns the actor | [Native interactions](native-interactions.md) |

- Names compare case-insensitively, as graph events do.
- On a mount, Skyrim's gait events are blocked instead, and on a flying mount
  its flight events ([Native interactions](native-interactions.md#mounts)).
- Idles the actor's own AI or packages request never take graph ownership.
  Network idles go through the bypass
  ([Idle presentation](idle-presentation.md#queue)).
- `ForceDefaultGraphState` sends `IdleForceDefaultState` past the filter, then
  raises a carried torch again, since the reset drops the torch arm layer.

### Graph channels

Skyrim copies each actor's own movement into graph variables during every
animation update, after main-loop writes. For a registered actor the hooks
report network values instead: `ActorDirectionChannel` the network direction,
`ActorTurnDeltaChannel` 0, and `ActorSpeedChannel` the Speed `ActorAnimation`
published, or a mount's, rider's, or airborne stand-in's speed
([Graph speed](#graph-speed)).

A flying mount's or an airborne dragon stand-in's `ActorTurnDeltaChannel`
reports its turn rate, and `ActorTargetSpeedChannel` and
`ActorPitchDeltaChannel` its target speed and pitch rate
(`ActorRegistry::GetFlightChannels`,
[Dragon flight](native-interactions.md#dragon-flight)).

`ActorWeaponSpeedChannel` and `ActorLeftWeaponSpeedChannel` keep the actor's
own value multiplied by its attack speed scale while attacks catch up
([Combat presentation](combat-presentation.md#catching-up)).

### Graph recovery

Some hit reactions enter the graph below `NotifyAnimationGraph`. A
`TESHitEvent` for a registered actor, or stagger or recoil state seen by
polling, queues a recovery; the hit callback never touches the actor. On the
next update the firewall opens and `RevertAnimationGraphManager` (ID 32883, SE
32139) resets the whole graph; `DoReset3D(false)` is the fallback when the
revert fails or the graph is not ready within 2 s. A recovery, or a detected
graph manager replacement, invalidates all dispatch bookkeeping. Translation
pauses until graph and controller have been ready for two consecutive passes;
then the newest checkpoint is replayed and a held idle re-entered
([Idle presentation](idle-presentation.md#re-entry)).

A shared actor's stand-in recovers only from ragdoll, knock state, or
paralysis: its stagger and recoil come from its source's
[replayed](shared-actors.md#replay) reaction, and a revert would leave its
graph sheathed while `ActorState` stays drawn, so it would refuse every later
attack.

## Survival and AI policy

- `ApplyRemoteReplicaPolicy`, every update, clears `kPlayerTeammate`,
  `kCanDoFavor`, `kCanSpeak`, `kAttackOnSight`, and `kAngryWithPlayer`,
  disables attacking and casting, and marks the AI process as ignoring combat.
  Presentation clears `kAttackingDisabled` or `kCastingDisabled` only for one
  synchronous dispatch; a held cast or shout keeps `kCastingDisabled` clear.
- `SanitizeRemoteCombatState`, once per pass, stops combat, clears flee flags,
  stops alarms, resets a fear emotion, takes back any engine-selected package,
  and clears the do-nothing procedure's target.
- **Health:** guards on `KillImpl`, `KillDying`, `HandleHealthDamage`, health
  `ModActorValue`, and `DoDamage`'s health write keep the actor alive. The last
  is a call detour in `Actor::DoDamage` (ID 37335, SE 36345), whose write (ID
  38468, SE 37523) the `ActorValueOwner` hook never sees, so a local hit never
  lowers a remote or held actor's health, not even for a moment. Each update
  also holds its health at `RemoteActor::health`: full, or a party member's or
  shared actor's own ([Member health](damage.md#member-health)).
- **Magic firewall:** `MagicTarget::AddTarget` on `Character` refuses a hostile
  or detrimental effect, and any shout's effect unless the actor cast it on
  itself, since effects through projectiles do not always keep their caster. A
  shared actor's stand-in keeps the hostile effects it casts on itself
  ([Stand-in](shared-actors.md#stand-in)). An effect of the local player that
  it refuses on a captured hit's target is measured first
  ([Damage](damage.md#spells)), and may attach for show with its changes cut
  ([Shown effects](damage.md#shown-effects)). Each update dispels an effect the
  hook missed by the same rule.
- A dead registration lets damage through and stops reasserting the policy
  ([Death](native-interactions.md#death)).

## Combat isolation

Local actors never become hostile to a remote actor, target it, or start combat
with it. Its replayed swings hit no actor, its native spells show but act on
nothing ([Spell world
isolation](combat-presentation.md#spell-world-isolation)), the local player's
attacks on it do not land, and nothing local staggers or knocks it down. A
party makes these exceptions:

- **Party hits:** the local player's melee hit or arrow on a member's stand-in
  runs the native actor hit, made harmless to the stand-in and
  [captured](damage.md#capture), and a member's hit on the local player runs it
  with the stand-in as aggressor. A member's spells reach the local world as
  [Reach](combat-presentation.md#reach) says, and its swings and spells damage
  [objects](#object-damage).
- **On the leader**, a shared enemy and a member's or companion's stand-in
  (`HitCapture::IsEnemyEngagement`) pass the hostility and `StartCombat` hooks,
  so the enemy fights the stand-in. The enemy's hostility toward it is the
  engine's answer about the local player, and for a commanded enemy also about
  its commander: the stand-in's runtime base has no faction, so the engine
  would judge it a neutral stranger. The leader's followers and other local
  actors stay isolated.
- **On a member**, a shared enemy's stand-in and the local player are hostile
  to each other in every query, though `StartCombat` still refuses it. The same
  holds between it and one of the member's own companions while it is
  [engaged](companions.md#combat-start), whose `StartCombat` runs the original.
- **Held actors** are treated like remote actors in every hook
  ([Hold](shared-enemies.md#hold)).

The policy clears `kPlayerTeammate`, with which the hostility decision (ID
37534) would replace the actor with the player, but very aggressive actors
attack neutral targets too, so hooks decide.

### Hooks

Hooked at their entry, so every caller, AI threads included, sees the same
answer:

| ID | Function | With a remote actor on either side, but for the exceptions above |
| --- | --- | --- |
| 37534 | Hostility decision `(actor, target, aggression, mode)`; the wrappers 37532 and 37533 tail-call it, and it holds the frenzy check | returns false |
| 37537 | `Actor::IsHostileToActor` (faction-reaction path) | returns false |
| 38561 | `Actor::StartCombat` (also reached from hits) | returns false |

Remote attack animations play natively, so their `HitFrame` annotations run the
local hit pipeline. More hooks drop hits:

| ID | Function | Hook | Drops when |
| --- | --- | --- | --- |
| 38603 | Melee hit frame `(attacker, leftHand, hitsTarget)`: the swing's target, from ID 38608 or, when that finds none or a ghost, from 38628, and the actor hit on it | entry | the attacker is remote. A party member's swing with `hitsTarget` runs 38628's original alone ([Object damage](#object-damage)) |
| 38628 | Swing hit target `(attacker)`: casts the weapon's reach, returns an actor it strikes, and handles any other reference itself | entry | the same |
| 38627 | Actor hit `(aggressor, target, projectile, leftHand)`: damage, stagger, hit effects, `TESHitEvent` | at +9, past its null-target guard | the target is remote, or the aggressor is and `GameplayPolicy::MayAffectWorld` or `MayReach` refuses the hit; never for a network hit or one `HitCapture::Begin` takes |
| 37275 | `Actor::IsGhost` as 38603 first asks it | call detour in 38603 | never; returns true for a held actor, so the frame uses 38628's reach cast |

The melee hook also covers the queued path (ID 36915 defers to task ID 36991,
which calls 38603 again). The actor hit is filtered at its entry because combat
mods call it directly, and because a local arrow reaches it through the
projectile impact (ID 44218).

### Kill moves

While the local player is in a party, no kill move starts in the local world
([Party](party.md#kill-moves)). Every vanilla kill move root idle but the
bleedout ones requires the `ShouldAttackKill` condition on the attacker.
`CombatIsolation` replaces that condition's function in the script command
table (`SCRIPT_FUNCTION::LocateScriptCommand`) and answers 0 in a party. The
bleedout roots (`KillMoveBleedOutRoot`) require a victim that is not essential,
which a remote actor and the local player in a party are, so they can still
finish another actor in bleedout.

Outside a party, the [animation firewall](#animation-firewall) rejects a kill
move's pair on a remote actor's graph, so that swing lands nothing.

### Object damage

Goal: a party member's actions break and damage objects in the local world as
the local player's would, and a destruction stage a member's world reaches is
reached in every member's world, so object scripts react and quests advance in
each player's own world without quest state on the network, such as from the
web in Bleak Falls Barrow. Non-goals: gating it by friendly fire, which governs
harm to players; damage to objects from other remote players or shared enemies'
stand-ins; the health an object loses short of its next stage, and stage
recovery.

`GameplayPolicy::MayDamageObjects` is true for a party member's remote actor.

- **Melee:** for a member's swing the melee hook runs only the original swing
  hit target (38628), which handles a struck reference that is not an actor
  itself: impulse, `TESHitEvent`, impact effects, and `DamageObject`. The actor
  it returns is dropped. Where `TaskQueueInterface::ShouldUseTaskQueue` holds,
  the hook calls the original hit frame, which only queues itself as a task.
  With Precision, a stand-in still takes this vanilla path, so an object takes
  one hit per swing.
- **Spells:** the destructible damage hook ([Spell world
  isolation](combat-presentation.md#spell-world-isolation)) passes a member's
  damage to a reference that is not an actor, whatever friendly fire says.

#### Destruction stages

Each world decides a member's object hit on its own, so a stand-in's replayed
swing can miss what the member's world hit. A stage the member's world reaches
through its own side is therefore also sent as `ObjectDestruction`
([Network](network.md#party)), and every member's world follows it.

- **Marks:** in a party, `DestructionStages` marks each object with destruction
  data that the player's side (`EnemyRules::IsPlayerSide`) damages, from
  `TESHitEvent` and the queued destructible updates, for 5 s
  (`kDamageMarkTime`). Either source may fire off the main-loop thread.
- **Capture:** a marked object whose stage rose
  (`TESDestructionStageChangedEvent`) is sent with its form reference and its
  health per mille, rounded down but 1 while any is left, so a receiver passes
  every stage it passed. A stand-in's replayed hit is not on the player's side,
  so the stages it causes stay in that world.
- **Apply:** a loaded object above the received health is damaged through
  `DamageObject` until it is at most half a per mille below it, so the engine
  enters the stages, swaps the model, and sends `OnDestructionStageChanged` as
  for the local player's damage. A capping stage stops one call at its
  threshold, so the call repeats, at most 16 times.
- **Replay:** the message arrives about one playout delay before the stand-in
  replays the same moment, whose own hit could push the object a stage further.
  So once the object was applied, that peer's damage to it is ignored for its
  playout delay plus 0.3 s (`kReplayMarginSeconds`).
- A share carries over modlists with other health values; with another stage
  table the object stops at the same share, which may be another stage.

### Kill credit

Goal: a kill a remote player's stand-in makes in the local world counts for the
local player's quests, since vanilla quests and statistics know one player.
While `[Gameplay] QuestingMode` is on, the `KillImpl` hook on `Character`
passes the local player as the killer in place of a registered actor that is
not a shared enemy's stand-in (`GameplayPolicy::GetCountedKiller`), whatever
dealt the damage.

- Skyrim credits followers the same way: the kill handler (ID 37896, SE 36872)
  replaces a killer that has `kPlayerTeammate` with the player. A stand-in's
  flag is kept clear, so the hook does it.
- The handler lets only the player kill a protected actor (ID 37229), so a
  member's killing blow on one passes that check too.
- Only the death changes: aggression, hit events, and damage keep the stand-in
  as their source.

### Knockdowns

`AIProcess::KnockExplosion` (ID 39895, SE 38858), which staggers or ragdolls an
actor away from a point, returns without acting for any registered remote
actor, and for a local actor a party member's explosion may not reach. Its
callers include Papyrus `PushActorAway`, explosions, and hit processing. Push
mods pass the magic firewall, and a local ragdoll would fight the network
placement every pass. The source's own knockdowns reach peers through
[pose windows](#source-window).

### Precision

Precision replaces melee hit detection with weapon collision bodies and applies
its own hit stop, impulses, and reactions before calling the actor hit.
`PrecisionIsolation` takes remote actors out of it, so they fall back to the
vanilla hit frame, which the hooks drop:

- `Initialize` at `kDataLoaded` calls `Precision.dll`'s `RequestPluginAPI` with
  `InterfaceVersion::V3`, keeps `ToggleDisableActor` (virtual slot 23), and
  registers a pre-hit callback (`AddPreHitCallback`, slot 0). Without V3 the
  actor hit hook is the only guard.
- Every remote actor and mount is excluded from its spawn to its removal.
  Precision clears its disabled actors when the player's `bhkWorld` changes, so
  `Update` reasserts the exclusions for 1 s after that.
- [Party hit targets](damage.md#precision) are the exception (`SetHittable`).
  The pre-hit callback then drops every Precision hit with a remote or held
  actor on either side, except one `HitCapture::MayLand` passes, before
  Precision's hit stop, impulse, and events. If Precision refuses the callback,
  no stand-in is made hittable.
- Precision processes a contact after the physics step that found it, so the
  callback first drops a stale hit (`CombatIsolation::IsStaleHit`): a deleted
  attacker or target, or an attacker without a process, which 38628 reads
  unchecked. A stand-in removed during its own swing reaches this.

### Detours

`CodeDetour` copies the first entry bytes, ending at an instruction boundary
and position independent, into an SKSE trampoline gateway that jumps back, then
writes a 5-byte branch to the thunk; an offset moves the detour past an entry
guard that only returns. The bytes are compared first. When another plugin's
branch sits there instead, the detour chains to its destination; any other
difference skips the hook with an error that lists the bytes found.

A plugin that later hooks the same entry by copying its first bytes breaks, so
a function with few callers is detoured at its call sites instead.
`WriteCalleeDetour` finds the site as the caller's first call to the callee,
scanning to the end of the caller's code as `RtlLookupFunctionEntry` reports
it. A site another plugin detoured first is found by the call's argument setup
bytes when the caller gives them, and chained; otherwise the hook is skipped
with an error.

Every chained or failed hook names the other plugin's code as `module+offset`.
Startup logs the game runtime version and which hooks were installed;
suppressions are logged with form IDs and a count, throttled.

## Reaction suppression

A remote actor keeps full actor processing, so its AI still evaluates the local
world. Flags reasserted from the main loop remove a reaction only after the
engine chose it, and some paths ignore them, so four functions are hooked where
the reaction is decided:

| ID | Function | Registered remote actor |
| --- | --- | --- |
| 39643 | AI process dialogue response `(process, DialogueItem by value, speaker, listener, flag)` | as speaker: returns without starting it and releases the item, except a shouted word ([Voice state](combat-presentation.md#voice-state)) |
| 37577 | `Actor::IsFleeing` | returns false |
| 42704 | `ActorKnowledge::SetDetectionState(state)` | as knowledge owner: returns without storing or notifying, so it detects no one |
| 38697 | `Actor::StopInteractingQuick(instant)` as the hit reaction (ID 38626) calls it | returns without standing the actor up |

- The dialogue item is a by-value copy the caller (ID 39642) took a reference
  for, so a blocked call releases it through the engine destructor (ID 35221)
  and sized delete (ID 109588).
- The hit reaction would set WantToStand or WantToWake for any actor that sits
  or lies and keep it when no exit idle passes its conditions, so the actor
  would no longer count as seated and its source's exit would be forced instead
  of played.

### Package takeover

A hit makes the engine select `DefaultMasterPackage` (`0003EAB9`), which wants
a sheathed weapon while the network holds it drawn, so the two would fight
every update. `SanitizeRemoteCombatState` therefore restores the do-nothing
package whenever a ready actor runs any other, furniture included
(`Took back local actor package`). A package the engine reselects every pass
would never converge, so:

- `Actor::CheckForCurrentAliasPackage` (vfunc `0x49`) returns null for a
  registered actor: a remote actor is never a participant in a local quest;
- `AssertDoNothingPackage` installs the package as the run-once package, which
  outranks quest and scene packages and survives reselection.

### Do-nothing procedure target

The do-nothing package's procedure (ID 39268) requests a sheathe whenever the
weapon is out, and once sheathed, with an `AIProcess::target`, faces it and
requests an idle whose event the firewall blocks, so it never completes, and
the weapon transition loops the equip clip. `SanitizeRemoteCombatState` clears
`AIProcess::target` whenever the current package is the do-nothing type.
`Remote actor weapon state opposes the network` logs an `ActorState` heading
away from the network's.

### Scene packages

A scene's package action also installs packages on the alias's actor, outside
package evaluation: `BGSSceneActionPackage` vfunc `0x10` (ID 24244, SE 23792)
starts the action, and ID 24252 (SE 23800) reinstalls the package whenever the
actor runs another. `ScenePackageSuppression` refuses both for a registered
actor and treats it like an alias without an actor.

## Detection

Local detection measures a target's movement noise from its movement controller
and its sneaking from its `ActorState`. A network-placed actor is moved by its
transform, so it would always be heard as standing still, and a leader's enemy
would not hear a member approach. `DetectionPresentation` detours three calls
in the detection calculation (ID 37774, SE 36758), the target's
`Actor::IsMoving` (ID 37953), `Actor::IsRunning` (ID 37234), and its sneak
check (ID 24917, SE 19632), and answers them for a living network-placed remote
actor from its source's movement state. Its sight, light, and line of sight are
the engine's.

## World isolation

The network transform is the only thing that places a remote actor. If each
update integrated its character controller from where the network put it, root
motion would add, the controller would push out of overlaps, and the next pass
would move it back, so it would shake.

### Placement ownership

`ActorRuntime` decides every update who places the actor, and `RemoteCollision`
publishes it (`networkPlaced`): the network for a ready on-foot actor or mount,
except while native furniture owns it; Skyrim for a rider, which its mount
carries, and for a dead actor, whose ragdoll it simulates.
`Remote actor placement owner changed` logs each change.

### Skipped movement update

The hook on the movement update call (ID 37350 + 0xFB, the only call of ID
37356; SE 36359 + 0xF0 calling 36365) skips it for a network-placed actor and
for a frozen [held actor](shared-enemies.md#hold). The movement job (ID 41306)
queues every actor of the high process list whether or not its AI is enabled.
The update applies the heading, integrates the controller (`Actor::Move`, vfunc
0xC8), and feeds requested against actual motion into the graph. Skipping only
`Move` would leave that last step measuring zero motion; skipping the whole
update removes the second writer of position and heading.

### Frame order

The main-loop hook wraps the call at ID 36564 + 0x6E (ID 40438), which reaches
the per-frame movement job list (ID 41306, calling ID 37350), so Skyrim's
movement update runs before the pass and the network transform is the last
write before render. The movement update runs on job threads.

### Graph speed

The Speed channel (ID 38330) reads `Actor::GetMovementSpeed`, which the skipped
update no longer refreshes, so `ActorAnimation` publishes the Speed it writes
and the channel hook reports it for a living network-placed actor. The hooks
replace only the polled value at `channel + 0x18`, not the actor's scale at
`+0x24`, by which the channel divides every later speed.

### Swimming

`Character::Update` (vfunc 0xAD, ID 37348) decides swimming from the submerged
fraction, which follows the network position: at 0.7 or deeper it starts
swimming; below that it stops only when the controller's `kSupport` is set.
With `Move` skipped nothing sets that, so an actor would keep swimming on land.
`RemoteCollision::PlaceByNetwork` sets `kSupport` whenever the checkpoint's
`swimming` is false and clears it while true, so the engine's own exit ends
swimming once the actor is shallow enough and its source stopped.

### Character body

Skyrim gives every non-player actor a rigid-body controller, whose character
body is simulated whether or not the movement update runs, so it collides with
and pushes local bodies and triggers local volumes. `RemoteCollision` sets
Havok's no-collision filter bit (14) on that body while the network or a mount
places the actor, reasserted each pass since a rebuilt controller collides
again, and clears it whenever Skyrim moves the actor, so a seated or dying
actor still stands on the world. The bit is set without
`updateCollisionFilterOnEntity`, so it applies to new contacts and queries
only; a held actor's [release](shared-enemies.md#release) does update them.

### Body write-back

Every physics step, the controller's post-simulation callback (ID 79185) sends
the controller position to the actor, unless `kNoSim` is set; a body left
tumbling after a dismount would carry the actor in circles. `RemoteCollision`
sets `kNoSim` while the network places the actor, reasserted each pass, and
clears it when handing the actor to Skyrim, death included.

### Solid remote actors

Goal: a network-placed remote actor or mount whose player is in the local
player's [party](party.md#collision), and every
[shared actor's stand-in](#shared-actor-stand-ins), collides as a local NPC
does: it blocks the local player and NPCs, stops arrows and spells, pushes
clutter, and sets off local traps, pressure plates, and trigger volumes. Every
other remote actor is passable. Non-goal: colliding with only the player and
arrows, which would need a detour at each of the collision comparison's seven
callers.

- `RemoteCollision::SetSolid` keeps the actor's state and the registry's copy,
  which the movement hook reads on any thread. `PlaceByNetwork` clears the
  no-collision bit on a solid actor's body. A rider stays isolated.
- Another member's [companion](companions.md) is solid but passable for the
  local player's own movement (`IsPassableForPlayer`), since an arrow lands on
  an actor through the character body.
- The body still does not place the actor, so a push moves only the body until
  the actor moves again.
- `PlaceByNetwork` writes the clamped frame delta to the controller's
  `stepInfo.deltaTime` and `invDeltaTime`, which only the skipped movement
  update writes otherwise. Havok scales the character's mass in a contact by
  its acceleration over that delta ([assumption 9](#engine-assumptions)); with
  0 it is infinite, after which nearly every awake body nearby drifts.

### Pass-through for the local player

Every remote character and skeleton body the local player's proxy phantom
overlaps is ignored for the player's own movement update, which also lets the
player walk through a seated rider's legs, and the character body any moving
controller bumped is ignored when either side is a passable remote actor. A
solid actor's character body is left out of both, unless it is a companion's
and the player moves.

## Shared actor stand-ins

`SharedActorCopy` spawns a [shared actor](shared-actors.md#stand-in) through
`ActorSpawner` and runs it through `ActorRuntime::Update` like a remote
player's actor. At this layer it differs in that:

- the registry marks it `enemy` or `companion`, which decide reach and
  hostility;
- it is [solid](#solid-remote-actors) from its spawn, except while it is
  concealed or the member's own corpse takes its ragdoll, when its bone bodies
  lose collision too (`SetSkeletonIsolated`);
- its base's Papyrus scripts are unbound once it is ready
  (`ActorSpawner::DetachScripts`), so that no save keeps them: the script
  engine saves every bound script under its actor's form ID without asking
  whether the actor is saved, so a script left bound could attach to whatever
  the loaded game creates under that ID;
- a stand-in of a race that is not playable is marked `creature`: its weapon
  transitions complete as a [beast's](locomotion.md#beast-graphs), and the
  firewall admits the `combatStanceStart` and `combatStanceStop` its native
  draw and sheathe send, without which the frostbite spider's graph refuses its
  attacks;
- a dragon flies its own graph in its source's fly state, and takes no
  furniture ([Dragons](shared-enemies.md#dragons)).

## Light budget

Skyrim lights each geometry with a few dynamic lights only, so many remote
players carrying torches or spells make the world's lights flicker or drop out.
`[Advanced] LightsLimit` (default 0, `0..8`) caps how many of their lights
light the scene. A culled light loses only its light; flames, hand art, and
sounds stay. Shadow-casting torches and hand lights are already
[fake lights](appearance-and-equipment.md#fake-lights).

`RemoteLights::Update`, at the end of `SyncCoordinator::OnFrame`, counts the
scene's lights whose `NiLight` belongs to a registered remote actor, so lights
in modded meshes or art count too, keeps the `LightsLimit` nearest to the
camera, and app-culls the rest every pass. A lit light's squared distance is
scaled by 0.64 (`kLitRankScale`), so it keeps its slot until an unlit one is a
fifth closer. A culled light is held as `NiPointer<BSLight>`, never its
`NiLight`: the engine drops a light once its `BSLight` holds the last reference
to the `NiLight`.

## Voice

[Voice chat](voice-chat.md) calls these on the game thread:

- `ActorLipSync::Apply` turns a speech level into the `Aah` and `BigAah`
  phonemes of the actor's `BSFaceGenAnimationData`, as the console's
  `mfg phoneme` does; 0 closes the mouth.
- `VoiceOcclusion::IsBlocked` casts one ray between two points on the character
  controller layer and counts static, terrain, ground, and prop hits, passing
  characters, water, and clutter.

## Skeleton pose

A remote actor shows animations its player's game plays that the vanilla
reproduction does not cover by taking the bone pose its player's game animated:
new graph states from mods such as Paraglider or SkyParkour, modded idles, and
reactions (staggers, the player's own kill moves, knockdowns). Poses travel
only during such an animation (a pose window), or while another plugin holds
one open through the [plugin API](plugin-api.md#pose-window-holds), so
everything else keeps syncing through the graph and a viewer's replacers apply.
Viewers with and without the mod see the same pose. The graph keeps running the
vanilla reproduction underneath, so weapon draws, sounds, and spell art still
come from it. Positions stay on checkpoints.

Non-goals:

- Replacers of vanilla clips (OAR and DAR variants): they sync natively.
- Modded behavior entered by vanilla events under modded conditions (MCO and
  SCAR attack chains), and modded idle forms played through vanilla events; a
  plugin that plays them can hold a window.
- Attack recoils, ritual spells, non-lethal paired animations, and flinches,
  which layer over locomotion and fire too often for a whole-body pose.
- A clip's side effects: AnimObjects (Paraglider's glider), sounds, contrails.
- Beast forms, furniture, mounts, and death, which keep the graph.
- Replaying modded behavior natively on viewers whose graph has it, which would
  need per-mod state.

### Source window

`sync/skeleton/PoseWindow` decides when the local player's checkpoints carry a
pose. Every client shares its windows; the server bounds what each recipient is
sent ([Interest and delivery](interest-and-delivery.md#skeleton-poses)).

- **Open:** an accepted graph event no vanilla behavior lists is modded, and
  opens a window on the next pass (`Pose window opened`). Windows open only in
  a third-person graph with the vanilla event and variable prefix
  (`GraphVocabulary::HasVanillaPrefix`), and not while disconnected, in a beast
  form, furniture, mounted, or dead; any of these closes an open one.
- **Reactions** open one too (`reaction=`): `kill-move` while
  `Actor::IsInKillMove`, `knockdown` while the knock state is not `kNormal` or
  the actor is ragdolled (also a [party member's down](damage.md#down)),
  `stagger` while the actor or its graph staggers, and `bleedout` while a
  quest-essential player is down, since a remote actor shows no bleedout of its
  own.
- **Plugin holds:** `AcquireHold` and `ReleaseHold`, from any thread, keep up
  to 64 holds under a mutex, each with its owner's name; at the limit a hold is
  refused. A block above closes a held window and keeps the holds, so it
  reopens once the block lifts. A new game or load drops every hold. A hold has
  no timeout.
- **Hold:** every 0.1 s, `ModdedGraph::ReadModdedState` reads the active state
  machines: a machine whose name is not vanilla, or a vanilla one in a
  non-vanilla state, is modded. The window holds while one is active, a
  reaction is, or a plugin hold remains, and one opened by a modded event at
  least 1 s, since a machine switches on the graph update after the event.
- **Close:** 0.25 s after the last of these, so the last poses show the vanilla
  state the receiver reproduces (`Pose window closed`, with the reason), or at
  once on an epoch or graph change, a block, or leaving the world.
- **Vanilla names:** `actor/VanillaGraphNames.h` holds the sorted hashes of the
  vanilla character behaviors' machine, state, and event names, generated by
  `scripts/generate_vanilla_graph_names.py` from the vanilla
  `Skyrim - Animations.bsa`.
- **Always-active machines:** a modded machine active in every sample for 2 s
  outside windows counts as vanilla for that graph, so a patch's always-on
  machine does not hold every window.
- **Idles:** a modded `Idle*` event opens a window instead of reaching
  [idle sync](idle-presentation.md#capture), and an opening window ends the
  held vanilla idle.

### Receiver

- **Posed peers:** a peer is posed while its played checkpoint carries a pose
  in its human form. After `ActorRuntime::Update`, `SyncSkeleton` poses a ready
  actor on foot outside furniture; at death and on a mount the pose is cleared
  at once.
- **Blend:** the actor blends from the graph's output to the pose over 0.2 s
  and back over 0.2 s, holding the last pose, once poses stop.
- **Interpolation:** the pose moves from the played checkpoint's toward the
  next one's by the playout's fraction
  ([Sync pipeline](sync-pipeline.md#checkpoint-playout)), per bone present in
  both.
- **Placement:** while the pose has weight, the actor stands at the
  interpolated network position and, at full weight, heading, without the holds
  and catch-up built for the vanilla reproduction
  ([Translation](locomotion.md#translation)). A posed checkpoint holds the
  [ground offset](locomotion.md#ground-offset), since a climb keeps its
  source's controller grounded while rising a ledge.

### Pose

- **Bones:** `Network::kSkeletonBoneNames`: 63 bones of the vanilla human
  skeleton. Skirt, camera, magic, `AnimObject`, sheath, physics, and modded
  bones are left out and keep the graph's output. Only COM's translation
  travels, so the receiver's bone lengths stay. Bones match by name in the
  graph's Havok skeleton; one either side lacks is skipped.
- **Source:** `ActorSkeleton::ReadThirdPersonPose` reads each mapped bone's
  local rotation from the third-person graph under `updateLock`, also in first
  person, where that graph is driven by the same events.
- **Ragdoll:** while the player is ragdolled, Skyrim moves the reference with
  the body while COM's local stays nearly fixed, so bone locals alone carry
  neither tilt nor fall. COM is then sent relative to an upright frame at the
  actor's position and heading (`RootSpace::kReference`). The source also
  clears `grounded` ([Locomotion](locomotion.md#source-capture)).
- **Hook:** the pose copy of `BShkbAnimationGraph` (ID 63589, SE 62644) writes
  the generated pose into the bone nodes. `ActorSkeleton` wraps its calls at ID
  63358 + 0x319 (SE 62416 + 0x267) and ID 63359 + 0x77 (SE 62417 + 0x66) and
  writes the network pose over the copied locals before Skyrim derives world
  transforms. While a graph's ragdoll is in the physics world, the copy is
  skipped and the ragdoll driver writes the locals instead (ID 63563).
- **Threads:** the hook runs on the graph's update thread and takes the pose
  map's lock shared, skipped by an atomic count while no actor has a pose.

### Face

Animations that drive the face through `BSFaceGenAnimationData` (expression,
modifier, and phoneme keyframes, as MFG console functions set them) show on a
posed peer's head during its window, blinks included, and combine with its
[voice](voice-chat.md#speaking-levels-and-lip-sync) lip sync. Non-goals: eye
direction outside the look modifiers, faces outside pose windows, and beast
heads.

- **Source:** `SampleLocalPose` reads the player's final keyframes with each
  posed checkpoint and sends them as [face weights](network.md#face-weights).
  While the player's own lip sync holds its mouth open, `Aah` and `BigAah` are
  sent as 0, since viewers lip-sync the voice themselves.
- **Receiver:** the face interpolates and blends with the pose. Over the head's
  own finals, each weight moves toward the received one; a phoneme moves toward
  the larger of the two, so voice lip sync shows through. A fully shown face
  blinks only with its source.
- **Hook:** `ActorFace` wraps the face update (ID 26598, SE 25983) at its only
  call, ID 26998 + 0xAD (SE 26417 + 0xAD). Skyrim copies an input keyframe into
  its final only while the input has a value, so a shown face restores the
  head's own finals before the update, saves them again after it, then writes
  the blended ones. Its slots live under a mutex, skipped by an atomic count
  while no face is shown.

### Budget

A whole pose is 211 B and a [change](network.md#pose-changes) averaged 87 B on
a recorded window, so a posed pair costs about 1.8 KB/s at 20 Hz, only during
windows. At the default `max_posed` of 32 a client receives about 56 KB/s of
poses at most, however many players pose around it.

## Engine assumptions

Checked by disassembly on 1.7.104 unless noted.

1. ID 38603 is the only caller of 38628, treats a null result as no target, and
   only queues itself (ID 36915) where ID 39033 holds. ID 38628 applies an
   object hit itself (`TESHitEvent` through ID 38668, then `DamageObject`), and
   nothing in it needs the rest of the hit frame to have run. The callers of
   38627 are 38603 and ID 44218.
2. `TESObjectREFR::ActivateRef` (ID 19796) sends `TESActivateEvent` before
   testing blocked activation, but for the player returns earlier without the
   event when the base's name is empty; `PlayerLabel::Format` never leaves one
   unnamed. The crosshair update (ID 40621, SE 39535) shows no prompt when the
   base's `GetActivateText` returns false.
3. Every bark starts through IDs 39642 and 39643; otherwise voice playback (ID
   37542) is the fallback. No combat path adds a remote actor to a local combat
   group without passing 37532, 37534, or `StartCombat`.
4. Precision (read from its source): `RequestPluginAPI` returns the same
   `IVPrecision4` object for V3, whose interfaces declare no virtual
   destructor; a disabled actor gets no attack collisions and no hittable
   bodies; pre-hit callbacks run on the main thread. Its patches inside ID
   38628 change nothing for a call outside its own pending hit; a stand-in's
   swing on a job thread while its update fills that data can hit nothing.
5. The SE 1.5.97 counterparts, matched by instruction sequence and callees:
   combat 36534 (37534), 36537 (37537), 37608 (38561), 37650 (38603), 37674
   (38628), 37673 (38627), 38858 (39895); reactions 38612 (39643), 34414
   (35221), 102158 (109588), 36575 (37577), 41626 (42704), 37672 (38626)
   calling 37752 (38697); ghosts 36286 (37275).
6. [Light budget](#light-budget): the scene's light updates (IDs 106342 and
   106392) detach a light from every geometry while its `NiLight` is hidden or
   its fade is below 0.05, and light it again once cleared; the engine never
   app-culls an actor's `NiLight` itself. SE treats them the same way.
7. [Skeleton pose](#skeleton-pose): Pandora, Nemesis, and FNIS never reorder or
   remove the vanilla events of `0_master`, and a patch names its machines and
   states differently from every vanilla one.
8. The do-nothing type's only procedure is ID 39268, and `DrawWeaponMagicHands`
   (ID 37279) leaves `kWantToSheathe` when the sheathe is refused. SE is
   assumed to share this.
9. [Solid remote actors](#solid-remote-actors): an arrow's collision with an
   actor pairs its body with the actor's character body, not a live actor's
   bones. Havok's `hkpCharacterRigidBody::setLinearVelocity` stores the body's
   acceleration as the velocity change over the step delta, and its listener
   scales the character's inverse mass in a contact with a dynamic body by the
   other's mass times that acceleration over `maxForce`.
10. [Detection](#detection): the detection calculation reads the target's
    movement and sneaking only through the three detoured calls. Also on
    1.5.97.
11. [Destruction stages](#destruction-stages): the destructible damage function
    (ID 14158) stores `ExtraObjectHealth`, then sends
    `TESDestructionStageChangedEvent` once per call that raises the stage, on
    the calling thread. `DamageObject` (ID 19526) with a true second argument
    skips the next stage's `kIgnoreExternalDamage` stop and the reference flag
    that refuses damage.

## Acceptance criteria

1. Bandits, draugr, and predators never detect, draw on, or attack a remote
   actor. Guards and townsfolk raise no alarm and do not flee because of it.
   Local NPCs still greet and look at it. Combat between local actors and the
   local player is otherwise unchanged.
2. A remote melee, bash, unarmed attack, or arrow deals no damage, stagger, or
   impulse to any local actor, also with Precision installed, nor, unless it is
   a party member's, to any object.
3. The local player's attack on a remote actor shows no damage, sound, blood,
   or reaction, unless friendly fire lets a party hit land
   ([Damage](damage.md)). The actor speaks no hit, combat, or detection line,
   and never flees or cowers.
4. A party member who cuts or burns the Bleak Falls Barrow web breaks it in the
   local world too, and the local game sets the quest stage. Whatever friendly
   fire says, its swing at a destructible object damages it.
5. A party member whose hit moves a destructible object to a new stage in its
   world moves the loaded local copy there as the message arrives, also where
   the stand-in's replayed swing missed, and that swing does not move it
   further. A stage only a replay caused is not sent back.
6. Hitting a drawn remote actor does not replay its equip animation; the actor
   stays on the do-nothing package and still uses furniture. After shouting, it
   draws once and plays every attack and cast.
7. A remote actor walking through NPCs, a doorway, or clutter, or idling inside
   an object, moves without shaking, also after a dismount. Outside the party,
   the local player walks through it, nothing local is pushed, and a pressure
   plate does not trigger.
8. A standing party member's actor blocks the player and a walking NPC, stops
   arrows and spells, and sets off a pressure plate. Joining or leaving the
   party applies on the actor's next pass.
9. A swimming remote actor leaves swimming when its player wades out, also up a
   shallow shore. A dying one ragdolls onto the ground.
10. With more remote torches or flame spells than `[Advanced] LightsLimit`,
    only that many nearest the camera light their surroundings, the rest still
    show their flames, and players at about the same distance do not trade the
    light.
11. A source gliding with Paraglider or climbing with SkyParkour, in first or
    third person, shows it on viewers with and without the mods: the actor
    blends into the pose, follows the source's positions, and blends back.
    Between windows, checkpoints carry no pose. A viewer who joins during a
    modded emote sees it.
12. With more posed players than `interest.max_posed`, the nearest that many
    show their poses and the others their vanilla reproduction, without trading
    places.
13. Sitting, mounting, dying, and transforming during a window hand the actor
    back to its graph without a lasting wrong pose.
14. A source's stagger, kill move, and knockdown with ragdoll and get-up show
    on peers; a source killed by a kill move ragdolls as soon as it dies.
15. A source whose animation or MFG console call sets an expression or mouth
    shapes during a pose window shows them on viewers, blended in and out with
    the pose; the viewer's actor speaks over them while its player talks, and
    returns to its own face after the window.
16. Pushing a remote actor or its mount with Get Out of My Way, or catching it
    in a local explosion, neither staggers nor ragdolls it.
17. With `[Gameplay] QuestingMode` on, an enemy a party member finishes in the
    local world advances the local player's quests and kill statistics as its
    own kill would; with it off, the kill is the stand-in's.

## Known limitations

- The skeleton pose's COM translation is the source skeleton's, so an actor of
  another height or race stands slightly too high or low during a window. A
  kill move shows only the source's side, and a window the source's variant of
  an animation without its props or sounds.
- A solid remote actor sets off local traps, pressure plates, and trigger
  volumes, including quest and scene triggers, and pushes clutter, so a party
  member or a stand-in can change the local world. It pushes clutter more
  weakly than the local player, since it has no velocity of its own.
- A stand-in's replay can damage an object more or less than the member did. A
  stage only the replay reached, and health lost short of a stage, stay in that
  world. A replayed hit that trails its checkpoint by more than the margin
  counts that hit's damage twice.
- An object changes one playout delay before the member's stand-in is seen to
  strike it. A destruction reaches only members whose copy is loaded, and no
  stage is sent again.
- A member's actions advance a quest only where the object's script does not
  compare its actor with `Game.GetPlayer()`. A member's spell explosion breaks
  nothing beyond what its projectile strikes while friendly fire is off.
- A member's kill that Skyrim counts as a murder is the local player's murder
  while questing mode is on. A kill whose stand-in is gone by then counts for
  nobody.
- Skeleton bodies are not isolated: local spells, melee, traps that test them,
  and the crosshair still find the actor. Isolating them would need the bit on
  every bone body, reapplied after a 3D rebuild and restored on death.
- The light budget counts only lights under remote actors' 3D, not projectiles
  or impacts; a new remote light can show for one pass.
- Local actors' non-combat awareness (detection, head tracking, greetings,
  pathing) is not suppressed.
