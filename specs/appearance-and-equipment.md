# Appearance and Equipment

## Status

Not confirmed in game:

- on SE 1.5.97, the face tint render, [body morphs](#body-morphs), and
  [face sliders](#face-sliders), which need a SKEE whose `BodyMorph` interface
  is version 5 or later; on AE 1.6.x, the tint mask offset;
- head parts of mod-added types and the extra parts listed on the receiver
  ([Actor base](#actor-base));
- tint textures that differ from the receiver's race asset, and RaceMenu
  [overlays](#overlays);
- [body morphs](#body-morphs) with OBody NG or BodyGen on the viewer.

## Scope

A remote actor looks like its source player's character, carries the player's
display name, and wears and wields what the source has equipped, from any
plugin the receiver also has. In a vanilla beast form the actor is that beast
([Shapeshifts](#shapeshifts)). What the receiver cannot resolve falls back to
vanilla data or the source's default look, so players with different
modpacks still see each other dressed and armed. A source can also publish the
default look in place of its own ([Always use](#always-use)).

The wire format is in [Network](network.md#appearance-and-equipment); how draws
and attacks wait for the hands in [Combat presentation](combat-presentation.md);
the settings in [Configuration](configuration.md#settings).

## Components

| Module | Responsibility |
| --- | --- |
| `sync/appearance/AppearanceSync` | Capture and publish; receive, build the actor base, respawn requests, hair, skin, face tint, and overlay presentation |
| `actor/SKEEInterfaces` | RaceMenu's SKEE interfaces: the exchange at `kPostPostLoad`, the local declarations, and a version check per interface |
| `actor/RaceMenuOverlays` | SKEE's overlay and override interfaces: capture the player's overlays, apply them to a remote actor, and release them ([Overlays](#overlays)) |
| `actor/RaceMenuBodyMorphs` | SKEE's body morph interface: capture the player's morphs, replace a remote actor's with the source's, keep them after a 3D rebuild, and release them ([Body morphs](#body-morphs)) |
| `actor/RaceMenuSliderCatalog` | The value sliders RaceMenu's `FaceGenMorphs` folders give each race and sex ([Face sliders](#face-sliders)) |
| `actor/RaceMenuFaceSliders` | SKEE's face morph interface: capture the player's slider values and give them to a remote actor base before it spawns ([Face sliders](#face-sliders)) |
| `forms/TextureFiles` | `TextureExists`: whether the receiver's loose files or archives hold a texture, cached per path |
| `sync/equipment/EquipmentSync` | Capture and publish; receive, resolve, reconcile the actor's inventory and a vampire lord actor's spells and armor; hand readiness |
| `sync/equipment/SpellStandIn` | Capture a spell hand's spell and look; resolve it to the receiver's own spell or a runtime stand-in spell ([Combat presentation](combat-presentation.md#spell-look)) |
| `sync/equipment/FakeLight` | A shadow-casting light's runtime copy without its shadow flags |
| `sync/look/DefaultLook` | Resolve `[DefaultLook]`, including the preset face, and select the pieces for a capture |
| `sync/look/LookPreset` | List RaceMenu presets and parse one into its vanilla face data, without engine access ([Preset face](#preset-face)) |
| `sync/PlayerLabel.h` | `PlayerLabel::Format` |
| `forms/RaceForms` | `IsPlayableRace`; `GetPlayableRace`, the playable race a capture sends for a race ([Playable race](#playable-race)); a race's face data and default head part per type |
| `forms/BeastForms` | The vanilla beast races and their forms, including the vampire lord's armor |
| `sync/shapeshift/ShapeshiftSync` | The local form and levitation; beast actions both ways ([Combat presentation](combat-presentation.md#beast-actions)) |
| `protocol/AppearanceState.h`, `EquipmentState.h`, `FormReference.h` | Plain data and validators shared by capture and the network parser |
| `forms/FormLookup` | Encode and resolve `{plugin, formId}` |
| `forms/DynamicForm.h` | `DynamicForm::Create`: a factory-built form with a dynamic form ID |
| `forms/ItemFilter.h`, `ItemCatalog`, `ItemForms` | Item traits, filters, and the searchable catalog |

## Appearance

The actor shows the source's race, sex, body weight, height, head parts (face,
eyes, hair, beard, brows, scars), hair color, face morph sliders and presets,
face detail texture, skin tone, face tint layers (war paint, dirt, lip and
cheek color) with their textures, RaceMenu overlays (body, hand, feet, and
face paint), RaceMenu body morphs, and RaceMenu face sliders.

### Capture

On the game thread, once per second:

- `race`: the [playable race](#playable-race) of the actor base race; without
  one, `originalRace` when playable; otherwise the capture is skipped. In a
  vanilla beast form the last revision stands and the form travels apart
  ([Shapeshifts](#shapeshifts)).
- `level`: `Actor::GetLevel`, shown only in the
  [player menu](ui-overlay.md#player-menu). `name` is left empty: the server
  sets the [display name](#display-name).
- `defaultRace`: `[DefaultLook] Race` when `race` is not from a base-game
  plugin, else unset; `defaultFace`, the [preset face](#preset-face), is set
  with it when a preset is configured. With `AlwaysUse` the capture is the
  default look instead ([Always use](#always-use)).
- `height`: `TESNPC::height` × the reference scale × the local scale of the
  third-person skeleton's `NPC` node, which RaceMenu's height slider scales,
  clamped to `0.25..4`. The race's height is left out, since the receiver's
  resolved race applies its own.
- `female`, `weight`, `headParts`, the hair color form's RGB, `faceDetails`,
  and `faceData` morphs and parts. Extra parts are implied by their parent and
  skipped. A head part's `type` is sent as is, since RaceMenu add-ons use types
  outside the vanilla `0..6` (nails 41, tails 40). At most 32 top-level parts
  are sent (`kMaximumHeadParts`). Presets are clamped to `-1..255`
  (`ClampFacePart`, `-1` none).
- `bodyTint`: `TESNPC::bodyTintColor`, or the skin tone mask's color if black.
- `tints`: the player's runtime `tintMasks` in blend order. Each mask maps to
  the race's `TintAsset` for the sex by texture for its stable `index`;
  zero-alpha masks and masks without an asset are skipped. `texture` is the
  mask's own texture name, since RaceMenu shows an alternative or add-on war
  paint by rewriting the race asset's path, which the index alone would lose.
- `overlays` ([Overlays](#overlays)), `bodyMorphs`
  ([Body morphs](#body-morphs)), and `faceSliders`
  ([Face sliders](#face-sliders)).

A changed capture must repeat in two consecutive captures, so dragging an
editor slider does not stream updates. A settled look failing
`IsValidAppearance` is never published, and its first failing field is logged
once per reason. Publishes are at least 3 s apart, each increments `revision`,
and the last is republished on every new connection.

### Playable race

`Forms::GetPlayableRace` returns a playable race as is, otherwise its morph
race (`TESRace::morphRace`) when that is playable. Every vanilla vampire race
is not playable and names its own race there, so a vampire character is
captured, for appearance and equipment, as its own race. The beast races name
no playable morph race, and only one step is taken, so transformations stay
unplayable.

### Actor base

Each accepted revision gets a new runtime `TESNPC` from the form factory with a
dynamic form ID, built from engine defaults rather than a template record, so
remote actors depend on no particular base form. It has no class, AI packages,
factions, inventory, or outfits. The base then gets:

- the `kUnique` flag: a remote player is one character, not a generic NPC;
- the full name set to the [player label](#player-label), read by the crosshair
  and other name displays;
- the race's default voice type for its sex when `VoicesPlayer` holds it, else
  `MaleEvenToned` or `FemaleEvenToned`, since the shouted words' dialogue
  requires a voice in that list ([Combat
  presentation](combat-presentation.md#shout-and-power-receiver)); every other
  line is suppressed ([Remote actor](remote-actor.md#reaction-suppression));
- race, sex, weight, and height clamped to `0.85..1.15`
  (`kMinimumRemoteHeight`, `kMaximumRemoteHeight`), so an extreme scale cannot
  make a giant or a doll in another player's world;
- the race's attack data map and the default combat style, which
  `TESNPC::InitItemImpl` fills only for NPCs loaded from plugins; weapon draws
  read the attack data map without a null check;
- the resolved head parts, each followed by its extra parts, hair color, face
  details, morphs, parts, body tint, and tint layers. Each layer's texture is
  kept beside the base in `RemoteState::baseTintTextures`, and the face sliders
  it shows in `RemoteState::baseFaceSliders`.

The head build attaches only listed parts, and a runtime base skips
`InitItemImpl`, which lists the extras, so `ResolveHeadParts` lists them itself
following the engine's rules (`HeadPartList`): a second part of a single-part
type is skipped with its extras, a listed part is not repeated, and the list
stops at 127.

Bases are never freed: a deleted reference may still point at its base for a
few frames, and the leak is bounded by the source's publish rate. A revision
that cannot be built keeps the previous base.

### Resolution and fallback

| Data | Unresolvable when | Fallback |
| --- | --- | --- |
| Race | plugin or form missing, not a race, or not playable | `defaultRace` if it resolves to a playable race, else `NordRace` (`Skyrim.esm` `013746`) |
| Head part | missing, wrong type, or its valid-race list rejects the race | the race's default part of that type and sex, else omitted; races have no default for a mod-added type, so such a part is left out |
| Face part | none after resolution | the race's default face |
| Hair color | color form creation fails | the race's default hair color |
| Face details | missing | the race's default face details |
| Tint layer | no race tint asset with that index and type, or a texture other than the asset's that `TextureExists` does not find | dropped |
| Overlay | no SKEE, no free overlay slot of its area, or a texture `TextureExists` does not find | dropped |
| Body morph | no SKEE, or a name the receiver's body meshes have no morph data for | does nothing; the rest of the body still morphs |
| Face slider | no usable SKEE face morph interface, or no slider of that name for the race and sex in the receiver's RaceMenu morph folders | does nothing; the rest of the face still shows |

A fallback race takes the race's default look in the source's sex, or, when the
race is the sent `defaultRace` and `defaultFace` is set, that face in its own
sex (`MakeFaceAppearance`). `NordRace` never takes the face, since it was built
for another race. The source's own head parts, tints, morphs, presets, face
details, hair color, and face sliders are dropped; display name, level, weight,
height, and body morphs are kept. Each fallback is logged once per revision.

### Spawn and respawn

- An actor waits up to 3 s after its first checkpoint for an appearance, then
  spawns with a default base: `NordRace` male with the race's default look and
  the [placeholder label](#player-label).
- A newer revision retires the actor at the next pass, at least 2 s after the
  previous respawn for that player. The respawn rebuilds locomotion, stance,
  and furniture from the played checkpoint. Coordinate-space respawns reuse the
  current base.
- A change of only display name, level, or body morphs adopts the revision
  without a new base or respawn (`HasSameBase`): the built base's full name is
  rewritten in place, and changed morphs are applied to the spawned actor.
- Right before each spawn, `AppearanceSync::OnActorSpawning` gives the base its
  [face sliders](#face-sliders). Once the actor is ready with 3D, its hair and
  skin colors, [overlays](#overlays), and [body morphs](#body-morphs) are
  applied once.
- **Face tint:** the engine gives a runtime-built face a blank tint texture and
  fills it only for the player base, so a remote face would render dark. The
  receiver finds the face geometry, takes its FaceGen material's tint texture,
  and queues the engine's tint render (ID 27040, SE 26454) with masks from the
  base's layers, at most 16. It renders again whenever the head gets a new tint
  texture. Each remote render is followed by a render of the local player's own
  tint list with no destination (`QueuePlayerFaceTintRestore`): after a
  RaceMenu tint edit the player's face shows the shared tint render target
  itself, and a remote face built then would repaint it
  ([tint render](#engine-assumptions)).

### Overlays

Goal: body, hand, feet, and face paint and tattoos that RaceMenu (SKEE) puts on
overlay shapes show on the remote actor when both players have RaceMenu and the
texture, with the source's color, transparency, and glow. Other NiOverride data
(node transforms, armor and skin overrides) is out of scope.

- **Interfaces:** `SKEEInterfaces::Initialize` asks SKEE for its interfaces at
  `kPostPostLoad`: `Overlay` and `Override`, both at version 2 or later,
  `BodyMorph`, and `FaceMorph`. One line logs each found, missing, or too old.
  Without both overlay interfaces no overlay is captured or applied.
- **Capture:** for each area, the slots of the nodes `Body [Ovl#]`,
  `Hands [Ovl#]`, `Feet [Ovl#]`, and `Face [Ovl#]`, in that order, up to 32
  overlays; spell overlays (`[SOvl#]`) are left out. Each value is the node
  override for the player's sex, or the node's current property when no
  override is saved: texture, tint color, alpha, glow color, and glow strength.
  A slot without a texture, with SKEE's default one, or with alpha 0 is
  skipped, as is a path that fails the [texture path](network.md#texture-paths)
  rule.
- **Apply:** `RaceMenuOverlays::Apply` fills the receiver's slots of each area
  from 0 in the order received, so a source's gaps close and layering order
  holds; an overlay beyond the receiver's slot count, or whose texture it does
  not have, is dropped. Each kept overlay becomes node overrides, which SKEE
  keeps per reference and reapplies when the actor's 3D is rebuilt.
- **Release:** `ActorSpawner::Remove` calls `RaceMenuOverlays::Release`, which
  removes the overrides and overlays, so SKEE's co-save does not keep the
  retired reference.

### Body morphs

Goal: a remote player shows the source's SKEE body morphs (RaceMenu body
sliders, OBody presets, BodyGen) on the body and on armor built with morphs. A
viewer whose body and armor meshes have morph data for the same names sees the
source's shape; any other viewer sees its own body unchanged. A remote actor
carries only the source's morphs: morphs the viewer's own OBody NG, BodyGen, or
other mods put on it are removed, also when the source has none.

Non-goals: BodySlide presets baked into meshes, node transforms other than the
`NPC` scale in [`height`](#capture), physics, and streaming morphs that mods
change at runtime (weight gain, inflation): only a settled set is published.

- **Interface:** SKEE's `BodyMorph` at version 4 or later; without it no morph
  is captured or applied.
- **Capture:** `VisitMorphValues` on the player, summed per morph name over
  every key, since SKEE shows the sum; rounded to thousandths, sorted by name,
  zero sums left out. Over 128 morphs the largest by magnitude are kept.
- **Settling:** a changed morph set replaces the settled one only after it has
  held unchanged for 10 s (`kBodyMorphSettleSeconds`), separately from the
  look's two-capture rule; until then each capture carries the settled set. So
  a RaceMenu slider drag publishes once, and a mod that keeps changing morphs
  publishes nothing while other look changes still go out.
  [Always use](#always-use) sends no morphs.
- **Apply:** `RaceMenuBodyMorphs::Apply` replaces the actor's morphs:
  `ClearMorphs` when it has any (every key, so other mods' go too), then
  `SetMorph` under the key `PlayerHub` for each sent morph, and
  `ApplyBodyMorphs`. With no sent morph and none on the actor it does nothing,
  so a crowd without morphs costs no geometry rebuild.
- **Foreign morph exclusion:** OBody NG assigns a preset on each 3D load to
  every adult NPC without its marker morph, which the clear removes.
  `RaceMenuBodyMorphs::Maintain`, called every frame, compares the actor's 3D
  root with the one the morphs were written for and replaces the morphs on a
  new root. 2 s after each apply (`kForeignCheckSeconds`) it checks once
  whether a key other than `PlayerHub` is present, for mods that write their
  morphs after the load, and replaces them again if so.
- **Release:** `ActorSpawner::Remove` calls `RaceMenuBodyMorphs::Release`, as
  for overlays.
- **Cost:** SKEE rebuilds each morphed mesh's vertices on the game thread when
  morphs are applied: once per spawn, per settled change, and per 3D rebuild. A
  crowd spawn has not been measured.

### Face sliders

Goal: a remote player's face shows the source's RaceMenu face sliders, the
extra morphs RaceMenu's `FaceGenMorphs` packs add (ears, lips, mouth, nose,
eyes, expressions), for a viewer whose RaceMenu has the same sliders for the
race. Any other viewer sees the face without them. The vanilla face sliders
travel in `faceMorphs` and `faceParts`.

Non-goals: sculpting (per-vertex offsets on each head part, far larger than a
slider value), node transforms, and the [preset face](#preset-face)'s sliders,
since a fallback face must render from base-game data.

- **Interface:** SKEE's `FaceMorph`, used only when `BodyMorph` is version 5 or
  later, since older builds put two more functions in the same vtable under the
  same version ([SKEE face sliders](#engine-assumptions)). Without it no slider
  is captured or applied.
- **Catalog:** `RaceMenuSliderCatalog` reads what SKEE reads at startup, on the
  first capture: `Meshes\actors\character\FaceGenMorphs\<plugin>\races.ini` for
  each loaded plugin, whose lines name a race by editor ID and its slider
  files. Only `Slider` and `Preset` types are kept; `HeadPart` sliders pick
  head parts, which sync on their own. Names are compared without case, as SKEE
  does.
- **Capture:** `GetMorphValueByName` on the player's base for each catalog
  slider of `race` and `female`, rounded to thousandths; zero is left out. Over
  256 sliders the largest by magnitude are kept. [Always use](#always-use)
  sends none.
- **Name holding:** SKEE frees a name from its string table once nothing holds
  it, so looking up a name no value uses would allocate an entry and scan the
  whole table, for every unused slider every second. So a runtime base that no
  actor uses holds every catalog name with a zero value, set again after a save
  load reverts them.
- **Apply:** `RaceMenuFaceSliders::Apply` sets each of `baseFaceSliders` on the
  base right before every spawn, because SKEE drops every base's values when a
  save loads. SKEE applies them while the engine builds the head, using the
  receiver's own slider definition and morph files.
- **Cost:** a capture is one hash lookup per catalog slider of the race and sex
  once per second (about 270 for RaceMenu's human races); applying is one
  lookup per sent slider per spawn.

### Shapeshifts

Goal: a player in a vanilla beast form appears to peers as that beast, and as
the character again once back, with no transition animation. Mod-added
transformations are out of scope: peers keep showing the player's own look.

| Form | Race | Behavior graph |
| --- | --- | --- |
| werewolf | `Skyrim.esm` `0CDD84` `WerewolfBeastRace` | `Actors\WerewolfBeast\WerewolfBeastProject.hkx` |
| vampire lord | `Dawnguard.esm` `00283A` `DLC1VampireBeastRace` | `Actors\VampireLord\VampireLord.hkx` |
| werebear | `Dragonborn.esm` `01E17B` `DLC2WerebearBeastRace` | the werewolf's |

Vanilla gives the player no way to become a werebear, so only a mod triggers
it. All three masters are base-game plugins, so every receiver resolves them.

- **Source:** `ShapeshiftSync::ObserveLocalForm` compares `Actor::GetRace` with
  the races each pass, and the context's `shapeshift` carries the form
  ([Network](network.md#checkpoint-and-context)). A race switch rebuilds the
  player's graph, advancing the graph epoch. Appearance capture pauses while
  transformed once a revision is published, since a beast's `originalRace`
  would respawn the beast on every peer. A game loaded in a beast form
  publishes its first revision with that race; the swap back publishes the
  right one.
- **Beast base:** `AppearanceSync::GetSpawnBase` builds, per form and
  appearance revision, a base like the [actor base](#actor-base) with the beast
  race and its attack data. The beast races have no head data, so it takes only
  the label, sex, weight, and height; the sex picks the vampire lord's model. A
  race that does not resolve logs once and shows the player's own look
  (`failedForm`).
- **Swap:** a played checkpoint whose form differs from the spawned one retires
  the actor, at least 1 s after the previous spawn
  (`kMinimumShapeshiftIntervalSeconds`), and it spawns again from the played
  checkpoint in the new form, as a [respawn](#spawn-and-respawn) does.
  `RemoteActor::form` records the form the actor was built in.
- **Equipment:** a beast actor counts its hands as settled and runs no human
  armor, weapon, or inventory reconciliation; the werewolf and werebear wear
  only their skins. A vampire lord actor holds its source's spells and wears
  its armor (`EquipmentSync::SyncBeastEquipment`):
  - Each `beast_armor` entry resolves to its armor, or else to the vanilla
    `DLC1ClothesVampireLordArmor` (`Forms::GetVampireLordArmor`). The actor's
    inventory holds exactly one of each, worn; anything else is removed.
  - Each `beast_*_hand` resolves to a
    [spell stand-in](combat-presentation.md#spell-look) as a human spell hand
    does. Only spells are compared and swapped, so the race's own hand objects
    stay. A swap waits while an attack, a weapon transition, or a cast request
    owns the graph, at most 2 s.
  - Checks run every 0.25 s, at once after a new revision or spawn, and at most
    4 passes run before both match.

  The human actor reconciles from the character's items, which the revision
  kept, after the swap back.
- **Presentation:** locomotion drives the beast graphs
  ([Locomotion](locomotion.md#beast-graphs)); beast actions, levitation, and
  vampire lord casts are in
  [Combat presentation](combat-presentation.md#beast-actions); a beast never
  trades ([Trade](trade.md#invitation)).

### Display name

A player is known to others by `[Connection] DisplayName`
([Configuration](configuration.md#connection)), the same for every character
and save; the character's own name is not read or sent. There is no default,
and the plugin does not connect without one.

The display name belongs to the player's session, unique per server
([Network](network.md#sessions)). The hello carries it, and the server writes
it into the `name` of every appearance it relays. A new one takes effect with
the next hello. A replayed player keeps the name it was recorded with.

### Player label

`PlayerLabel::Format` builds the label for the actor base's name, chat
senders, and [nameplates](ui-overlay.md#nameplates): the display name, or a
placeholder before a peer's appearance arrives. The level is not part of it.

## Equipment

The actor wears and wields the source's armor, clothing, jewelry, shield,
weapons in either hand, torch, spell hands, and ammunition, and follows a change
within a fraction of a second, with no respawn, equip animation, or sound. Its
inventory holds only the synchronized equipped items: the rest of the source's
inventory is never sent, so the actor cannot equip anything else.

### Capture

A capture runs:

- 100 ms after the last `TESEquipEvent` of the player, whose sink only sets an
  atomic flag, since it runs on whichever thread fires the event. The wait
  coalesces multi-event changes such as a favorites swap;
- once per second anyway, for changes without an event;
- at once, and publishes immediately if changed, for a captured attack, a
  starting hand presentation, or a starting shout, so the new weapon or shout
  arrives before its use.

With a [playable race](#playable-race) it takes:

- `armor`: every worn `TESObjectARMO`, including shields, deduplicated after
  enchantment reduction. Non-playable armor is included, such as the Greybeard
  robes, except effect armor: a non-playable piece whose only slot is 61
  (`BipedObjectSlot::kFX01`), as Dragon Aspect's, which the receiver's own copy
  of the effect equips ([Reconciliation](#reconciliation)).
- Hands: a `TESObjectWEAP` other than hand-to-hand is `weapon` with its type,
  and a staff that casts also carries the spell it casts and that spell's look
  ([Staves](combat-presentation.md#staves)); a carriable `TESObjectLIGH` in the
  left hand is `torch`; a `SpellItem` or `ScrollItem` is a `SPELL` hand with
  the spell and its look ([Spell look](combat-presentation.md#spell-look));
  bare fists or anything else is an unset hand. A two-handed weapon, bow, or
  crossbow is reported in the right hand only.
- `ammo`: the worn `TESAmmo` entry.
- `shout`: the voice slot (`Actor::selectedPower`) when it holds a
  `TESShout`; a power is sent when cast
  ([Combat presentation](combat-presentation.md#shouts-and-powers)).
- `defaultOutfit`: the pieces for items that are not from base-game plugins
  ([Default look](#default-look)); empty with `AlwaysUse`, whose pieces are
  `armor`, `hands`, and `ammo` themselves.
- `beast_right_hand`, `beast_left_hand`, `beast_armor`: unset or empty.

Without a [playable race](#playable-race), as in a transformation, which
unequips everything, the last published items stand. As a vampire lord, a
`SpellItem` in either hand also becomes that `beast_*_hand`, and every worn
armor entry becomes `beast_armor`, at most 8. Other beast races capture
nothing. The human fields thus stay the character's, a human actor never takes
up the vampire lord's spells, and a late joiner gets both.

A player-enchanted item keeps its base form, so only the unenchanted form is
sent. Vanilla pre-enchanted records point at their unenchanted item through
`templateWeapon` or `templateArmor`; the sender follows that chain, at most 8
steps, and skips the item if the root is dynamic. Vanilla staves keep their
model in the root, and a staff's enchantment, which is what it casts, travels
beside it in the hand.

A changed capture is published at least 250 ms after the previous one, sending
only the newest when the interval ends. Each publish increments `revision`, and
the last one is republished on every new connection. The sender publishes every
referenceable item, vanilla or not; all filtering is on the receiver.

### Resolution

An entry is accepted if `TESDataHandler::LookupForm` resolves it to the
expected type. Any loaded plugin qualifies, at any local load-order index; a
reference names the defining plugin, so a form overridden by a local mod still
resolves, as the receiver's version. A spell hand, and a staff's enchantment,
resolve to the receiver's own version or otherwise to a stand-in spell
([Combat presentation](combat-presentation.md#spell-look)). A shout resolves to
a `TESShout` with a spell in at least one variation and otherwise falls back to
Unrelenting Force; it is not equipped, only cast.

Each drop is logged once per revision with its reason and stand-in. A resolved
or outfit torch is replaced by its [fake light](#fake-lights) version.

### Fake lights

Goal: a remote actor's light never takes one of the engine's few
shadow-casting light slots, while looking the same. `Skyrim.esm` has a
shadow-casting `Torch01Shadow` (`00036343`) beside the plain `Torch01`
(`0001D4EC`), and mods may flag torches too.

`FakeLight::Get` returns a light without `kSpotShadow`, `kHemiShadow`, and
`kOmniShadow` as is; for one with any, a runtime copy without those flags.
Copies are cached by the source's form ID, shared, and never deleted. It
applies to a remote torch and to every spell stand-in's hand light
([Combat presentation](combat-presentation.md#spell-look)), not to a spell the
actor holds as its own. The [light budget](remote-actor.md#light-budget) still
counts them.

### Reconciliation

The actor's inventory must always equal the resolved set. Reconciliation runs
for a ready, 3D-loaded actor and compares live inventory counts, worn armor,
and equipped hand objects with the resolved set. When they differ:

1. Required counts are one per armor entry and one per hand object (two when
   dual-wielding one weapon), plus 20 of the resolved ammo.
2. Every other object, and any excess, is removed and deleted, never
   transferred to a container or the player. Worn non-playable armor that no
   revision from this peer resolved (`RemoteState::sentNonPlayableArmor`) is
   kept: it comes from the actor's own magic, such as Dragon Aspect's. Once
   unworn it is removed as any other object.
3. Equipped armor and hand objects outside the set are unequipped. A spell in a
   hand that should be empty is removed with `ActorEquipManager::UnequipSpell`
   (ID 38902, SE 37946), whose `ActionForceEquip` lowers a drawn hand;
   `Actor::DeselectSpell` leaves it raised.
4. Missing objects are added.
5. Armor, then the right hand, then the left, are equipped with
   `queueEquip=false`, `forceEquip=true`, `playSounds=false`. A spell hand uses
   `EquipSpell` in its slot and never counts as inventory. The ammo is
   equipped, which fills the quiver; remote shots never spend it.
6. Each hand that holds no spell gets its selection (`Actor::selectedSpells`)
   through `Actor::SelectSpell` (ID 38768, SE 37819): a staff's resolved spell,
   and otherwise none.

A mismatch is checked every frame until the first mutation pass, so a new
revision applies at once; afterwards, and while matching, every 0.25 s. At most
4 mutation passes run before the state matches; then the actor keeps what it
reached until a new revision, a respawn, or a later match resets the budget,
and the inventory is read in full only when the hands and worn armor match, or
every 5 s. Checking the live state also undoes the actor's own AI auto-equip
and unequip-on-hit.

**Queued equips.** `RemoveItem` frees the extra lists of what it removes, and
the actor update drains the process's queued equips
(`MiddleHighProcessData::itemstoEquipUnequip`) on a job thread with each
entry's extra list, so removing an item with a queued equip crashes the game in
that drain. A mutation pass therefore waits, without spending one of the 4,
while the process has queued equips, which a
[shared actor's stand-in](shared-actors.md#stand-in) has once spawned. Removing
a weapon from a living actor also queues the best remaining weapon, which the
pass may remove next, and the engine purges the queue only of entries without
an extra list. The `RemoveItems` helper, which makes every removal from a
remote actor, therefore first clears the extra list of the object's queued
entries.

Hand timing:

- Armor applies immediately in every graph state. Hand and ammo swaps are
  instant on the live actor, even while drawn, but wait while a draw or
  sheathe, an attack, a bow draw or shot, or a cast owns the graph, bounded to
  2 s.
- `AreHandsSettled` gates attack dispatch and hand presentation, and
  `IsReadyForWeaponDraw` holds a first draw, at most 1 s. `IsSettled` also
  requires the worn armor and the inventory, and gates when a hidden
  [stand-in](shared-actors.md#stand-in) may show.
- Retiring an actor keeps the equipment state; the new reference reconciles
  from it. Equipment never triggers a respawn.

### Default look

Each player configures a default look, a race and an outfit of armor, weapons,
and ammunition, that peers show in place of the player's items and race they
cannot resolve; the receiver has no look of its own. Its forms are limited to
base-game plugins (`Multiplayer::IsBaseGamePlugin`): the five Special Edition
masters and `ccFSVSSE001-Backpacks.esl`, which only uses slot 47, so a receiver
without it shows no backpack and everything else.

`DefaultLook` resolves every configured form at `kDataLoaded` and whenever the
settings change `[DefaultLook]` (`Refresh`), checked with the key's
[item filter](#item-filter-and-catalog). A form that is missing or does not fit
is logged with its key and replaced by the key's default, or treated as unset
when the default is unusable too. An empty `Head`, `Circlet`, or `Backpack` is
unset by choice ([Configuration](configuration.md#defaultlook)).

Each equipment capture selects pieces only for items not from base-game
plugins (for every item with [`AlwaysUse`](#always-use)):

- `armor`: the piece of each outfit slot a modded worn item covers, in the
  order of `DefaultLookSettings::kArmorSlotPrecedence`: Body, Head (for Head
  or Hair), Hands, Feet, Shield, Amulet, Circlet, Backpack. Each piece carries
  the slot mask of the outfit slot it stands in for.
- `hands`: the weapon of each modded hand weapon's type and `Torch01` for a
  modded torch, each at most once. The torch is not configurable, since it is
  the only carriable base-game torch besides test items.
- `ammo`: the `Bolt` or `Arrow` piece for modded bolts or arrows.

An all-base-game player sends an empty outfit. A changed outfit publishes a
new equipment revision, a changed default race or preset face a new appearance
revision (every receiver then respawns the player once).

#### Preset face

`[DefaultLook] Preset` names a RaceMenu preset (`.jslot`) in
`Data\SKSE\Plugins\CharGen\Presets`, whose face the default look shows on
`[DefaultLook] Race` in place of the race's default face, both with
[`AlwaysUse`](#always-use) and on a receiver that falls back to `defaultRace`.
RaceMenu itself is not used: its menu edits only the player, and putting the
default look on the player would change the race and every SKEE layer.

`LookPreset::Parse` reads the file ([format](#engine-assumptions)) into a
`PresetFace`: head parts by plugin and local form ID, hair color, face details,
the 19 face morphs, the 4 face presets, and the tint layers with a non-zero
alpha. A file that is not JSON, whose signature is not SKEE's, or whose
`formatVersion` is 0 is unreadable. Data only RaceMenu can show, such as custom
sliders and sculpting, sets `raceMenuData`.

`DefaultLook` resolves it on the game thread, with the other forms:

- Race: `[DefaultLook] Race`, since the preset stores none.
- Sex: the preset stores none. The face part's `kMale`/`kFemale` flag decides,
  else the majority of the other parts flagged for one sex, else the player's
  sex. So the default look can have another sex than the character.
- Head parts: extra parts are skipped, since their parent lists them. A part
  that is missing, not from a base-game plugin, or of a type above 6 counts as
  modded; one whose valid races reject the race, or that is flagged only for
  the other sex, as unfit. Either is replaced by the race's default part of its
  type for the sex when it is base-game. Of two parts of one type the first is
  kept, so at most one part of each type 0..6 remains.
- Face details: kept when base-game and a texture set, else counted as modded.
- Tints: each layer is matched to the race's tint asset for the sex by its
  texture path, case-insensitively, which gives the index and type. A layer
  matching none (an add-on war paint) or past 16 is dropped. The skin tone
  layer's color is the body tint, else the race's default skin tone.
- Weight, height, and level stay the character's.

The applied preset's result is logged once (`Default look preset loaded`); an
unreadable preset, or a race that does not resolve, leaves the default look
with the race's face. For the
[Default Look tab](ui-overlay.md#settings-window), `RequestPresetOutcome` asks
for a staged preset and race, which `ServeRequests` resolves the same way on
the next main-loop pass, paused included, and `GetPresetOutcome` returns.

#### Always use

`[DefaultLook] AlwaysUse` makes the sender publish the outfit as its real
look, so every receiver shows it whatever mods it has, and a receiver needs no
knowledge of the setting. The selection above runs for every worn item,
base-game or not, and the capture then keeps only its result:

- Appearance: the default look's race, with the player's level, weight, and
  height, and the [preset face](#preset-face) in its sex, or without a preset
  the race's default face in the player's sex: the look a receiver builds for a
  race it cannot resolve. `defaultRace` and `defaultFace` are unset, since
  `race` is already base-game.
- Equipment: `armor` holds only the outfit pieces, so an item covering only
  slots without a piece is hidden. Each weapon and torch hand takes the outfit
  piece of its weapon type and `ammo` the outfit arrow or bolt. Spell hands, a
  staff's enchantment, the shout, and the beast fields are left as captured,
  since they are what the player casts, not what is worn.

The receiver treats the outfit as part of the equipment revision:

1. The union of the unresolved armor entries' slot masks becomes the missing
   slots. A piece is a candidate when its stand-in mask covers a missing slot
   and it resolves to armor with slots.
2. `DefaultLook::SelectArmor` takes the resolved armor and the candidate pieces
   by rank: the position in `kArmorSlotPrecedence` of their main slot. A
   resolved item comes before a piece of the same rank. A piece is skipped once
   every missing slot it stands in for is taken, and any item whose slots
   overlap one already taken is left out, since equipping it would unequip that
   item. So a missing cuirass with built-in gauntlets gets body and hands
   pieces except where real gauntlets show, and a hooded Body piece wins over a
   resolved helmet rather than leave the body bare.
3. An unresolved weapon uses the outfit weapon of its `weaponType`, so attacks
   keep their animations; a two-handed stand-in still clears the left hand. An
   unresolved torch uses the outfit torch, and unresolved ammo the outfit ammo.
4. Without a usable piece, nothing is shown there.

## Item filter and catalog

`Forms::ItemTraits` decides whether an item can stand in for another: its kind,
slot mask, weapon type, bolt flag, and whether a base-game plugin defines it.
`Forms::GetItemTraits` gives none for non-playable items, NPC-only variants
that can show a player wrongly, such as without a head.
`Forms::ItemFilter::Matches` checks traits against what a setting accepts. The
settings window lists only matching items and `DefaultLook` resolves with the
same filters, so the list and the live behavior never disagree.

| Key | Accepts (base-game only) |
| --- | --- |
| `<Slot>` | armor whose main slot it is: armor covering the slot and no slot earlier in `kArmorSlotPrecedence`, so each item fits one key and a hooded robe is a `Body` piece, not a `Head` one |
| `Head` | the same, with Head or Hair as the slot; vanilla helmets cover Hair and Circlet, so they fit `Head` and only circlet-only items fit `Circlet` |
| weapon keys | a weapon of exactly that type |
| `Arrow`, `Bolt` | ammunition that is not, or is, a bolt |
| `Race` | a playable race |

`Forms::BuildItemCatalog` runs at `kDataLoaded`, before `DefaultLook` resolves
anything, and collects every named armor, weapon, light, ammunition, and race
with traits and a plugin-local reference, leaving out enchanted variants, which
look like their listed template. It is sorted by name, never changes, and is
published through an `std::atomic<std::shared_ptr>`, so the overlay reads it
without the engine. `Search` keeps items matching a filter whose name or plugin
contains every query word; it runs when a list opens and when the query
changes, never per frame.

## Engine assumptions

For a dynamic form without a preprocessed FaceGen file, Skyrim builds the head
at runtime from the base's head parts and face data. Read from the 1.7.104
executable unless noted.

1. `TintAsset::texture.index` matches `TESNPC::Layer::tintIndex`, and
   `interpolationValue = alpha × 100` with the matching preset reproduces war
   paint and face tint colors exactly.
2. `GetEquippedObject(true)` may also report two-handed weapons, bows, and
   crossbows in the left hand, and reports a worn shield there; capture and
   reconciliation handle either answer.
3. `EquipObject` with `forceEquip=true` swaps a drawn weapon in place and
   updates `iRightHandType`/`iLeftHandType` without events the firewall blocks.
   With `queueEquip=false` the worn state and hand objects show before the next
   check.
4. `RemoveItem` (IDs 19689 and 37797, SE 19263 and 36781) purges the equip
   queue of the removed object (ID 39822, SE 38792) only where the entry's
   extra list is the one it was given.
5. `TESObjectLIGH::GenDynamic` (ID 17610) creates a shadow light exactly when
   the form's flags have a bit of `0x1C00`. The light's `Copy` is TESForm's
   empty one, so a fake light copies each component on its own.
6. Face presets default to `-1` and outside the race menu only format a morph
   name, so an unknown preset names a missing morph rather than indexing a
   table (SE not checked).
7. The head build (ID 25366) attaches exactly the base's `headParts` when
   `numHeadParts` is non-zero, otherwise the race's defaults with extras.
   `TESNPC::InitItemImpl` (ID 24719) expands a plugin NPC's list. No head part
   code indexes a table by `BGSHeadPart::type`.
8. The height slider's node transform on the `NPC` node is RaceMenu's alone:
   the engine scales the skeleton's root by the reference scale and heights. A
   beast skeleton is not checked.
9. **Tint render:** ID 27040 (SE 26454) reads a mask's `texture` only for
   `textureName`, and passes it to the texture load before returning, so each
   mask may live on the stack. It queues a job that runs in queue order after
   the main-loop hook; each job renders into the shared face tint render target
   and, when it has a destination, copies the target into a new texture. The
   player tint update (ID 52396, run by RaceMenu on tint edits) queues the
   player's list with no destination and gives the player's face a texture that
   views the target, so later jobs draw on the player's face until its head is
   rebuilt. The player's list is `overlayTintMasks` when set, else `tintMasks`.
10. SKEE's `AddOverlays` installs overlays on a non-player reference whatever
    `bPlayerOnly` says, and reinstalls them with the node overrides when its 3D
    is rebuilt.
11. The RaceMenu preset format, from SKEE's `PresetInterface` (`formatVersion`
    3): `headParts[].formIdentifier` is `Plugin|XXXXXX`, and `type` is the
    part's index in the player's head part list with extra parts left out, not
    `BGSHeadPart::type`; `actor.hairColor` is `0xRRGGBB`; `tintInfo[].color` is
    ARGB and `index` the position in the player's tint mask list; race and sex
    are not stored.
12. **SKEE body morphs:** the `BodyMorphInterface` vtable is laid out as
    RaceMenu's `IPluginInterface.h` orders it (read in `skee64.dll` for
    1.7.104, not for SE 1.5.97). `SetMorph` stores the value under the
    reference, name, and key, `ApplyBodyMorphs` rebuilds at once on the main
    thread, and SKEE reapplies a reference's morphs when armor or 3D attaches.
13. OBody NG assigns a preset from a `Character::Load3D` hook to an adult
    `ActorTypeNPC` actor without its per-save marker morph. SKEE's BodyGen
    picks templates by the NPC bases listed when its morph files load, so a
    runtime-built base never matches.
14. **SKEE face sliders:** the `FaceMorphInterface` vtable, read in
    `skee64.dll` for 1.7.104, holds the destructor, `GetVersion` (returns 2),
    `Revert`, `GetMorphValueByName` at 3, and `SetMorphValue` at 4; builds
    before SKEE's `BodyMorph` version 5 have `Load` and `Save` before `Revert`,
    also at version 2. `SKEEFixedString` is an MSVC `std::string` followed by
    FNV-1a over its lower-cased bytes. Values are kept per `TESNPC*` and slider
    name and reverted when a save loads.

## Acceptance criteria

1. A remote actor shows the source's race, sex, weight, hair, eyes, hair color,
   face shape, skin and face tints, and its label, and wears the source's
   armor, clothing, jewelry, shield, hand items, and ammo from any plugin the
   receiver has. Late joiners see both without the source changing anything.
2. An appearance change (barber, RaceMenu) updates the actor within a few
   seconds with a single respawn, returning to its locomotion and furniture
   state; a level change does not respawn it. An equipment change applies
   within 0.5 s without respawn, animation, or sound.
3. The actor's inventory holds exactly the synchronized items, also after a
   cell reload, a respawn, and a hit reaction. The local player's appearance,
   inventory, and equipment never change because of a remote actor, also while
   the local player edits tints in RaceMenu.
4. A peer missing a race or head part plugin sees a vanilla fallback, or the
   source's default race with its default look or the preset face, and no
   crash. A head part whose valid races reject the resolved race is left out
   without affecting the rest of the look.
5. Armor from a missing plugin shows the source's outfit armor in the covered
   slots without displacing resolved items of the same or a higher slot in
   `kArmorSlotPrecedence`; a missing weapon, torch, or ammunition shows the
   outfit's of the same type, and attacks use that type's animations.
6. Player-enchanted items appear as their unenchanted base item.
7. Drawing right after spawn or a swap draws the synchronized weapon, and the
   next attack uses its animation.
8. A remote player carrying `Torch01Shadow`, or a spell whose hand light casts
   shadows, shows the same light without a shadow, and leaves the world's
   shadow-casting lights as they are.
9. A player's label shows the configured display name whatever the character is
   called, and whatever name its client put in the appearance. Without a
   display name the player never appears to peers.
10. A player turning into a werewolf, vampire lord, or werebear appears to
    peers as that beast at once after the race switch, with the same label, a
    vampire lord with its spells and armor; turning back restores the
    character's look and equipment with one more respawn. A late joiner sees
    the beast directly. A mod's own transformation race leaves peers showing
    the player's own look.
11. A vampire player appears to peers in the character's own race, wearing and
    wielding what it has equipped.
12. A character made taller or shorter with RaceMenu's height slider or a
    reference scale appears to peers at the same height within `0.85..1.15`,
    whether or not they have RaceMenu.
13. Peers with the same mods see the source's alternative and add-on war
    paints, overlays, body morphs, extra face sliders, and mod-added head
    parts, also after a cell change and a respawn. A peer without RaceMenu or
    the asset sees the player without that part, and nothing else changes. A
    changed body morph reaches peers about 10 s after the last change, without
    a respawn.
14. A remote player never shows a preset the viewer's own OBody NG or BodyGen
    would give it, also after a cell or equipment change.
15. A player who picks a RaceMenu preset for the default look appears with its
    face, hair, and vanilla tints, in the preset's sex, to every peer that
    shows the default look, whatever mods that peer has. A modded part, or one
    that does not fit the race or sex, shows as the race's default of that
    type.

## Known limitations

- Voice type, actor values, mod-added transformation races, and
  RaceMenu/NiOverride data other than overlays, body morphs, and face sliders
  (sculpting, node transforms, armor and skin overrides) are not synchronized,
  except the `NPC` node scale, which travels in [`height`](#capture). A face
  shaped mostly by sculpting looks simpler to peers.
- Face sliders and body morphs show only for a viewer whose morph packs and
  meshes define the same names for the race and sex; a pack that gives a name
  other morphs shows those. Shapes baked into meshes by BodySlide are each
  peer's own.
- An overlay carries only its diffuse texture; the other texture set slots
  RaceMenu can set and spell overlays are not shown. A receiver with fewer
  slots of an area shows only the first overlays of it. A tint or overlay whose
  path is not printable ASCII is not sent.
- The transformation itself is not shown; the swap is a respawn, so the actor
  is briefly absent while the new form's 3D loads.
- Enchantments, tempering, poison, charge, player-given names, and SMP/CBPC
  physics are not shown, except the spell a staff casts.
- An outfit piece stands in only for its slot and weapon type, not for the
  missing item's look.
- The preset face carries vanilla data only, since every receiver must render
  it from base-game forms. The preset is not edited in game, and one saved
  again under the same name is read when `[DefaultLook]` next changes.
- Lights built into a mesh (an `NiLight` in the model, not a `TESObjectLIGH`),
  such as some modded armor or weapons, keep their shadows.
