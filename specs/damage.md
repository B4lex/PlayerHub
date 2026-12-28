# Damage

## Status

The `[combat]` defaults are placeholders that await a measurement pass. Spell,
staff, and shout damage ([Spells](#spells)), the stand-in casting the effect
spells on the victim, and a party member's native spells and shouts on the
victim with their health cut ([Native spells](#native-spells)), absorb
effects, the [weapon items](#weapon-items) cast natively on the victim,
[heals](#heals), and harmful effects
[shown on a party member's stand-in](#shown-effects) have not run in game.

## Scope

Party members damage each other with melee (swings, power attacks, bashes,
unarmed) and bows, physical damage plus the health damage of weapon
enchantments and poisons, whose other effects act natively on the victim, and
with the health damage of spells, staves, and shouts, while the leader has
friendly fire on. A member's spell or staff that restores another member's
health heals it as the healer's world measured it, whatever friendly fire
says ([Heals](#heals)). A member is
never killed while in a party, by a party hit or anything else: the death
becomes a held ragdoll, and the member gets up. Reviving a
downed member and party checkpoints are planned on top of it.

A hit travels as a unitless share measured in the attacker's world and
converted in the victim's ([Units](#units)), so two modlists with different
health and damage scales still trade hits that mean the same. The server checks
each hit, applies the balance curve, and relays it.

This system owns the hit and the heal: their units and yardstick, the capture
on the attacker's stand-in, the server's rules and curve, the application to
the local player, the party down, and members' health on their stand-ins. It
also carries hits on and by a party leader's shared enemies
([Shared enemies](#shared-enemies)) and the members'
[companions](#companions), whose routing and rules belong to
[Shared enemies](shared-enemies.md#hits). The friendly
fire setting belongs to [Party](party.md#friendly-fire); the messages and
validation are in [Network](network.md#hits); the exception to the stand-in's
hit isolation is in [Remote actor](remote-actor.md#combat-isolation); the
leader's switch is in [UI overlay](ui-overlay.md#party-preferences); rejection
counts are in [Metrics](metrics.md#recording).

Goal: with friendly fire on, a party member's melee hit or arrow on another
member lands in the victim's world with the victim's own armor, block,
resistances, perks, stagger, reaction, blood, and sound, and a spell's, staff's,
or shout's health damage with the victim's own resistances and perks, while
the member's spell or shout, and the enchantment and poison of its weapon, act
natively on the victim with their health damage cut; the attacker sees and
hears its own hit natively on the stand-in, and the victim's health on the
stand-in for the vanilla enemy health meter and health bar mods, as for a
companion; a lethal hit downs the victim
into a ragdoll instead of killing it. A member's Healing Hands or Heal Other on
another member lands natively in the healed member's world and heals it by the
amount the healer's world measured, with the healer's perks, whatever friendly
fire says.

Non-goals:

- Carrying the other effects of a spell or weapon item in the hit, such as
  paralysis, slow, fear, absorption, or stamina and magicka damage: they come
  from the member's native spell in the victim's world
  ([Native spells](#native-spells)), at the stand-in's own magnitudes, or from
  the weapon's enchantment and poison the victim casts
  ([Weapon items](#weapon-items)), at the items' own, without the attacker's
  perks, the yardstick, or the curve. A hit carries health damage by type only,
  decided in the attacker's world, so a spell may burn the victim without
  health loss, or the reverse.
- The victim's spell absorption or reflection against the synced damage: it
  stops only the native spell.
- Control effects on the attacker's stand-in, such as paralysis or fear, and
  effects of any archetype but the [shown ones](#shown-effects): the stand-in
  only replays its source.
- Open PvP outside a party: the `Hit` message, its units, and the server's
  checks would carry it, but only party hits between players are accepted.
- A sneak bonus between players: a remote player's stand-in never really
  detects anyone, so the bonus would apply to nearly every hit. The attacker
  removes it, and the server drops the flag.
- Skill XP from party hits: they never kill, so two members could level weapon
  skills on each other without end. A hit on a shared enemy's stand-in keeps
  it ([Shared enemies](#shared-enemies)).
- A notice to members when the leader changes friendly fire.

## Components

| Module | Responsibility |
| --- | --- |
| `actor/DamageScale` | The yardstick: a reference enemy's health by level, read from vanilla records once after `kDataLoaded` |
| `actor/HitCapture` | The attacker's party hit: the pass-through decision, the measure after `HitData::Populate`, the weapon's enchantment and poison as items, the stand-in's neutralization, the recoil and XP detours, spell effects and heals measured at the magic firewall with concentration contact time, the queue; the members' stand-ins by session |
| `actor/HitApplication` | The victim's side: block history, conversion, the native actor hit with the stand-in as aggressor and its detours, the weapon items the stand-in casts natively, player-made ones rebuilt, the damage and heal spells the stand-in casts on the player, silent where a native spell or item presents the hit |
| `forms/RuntimeMagicItem` | A player-made enchantment's or poison's effects to send, and the runtime item rebuilt from them |
| `actor/HarmPresentation` | Which harmful effects of a captured hit attach to a stand-in for show, which of their value changes are cut, and the skill XP withheld for a party member's stand-in ([Shown effects](#shown-effects)) |
| `actor/PartySpellHealth` | The `ModifyActorValue` hook: the cut on a stand-in that `HarmPresentation` decides, and the health cut on the local player for a remote actor's native effects, a shared enemy's shouts excepted: their health loss and the health a heal effect restores |
| `actor/ActorHealth` | Holding an actor's maximum health and its health at a share of it, the stale mark and below-maximum flag a direct write needs, the enemy meter's target message |
| `actor/PlayerDown` | The local player's protection while in a party and until it is back up: the dropped kill, the essential flag held through the engine's flag update, the paralysis knock-out and its hold, the downtime, the protected get-up, its health and ghost look |
| `sync/damage/DamageSync` | Each pass: the members' stand-ins for `HitCapture` and the damage targets for `PrecisionIsolation`, the capture's clock, each member's health share on its stand-in, the meter after a sent hit, sending captured hits with sequences, applying received hits |
| `protocol/HitState.h` | Plain hit values and their quantization |
| `server/internal/validate/combat.go` | The `Hit` fields ([Network](network.md#hits)) |
| `server/internal/hub/combat.go` | Party settings, the hit rules, the curve, latency, rejection counts |
| `server/cmd/partybot` | `ff`, `hit`, and `hit enemy` commands, printed received hits, and a scripted leader's enemy hits ([Party bot](party.md#party-bot)) |

## Units

A hit carries `O`, its damage divided by a measure both worlds compute for the
same thing; the receiver multiplies by that measure in its own world. The
measure is always the [reference health](#reference-health), at a level the
hit's parties decide:

- between players, the victim's: its `Appearance.level` in the attacker's
  world and its own level in its own;
- on or by a shared enemy, the enemy's `SharedActorInfo.level` in both worlds, so a
  weak enemy's hit stays weak whatever the member's level is.

The target's defense in its own world then applies.

`O` is measured before the target's armor, resistances, incoming damage perks,
and block, and without either side's difficulty multiplier. The attacker's
perks, skill, power attack, and critical stay in it. The stand-in's own health,
gear, and perks do not change it, so an enemy's defense is the leader's alone,
even where the member's modlist gives the same enemy other stats.

### Reference health

`DamageScale` reads `TESNPC::playerSkills.health`, which auto-calc fills at
load, of the Skyrim.esm bandit melee templates `EncBandit01TemplateMelee`
`00039CFD` through `EncBandit06TemplateMelee` `0001E611` (`0001BCD9`,
`0001BCDA`, `0001E60D`, `0001E610` between), at their runtime
`TESActorBaseData::GetLevel`. They own their stats, so an overhaul that edits
them moves the yardstick with the modlist. Between tiers the value is linear;
past the last it continues with the last slope; below the first it holds. A
missing or zero record is skipped with a warning; with fewer than two left the
yardstick is the Nord race's `startingHealth` plus (level − 1) ×
`fNPCHealthLevelBonus`. Each tier is logged (`Damage yardstick tier`).

Rejected yardsticks: the player's own max health, since putting level-ups into
health would lower the damage the player deals; a running average over real
fights, which is noisy and inflatable by farming weak targets; for a hit on a
shared enemy, the stand-in's own maximum health, which comes from the member's
version of that enemy, so a hit grew or shrank by the ratio of the two versions'
health.

### Curve

The server scales a PvP hit's whole share — physical plus effects —
`O' = min(pvp_hit_cap, pvp_scale × pvp_pivot × (O / pvp_pivot)^pvp_exponent)`,
then scales the physical part and each effect by `O' / O`, so the cap bounds the
hit as a whole. An effect that rounds to 0 is dropped. `pvp_scale` is how much
of a reference enemy a player is worth; `pvp_exponent` below 1 compresses gaps
between modlists and builds (0.5 turns a 4× stronger attacker into a 2×
stronger one); `pvp_pivot` is the share the exponent leaves unchanged. The
receiver never sees the curve.

## Capture

`CombatIsolation`'s actor hit (ID 38627) asks `HitCapture::Begin` first: a hit
whose aggressor is the local player and whose target is one of the damage
targets `DamageSync` listed, by a melee hit or an `ArrowProjectile`, runs the
native actor hit inside a thread-local capture instead of being dropped.
`DamageSync` lists the stand-ins of the connected members other than the local
player, with each member's session and level, while the local player is in the
world and in a party, each a damage target (`Target::damage`,
`HitCapture::IsTarget`) while friendly fire is `ON`; heals land on every listed
stand-in. The list changes only when one of them does.

The populate call detours (ID 38627 + 0x1C6 melee, ID 44001; + 0x1B7
projectile, ID 44002) let `HitData::Populate` run, then:

- read `physicalDamage`, divided by `bonusHealthDamageMult` (+0x70) when
  `kSneakAttack` is set; the flags; `stagger`; the weapon and its type;
- add the effects ([Effects](#effects)) measured in the same yardstick;
- neutralize the `HitData` for the stand-in: `stagger`, `percentBlocked`, and
  `reflectedDamage` to 0, +0x70 to 1, and clear `kTimedBash`, `kFatal`,
  `kCriticalOnDeath`, `kDismemberLimb`, `kExplodeLimb`, `kCrippleLimb`,
  `kDisarm`, `kDisableWeapon`, and `kSneakAttack` (which drives the sneak XP
  and message). `kBlocked` stays, so the impact still shows a blocked hit;
- mark the stand-in in `ActorRegistry`, so `SurvivalPolicy`'s `TESHitEvent`
  sink skips that hit's observation and `GraphRecovery` reverts nothing;
- queue the hit (32 at most) and log `Captured party hit` with the share,
  damage, yardstick, level, and each effect's type, share, and seconds.

Both populates run the attack damage step (ID 44016, SE 42844), which applies
the target's `kModIncomingDamage` perks before `physicalDamage` is set. A
detour of that call (+ 0xB4, SE + 0xC3) skips it during a capture, since the
target's perks run in its own world: an enemy's stand-in is spawned from an NPC
record of the member's game and keeps its perks.

The detour only reads, writes the `HitData`, and queues, since the projectile
path may run off the main thread. `DamageSync` drains the queue each pass,
drops hits for a member who left and, but for heals, while friendly fire went
off, numbers the rest per connection, and sends them.

The rest of the native hit gives the attacker its own feedback: impact sound and
blood from the impact data set, decals, hit shaders, hit stop and camera shake,
block sparks, weapon charge and poison doses spent, and its on-hit perks. Blood
and impact mods keep working, since they hook the same path. What it would do
to the stand-in is cut where the hit decides it:

- health: `SurvivalPolicy`'s damage and kill guards;
- combat and hostility: the 37534, 37537, and 38561 hooks;
- crime and assault: the runtime base has no factions;
- hit lines and grunts: `ReactionSuppression`;
- knockbacks: the `KnockExplosion` hook;
- poisons and harmful enchantment effects: the magic firewall, or the value
  cut for those it [shows](#shown-effects);
- the recoil hit processing requests (ID 38586 + 0x10D5, SE 37633 + 0xEAD,
  through ID 44673, SE 43467, kind `0x1D`, the hit actor second): skipped for
  any registered actor, which hit processing reaches only through a party hit;
- the attacker's weapon XP, the `UseSkill` vcall (`[rax + 0x7B8]`, vfunc
  `0xF7`) at ID 38627 + 0x2D2 (SE 37673 + 0x2C8): a 6-byte
  `call [rip+disp]` to a thunk that skips it during a capture and otherwise
  makes the same vcall.

The stand-in's own replayed swing still hits no actor; it reaches objects alone
([Object damage](remote-actor.md#object-damage)).

### Precision

Precision drops the vanilla hit frame's targets for an actor with an active
attack collision and hits only bodies in its own Havok world, where remote
actors are [excluded](remote-actor.md#precision). `DamageSync` therefore passes
the same stand-ins it gives `HitCapture` to `PrecisionIsolation::SetHittable`,
which keeps them in Precision's world, and Precision's actor hit then reaches
`HitCapture::Begin` like a vanilla one. Precision's pre-hit callback lets
through only the local player's hits on those stand-ins (`HitCapture::IsTarget`),
so their replayed swings, which get attack collisions there too, hit nothing.
A bash has no Precision attack collision and takes the vanilla path.

### Effects

A melee hit reads the hand's `InventoryEntryData`: its enchantment while its
charge is above 0 (or it has none), and its `ExtraPoison` with doses left. It
reads them at the actor hit's weapon effects call (ID 38627 + 0x194 to ID 38748,
SE 37673 + 0x185 to ID 37799) before letting it run, since that call, ahead of
`HitData::Populate`, casts both on the target, spends the player's charge, and
takes a poison dose, removing `ExtraPoison` at the last one. An arrow reads the
`ArrowProjectile`'s enchantment and poison at the projectile populate call.
Each effect whose archetype is a value modifier (plain, dual, or peak) or an
absorb (such as Absorb Health enchantments and Vampiric Drain) on health, that
is hostile or detrimental, and whose effect item and base effect
conditions pass counts as magnitude × max(1, duration) and takes its type from
its resistance: `FIRE`, `FROST`, `SHOCK`, `POISON`, otherwise `HEALTH`; a
poison's effects all count as `POISON`, since the engine resists a poison as a
whole. Effects of one type merge, at most four.

The conditions run as `ActiveEffect`'s condition check (ID 34062) runs them,
with the stand-in as the subject and the attacker as the target, so an effect
the engine would leave inactive deals no damage, such as Sparks' Disintegrate
(`PerkDisintegrateConcAimed`, 200 per second, gated by the caster's
Disintegrate perk and the subject below 15% health). A spell effect that fails
them is logged (`Skipped party spell effect whose conditions fail`, throttled).

### Spells

The [magic firewall](remote-actor.md#survival-and-ai-policy) refuses every
hostile or detrimental effect on a stand-in; for each it refuses, it first calls
`HitCapture::CaptureSpellEffect`, which captures the effect when:

- its item is a spell, power, lesser power, shout (`kVoicePower`), staff
  enchantment, or scroll; a weapon's enchantment and poison count in its melee
  hit or arrow ([Effects](#effects));
- its source is the local player, found by `SpellIsolation::FindSourceActor`
  as a remote source is
  ([Spell world isolation](combat-presentation.md#spell-world-isolation));
- the effect counts as health damage by the rule in [Effects](#effects) and
  is not `kNoMagnitude`;
- its target is one of the damage targets `DamageSync` listed.

The measure is what the target's `ActiveEffect` would start with before the
target's resistance and incoming perks, which the victim applies. The engine's
`AddTarget` (ID 38786, then 34526 and 34547) creates the `ActiveEffect` from the
effect item's magnitude and duration (ID 34049), scales it by
`AddTargetData::power` × the target's `CheckResistance` (`MagicTarget` vfunc
0xA) through ID 34052, and then runs `ActiveEffect::AdjustForPerks` (vfunc 0,
ID 34053): the caster's `kModSpellDuration` and `kModSpellMagnitude` with
(spell, target), then the target's `kModIncomingSpellDuration` and
`kModIncomingSpellMagnitude`. The capture repeats the steps before the
resistance: the effect item's magnitude and duration; scaled by `power`, unless
it is 1 or negative, as ID 34052 does (for a dual cast of a
`kPowerAffectsDuration` effect, the duration, and the magnitude only with
`kPowerAffectsMagnitude`; otherwise the magnitude, to at least 1); then the
player's `kModSpellDuration` and `kModSpellMagnitude` with the spell and the
stand-in.

A spell that is not concentration counts as an [effect](#effects) does:
magnitude × max(1, seconds) over the reference health at the member's level,
with its seconds. The stand-in's open spell hit is then due at the next pass,
so the effects of one cast travel in one hit.

A concentration spell fires again every `fMagicCasterTargetUpdateInterval`
(0.25 s; ID 34430 sets the next fire from the spell fire, ID 34407), and a cloak
every `fCloakEffectUpdateInterval` (0.5 s, read by ID 34243). Each fire adds the
effect to the target again, which refreshes it there, and its magnitude is per
second. The capture keeps a contact per stand-in, caster (the local player or a
shared enemy), spell, and effect: each add counts the magnitude × the time since
the contact's last add, at most
`kContactGapSeconds` (1 s), or × `fMagicCasterTargetUpdateInterval` for a new
contact. A contact not renewed within 1 s has ended. The time is the clamped
frame time `DamageSync` advances (`HitCapture::Advance`). Concentration damage
collects in the stand-in's open spell hit with 0 seconds, which is due
`kSpellBatchSeconds` (0.5 s) after it opened.

A due spell hit joins the queue with kind `SPELL` and effects only (`Captured party spell hit`, with the target and effects); one
whose every effect quantizes to 0 is dropped, since the server refuses a spell
hit without an effect.

Measured or not, the effect then attaches to the stand-in only when it is a
[shown effect](#shown-effects). A spell projectile or explosion reaches hit
processing (ID 38586) without the actor hit; for one from the local player on a
listed stand-in, `SpellIsolation`'s hook there calls
`HitCapture::NeutralizeSpellHit`, which neutralizes the `HitData` and marks the
stand-in as for a captured melee hit.

### Shown effects

Goal: the attacker sees and hears its spell's, enchantment's, and poison's
effects on the stand-in as on any target, and an absorb effect feeds it.

- **Which.** Before the magic firewall refuses a harmful effect, it asks
  `HarmPresentation::MayPresent`, which passes an effect that is a plain, dual,
  or peak value modifier or an absorb, from a source whose harm is captured on
  that stand-in (`HitCapture::IsCapturedHarm`): the local player's on a damage
  target, or a shared enemy's on a member's stand-in, with the weapon's
  enchantment and poison as well as spells. These archetypes act on their
  target through `ValueModifierEffect::ModifyActorValue` alone. The effect
  attaches natively, so its shader, art, sounds, duration, conditions, and
  scripts are the engine's: the stream an absorb effect draws from its target is
  its script's (`magicAbsorbFXScript`), which a copy of the effect would lack.
- **Refused ones.** `kRefusedEffects` lists value modifiers whose scripts do
  more: Wabbajack's, which transforms or removes its target, and those that
  leave an ash pile in the cell when the target dies.
- **Cut.** `PartySpellHealth`'s hook skips every value change, health or not,
  that such an effect from anyone else would make to a registered actor
  (`HarmPresentation::CutChange`), so a slow or a stamina drain leaves the
  stand-in as its source has it. The dispel pass leaves these effects alone,
  since the cut holds whatever let them in. Without the hook none is shown.
- **Absorb.** `AbsorbEffect` pays its caster in a second `ModifyActorValue`
  call (IDs 34019 and 34020, SE 33246 and 33247), which is not cut, so the
  attacker gains health, stamina, or magicka at once, at the effect's magnitude
  with its own perks and the stand-in's resistance. For a value other than
  health the engine caps it at what the stand-in has (ID 35078, SE 34278).
- **Skill XP.** An effect that attaches gives its caster skill XP: a
  fire-and-forget one through `UseSkill` in ID 34526 (+ 0x27F, SE 33742 +
  0x25C), others as they update (ID 34100), scaled by
  `ValueModifierEffect::value`. On a shared enemy's stand-in the player keeps
  it, as for weapons, so a cut change still sets `value`. On a party member's
  `SkillGuard` withholds the first through a detour of that call, and `value`
  stays 0 for the second; without the detour a member's stand-in shows none.

## Application

`DamageSync` applies each received hit on the game thread, from the attacker's
stand-in; a hit from someone who is not a member, one other than a heal while
friendly fire is off, or one without a spawned stand-in is dropped with a debug
line, and so is any hit, also on or by a shared enemy, whose estimated time
(below) is more than 1 s ago (`kHitMaximumAge`): hits received while the game
is paused or stalls queue in `ServerClient`, and would otherwise all land in the
first pass after it. `HitApplication::Apply` drops it while the player is dead,
the game is paused by a menu, or the player is [down](#down). Otherwise it
converts it, and for any kind but `SPELL` and `HEAL` decides block and runs the
native hit; every kind then applies its effects:

- Block: the player's block at the hit's estimated time — its receipt less the
  server's `age_ms` and half the client's measured round trip — from a history
  of block changes over the last 3 s, blocking if it blocked at any moment
  within 0.15 s of that time.
- Conversion: damage = `O` × the player's own reference health; each effect
  likewise.
- The native hit: ID 38627 is called as `(stand-in, player, null, leftHand)`
  with a game-thread context set, which `CombatIsolation` and `SpellIsolation`
  (hit processing, ID 38586) let through. The context's detours:

| Site | AE | SE | Change |
| --- | --- | --- | --- |
| Populate → armor and block (44014, SE 42842) | 44001 + 0x358 | 42832 + 0x37C | `totalDamage` = the converted damage after `kModIncomingDamage` for the player with the stand-in and its weapon; `stagger` from the wire; `criticalEffect` cleared and +0x70 = 1; `kCritical` and `kSneakAttack` cleared; `kPowerAttack`, `kTimedBash`, `kLeftHand`, and `kBash` set from the wire |
| Armor and block → `IsBlocking` (37952, SE 36927) | 44014 + 0x21C | 42842 + 0x231 | the history's block decision |
| Hit processing → `DoDamage` (37335, SE 36345) | 38586 + 0x4A7 | 37633 + 0x397 | `dontAdjustDifficulty` set |
| Victim block or armor XP, `UseSkill` vcall | 38627 + 0x460 | 37673 + 0x349, + 0x376 (`41 FF 90`) | skipped |

  The engine then does armor, block, perks, stagger, the hit reaction, blood,
  sounds, and `TESHitEvent` as for any hit.
- Weapon items: the hit's enchantment and poison, cast natively
  ([Weapon items](#weapon-items)).
- Effects: each as a runtime fire-and-forget target-actor spell copied from
  Candlelight (`00043324`) onto a vanilla contact damage effect, cast by the
  stand-in's instant caster on the player with a magnitude override per
  second over its whole seconds, so the player's resistances and incoming
  perks apply natively. Each spell's `hostileCount` is set to 1:
  `Actor::CheckResistance` (ID 38737) skips resistance for a spell without
  hostile effects, and Candlelight has none. A cast by the player on itself
  would also run the player's own caster perks, such as Augmented Flames, on
  the damage it takes.
  `SpellIsolation` lets these spells (`HitApplication::IsHitSpell`) through
  its `CastSpellImmediate` and `AddTarget` hooks. They are recognized by
  pointer, not by form ID, which a save load can change
  ([Engine assumptions](combat-presentation.md#engine-assumptions), 12): an
  unrecognized one is refused, so later hits and heals would do nothing.
  The effects: fire
  `0004605A`, frost `0004605B`, shock `0004605C` (the frost and shock effects
  also drain stamina and magicka as they do in vanilla), poison `0003EB42`
  (`AlchDamageHealth`, `PoisonResist`; the vanilla contact poison effects carry
  conditions such as `HasKeyword ActorTypeAnimal`, which the player fails),
  plain health `000EA075` (no resistance). A `SPELL` hit's are silent
  ([Native spells](#native-spells)), and so are a `POISON` effect beside a
  poison item that was cast and the other types beside a cast enchantment
  ([Weapon items](#weapon-items)). Each spell takes its effect's name in
  place of the template's. One spell per type, duration, and silence, created
  when first used, logged once as `Party hit spell created`, and never
  deleted.
- A log line, `Applied party hit`, gives the share, damage, yardstick, block,
  health before and after, each effect's type, share, and seconds, and whether
  the hit was lethal.

### Native spells

With friendly fire on, a party member's spells, staves, and shouts act on the
local player and the local world natively, local actors only while hostile to
the local player ([Reach](combat-presentation.md#reach))
([Spell world isolation](combat-presentation.md#spell-world-isolation)):
shaders, art, sounds, stagger and push, frost's stamina and shock's magicka
damage, paralysis, slow, and modded or scripted effects. Their health damage to
the local player is cut, since the member's `SPELL` hit carries it:

- `PartySpellHealth` entry-detours `ValueModifierEffect::ModifyActorValue`
  (vfunc 0x20, ID 35086, SE 34286) at +9, past its null-actor guard
  (`mov rax, rsp; push rdi; push r12` on both runtimes); fourteen vtables and
  eight direct calls reach it, too many for call-site detours. Every value
  modifier archetype changes its actor value there, health loss through
  `Actor::DoDamage`: plain, peak, accumulating, and absorb effects through the
  vtable slot, dual value modifier (ID 34324) and value-and-conditions (ID
  35067) overrides by direct calls, once per actor value. A call that lowers
  the local player's health, or raises it for a heal effect
  (`GameplayPolicy::IsHealEffect`, [Heals](#heals)), is skipped when the
  `ActiveEffect`'s `caster` resolves to a remote actor through
  `SpellIsolation::GetRemoteSourceActor`; `caster` is the handle of
  `AddTargetData::caster` (ID 34049), so the actor or its projectile,
  explosion, or hazard. `HitApplication`'s spells (`IsHitSpell`), a health
  gain from any other effect, such as a fortify, another actor value such as
  frost's stamina, and other actors pass. Any remote actor counts, so an effect
  that outlasts friendly fire or the party, such as a burn, is still cut. A
  skipped call leaves `ValueModifierEffect::value` unchanged, so a recovering
  effect restores nothing when it ends. Logged as `Cut remote spell health
  change on the player` (throttled).
- `SpellIsolation`'s hit processing hook clears `totalDamage`,
  `physicalDamage`, and `targetedLimbDamage` of a remote actor's `HitData` on
  the local player, such as an explosion's own damage, so hit
  processing skips `DoDamage` (ID 38586 + 0x464 tests them) as for any spell
  hit and keeps the stagger, the hit reaction, and `TESHitEvent` (`Cleared
  remote party member hit damage on the player`, throttled).
- A `SPELL` hit's damage spells are silent, since the native spell shows the
  hit, raises the hit event, and drains stamina and magicka itself: each
  type's effect is a runtime copy with archetype `kValueModifier` on health
  alone, no secondary value, `kNoHitEvent`, `kNoHitEffect`, and `kPainless`,
  no shaders, art, impact data, visuals, image space, light, or sounds, and the
  source's keywords, which `EffectSetting::Copy` (ID 11059) leaves out, for
  incoming perk conditions; they are cast with `noHitEffectArt`. A melee
  hit's or arrow's are silent only beside the weapon item that presents them
  ([Weapon items](#weapon-items)); otherwise they keep the vanilla effects.

A [shared enemy's](shared-enemies.md#hits) stand-in's shouts act on the local
player and its companions natively too, whatever friendly fire says, and on no
other actor. Their health damage is not cut, their `HitData`'s included, since
no hit carries it ([Shared enemies](#shared-enemies)).

A member's spells and shouts fire natively whatever `[Gameplay]
ShowSpellEffects` and `ShowShoutEffects` say
([Hidden effects](combat-presentation.md#spell-world-isolation)), so their
effects land on the local player whenever friendly fire is on.

### Weapon items

A melee hit or arrow carries the weapon's enchantment and poison that landed
with it, so their effects other than health damage, such as paralysis,
stamina and magicka damage, absorption, slow, and modded effects, act on the
victim natively, as the attacker's own effects do on an NPC.

`HitCapture` reads them with the [effects](#effects): the melee hand's
enchantment while it has charge and its poison while it has doses, or the
arrow's enchantment and poison. A plugin's item travels by form reference; a
player-made one, a dynamic form, by its effects
(`RuntimeMagicItem::ReadEffects`: each base effect's reference, magnitude,
area, duration, and cost, at most 8; an effect whose record cannot be
referenced is left out, and an item without one is not sent).
`Captured party hit` logs them as `items`.

`HitApplication::Apply` casts each after the native actor hit and before the
damage spells, as the weapon effects call (ID 38748, SE 37799) does: through
the magic caster's cast without an animation (ID 34409, SE 33631) with the
player as the target and the hit's weapon as the source, the enchantment
from the stand-in's caster of the hand that struck (`LEFT_HAND`), the poison
from its instant caster. For a contact item that call adds the target at once
through `FindTargets` (ID 34410), without spell fire. The stand-in's
`kCastingDisabled` is cleared for the call, as `VoicePresentation::CastPower`
does, and restored. The item is resolved by reference, an enchantment as an
`EnchantmentItem` and a poison as an `AlchemyItem` that is a poison; a
player-made one is rebuilt by `RuntimeMagicItem::Get` from the effects the
receiver has as a runtime `EnchantmentItem` (fire and forget, contact, kind
enchantment) or poison `AlchemyItem`, with each effect's cost, its hostile
effect count set for `Actor::CheckResistance`, named after its first effect,
and kept by content, at most 256 in a session, never deleted. It is a runtime form rather than one of
`BGSCreatedObjectManager`'s created objects, which a save keeps. An item that
does not resolve is skipped. `Party hit item` logs each cast.

While a cast runs, `HitApplication::IsCastItem` names its item, and
`SpellIsolation`'s `AddTarget` hook lets it onto the player, as it does the
damage spells; outside a hit, a member's weapon effects never reach the local
world. `PartySpellHealth` cuts the items' health damage like a native
spell's, since the hit's effects carry it, and the effects beside a cast item
are silent: the item's own shader, sounds, and stamina or magicka drain
present them.

### Down

While the local player is in a party (`PartyState` ID not 0), whatever the
friendly fire setting, `PlayerDown` turns every kill into a held ragdoll and
the engine's get-up: an enemy, a fall, a trap, drowning, a lingering effect, a
party hit, and a script's or the console's kill. The player never leaves the
alive life state. The engine's essential bleedout (life state 7) is not used:
holding it past its 2 s timer and getting the player up with part of its
health took direct writes against the engine's own get-up, and the state
behaves poorly for the player. Playing its animation alone
(`ActionBleedoutStart` and `ActionBleedoutStop` without the life state) was
dropped as well: after a down with a weapon drawn, the get-up left the graph
in its unarmed default state while the engine still held the weapon drawn, so
peers saw it drawn and the player could not draw it again.

Every kill of the player reaches `PlayerCharacter::KillImpl` (vfunc 0x10E, ID
40733, SE 39646), the kill handler's (ID 37896, SE 36872) only caller for the
player. `HandleHealthDamage` (Actor vfunc 0x104, ID 38606) sees health at or
below 0 and calls `Actor::Kill` (ID 37316), which queues a kill task (ID
36911, task type 10); the task runner (ID 36991) clears the process's
kill-pending byte (ID 37319) and calls `KillImpl`. While the protection holds,
a vtable hook drops the call and notes it for the next pass, so nothing is
left pending.

The protection also keeps the reference-level `Actor::BOOL_FLAGS::kEssential`
(+0x204 bit 18 on AE) set; the base record is never touched. The bit keeps
NPC kill moves off the player, and a kill that missed the hook becomes the
engine's essential bleedout instead of a death. The essential flag update (ID
37227, SE 36245) rebuilds that bit from the base record and quest aliases in
the player's update (ID 40447), `Actor::Update` (ID 37347), and the kill
handler, so an entry detour on it sets the bit again after the engine's value
for the player. When the protection ends, `PlayerDown` runs the update once so
the engine's own value returns at once.

The down starts on the pass after a dropped kill, or on a pass where the
player is in a party and alive at 0 health or less with its kill still queued.
`PlayerDown` sets `Actor::BOOL_BITS::kParalyzed`, which holds the ragdoll, and
then knocks the player down with `AIProcess::KnockExplosion` (ID 39895, SE
38858), the push behind `PushActorAway`, from the player's own position with
magnitude 0. The push direction is then zero, so the player goes limp from its
current pose and collapses where it stands (`kExplodeLeadIn`, then `kExplode`).
The push ragdolls the player only while `PlayerCharacter` vfunc 0xC5 is true,
a byte the player's 3D load sets when the skeleton has ragdoll collision;
otherwise it only pushes the character controller and the knock state stays
`kNormal`. Then `PlayerDown` falls back to `AIProcess::KnockParalyze` (ID
39894, SE 38857), the knock-out `ParalysisEffect::Start` (ID 34727) calls, which
needs the bit, takes the player out of furniture, and sets `kOut`. The paralysis
knock-out is not the first choice because it also runs two passes over the
ragdoll's bodies (ID 78103 into IDs 78101 and 78102), and the player falls stiff
in its pose, as a paralyzed actor does. Both knocks put the player's camera
into its bleedout state (ID 40151 into ID 50823), which pushes the current
camera state as the one the knock finish (ID 39897) returns to; before each
knock `PlayerDown` switches the AFK auto-vanity camera to third person, so the
orbit is not the state to return to (`Party down left the auto-vanity
camera`).

The knock state machine (ID 39896, SE 38859) only counts down a timer in
`kExplode` and `kOut` while the bit is set, and the knock finish (ID 39897, SE
38860) refuses it, so either ragdoll holds, also one that a hit had already
started. Each pass while down sets the bit again, since a paralysis effect that
ends clears it through the paralysis actor value callback (ID 38498), and
knocks the player again after the knock state has stayed `kNormal` or `kGetUp`
for `kKnockRetrySeconds` (0.5 s).

The down lasts `kDownSeconds` (10 s), counted in clamped frame time. Each pass
sets the health damage modifier (`Actor::healthModifiers`) directly to minus
the maximum and marks the cached health stale (ID 38483, SE 37534), as
`ModActorValue` does, so health stays at 0 against regeneration, which runs
while the player is alive, and against hits, and peers' party bars stay empty
[beside the down mark](ui-overlay.md#party-panel).
Hits while down queue kills that the hook drops. At the end `PlayerDown` clears
the bit, unless a paralysis effect still holds the paralysis actor value, and
restores health through `ModActorValue` to `kGetUpHealthShare` (10%) of
maximum health, fortify effects included, at least 1; the knock state machine
then plays the engine's get-up. The get-up is protected: each pass raises
health back to the get-up health through `ModActorValue` and kills are dropped
without a new down, until the knock state has stayed `kNormal` for
`kGetUpGraceSeconds` (3 s); a knock meanwhile starts the count again. For that
time the player wears Philter of the Phantom's ghost look
(`AbGhostPotionEffect`, `Skyrim.esm` `0x103647`, a ghost shader and an alpha
script), applied through `EffectPresentation` as on a remote actor and removed
when the protection ends, so peers see it through
[active effects](combat-presentation.md#active-effects) as any presented
effect on the player, with the receiver's spell-effect setting and playout
delay. Its spell lasts a day, so the first pass after a load removes one a
save kept. Enemies are not told: they keep attacking the ragdoll without
effect on its health and are still in combat when the player stands.

The engine's get-up (ID 40150, SE 39085) begins with fall damage (ID 37336, SE
36346) for the height lost since the ragdoll began
(`bhkCharacterController::fallStartHeight` minus the current height), with a
quarter of `fJumpFallHeightMin` as the free height, and then quits while a kill
is pending. It resets the height only after that check. A fall that costs more
than the get-up health, about 210 units at 20 health on the default difficulty,
would therefore queue a kill on every frame, each one dropped, and the player
would never stand. `PlayerDown` clears `fallStartHeight` when the down ends and
on each pass of the protected get-up while the knock state is not `kNormal`, so
the get-up deals no fall damage, also after another knock.

`PartySync::Sync` updates the protection and the down each pass, before
`DamageSync` applies hits. The protection lasts while the player is in a party,
down, getting up, or essential-down: a party that ends while the player is
down, by leaving, a kick, the party ending, or a disconnect, keeps it until
the protected get-up ends, and `Actor::Update` kills an essential-down actor
whose flag is off. Party hits and heals are dropped while the player is down,
getting up, or alive at 0 health. Log lines: `Party death protection on` and
`off`, `Party down started` (with the cause: `kill`, `health`, or `load`),
`Party down fell back to the paralysis knock-out`, `Party down left the
auto-vanity camera`, `Party down knocked again`, `Party down ended` (with the
height fallen), `Party down kill dropped while getting up` (the first of each
get-up), `Party down get-up look could not be shown`, and `Party down get-up
protection ended` (with the count of dropped kills).

A save stores the essential bit, but the player's first update after a load
rebuilds it, so the protection never outlives the session in a save. On
`kPreLoadGame` and `kNewGame` the state is forgotten; on `kPostLoadGame`,
`PartySync::OnGameLoaded` runs the first pass, which starts a full down when the
loaded player is alive at 0 health or holds `kParalyzed` without a paralysis
actor value, as a save made while down does, in a party or not.

The kill path's IDs other than `KillImpl`, the kill handler, and the flag
update, and the paralysis callback, were read on AE only.

Peers see the ragdoll through a `knockdown` [pose window](remote-actor.md#source-window)
reaction.

## Heals

A heal travels as a `HEAL` hit of `HEALTH` effects alone, in the units of
damage ([Units](#units)): measured in the healer's world, so the healer's
caster perks, such as Regeneration, count, which the healed world could not
repeat, since a stand-in has no perks. Friendly fire governs harm alone, so
heals pass between members whatever it says; outside a party nothing heals
anyone.

- **Capture.** The magic firewall lets beneficial effects onto a stand-in.
  When the stand-in's `AddTarget` (ID 38786) accepts one, `SurvivalPolicy`
  calls `HitCapture::CaptureHealEffect`, which takes a heal effect
  (`GameplayPolicy::IsHealEffect`: a plain or dual value modifier on health,
  neither hostile nor detrimental) of the item types and source in
  [Spells](#spells) on any listed stand-in. It is measured as a spell's damage
  is, conditions, power, the player's spell perks, and concentration contact
  time included, and collects in the stand-in's open heal, kept apart from its
  open spell hit and sent the same way (`Captured party spell hit` with kind
  `heal`). The native heal lands on the stand-in, whose health follows the
  member's ([Member health](#member-health)), and a sent heal does not point
  the enemy meter at it.
- **Server.** The hub checks a heal as a spell hit, sharing its rate and
  reach, but neither requires friendly fire nor runs the [curve](#curve),
  which balances damage ([Network](network.md#hits)).
- **Application.** `HitApplication::Apply` drops a heal as any hit while the
  player is dead, paused, or [down](#down), so a heal never shortens a down
  or revives a player at 0 health. Otherwise the stand-in's instant caster
  casts a heal spell on the player with the share × the player's reference
  health, per second over the effect's whole seconds, through
  `CastSpellImmediate` with `noHitEffectArt`. The spell is the damage spells'
  runtime Candlelight copy onto a silent copy of `AlchRestoreHealth`
  (`0003EB15`) with `kNoDuration`, `kHostile`, `kDetrimental`, and `kRecover`
  cleared, and no hostile effect, so the player's resistances leave it alone;
  one per whole seconds, created when first used and never deleted.
- **Native spell.** The member's heal lands natively on the local player
  ([Reach](combat-presentation.md#reach)), a Target Actor spell at the
  member's [cast target](combat-presentation.md#spells), with its shader and
  art. `PartySpellHealth` cuts the health it restores
  ([Native spells](#native-spells)), so the player gains health only by the
  heal hit. Its other effects, such as the stamina that Respite restores, stay
  native.

## Member health

A party member's stand-in holds the member's own health and maximum health, so
the vanilla enemy health meter (`EnemyHealth` HUD object) and health bar mods
that read an actor's health show them as they show a wounded companion's,
whoever wounded the member and whatever the friendly fire setting. Every other
stand-in stays at full health of its runtime base's maximum.

`RemoteActor::health` (`ActorHealth::Target`) is what a stand-in keeps: a share
of its maximum, 1 by default, and a maximum in whole points, 0 for the base
record's own. Each pass, `DamageSync` sets it for the stand-ins of the
connected members other than the local player from the member's `PartyState`
health and maximum ([Party](party.md#health)), and back to the default for a
stand-in whose player left the party or went offline; a dead stand-in is left
alone. On a change it applies it at once through `ActorHealth::HoldTarget`.
Every update, the [survival policy](remote-actor.md#survival-and-ai-policy)
holds it too, which undoes regeneration and local damage that got past the
guards.

`HoldTarget` reaches the maximum through the permanent health modifier
(`Actor::healthModifiers`), which the plugin owns on remote actors: the
member's maximum less the base value and temporary modifier, or 0 for the base
record's own. A member who has not sent a maximum yet keeps the base record's.
Writing it moves health by as much, so the share is held after it.

`HoldTarget` raises health through `RestoreActorValue`, as any healing does. It
writes a drop straight to the damage modifier: SurvivalPolicy's guard refuses
a health drop through `ModActorValue` on a remote actor, and its health
callback (ID 38492, SE 37543) would set the race's injured graph variable (ID
37223) below its injured health share. After either write it does what that
path does for readers: marks the cached health stale (ID 38483, SE 37534), and
after a drop updates the below-maximum flag in the process's cached values (ID
38488, SE 37539). A member who is down holds its stand-in at 0 health, alive.

The engine points the meter at an actor through HUD message 8 (ID 52844, SE
51906): the crosshair pick (ID 41246) sends it when the crosshair target
changes, and the health callback when the player changed an actor's health.
The meter's handler (ID 51672, SE 50777) takes an actor in combat with the
player (ID 38571) or below its maximum (ID 38450, SE 37508, which reads that
flag); its update (`EnemyHealth` vfunc 1, ID 51671, SE 50776) shows health over
the permanent value (ID 37337, SE 36347) and hides the actor at 0 or dead. A
party hit's own damage never lands on the stand-in, so after sending a hit
`DamageSync` waits up to `kMeterHitSeconds` (2 s) for that member's health to
drop and then sends the message itself (`ActorHealth::TargetEnemyMeter`), and
the meter shows a member the local player hit out of the crosshair too.

## Shared enemies

The same capture and application carry hits on and by a party leader's shared
enemies ([Shared enemies](shared-enemies.md#hits)); friendly fire governs
neither (`DamageSync`'s `MayLand`):

- **Member's capture:** `EnemyMirror::AppendHitTargets` adds each ready,
  living enemy stand-in to `HitCapture`'s targets with its `enemy` ID and its
  `SharedActorInfo.level`, as a damage target and Precision hittable. A melee hit,
  arrow, or spell effect on it is measured as one on a member, by the reference
  health at that level, and sent with `target_enemy_id` and `session_id`
  0, unless the leader's game is paused. The attacker skill hook keeps the
  weapon XP of such a hit.
- **Leader's capture:** `EnemyPublisher` names its shared enemies to
  `HitCapture::SetAttackers` as those of its roster kind. `HitCapture::Begin`
  takes a melee hit or arrow from one of them on any party member's stand-in,
  and the magic firewall a spell effect from one (`FindCapturedCaster`), but no
  shout's (`GameplayPolicy::IsShoutSpell`: a `kVoicePower` spell), measured by
  the reference health at the enemy's level and sent with `attacker_enemy_id`
  and the member's session. While it shares, every party member's stand-in is
  Precision hittable, and `OnPreHit` passes a shared enemy's hit on it.
- **Application on the member:** `HitApplication::Apply` with the enemy's
  stand-in as aggressor and the enemy's level, as a member's hit otherwise.
- **Application on the leader:** `HitApplication::ApplyToActor` runs the same
  native actor hit on the enemy with the member's stand-in as aggressor,
  measured by the leader's reference health at the level it published
  (`EnemyPublisher::FindEnemy`); the enemy's own armor, perks, resistances,
  and block decide, what lands is cut by the party's
  [health scaling](shared-enemies.md#health-scaling), and the hit's effects and
  weapon items are cast on it as on the player. `PartySpellHealth` cuts a
  remote effect's health loss on a shared enemy as on the player, since the
  hit's effects carry it.
- The [curve](#curve) does not run on hits on or by a shared enemy.
- A member's native spell never harms a shared enemy in the leader's world
  (`GameplayPolicy::MayReach`), and an enemy stand-in's spells never affect the
  member's world. Its shouts act on the member natively and whole, health damage
  included ([Enemy shouts on a member](shared-enemies.md#hits)).

## Companions

Hits between a leader's shared enemies and the other members'
[companions](companions.md#hits) take the same path:

- **Attackers and targets:** `HitCapture` holds the local player's companions as
  attackers beside a leader's enemies, and other members' companions' stand-ins as
  targets with `companion` set, while the leader shares enemies
  (`CompanionMirror::AppendHitTargets`). `FindAttackerTarget` decides who lands
  on whom: an enemy on members and companions, a companion on enemies. No hit or
  heal of the local player lands on a companion (`FindTarget`), so none is sent.
- **Measured** by the reference health at the enemy's level in both directions,
  and sent with `target_enemy_id` and `attacker_companion_id`, or
  `attacker_enemy_id` and `target_companion_id` with the owner's session.
- **Applied** with `HitApplication::ApplyToActor`: on the enemy with the
  companion's stand-in as aggressor (`CompanionMirror::FindStandIn`), and on the
  own companion (`CompanionPublisher::FindCompanion`) with the enemy's.
  `PartySpellHealth` cuts a remote effect's health loss on an own companion as on
  the player, except an enemy's shout.
- A companion's hit engages the enemy for the member's other companions but does
  not turn the enemy meter to it (`EnemyMirror::OnHitSent`).

## Engine assumptions

1. A party hit on a stand-in shows sound and blood, and no stagger, recoil,
   graph revert, or XP; a blocked hit shows the block impact.
2. `KnockExplosion` ragdolls the player whenever a skeleton with ragdoll
   collision is loaded, in first and third person, with the engine's
   knockdown camera and controls, also when sneaking, swimming, or mounted; a
   ragdoll held by the bit stays limp; and the get-up after the bit clears
   plays as after any knockdown.
   Health written to the damage modifier during the down shows on the health
   bar with no other effect, and nothing other than `HandleHealthDamage` kills
   an alive player at 0 health.
3. The victim's armor, block, and `kModIncomingDamage` perks change the damage
   taken, and difficulty does not; `HandleEntryPoint(kModIncomingDamage, player,
   stand-in, weapon, &damage)` matches the engine's arguments.
4. Whether stand-ins collect arrows in their inventory.
5. What a poise or stagger combat mod acting on `TESHitEvent` or the hit path
   does to the stand-in on a party hit; damage stays guarded.
6. Skipping the `kModIncomingDamage` call in ID 44016 during a capture changes
   nothing but the measured damage.
7. The bandit templates' runtime levels and health, in vanilla and an overhaul.
8. ID 44673's second argument (SE 43467) is the hit actor whose recoil it
   requests, and its return value is unused at that call.
9. `UseSkill` takes a fifth argument on the stack, which the thunks forward.
10. A target-actor damage spell that a stand-in's instant caster casts on the
    player through `CastSpellImmediate` applies at once, is resisted by the
    player's resistances and changed by its incoming perks, and starts no
    combat or crime between the player and the stand-in.
11. Hit processing runs inline for the native hit, not through the task queue
    (ID 36905), since `Apply` calls it on the main thread.
12. SE 1.5.97 queues the kill, clears the kill-pending byte before
    `KillImpl`, and rebuilds the essential flag in its updates the same way as
    AE.
13. No mod calls the kill handler on the player other than through `KillImpl`;
    one that did would put the player into the engine's essential bleedout.
14. Precision's hit stop, hit impulse, and `Precision_Hit*` graph events on a
    hittable stand-in hit by the local player do not disturb its replay, and
    its active ragdoll does not change how it moves or collides.
15. `kPostLoadGame` comes before the engine's first actor update of the loaded
    game.
16. The engine keeps an essential player out of kill moves, as it does an
    essential NPC.
17. A stand-in alive at 0 health, or below its maximum, is neither killed nor
    put into bleedout outside the guarded kill and damage paths, and its
    animation does not change with its health except through the injured
    graph variable the direct drop skips.
18. The HUD menu handles the queued message 8 after the pass that lowered the
    stand-in's health, so the meter sees the below-maximum flag.
19. Nothing else writes a remote actor's permanent health modifier, and health
    bar mods read the maximum from the permanent value, with or without the
    temporary modifier, so they see the member's.
20. The `ActiveEffect`'s dual flag, which ID 34052 tests, comes from
    `AddTargetData::dualCasted`, and `power` at the `AddTarget` hook is the one
    ID 34547 uses. For an area target in front of an actor, ID 38786 replaces
    `power` before ID 34547 (a spell absorption step, ID 38787); a stand-in has
    no absorption, so the capture uses the caster's.
21. Every fire of a concentration spell or a cloak calls `AddTarget` on each
    target it reaches, also when the firewall refused the last one, and a
    concentration effect deals its magnitude per second while refreshed.
22. A projectile, hazard, or explosion that applies the local player's spell
    names the player as its `shooter`, `ownerActor`, or actor cause, and one
    that applies a party member's names the stand-in.
23. No effect lowers the local player's health outside ID 35086 and hit
    processing except a script's, and skipping ID 35086 changes nothing else,
    such as combat, crime, or a kill.
24. A spell hit's `HitData` with no damage keeps its stagger, hit reaction,
    and `TESHitEvent`.
25. A runtime copy of a dual value modifier effect set to `kValueModifier` on
    health damages health alone, resisted by the source's resistance.
26. The engine runs a base effect's conditions with the same subject and
    target as the effect item's (ID 34062 runs the item's), and an effect
    whose conditions fail deals no damage while they fail.
27. ID 34409 with a contact enchantment or poison and a target adds the
    target's effects on the calling thread before it returns, through ID
    34410 and without spell fire (ID 34407), whatever the stand-in's charge,
    as the weapon effects call relies on; the weapon as its fourth argument
    only names the source.
28. A runtime `EnchantmentItem` or poison `AlchemyItem` built from effects
    acts as a player-made one: resisted as a whole for a poison and per
    effect for an enchantment.
29. An absorb effect's health loss on the local player goes through ID 35086
    like a value modifier's, so `PartySpellHealth` cuts it.
30. A heal effect's health gain on the local player goes through ID 35086, and
    the runtime copy of `AlchRestoreHealth` without `kNoDuration` restores its
    magnitude per second over the spell's duration, or at once without one.
31. The local player's heal on a stand-in reaches `Character`'s `AddTarget`
    on each fire, as a damage effect does (21).
32. A harmful value modifier or absorb effect that attaches to a stand-in
    changes nothing on it outside ID 35086, and the "attacked" reaction it
    queues (ID 38626 through task type 0x62) does no more to a stand-in than
    the same call from a captured melee hit.

## Acceptance criteria

1. With friendly fire `OFF` or `UNAVAILABLE`, a member's hit on another member's
   stand-in is dropped as before and nothing is sent.
2. With it `ON`, a melee hit or arrow on a member's stand-in plays the native
   impact for the attacker, does no damage to the stand-in itself (its health
   follows the victim's), leaves it unstaggered, gives no XP, and sends one
   `Hit`, also when the attacker has Precision installed
   and the victim does not, or the reverse.
3. The victim takes the hit with its own armor, block, resistances, and perks,
   staggers and reacts natively, and gets no block or armor XP.
4. A hit blocked by the victim within 0.15 s of its estimated time counts as
   blocked.
5. Weapon enchantment and poison health damage reach the victim as resisted
   damage of their type, absorb effects included. Their other effects, such
   as paralysis, stamina or magicka damage, and absorption, act natively on
   the victim with its resistances, with the item's shader and sounds, also
   for a player-made enchantment or poison, and add no health loss of their
   own.
6. While in a party, any lethal damage or kill, a party hit's or a local
   enemy's, a fall's, or a script's, ragdolls the player where it is instead
   of killing it, without entering the engine's bleedout; it is not killed
   while down; peers see the ragdoll. It stays down for 10 s with an empty
   health bar, then gets up with a tenth of its maximum health and cannot be
   brought below it or downed again until it has stood for 3 s, looking like
   a ghost for that time, also to peers that show spell effects. Outside a
   party the player dies as in vanilla.
7. The server drops a hit between non-members, one other than a heal with
   friendly fire off, across spaces, beyond reach, over the rate, or
   with a stale sequence, and counts each reason; it
   refuses a `SPELL` or `HEAL` hit with physical damage, flags, stagger, or a
   weapon, or without an effect, and a `HEAL` with an effect other than
   `HEALTH`.
8. A party that ends while the player is down leaves it down until it gets up;
   from then on it dies as in vanilla.
9. A save made while protected and not down, loaded outside a party, leaves
   the player as essential as it was before the party. A save made while down
   loads into a full down, in a party or not.
10. A party member's stand-in has the member's health and maximum health,
    whoever hurt it and whatever the friendly fire setting: looking at a
    wounded member shows the vanilla enemy health meter with its name and
    health, as does the local player's hit on it, also by an arrow off the
    crosshair; a health bar mod shows the same health and maximum. The meter
    hides while the member is down. A player outside the party, and a member
    after leaving, is at full health of its base record's maximum.
11. With friendly fire on, a spell, staff, or shout that damages health on a
    member's stand-in, by projectile, beam, spray, cone, explosion, rune, or
    cloak, sends `SPELL` hits that the victim takes as resisted damage of each
    type, with the attacker's dual cast and spell perks and the victim's
    incoming spell perks and none of its own caster perks, an absorb effect
    such as Vampiric Drain included. A concentration
    spell held on the stand-in sends one hit per half second whose damage
    matches the time held; vanilla Sparks without the Disintegrate perk sends
    8 shock per second. The stand-in shows the spell's shader and art, keeps its
    values, and does not stagger; the attacker's impact plays as for any target.
12. With friendly fire on, a member's spell or shout on the local player shows
    its native impact, shader, art, and sounds, staggers and pushes as native,
    and applies its stamina and magicka damage, paralysis, and slow natively;
    the player's health changes only by the member's `SPELL` hits, and a
    lethal one downs it. Local NPCs and clutter take the member's spells and
    shouts as a local caster's. With friendly fire off, nothing of a member's
    spell or shout lands but its heal (13).
13. Whatever friendly fire says, a member's Healing Hands or Heal Other aimed
    at the local player's stand-in lands on the local player with its native
    shader and sounds, and the player's health rises by the amount the
    healer's world measured, converted by the reference health and with the
    healer's Regeneration perk; the native spell adds no health of its own. A
    concentration heal held on a member sends one heal per half second whose
    health matches the time held. A player who is down gains nothing until the
    get-up, and a player outside the party never heals a member or is healed
    by one. Heals and spell hits keep landing after either player loads a save.
14. A melee hit or arrow with an absorb enchantment, or an absorb spell, on a
    shared enemy's stand-in, or on a member's with friendly fire on, shows the
    drain and raises the attacker's health, stamina, or magicka; a fire, frost,
    or shock one shows its shader for its duration. The stand-in's health,
    stamina, magicka, and speed do not change. The attacker gains the spell's
    skill XP from an enemy and none from a member.

## Known limitations

- Weapon enchantment and poison magnitudes are the items' own: the attacker's
  magic perks that scale them at the hit do not enter the share. A spell's,
  staff's, or shout's do.
- An effect reapplied before its duration ends, such as a cloak's lasting
  damage or a repeated damage-over-time spell, counts in full each time, where
  the engine refreshes it instead. Effects of one type in one hit merge into the
  longest duration. A curve exponent other than 1 applies to each half-second
  batch of a concentration spell, not to the whole contact.
- A spell's damage that a script applies, or that a magnitude override sets
  (`CastSpellImmediate` from a script), counts at the effect item's magnitude.
- An explosive arrow's or bolt's explosion damage is a weapon enchantment and
  is not captured.
- A player-made weapon item loses the effects whose records the victim does
  not have; past 256 rebuilt items in a session, new ones are
  not cast. A scripted effect of a weapon item runs its script in the victim's
  world.
- An absorb effect feeds the attacker by its own world's measure, not by what
  the victim lost: the curve, the victim's resistances, and a hit the server
  drops do not lower the gain.
- A mod's value modifier effect whose script does more than change a value runs
  that script on the attacker's stand-in.
- Only the attacker sees an effect on the stand-in; other members, and the
  leader for a spell on a shared enemy, do not.
- Non-goal: carrying Respite's stamina restore in a heal. The member's native
  spell restores it in the healed world, where its `HasPerk` condition on the
  player reads the healed player's perk, at the stand-in's magnitude; the
  simplest choice, and a small amount.
- With friendly fire off, a member's spell that heals and also harms, or a
  power that heals, reaches the local player only through its heal hit,
  without the native spell, since only a wholly beneficial spell reaches the
  local world then ([Reach](combat-presentation.md#reach)).
- Non-goal: an effect whose conditions require hostility, such as the Ebony
  Mail cloak's poison (`DA02PoisonDamageFFContact`, subject `IsHostileToActor`
  the player) or a mod's spell that checks `IsHostileToActor` on its target,
  never damages a member, since a stand-in is never hostile to the local
  player. Party damage stays limited to what targets a member directly, so such
  area effects do not hurt teammates by accident.
- The native spell the victim sees comes from the member's projectile in the
  victim's world, which may strike where the hit in the attacker's world did
  not, or the reverse: a burn without health loss, or health loss without
  the spell.
- The victim's difficulty scales the health damage of a hit's effects, a `SPELL`
  hit's included, but not its physical part: a value modifier effect calls
  `DoDamage` (ID 37335, from ID 35086 + 0x232) with `dontAdjustDifficulty` clear,
  and only the hit processing call has it set
  ([Application](#application)). A `SPELL` hit took 1.5 times its share's damage
  on a member in game.
- A script's health damage from a member's scripted effect is not cut and
  lands beside the hit. So does a native effect whose stand-in despawned, since
  its caster then resolves to nothing.
- A hit from a member whose stand-in is not spawned here, such as an arrow from
  beyond the interest radius, is dropped.
- The victim's impact uses its stand-in's current weapon; for an arrow it is the
  bow's impact. The arrow seen in flight is a separate one that harms nothing
  ([Shots](combat-presentation.md#shots)), so the hit may land before it.
- Non-goal: enemies leaving a downed player alone. They keep attacking the
  ragdoll, without effect on its health, and may down the player again once
  the protected get-up ends. The engine's bleedout got this from counting as
  dead; no engine flag makes combat AI ignore a living actor.
- While the protection holds, a quest alias or base record change that would
  make the player non-essential has no effect until it ends.
- A stand-in's health follows the member's party health, which changes in
  steps of 5 per mille at most every 0.25 s and arrives through the server, so
  the meter shows the attacker's hit a moment after the impact.
- A mod that acts on a wounded NPC, such as a surrender or NPC bleedout mod,
  sees a wounded member's stand-in as one; what reaches the actor is still
  bounded by the remote actor's guards and firewalls.
- `[combat]` defaults are placeholders until the measurement pass (vanilla and
  one overhaul, same weapons) sets them.
- Another plugin's Precision weapon-against-weapon callback, such as a parry
  mod's, still sees a hittable stand-in's attack collisions: Precision runs it
  in its contact listener, outside the pre-hit callback.
