# Damage

## Status

The `[combat]` defaults are placeholders that await a measurement pass (vanilla
and one overhaul, same weapons). [Heals](#heals) and player-made
[weapon items](#weapon-items) have not been confirmed in game.

## Scope

Party members damage each other with melee (swings, power attacks, bashes,
unarmed), bows, and the health damage of weapon enchantments, poisons, spells,
staves, and shouts, once the leader turns friendly fire on. They heal each
other whatever it says. This system owns the measure of a hit in the attacker's
world, its application in the victim's, the effects the attacker sees, the held
ragdoll in place of a death, and members' health on their stand-ins. The same
path carries hits on and by [shared enemies](#shared-enemies) and
[companions](#companions).

Messages and validation are in [Network](network.md#hits); the exception to the
stand-in's hit isolation is in
[Remote actor](remote-actor.md#combat-isolation); the leader's switch is in
[UI overlay](ui-overlay.md#party-preferences); rejection counts are in
[Metrics](metrics.md#recording).

Goal: a member's hit lands in the victim's world with the victim's own armor,
block, resistances, perks, and reactions, by the amount the attacker's world
measured. The attacker sees and hears its own hit natively on the stand-in, and
the victim's health on it as on a companion. A lethal hit downs the victim
instead of killing it.

Non-goals:

- Carrying effects other than health damage in the hit, such as paralysis,
  slow, or stamina damage: they come from the member's
  [native spell](#native-spells) or the [weapon items](#weapon-items) the
  victim casts, at the items' own magnitudes. So a spell may burn the victim
  without health loss, or the reverse, when the two worlds disagree on whether
  it struck.
- The victim's spell absorption or reflection against the synced damage: it
  stops only the native spell.
- Control effects on the attacker's stand-in: it only replays its source.
- Open PvP outside a party: the `Hit` message and the server's checks would
  carry it, but only party hits are accepted.
- A sneak bonus between players: a stand-in never really detects anyone, so it
  would apply to nearly every hit. The attacker removes it, and the server
  drops the flag.
- Skill XP from hits between members, who could level on each other without
  end. A hit on a shared enemy keeps it.
- Effects whose conditions require hostility, such as the Ebony Mail cloak's
  poison: a member's stand-in is never hostile to the local player, so area
  effects do not hurt teammates by accident.
- Enemies leaving a downed player alone: no engine flag makes combat AI ignore
  a living actor.

## Components

| Module | Responsibility |
| --- | --- |
| `actor/DamageScale` | The yardstick: a reference enemy's health by level, read from vanilla records after `kDataLoaded` |
| `actor/HitCapture` | The attacker's side: which hits pass, their measure, weapon items, the stand-in's neutralization, spell effects and heals at the magic firewall, the queue, the tables of targets and attackers |
| `actor/HitApplication` | The victim's side: block history, conversion, the native actor hit with the stand-in as aggressor, and the items and spells the stand-in casts on the player |
| `forms/RuntimeMagicItem` | A player-made enchantment's or poison's effects to send, and the runtime item rebuilt from them |
| `actor/HarmPresentation` | Which harmful effects attach to a stand-in for show, and the skill XP withheld for a member's |
| `actor/PartySpellHealth` | The `ModifyActorValue` hook: cuts a shown effect's value changes on a stand-in, and the health change of a remote actor's native effects on the local player |
| `actor/ActorHealth` | Holding an actor's health share and maximum, the enemy meter's target message |
| `actor/PlayerDown` | The local player's protection in a party: the dropped kill, the ragdoll, the downtime, and the protected get-up |
| `sync/damage/DamageSync` | Each pass: targets and attackers for `HitCapture` and `PrecisionIsolation`, members' health on their stand-ins, sending captured hits, applying received ones |
| `protocol/HitState.h` | Plain hit values and their quantization |
| `server/internal/validate/combat.go`, `server/internal/hub/combat.go` | The `Hit` fields; the hit rules, the curve, latency, and rejection counts |

## Units

A hit carries `O`, its damage divided by the
[reference health](#reference-health) at a level both worlds know; the receiver
multiplies by the same measure in its own world. The level is the victim's
between players (`Appearance.level` in the attacker's world), and the enemy's
`SharedActorInfo.level` for a hit on or by a shared enemy, so a weak enemy's
hit stays weak whatever the member's level is.

`O` is measured before the target's armor, resistances, incoming damage perks,
and block, and without either side's difficulty. The attacker's perks, skill,
power attack, and critical stay in it. The stand-in's own health, gear, and
perks do not change it.

### Reference health

`DamageScale` reads `TESNPC::playerSkills.health` of the Skyrim.esm bandit
melee templates `EncBandit01TemplateMelee` through `EncBandit06TemplateMelee`
(`kReferenceNPCs`) at their runtime levels. They own their stats, so an
overhaul that edits them moves the yardstick with the modlist. The value is
linear between tiers, continues with the last slope, and holds below the first.
With fewer than two usable records it is the Nord race's `startingHealth` plus
(level − 1) × `fNPCHealthLevelBonus`. Each tier is logged
(`Damage yardstick tier`).

Rejected yardsticks: the player's own maximum health, since putting level-ups
into health would lower the damage it deals; a running average over real
fights, which is noisy and inflatable; and a shared enemy's stand-in's health,
which comes from the member's version of that enemy.

### Curve

The server scales a hit between players as a whole: `O' = min(pvp_hit_cap,
pvp_scale × pvp_pivot × (O / pvp_pivot)^pvp_exponent)`, and the physical part
and each effect by `O' / O`. `pvp_scale` is how much of a reference enemy a
player is worth; `pvp_exponent` below 1 compresses gaps between modlists and
builds; `pvp_pivot` is the share the exponent leaves unchanged. It does not run
on heals or on hits on or by a shared enemy.

## Capture

`DamageSync` lists the stand-ins of the connected members with their sessions
and levels, each a damage target while friendly fire is on, and the shared
enemies' and companions' where those are. `CombatIsolation`'s actor hit (ID
38627) asks `HitCapture::Begin` first: a melee hit or arrow of the local player
on a listed target runs the native actor hit inside a thread-local capture
instead of being dropped.

The populate call detours (ID 38627 + 0x1C6 melee, ID 44001; + 0x1B7
projectile, ID 44002) let `HitData::Populate` run, then:

- read `physicalDamage` (without the sneak multiplier), the flags, `stagger`,
  the weapon, and the [effects](#effects);
- neutralize the `HitData` for the stand-in: no stagger, block, reflected
  damage, timed bash, kill, dismemberment, disarm, or sneak attack (which
  drives the sneak XP and message). `kBlocked` stays, so the impact still shows
  a blocked hit;
- mark the stand-in in `ActorRegistry`, so nothing observes or reverts a
  reaction, and queue the hit (at most 32; the projectile path may run off the
  main thread). `DamageSync` drains the queue each pass.

Both populates apply the target's `kModIncomingDamage` perks before
`physicalDamage` is set (ID 44016, SE 42844). A detour skips that call during a
capture, since the target's perks run in its own world.

The rest of the native hit gives the attacker its feedback: impact, blood,
decals, hit stop, block sparks, weapon charge and poison spent, and on-hit
perks. Blood and impact mods keep working. What it would do to the stand-in is
cut where the hit decides it:

- health, combat, crime, hit lines, and knocks by the
  [remote actor's](remote-actor.md#combat-isolation) guards;
- poisons and harmful enchantment effects by the magic firewall, or the value
  cut for those it [shows](#shown-effects);
- the recoil hit processing requests (ID 38586 + 0x10D5, SE 37633 + 0xEAD,
  through ID 44673, SE 43467), skipped for any registered actor;
- weapon XP on a member, by a detour of the `UseSkill` vcall at ID 38627 +
  0x2D2 (SE 37673 + 0x2C8).

### Precision

Precision drops the vanilla hit frame's targets for an actor with an active
attack collision and hits only bodies in its own Havok world, where remote
actors are [excluded](remote-actor.md#precision). `DamageSync` therefore also
passes the targets to `PrecisionIsolation::SetHittable`, which keeps them in
that world, and Precision's pre-hit callback lets through only captured hits on
them, so their replayed swings hit nothing. A bash takes the vanilla path.

### Effects

A melee hit reads the hand's enchantment, while it has charge, and its poison,
while it has doses. It reads them at the actor hit's weapon effects call (ID
38627 + 0x194 to ID 38748, SE 37673 + 0x185 to ID 37799), since that call,
ahead of `HitData::Populate`, spends the charge and the dose. An arrow reads
the `ArrowProjectile`'s.

An effect counts when it is a value modifier (plain, dual, or peak) or an
absorb on health, is hostile or detrimental, and its conditions pass as
`ActiveEffect`'s check (ID 34062) runs them, with the stand-in as the subject.
So an effect the engine would leave inactive deals no damage, such as Sparks'
Disintegrate without the perk. It counts as magnitude × max(1, duration), typed
by its resistance: `FIRE`, `FROST`, `SHOCK`, `POISON`, otherwise `HEALTH`. A
poison's effects all count as `POISON`, since the engine resists a poison as a
whole. Effects of one type merge.

### Spells

The [magic firewall](remote-actor.md#survival-and-ai-policy) refuses every
hostile or detrimental effect on a stand-in. For each, it first calls
`HitCapture::CaptureSpellEffect`, which captures an effect that counts as
above, on a damage target, from the local player's spell, power, shout, staff,
or scroll.

- **Measure:** what the target's `ActiveEffect` would start with before the
  target's resistance and incoming perks: the effect item's magnitude and
  duration (ID 34049), scaled by `AddTargetData::power` as ID 34052 does, then
  the caster's `kModSpellDuration` and `kModSpellMagnitude`.
- **Concentration and cloaks** add the effect again every
  `fMagicCasterTargetUpdateInterval` or `fCloakEffectUpdateInterval`, with a
  magnitude per second. The capture keeps a contact per stand-in, caster,
  spell, and effect, and each add counts the magnitude × the time since the
  last, at most 1 s (`kContactGapSeconds`).
- **Batching:** the effects of one cast travel in one `SPELL` hit at the next
  pass, concentration damage every 0.5 s (`kSpellBatchSeconds`). A hit whose
  every effect quantizes to 0 is dropped.
- A spell projectile or explosion reaches hit processing (ID 38586) without the
  actor hit; `HitCapture::NeutralizeSpellHit` neutralizes its `HitData` as for
  a melee hit.

### Shown effects

Goal: the attacker sees and hears its spell's, enchantment's, and poison's
effects on the stand-in as on any target, and an absorb effect feeds it.

- **Which:** the firewall lets a harmful value modifier or absorb attach
  natively when its source's harm is captured on that stand-in
  (`HarmPresentation::MayPresent`), so its shader, art, sounds, and scripts are
  the engine's. `kRefusedEffects` lists those whose scripts do more, such as
  Wabbajack's and the ash pile ones.
- **Cut:** `PartySpellHealth` skips every value change such an effect would
  make to the stand-in, so a slow or drain leaves it as its source has it.
  Without that hook none is shown.
- **Absorb:** `AbsorbEffect` pays its caster in a second `ModifyActorValue`
  call (IDs 34019 and 34020, SE 33246 and 33247), which is not cut, so the
  attacker gains at once, by its own world's measure.
- **Skill XP:** the player keeps it on a shared enemy's stand-in. On a
  member's, a detour of the `UseSkill` call in ID 34526 (SE 33742) withholds a
  fire-and-forget effect's, and a zero `ValueModifierEffect::value` the
  others'.

## Application

`DamageSync` applies each received hit on the game thread, with the attacker's
stand-in as aggressor. It drops a hit from a player who is not a member, one
other than a heal while friendly fire is off, one whose stand-in is not spawned
here, and one older than 1 s (`kHitMaximumAge`): hits received while the game
is paused or stalls queue up, and would all land in the first pass after it.
`HitApplication::Apply` drops hits while the player is dead, paused, or
[down](#down).

- **Block:** the player's block at the hit's estimated time (its receipt less
  the server's `age_ms` and half the round trip), from a history of the last 3
  s, blocking if it blocked at any moment within 0.15 s of that time.
- **Native hit:** for any kind but `SPELL` and `HEAL`, ID 38627 is called as
  `(stand-in, player, null, leftHand)` with a game-thread context set, which
  the isolation hooks let through. The engine then does armor, block, perks,
  stagger, reactions, blood, sounds, and `TESHitEvent`. The context's detours:

| Site | AE | SE | Change |
| --- | --- | --- | --- |
| Populate → armor and block (44014, SE 42842) | 44001 + 0x358 | 42832 + 0x37C | `totalDamage` = `O` × the player's reference health after its `kModIncomingDamage`; `stagger` and flags from the wire; no critical or sneak attack, which `O` contains |
| Armor and block → `IsBlocking` (37952, SE 36927) | 44014 + 0x21C | 42842 + 0x231 | The history's block decision |
| Hit processing → `DoDamage` (37335, SE 36345) | 38586 + 0x4A7 | 37633 + 0x397 | `dontAdjustDifficulty` set |
| Victim block or armor XP, `UseSkill` vcall | 38627 + 0x460 | 37673 + 0x349, + 0x376 | Skipped |

- **Weapon items** are cast next ([Weapon items](#weapon-items)).
- **Effects:** each is a runtime target-actor spell copied from Candlelight
  onto a vanilla contact damage effect (`kEffects`), cast by the stand-in's
  instant caster on the player with a magnitude per second over its whole
  seconds, so the player's resistances and incoming perks apply natively. A
  cast by the player on itself would also run its own caster perks. Each
  spell's `hostileCount` is set to 1, since `Actor::CheckResistance` (ID 38737)
  skips resistance for a spell without hostile effects. One spell per type,
  duration, and silence is created when first used and never deleted.
  `SpellIsolation` recognizes them by pointer (`IsHitSpell`), not by form ID,
  which a save load can change ([Engine
  assumptions](combat-presentation.md#engine-assumptions)). An effect is silent
  where a native spell or a cast item presents it.

### Native spells

With friendly fire on, a party member's spells, staves, and shouts act natively
on the local player, the world, and local actors hostile to the player
([Reach](combat-presentation.md#reach)): art, sounds, stagger and push, and
every effect but health damage, whatever `[Gameplay]` shows. Their health
damage to the local player is cut, since the member's `SPELL` hit carries it:

- `PartySpellHealth` detours `ValueModifierEffect::ModifyActorValue` (vfunc
  0x20, ID 35086, SE 34286) at +9, past its null-actor guard; fourteen vtables
  and eight direct calls reach it, too many for call-site detours. A call that
  lowers the player's health, or raises it for a [heal](#heals), is skipped
  when the effect's caster resolves to a remote actor
  (`SpellIsolation::GetRemoteSourceActor`), also after friendly fire or the
  party ended, such as for a burn that outlasts it. A shared enemy's shouts are
  not cut ([Hits](shared-enemies.md#hits)).
- `SpellIsolation`'s hit processing hook clears the damage of a remote actor's
  `HitData` on the player, such as an explosion's own, and keeps the stagger,
  the hit reaction, and `TESHitEvent`.
- The hit's own spells use silent copies of their effects, without the shader,
  art, and sounds the native spell already shows.

### Weapon items

A melee hit or arrow carries the weapon's enchantment and poison that landed
with it, so their other effects, such as paralysis, stamina damage, slow, and
modded ones, act on the victim natively.

- **Capture:** a plugin's item travels by form reference; a player-made one, a
  dynamic form, by its effects (`RuntimeMagicItem::ReadEffects`, at most 8).
- **Cast:** after the native hit, `HitApplication::Apply` casts each as the
  weapon effects call does: through the magic caster's cast without an
  animation (ID 34409, SE 33631), the enchantment from the stand-in's caster of
  the hand that struck, the poison from its instant caster. For a contact item
  that adds the target at once, without spell fire.
- **Player-made items** are rebuilt by `RuntimeMagicItem::Get` as runtime forms
  from the effects the receiver has, kept by content, at most 256 in a session,
  never deleted. They are not `BGSCreatedObjectManager`'s created objects,
  which a save keeps.
- `PartySpellHealth` cuts their health damage, since the hit's effects carry
  it. Outside a hit, a member's weapon effects never reach the local world.

### Down

While the local player is in a party, whatever friendly fire says, `PlayerDown`
turns every kill into a held ragdoll and the engine's get-up: an enemy, a fall,
a trap, drowning, a party hit, and a script's or the console's kill. The player
never leaves the alive life state.

The engine's essential bleedout is not used: holding it past its 2 s timer and
getting up with part of the health took direct writes against its own get-up,
and it left the graph unarmed while the engine held the weapon drawn, so the
player could not draw it again.

- **Dropped kill:** every kill of the player reaches
  `PlayerCharacter::KillImpl` (vfunc 0x10E, ID 40733, SE 39646). A vtable hook
  drops the call and notes it for the next pass.
- **Essential flag:** the protection keeps `Actor::BOOL_FLAGS::kEssential` set
  on the reference, never on the base, which keeps NPC kill moves off the
  player and turns a kill that missed the hook into a bleedout. The engine
  rebuilds the bit from the base and quest aliases (ID 37227, SE 36245), so an
  entry detour sets it again after each update.
- **Knock:** the down starts on the pass after a dropped kill, or when the
  player is alive at 0 health. `PlayerDown` sets `kParalyzed`, which holds the
  ragdoll, and calls `AIProcess::KnockExplosion` (ID 39895, SE 38858) from the
  player's own position with magnitude 0, so it goes limp where it stands.
  Without loaded ragdoll collision that does nothing, and `KnockParalyze` (ID
  39894, SE 38857) follows; it is not the first choice because the player then
  falls stiff. Before a knock the AFK auto-vanity camera is switched to third
  person, or the get-up would return to its orbit.
- **Hold:** the knock state machine (ID 39896, SE 38859) and the knock finish
  (ID 39897, SE 38860) do not end a knock while the bit is set. Each pass sets
  it again, since an ending paralysis effect clears it, and knocks again after
  0.5 s of standing. Health is held at 0 by writing the damage modifier each
  pass, against regeneration and hits, so peers' party bars stay empty beside
  the [down mark](ui-overlay.md#party-panel).
- **Get-up:** after 10 s (`kDownSeconds`) the bit is cleared and health
  restored to 10% of the maximum (`kGetUpHealthShare`), at least 1. Until the
  player has stood for 3 s (`kGetUpGraceSeconds`), health is raised back to
  that and kills are dropped, so it cannot be downed again. Meanwhile it wears
  Philter of the Phantom's ghost look (`AbGhostPotionEffect`), which peers see
  through [active effects](combat-presentation.md#active-effects).
- **Fall damage:** the engine's get-up (ID 40150, SE 39085) begins with fall
  damage for the height lost since the ragdoll began and quits while a kill is
  pending, resetting the height only after that. A fall that costs more than
  the get-up health would queue a kill on every frame, each one dropped, and
  the player would never stand. `PlayerDown` therefore clears
  `bhkCharacterController::fallStartHeight` through the get-up.
- **End:** the protection lasts while the player is in a party or down or
  getting up, so a party that ends meanwhile keeps it until the player stands.
- **Saves:** the player's first update after a load rebuilds the essential bit,
  so the protection never outlives the session. A loaded player alive at 0
  health, or paralyzed without a paralysis effect, as a save made while down
  leaves it, starts a full down, in a party or not.

Peers see the ragdoll through a `knockdown`
[pose window](remote-actor.md#source-window) reaction. `Party down started`
logs the cause; the other `Party down` and `Party death protection` lines log
each later step.

## Heals

A heal travels as a `HEAL` hit of `HEALTH` effects, measured in the healer's
world, so the healer's caster perks, such as Regeneration, count, which a
stand-in lacks. Friendly fire governs harm alone, so heals pass between members
whatever it says; outside a party nothing heals anyone.

- **Capture:** when a listed stand-in's `AddTarget` (ID 38786) accepts a heal
  effect (`GameplayPolicy::IsHealEffect`), `HitCapture::CaptureHealEffect`
  measures it as a spell's damage and collects it in the stand-in's open heal.
- **Server:** a heal shares spell hits' rate and reach, without friendly fire
  or the [curve](#curve).
- **Application:** the stand-in's instant caster casts a silent runtime heal
  spell on the player for the share × its reference health. Dropped while the
  player is [down](#down), so a heal never shortens a down.
- **Native spell:** the member's heal also lands natively, with its shader and
  art, at the member's [cast target](combat-presentation.md#spells);
  `PartySpellHealth` cuts the health it restores. Its other effects, such as
  the stamina Respite restores, stay native, at the healed player's own perks.

## Member health

A party member's stand-in holds the member's own health and maximum, so the
vanilla enemy health meter and health bar mods show them as a wounded
companion's, whoever wounded the member. Every other player's stand-in stays at
full health of its base's maximum.

- `RemoteActor::health` (`ActorHealth::Target`) is what a stand-in keeps: a
  share of its maximum and a maximum in points, 0 for the base's own.
  `DamageSync` sets it from the member's `PartyState`
  ([Party](party.md#health)), and the
  [survival policy](remote-actor.md#survival-and-ai-policy) holds it in every
  update.
- The maximum is reached through the permanent health modifier, which the
  plugin owns on remote actors. A drop is written straight to the damage
  modifier, since the guards refuse one through `ModActorValue` and its
  callback would set the race's injured graph variable; the write then marks
  the cached health stale (ID 38483, SE 37534) and updates the below-maximum
  flag (ID 38488, SE 37539), as the engine's path does.
- The meter shows an actor below its maximum that HUD message 8 (ID 52844, SE
  51906) points it at, which the engine sends for the crosshair target and for
  an actor the player damaged. A party hit's damage never lands on the
  stand-in, so within 2 s (`kMeterHitSeconds`) of sending one `DamageSync`
  waits for the member's health to drop and sends the message itself
  (`ActorHealth::TargetEnemyMeter`).

## Shared enemies

The same capture and application carry hits on and by a leader's shared enemies
([Shared enemies](shared-enemies.md#hits)), whatever friendly fire says:

- **Member's capture:** `EnemyMirror::AppendHitTargets` adds each ready, living
  enemy stand-in as a damage target. Its hits are sent with `target_enemy_id`,
  unless the leader's game is paused.
- **Leader's capture:** `EnemyPublisher` names its enemies to
  `HitCapture::SetAttackers`. A melee hit, arrow, or spell effect of one on a
  member's stand-in is captured with `attacker_enemy_id`, but no shout's, which
  act natively in the member's world.
- **Application on the leader:** `HitApplication::ApplyToActor` runs the same
  native actor hit on the enemy, with its own armor, perks, resistances, and
  block, cut by [health scaling](shared-enemies.md#health-scaling).
  `PartySpellHealth` cuts a remote effect's health loss on it, since the hit's
  effects carry it.

## Companions

Hits between a leader's shared enemies and the other members'
[companions](companions.md#hits) take the same path.
`HitCapture::FindAttackerTarget` decides who lands on whom: an enemy on members
and companions, a companion on enemies. The local player's hits and heals land
on no companion. They are sent with `target_enemy_id` and
`attacker_companion_id`, or `attacker_enemy_id` and `target_companion_id` with
the owner's session, and applied with `ApplyToActor` in both directions.

## Engine assumptions

Checked by disassembly on 1.7.104 where an ID is given; the kill path's other
IDs and the paralysis callback were read on AE only.

1. `HandleHealthDamage` (Actor vfunc 0x104, ID 38606) sees health at or below 0
   and calls `Actor::Kill` (ID 37316), which queues a kill task (ID 36911); the
   task runner (ID 36991) clears the kill-pending byte and calls `KillImpl`,
   whose only caller for the player is the kill handler (ID 37896, SE 36872).
   Nothing else kills an alive player at 0 health. A mod that calls the kill
   handler directly would put the player into the engine's bleedout.
2. Both knocks put the camera into its bleedout state (ID 40151 into ID 50823),
   which pushes the current camera state as the one the knock finish returns
   to.
3. `ActiveEffect`'s dual flag, which ID 34052 tests, comes from
   `AddTargetData::dualCasted`, and `power` at the `AddTarget` hook is the one
   ID 34547 uses, but for an area target in front of an actor, where ID 38786
   replaces it for spell absorption (ID 38787), which a stand-in lacks.
4. A projectile, hazard, or explosion that applies the local player's spell
   names the player as its `shooter`, `ownerActor`, or actor cause, and one
   that applies a member's names the stand-in.
5. No effect changes the local player's health outside ID 35086 and hit
   processing except a script's; an absorb and a heal go through it too.
6. ID 34409 with a contact enchantment or poison and a target adds the target's
   effects on the calling thread through ID 34410, without spell fire (ID
   34407) and whatever the caster's charge.
7. The engine points the meter through the crosshair pick (ID 41246) and the
   health callback (ID 38492, SE 37543); the meter's handler (ID 51672, SE
   50777) takes an actor in combat with the player or below its maximum (ID
   38450, SE 37508), and its update (ID 51671, SE 50776) shows health over the
   permanent value (ID 37337, SE 36347).
8. The value modifier's "attacked" reaction (ID 38626) does no more to a
   stand-in than the same call from a captured melee hit.
9. Unchecked: whether stand-ins collect arrows in their inventory, and what a
   poise or stagger mod acting on `TESHitEvent` does to the stand-in; damage
   stays guarded.

## Acceptance criteria

1. With friendly fire `OFF` or `UNAVAILABLE`, a member's hit on another's
   stand-in is dropped and nothing is sent.
2. With it `ON`, a melee hit or arrow plays the native impact for the attacker,
   neither damages nor staggers the stand-in, gives no XP, and sends one `Hit`,
   also when only one of the two has Precision installed.
3. The victim takes the hit with its own armor, block, resistances, and perks,
   reacts natively, and gets no block or armor XP. A hit blocked within 0.15 s
   of its estimated time counts as blocked.
4. Weapon enchantment and poison health damage reaches the victim as resisted
   damage of its type. Their other effects act natively, also for player-made
   ones, and add no health loss of their own.
5. A spell, staff, or shout that damages health on a member's stand-in, by
   projectile, beam, spray, explosion, rune, or cloak, lands as resisted damage
   of each type, with the attacker's perks and none of the victim's caster
   perks. Vanilla Sparks without the Disintegrate perk sends 8 shock per
   second.
6. A member's spell or shout on the local player shows its native impact, art,
   and sounds, staggers, and applies its other effects natively; health changes
   only by `SPELL` hits. With friendly fire off, nothing of it lands but its
   heal.
7. The attacker sees its burn, frost, shock, or drain on the stand-in, and an
   absorb raises its own health, stamina, or magicka, while the stand-in's
   values and speed do not change.
8. While in a party, any lethal damage or kill ragdolls the player where it is.
   It stays down for 10 s with an empty health bar, then gets up with a tenth
   of its health and cannot be downed again until it has stood for 3 s, looking
   like a ghost, also to peers that show spell effects. Outside a party the
   player dies as in vanilla.
9. A party that ends while the player is down leaves it down until it gets up.
   A save made while protected and not down leaves the player as essential as
   before the party; one made while down loads into a full down.
10. Looking at a wounded member, or hitting one off the crosshair, shows the
    vanilla enemy meter with its name and health, and a health bar mod shows
    the same health and maximum. A player outside the party is at full health
    of its base.
11. Whatever friendly fire says, a member's Healing Hands or Heal Other lands
    on the local player with its native art and raises its health by the amount
    the healer's world measured. A player who is down gains nothing. Hits and
    heals keep landing after either player loads a save.
12. The server drops a hit between non-members, one other than a heal with
    friendly fire off, across spaces, beyond reach, over the rate, or with a
    stale sequence, and counts each reason.

## Known limitations

- Weapon enchantment and poison magnitudes are the items' own: the attacker's
  magic perks that scale them at the hit do not enter the share.
- An effect reapplied before its duration ends, such as a repeated
  damage-over-time spell, counts in full each time, where the engine refreshes
  it. A curve exponent other than 1 applies to each half-second batch of a
  concentration spell.
- A script's spell damage counts at the effect item's magnitude, and a script's
  own health damage from a member's scripted effect is not cut and lands beside
  the hit. So does a native effect whose stand-in despawned.
- An explosive arrow's or bolt's explosion damage is not captured.
- A player-made weapon item loses the effects whose records the victim does not
  have. A scripted effect of a weapon item runs its script in the victim's
  world.
- An absorb effect feeds the attacker by its own world's measure, not by what
  the victim lost.
- Only the attacker sees an effect on the stand-in; other members do not.
- With friendly fire off, a member's spell that heals and also harms reaches
  the local player only through its heal hit, without the native spell.
- The victim's difficulty scales the health damage of a hit's effects, but not
  its physical part: a value modifier effect calls `DoDamage` with
  `dontAdjustDifficulty` clear.
- The victim's impact uses the stand-in's current weapon. The arrow seen in
  flight is a separate, harmless one ([Shots](combat-presentation.md#shots)),
  so the hit may land before it.
- A stand-in's health follows the member's party health, which arrives in steps
  through the server, so the meter shows a hit a moment after the impact. A mod
  that acts on a wounded NPC sees a wounded member's stand-in as one.
- Another plugin's Precision weapon-against-weapon callback, such as a parry
  mod's, still sees a hittable stand-in's attack collisions.
