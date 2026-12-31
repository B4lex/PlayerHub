# Shared mechanisms

## Status

Not run in game yet: the claw a member sees turning. Nothing has run on 1.5.97,
whose engine assumptions are read from its disassembly.

## Scope

Goal: a party goes through a dungeon together. A door, lever, gate, or puzzle
piece that one member uses moves in every member's world, so nobody stands
before a door that is open for the others.

This system owns what counts as a door or mechanism, which uses are sent, how a
member's own copy follows, and what an arriving member gets. The party and its
switch are in [Party](party.md#party-settings), the message `MechanismState` in
[Network](network.md#party), and the switch's row in
[UI overlay](ui-overlay.md#party-preferences). The other shared state of objects
is their [destruction stage](remote-actor.md#destruction-stages).

Rules:

- Any member's use counts; the leader only turns the sharing on or off for the
  party, on by default (`[PartyPreferences] SyncDoors`).
- Whenever the leader and a member come together, the member takes the leader's
  state, whichever of them arrived, also when it was further ahead.
- A lock one member opens is open for all, also on a door to another area. The
  others are not moved through that door.
- A claw door one member opens is open for the others without the claw.
- Quest state is not sent. The object's scripts run in each world, so each
  game advances its own quests.

## Components

| Module | Responsibility |
| --- | --- |
| `actor/Mechanisms` | What a placed object is (`Classify`), its state (`Read`), the object its scripts activate others through (`GetProxyActivator`), and moving it (`Unlock`, `Activate`, `AdvanceScripts`, `TurnClaw`, `OpenKeyhole`) |
| `actor/MechanismCapture` | A `TESActivateEvent` sink that queues what the local player's side used and what those objects activated in turn |
| `sync/mechanisms/MechanismSync` | Watches used objects and sends their states, replays the members' uses, moves local copies to a received state, hands the leader's to the members it meets |
| `protocol/MechanismState.h` | The plain values and `IsValidMechanismState` |
| `server/internal/hub/mechanisms.go` | The relay to the party or to one member |

## Kinds

Most puzzle pieces hold their state in a Papyrus script, not in the reference,
so an object is classified by its base type and its scripts, each matched with
the scripts it extends:

| `Kind` | Objects | State |
| --- | --- | --- |
| `kDoor` | A `DOOR` without a teleport | Open or closed, its lock |
| `kLoadDoor` | A `DOOR` that leads elsewhere | Its lock |
| `kTrigger` | Levers, pull bars, buttons, valves (`kTriggerScripts`) | None: using one only moves other objects |
| `kPositioned` | Scripts with states `position01`, `position02`, … (rings, pillars, domes), `kToggleScripts` (`NorPortcullisSCRIPT`, `doorBar`), `default2StateActivator` | The script's state; for `default2StateActivator` its `isOpen` property, sent as `open` or `closed` |
| `kKeyhole` | `HallofStoriesKeyholeScript` | Its state, of which only `done` counts |
| `kOther` | Everything else | Not shared |

- The script lists name what may be replayed for everyone. An unknown script is
  `kOther`, since activating an ore vein, a shrine, or an item pedestal for
  another player would give or take something. `kPersonalScripts` excludes the
  exceptions that extend a listed script, such as the Atronach Forge.
- Some levers and pull chains are `FURN` records, such as those of the pillar
  puzzles in Bleak Falls and Yngol Barrow and those in Helgen's keep. They count
  when they have the keyword `FurntiureNoPlayerAnim` (`0B7DB3`), with which the
  player uses them without taking a place. Other furniture is `kOther`: the only
  lever in the vanilla world that seats its user runs a sawmill, a work site
  rather than a way through.
- A mod's puzzle works when its scripts extend a listed one or name their
  states `position` and a digit.
- `Read` reports an object as not settled while a door's animation runs, a
  script is in a state starting with `busy`, or it has no state yet.

## Capture

While the party shares mechanisms and the player is in a synced world, the sink
queues each activation of a `DOOR`, `ACTI`, or `FURN` whose activator is

- on the player's side (`EnemyRules::IsPlayerSide`). A trigger volume
  (`ExtraDataType::kPrimitive`) is skipped, since each member walks through its
  own; or
- an object marked in the last 12 s (`kMarkTime`). Every captured object is
  marked, so a gate behind a lever, or behind a pedestal that opens it, is
  found through the engine's activate links and through scripts that activate.
  Puzzle levers and pillars activate their gate in the name of another object,
  the lever's property `puzzleDoorActivator` (`GetProxyActivator`), which is
  marked with them.

The event comes before the activation changes anything, so the sink also reads
the state from before. It may run off the main-loop thread. Activations the
plugin itself makes are ignored (`Mechanisms::IsMoving`).

An activation is `replayed` when the members can repeat it: of a trigger or
positioned object that was used directly, or that an object they do not replay
activated, such as an item pedestal.

## Sending

`SendActivations` handles the queue each pass:

- A replayed activation is sent at once as `activated`, with the scripts'
  states from before.
- A load door sends its lock if it is open now.
- The use of a door or positioned object that is still moving is ignored, as the
  engine and the scripts ignore it.
- A door, positioned object, or keyhole gets a `Watch`, read every 0.2 s until
  12 s after its last activation.

A watch sends the state when it differs from what the members have:

- a door used by hand at once, as `activated` with the state it swings to;
- another door or a positioned object once it has been settled for 1 s
  (`kSettleSeconds`), so the members' own copies get there by the replay first,
  and also when it did not change within 3 s, in case a member's did;
- a keyhole when it is `done`. Before that, as `activated`, when its script turns
  busy: it took the claw, and shows only 3 s later whether the rings are right.

## Receiving

A message from a player who is no longer a member is dropped, as is one for a
reference the local game lacks. An open lock is opened even on an unloaded door.
The rest needs the object enabled, with its 3D, in an attached cell
(`Mechanisms::IsLoaded`).

**Replay.** An `activated` trigger is activated. A positioned object is only
when it is in the state the sender's was in; otherwise the settled state that
follows corrects it. `Mechanisms::Activate` sends the activation event as the
local player and then activates with no activator; an activator whose activation
is blocked gets the event alone, since its script does the rest. The rings
beside a claw door accept only the player. An object that only its linked
parents may activate is activated by the first of them. A lever that is furniture
gets the event and plays its use (`Lever_PlayerPush`, or `Pull` for a chain),
whose graph then activates what is linked to it.

An `activated` keyhole only shows the claw turning (`TurnClaw`, the event
`Trigger01`), also when the rings turn out wrong.

**Targets.** A door's state or a settled state becomes a `Target`, replaced by a
newer one and dropped when the local side uses the object or a replay moves it.
Every 0.2 s an object in another state may take one step, until 30 s pass
without one. How long it must have stood in the wrong state for that
(`GetPatience`) depends on what else could still bring it to the right one:

- Not at all for a door the member used by hand and for a keyhole.
- 0.2 s after its own last step is done, and when nothing was used or replayed
  here in the last 12 s, as after loading a save. A puzzle that is several turns
  behind so takes little more than the turns themselves.
- Otherwise 1 s, since a replayed use may be moving it.

The steps are:

- A door is activated.
- A positioned object gets the event alone (`AdvanceScripts`), so its script
  turns it on by one position while its linked children stay as they are.
  It takes one step per settled position, at most 10 (`kMaximumMoves`), and is
  done when it has stood in the right one for 1 s after the last step.
- A keyhole runs its script's `openDoor`, which opens the door and sets the
  quest stage without asking for the claw.

A script can still move a gate as its object turns: `defaultPuzzlePillarScript`
activates the gate again when a pillar leaves the solution. So a target that is
reached is held, and corrected if the object moves away, until every positioned
target is reached and 3 s (`kLinkedSeconds`) have passed since the last new
target or step. A door used by hand is not held, and a replay ends the hold,
since it may move the object rightly.

**Races.** `LosesRace` decides when a state arrives for an object the local side
watches or has just handed over:

- While the local side has not sent its own state yet, the received one is older
  and is ignored (`IsPending`). A door used by hand and a keyhole may never send
  one, so this holds for 1 s (`kRaceSeconds`) and not at all.
- When both sent a state within 1 s, the lower session keeps its own. For a door
  used by hand the time is 0.5 s, less than its swing, after which a member may
  have used it knowingly.

The side that keeps its state sends it again once it has settled, since the
other may have taken an older one.

## Meeting the leader

Only the leader hands over its state (`UpdateArrivals`), to each member whose
interior cell or worldspace becomes the same as its own
([location](party.md#location)): when the member arrives, when the leader does,
when either comes back from a loading screen, as after loading a save, and when
sharing starts. It depends on the space alone, not on the distance to a puzzle.

- **When.** Once the leader has been in the space for 1 s, so that its objects'
  scripts have put them in place. Outdoors the member must also be a peer within
  10 s, since a worldspace is one space. Members beyond that get nothing by
  walking up later.
- **What.** Every loaded door and positioned object, each open lock, and each
  `done` keyhole, at most 30 per second. A message goes to all members at once
  when all of them are due, otherwise to each alone.
- **Waiting.** An object that is not loaded or still moving is tried again for
  10 s. Nothing is handed over while a positioned object of the leader's moves
  to a member's state, or within 3 s after a replayed use (`IsPuzzleMoving`),
  since that can still move other objects.
- **Crossing.** When a member's change arrives within 1 s of a hand-over, the
  other members get that object again (`HandAgain`), and after a replayed use
  everything handed over in that time.

A member that solved more than the leader sees its pillars turn back and its
gates close. A lock it opened and a claw door it opened stay open.

## Engine assumptions

1. `BGSOpenCloseForm::GetOpenState` (ID 14288, SE 14180) tells a door's state
   and whether it moves. A toggle (14284, SE 14176) is ignored while it moves.
2. `TESObjectREFR::ActivateRef` (19796, SE 19369) without an activator sends no
   event and skips the blocked test. `DOOR::Activate` (17922, SE 17521) then
   opens a plain door whatever its lock, as Papyrus `SetOpen` does. Linked
   children activate as usual.
3. A reference with `ExtraActivateRef` flag 1 refuses any activator but its
   parents, also none.
4. The activation event reaches the scripts of an object with blocked
   activation, and comes before the activation's effect.
5. The engine activates a door again after a successful lockpick, so the lock is
   read as open then.
6. A script's `currentState` may be read off the script engine's threads, since
   its type keeps the name interned.
7. `openDoor` on a keyhole runs outside the claw check.
8. `TESFurniture::Activate` (17420, SE 17034) does nothing for any activator but
   the player, and `ActivateRef` then leaves the furniture's linked children
   alone. The furniture's graph emits `ObjectActivated` partway through the use,
   on which `TESObjectREFR`'s graph event sink (20102, SE 19708) activates them.

## Acceptance criteria

1. A door one member opens or closes does the same for the members near it
   within the network delay, and no one hears it move twice.
2. A door one member unlocks by key or lockpick, also one to another area, opens
   for the others without a key. No member is moved through it.
3. A lever or button moves and opens its gate in every member's world, once per
   use, also with a delay between them, and also when it is furniture.
4. Pillars and rings that members turn, by turns or at once, show the same
   symbols for all within a few seconds, and the puzzle is solved for all.
5. A claw door opened by one member opens for a member without the claw, who
   sees the claw turn first, and that member's quest advances.
6. When the leader and a member meet in a dungeon, whichever came second, the
   member's doors, gates, and puzzles become as they are for the leader within
   seconds, wherever in the dungeon they are. A pillar puzzle the member had
   solved and the leader had not ends unsolved with its gate closed.
7. An ore vein, a shrine, a plant, a container, or a placed item is not taken or
   used for another member.
8. With the switch off, or outside a party, nothing is sent or moved.

## Known limitations

Non-goals:

- Containers, loot, and items placed in sockets; only what those open is
  shared.
- Doors an NPC, a quest, or a spell opens.
- Locking: a member's door stays unlocked, also after the party ends.

Limitations:

- The braziers of Dimhollow Crypt (`DLC1VQ01PuzzleBrazierScript`) are not
  shared: they move away from where the player who pushes stands.
- A member that uses its own claw or item after another did activates the opened
  gate again, which closes it; the state then follows for all.
- Outdoors, a member that comes near the leader after 10 s in the same worldspace
  keeps its own state until someone uses the object.
- Where two members' puzzles differ away from the leader, only the objects one of
  them uses become the same. A lever then checks each world's own pillars, so it
  may set off the trap for one and open the gate for the other, whose gate
  follows about a second later.
- When members use linked objects and leave within the same few seconds, a gate
  can stay different until its next use or the next meeting with the leader.
- A wrong claw combination's traps fire only for the member who tried it.
- A mod's mechanism with unknown scripts stays local.
