# Shared actors

## Scope

A shared actor is an actor one party member's game runs and shows to the
members near it, who see it as a stand-in. There are two kinds of roster
(`Multiplayer::RosterKind`):

| Kind | Owner | Actors | At most |
| --- | --- | --- | --- |
| `ENEMIES` | The party leader, while the party shares enemies | [Shared enemies](shared-enemies.md) | 64 (`kMaximumSharedActors`) |
| `COMPANIONS` | Every member, always | [Companions](companions.md): its summons and followers | 16 (`kMaximumCompanions`) |

This system owns what both kinds share: who receives a roster, its epochs, how
an owner describes and streams its actors, and the stand-in. Which actors a
kind picks, whom they fight, and what a member does with its own actors belong
to the kind's spec. The messages and their validation are in
[Network](network.md#shared-actors), their order in
[Interest and delivery](interest-and-delivery.md#ordering), and the stand-in's
actor layer in [Remote actor](remote-actor.md#shared-actor-stand-ins).

## Components

| Module | Responsibility |
| --- | --- |
| `server/internal/hub/rosters.go` | Audiences, scopes, and epochs per owner and kind, each roster with its actors' last positions, relaying, and hits between enemies, members, and companions |
| `server/internal/validate/shared_actor.go` | The owner's messages: roster limits, graph event names, health, flags, scale |
| `src/protocol/SharedActorState.h` | Plain values: kinds, IDs, epochs, flags, info, states, actions, scope |
| `sync/sharedactors/SharedActorPublisher` | The owner's side: `Roster`, which a kind derives from to choose its actors (`Keeps`, `Collect`), tracks them, and sends infos, removals, states, and actions |
| `actor/SharedActorGraphCapture` | The graph input events the tracked actors accept and the shots they fire, a queue per kind, from the `AnimationFirewall` Character hook and `ShotCapture` on any thread |
| `sync/sharedactors/SharedActorCopy` | One stand-in: spawn, motion, furniture, health, death, graph event replay, shots, arrival, and departure. `State::kind` says which kind it shows |
| `sync/sharedactors/SharedActorBase` | The base a stand-in is spawned from ([Missing base](shared-enemies.md#missing-base)) |
| `actor/SummonPortals` | The portals a conjured creature comes and goes through |

## Audience and scope

The server decides who receives a roster from the party, its settings, and the
players' last checkpoints (`Hub.updateRosters`, run on every interest update
and at once when a party changes, the leader changes a setting, or a member
changes space or leaves the world):

- A member is near an owner when both are placed in the same space and,
  outdoors, within `enemies.share_distance` (12288 game units, about the
  loaded 5 × 5 cell grid) of it; one already receiving leaves at 1.2 times
  that distance (`scopeHysteresis`). In one interior cell any distance counts.
- While at least one member is near, the owner has an audience for the kind
  with an epoch, a server-wide counter that is never 0, so an epoch alone names
  one roster of one owner. The owner is told with
  `SharedActorAudience{epoch, kind}`, with epoch 0 when the last member leaves.
  A new audience starts with an empty roster on the server, so the owner sends
  every actor again.
- Each near member gets `SharedActorScope{owner, epoch, kind}` and, at once,
  every `SharedActorInfo` the server holds for that epoch; a member leaving
  gets the owner and kind with epoch 0. A member is in the scope of one leader's
  enemies and of up to four members' companions at a time.
- Every owner message carries the epoch; one with an epoch other than a current
  audience's of its sender is dropped without an error, so messages sent before
  a change never reach the next audience.
- Leaving the party and the party ending end every roster of and to the player.
  A disconnected player is not told.

## Owner

`SharedActorPublisher::Roster` runs while the server names an audience for its
kind:

- **Scan**, every 0.5 s: tracked actors that are gone or that the kind no
  longer keeps are removed with `SharedActorRemove`, and new ones the kind
  collects are added, nearest to the player first, up to the kind's limit. Gone
  is disabled, deleted, without loaded 3D, or outside the player's interior
  cell or worldspace.
- **Furniture:** an actor is in furniture (`ActorFurniture::IsInLocalFurniture`)
  while its sit/sleep state is not Normal: from the start of its entry until its
  exit animation ends. Its occupied furniture alone does not count, since Skyrim
  records it before the walk there and keeps it when a fight interrupts that
  walk ([assumption 21](native-interactions.md#engine-assumptions)); shared as
  seated, such an enemy's stand-in would await a seat its source never takes and
  stay concealed for the whole fight. A flying race counts by the record too: a
  dragon's perch is recorded before its pose sets the sitting state. A living
  actor in furniture is added only while its occupied furniture is a placed
  reference (`MayShareFurniture`), which its stand-in sits or lies in
  ([Furniture](shared-enemies.md#furniture)), and not during its stand-up or
  wake, so its stand-in starts in the furniture or out of it, never from an exit
  it would have missed.
- **Identity:** `id` is the reference's FormID in the owner's game, an
  identifier only. `reference` is its form reference, unset for a reference
  created at run time (`0xFF` FormIDs: random encounters, ambushes, summons).
  `base` is the actor base, or for a leveled actor the leveled list's pick
  (`GetTemplateBase`). `flies` is set for a race with
  `RACE_DATA::Flag::kFlies`, which only dragons have in vanilla
  ([Dragons](shared-enemies.md#dragons)). `summoned` is `Actor::IsSummoned`, for
  a conjured creature ([Arrival and departure](#arrival-and-departure)). An actor
  whose base or race cannot be referenced is rejected for the rest of the
  audience.
- **Info:** race, sex, level, `refScale` / 100, and equipment from
  `EquipmentSync::CaptureActorEquipment` (worn armor, hands, ammunition; no
  default outfit, beast items, or shout). A `TESEquipEvent` on a tracked actor,
  from any thread, marks it; the next scan captures again and sends a new
  `SharedActorInfo` when the items differ.
- **Furniture info:** `furniture` is the placed furniture the actor occupies
  (`ReadFurniture`), unset for none, once it is dead, and from its stand-up or
  wake on (WantToStand or WantToWake). Each states pass sends a new
  `SharedActorInfo` when it changes (`Shared actor furniture changed` in the
  log), before the batch, so a member has the furniture of an exit before the
  exit event the batch's actions carry. Once cleared, the same furniture stays
  unset until the actor is out of it (`Tracked::leavingFurniture`), whatever its
  sit/sleep state: Arvel left WantToStand within 50 ms of being cut out of his
  web while it held him for the rest of the exit, and a member drops the
  events it receives while the actor has furniture, the exit event included.
- **Effects:** the actor's presented effects, as a player's are captured
  (`EffectSync::CaptureEffects`,
  [Active effects](combat-presentation.md#active-effects)), every 0.1 s, sent
  with a new `SharedActorInfo` when they change, at most 8 a second with a burst
  of 16, so the server's `SharedActorInfo` rate keeps room for equipment changes
  and new actors. A change past the budget waits for the next poll, which starts
  at that actor, so later ones are not starved. Info carries them rather
  than states, so a member whose scope starts later, or whose stand-in spawns
  later, gets the effects of casts it never saw, such as Dragon Aspect.
- **States:** every 0.05 s, the actors due: those in combat or moved 1 unit
  or turned a heading step, and the rest every 0.2 s or when health, flags,
  or shout change, or their graph starts or stops moving. Position and heading
  as a checkpoint's, `speed` and `direction` its graph's `Speed` and `Direction`
  (`SampleLocomotion`; the ice wraith's and the chaurus hunter's graphs have no
  `Speed`, so theirs is measured from the last sent state), health per mille
  (`ActorHealth::ReadPerMille`), flags `DEAD`, `WEAPON_DRAWN`, `IN_COMBAT`,
  `SNEAKING`, the drawn hands' casts as a checkpoint carries a player's
  (`CASTING_LEFT`/`RIGHT`, `CAST_RELEASED_LEFT`/`RIGHT`, `DUAL_CASTING`, read by
  `CombatSync::ReadHandCast`, [Combat presentation](combat-presentation.md#spells)),
  its shout as a checkpoint carries a player's (`SHOUTING`, `SHOUT_RELEASED`,
  the word bits, `SHOUT_FAILED`, read by `VoiceSync::ReadVoice`,
  [Combat presentation](combat-presentation.md#shout-and-power-capture)) with
  the high process's `currentShout` in `shout`, none for a shout without a
  form reference, `IN_FURNITURE` while a living actor is in furniture, its
  exit included, and `GHOST` while `Actor::IsGhost` holds. A flying race's
  states also carry its fly state, wing state, pitch, and the party member or
  companion its head follows, whose change makes them due
  ([Dragons](shared-enemies.md#dragons)). One that looks at anyone else, as a
  companion dragon at the enemy it fights, sends none.
- **Actions:** `SharedActorGraphCapture` queues, from the `AnimationFirewall`
  Character hook (the base graph notify, ID 32901, behind the vfunc 1 thunk ID
  38048 that `Character` and `PlayerCharacter` share), each graph input event a
  watched actor's graph accepted, and from `ShotCapture` each arrow or bolt it
  fires ([Shots](combat-presentation.md#shots)); the hooks run on AI worker
  threads, so the queues (2048 entries each) are locked and an atomic flag keeps
  the hooks off the lock while nothing is watched. After each states batch the
  publisher sends the events and shots with the pass's sample time, at most 16
  events and 4 shots per actor per message, the rest carried to the next in
  order.
- **Pause:** a game paused in a menu skips the sync pass
  (`Main::QFrameAnimTime` stops), so `SyncCoordinator::OnPausedFrame`, called
  from `MainLoopHook`'s non-advancing branch, sends the last sent states with
  `paused` set and `speed` 0 on entry and every 0.5 s while paused, not in the
  main menu or a loading screen. The first advancing pass sends every actor
  unpaused.

## Stand-in

`SharedActorCopy` shows an actor of either kind the same way. Its spawn,
motion, casts, shouts, effects, and health are in
[Shared enemies](shared-enemies.md#stand-ins), with the
[missing base](shared-enemies.md#missing-base),
[furniture](shared-enemies.md#furniture), [dragons](shared-enemies.md#dragons),
and [replay](shared-enemies.md#replay) sections. It differs by kind:

| | Enemy | Companion |
| --- | --- | --- |
| Registry | `ActorRegistry::SetEnemy` | `ActorRegistry::SetCompanion` |
| Look | The member's own copy of the reference, if any (`EnemyLook`) | The owner's base, scale, and gear |
| The member's own copy | Held; dies or returns in the stand-in's place | Left in play |
| Collision | [Solid](remote-actor.md#solid-remote-actors) | Solid, but the local player walks through it |
| Its shouts | Act on the local player and its companions | Act on nothing |
| Meter, compass | `EnemyHUD` | None |

`ActorRegistry::IsSharedActor` answers for both where only the look or the
replay is asked, and `IsEnemy` or `IsCompanion` where reach or hostility is.

### Position jumps

A sample over 500 units from the previous one that no actor walks (over 2000
units per second), such as a follower that catches up with its player, is taken
at once instead of played as a slide (`IsJump`). A flying race is left out, since
a dragon covers such a distance between late samples.

### Arrival and departure

A stand-in is an ordinary actor, so the engine's conjure effect, which places
the portals, never runs for it. For an actor with `summoned` set:

- one added to a roster that already streams (`AnnounceArrival`: the mirror has
  had a states or actions message of the epoch) spawns with
  `SummonTargetFXActivator` (`Skyrim.esm` `0x07CD55`) placed on it, if it spawns
  within 2 s. The infos sent as an audience starts come before its first states,
  so creatures summoned earlier appear without a portal;
- one the owner removes while its stand-in shows leaves
  `BanishTargetFXActivator` (`0x0C9ED4`) where it was (`PlayDeparture`). The end
  of a scope, a loading screen, and a disconnect remove stand-ins without one.

Both activators' script (`SummonTargetFXActivatorScript`) disables the reference
5 s after it loads and deletes it 1 s later, so the plugin does not track it.

## Engine assumptions

1. `PlaceObjectAtMe` on a stand-in places a portal that plays and deletes itself
   as one the conjure effect places. The script was read from `Skyrim -
   Misc.bsa`; the placed reference was not checked in game.
2. The summoned mark (`MiddleHighProcessData::summonedCreature`) is set by the
   conjure effect alone (`SummonCreatureEffect`, ID 34992 through 38796) and
   never cleared, and a raised corpse gets only a commander (`CommandEffect`,
   ID 34256); either effect's end clears the commander (ID 38800). Checked by
   disassembly on 1.7.104.

## Known limitations

- An actor the owner's scan has not seen yet, up to 0.5 s after a summon, is
  missing for the members, so its portal and stand-in come that much later.
- A conjured creature the owner removes for another reason than its end, such as
  one that unloads far from its player, also leaves through a portal.
- A refused or lost `SharedActorInfo` leaves that actor without a stand-in until
  the next audience.
