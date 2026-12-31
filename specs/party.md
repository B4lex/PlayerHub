# Party

## Status

[Teleport](#teleport), a new party starting with its leader's saved
[settings](#party-settings), and the release of a weather saved while following
the leader ([A member](#a-member)) have not been confirmed in game.

## Scope

Players group into a party of up to five. Any member, or a player in no party,
invites another connected player from the
[player menu](ui-overlay.md#player-menu); the other accepts from a prompt. The
player whose invitation formed the party leads it until it ends. Members see
each other in the [party panel](ui-overlay.md#party-panel) and by their
[nameplates](ui-overlay.md#nameplates), and talk on the Party
[chat](ui-overlay.md#chat) channel, whatever the distance between them.

This system owns the party's membership and rules: invitations, the leader,
joining, leaving, removing a member, the seat a disconnected member keeps,
ending the party, its settings, each member's health and location, shared
weather and time, and the teleport to a member. The server holds the party and
relays it; each client mirrors the server's state in `PartySync`. Messages and
validation are in [Network](network.md#party); the prompt, panel, and
preferences window are in [UI overlay](ui-overlay.md#party-panel).

Being in a party also changes the player's world through systems of their own:

- members damage and heal each other, and a [ragdoll down](damage.md#down)
  replaces every death ([Damage](damage.md));
- members see the leader's enemies instead of their own
  ([Shared enemies](shared-enemies.md)) and each other's summons and followers
  ([Companions](companions.md));
- doors, levers, and puzzles a member uses move for the others
  ([Shared mechanisms](shared-mechanisms.md)), and objects a member damages
  break for them ([Object damage](remote-actor.md#object-damage));
- members are solid to each other ([Collision](#collision)), and no
  [kill move](#kill-moves) plays.

Goal: a player can form a party with up to four others, see who is in it, who
leads it, who is away, and how or where each member is, talk to them, leave it,
or as the leader remove a member, and keep its place through a short
disconnect.

Non-goals:

- Handing the lead to another member: the leader leaving, or staying away past
  the reconnect time, ends the party.
- A party that survives a server restart.
- A notice to members when the leader changes a setting.
- Shared quests, experience, or loot; a party marker on the map or compass;
  magicka or stamina in the panel.

## Components

| Module | Responsibility |
| --- | --- |
| `server/internal/hub/party.go` | Parties, seats by session, invitations, leaving, kicks, health, disconnects, reconnects, expiry, party chat recipients |
| `server/internal/hub/combat.go` | The leader's `PartySettings` |
| `server/internal/hub/environment.go`, `teleport.go`, `destruction.go` | The leader's `PartyEnvironment`, a `PartyTeleport`'s answer, and a member's `ObjectDestruction` ([Destruction stages](remote-actor.md#destruction-stages)) relayed |
| `server/internal/validate/party.go` | The client messages' fields and limits |
| `src/protocol/PartyState.h` | Plain party values |
| `sync/party/PartySync` | The local mirror of the party, invitations, requests waiting for an answer, notices, publishing the local player's health, the `View` the overlay draws, membership by peer slot (`IsMember`) |
| `sync/party/PartyActors` | The actor of this world for a member's or companion's ID, and the reverse (`Multiplayer::PartyActor`) |
| `sync/party/PartyTeleport`, `actor/PlayerTeleport` | What blocks a teleport, its request, and the arrival; the engine side of the move |
| `sync/environment/EnvironmentSync`, `SkyControl` | The leader's weather and hour sent and followed; the game hour, the sky, and the held weather in the co-save |
| `ui/party/` | The prompt, the panel and its buttons, and the preferences window ([UI overlay](ui-overlay.md#party-panel)) |
| `server/cmd/partybot` | Scripted party members ([Party bot](#party-bot)) |

## Invitation

- A client with a session sends `PartyRequest{slot, settings}` with its own
  [preferences](#party-settings). The server refuses with
  `PartyInviteClose{0, reason}` to the sender only: `UNAVAILABLE` for an
  unknown or unlisted slot, oneself, a player the sender vanished, or over the
  rate limit; `BUSY` for a player in a party or with another invitation
  waiting, or one the sender already invited; `FULL` when members and waiting
  invitations would pass five. Otherwise both players get `PartyInvite`. There
  is no range.
- An invitation joins the party its sender is in when it is accepted; a sender
  in no party forms one with the invitation's settings and leads it.
- A player holds one received invitation and answers it with
  `PartyAnswer{invite_id, accept}`. It closes for both with `ACCEPTED`,
  `DECLINED`, or, when it cannot be joined any more, `BUSY` or `FULL`. The
  sender cannot withdraw one: it closes with `CANCELLED` only when the sender
  leaves its party, the party ends, or the sender joins another.
- It expires after `party.invite_seconds` (30) with `EXPIRED`; a disconnect of
  either player closes it with `DISCONNECTED`.
- A player who vanished the sender is never told: the invitation waits until it
  expires and leaves that player free to be invited, as a trade invitation does
  ([Trade](trade.md#invitation)). A muted sender's invitation is dropped by the
  client, unanswered.
- `PartySync::Invite` keeps each request until the server answers it: an
  outgoing `PartyInvite` takes the request for its recipient, a refusal the
  oldest, since it names no player. Requests are dropped after 10 s and
  invitations 5 s after their 30, as for a lost message.

## Membership

- `PartyState` is the recipient's whole party after every change: the party ID,
  the leader's session, the members in joining order, the change (`JOINED`,
  `LEFT`, `KICKED`, `DISCONNECTED`, `RECONNECTED`, `TIMED_OUT`, `DISBANDED`, or
  `NONE` for a refresh), and the session it is about. A party ID of 0 means the
  recipient is in none, with the change that ended its membership.
- Seats are kept by session, so the leader and a member are named by session,
  and a disconnected member is listed with slot 0.
- `PartyLeave` takes the sender out. `PartyKick{session_id}` from the leader
  removes that member, connected or not; from anyone else, for oneself, or for
  a session outside the party, it is rejected.
- A party ends when its leader leaves or its seat times out (`DISBANDED`), or
  when one member would be left. Every remaining connected member gets a state
  without a party.
- A member's role ([Network](network.md#roles)), level, race, or location
  changing refreshes its party with `NONE`.

## Reconnect

- A disconnect keeps the member's seat for `party.reconnect_seconds` (60): the
  others get `DISCONNECTED`, and while the leader is away the members still
  talk and invite. The next connection of the same session within that time
  takes the seat back, and every member gets `RECONNECTED`. A session replaced
  by a new connection ([Network](network.md#sessions)) takes it back at once
  with a `NONE` refresh.
- A seat not taken back in time is removed with `TIMED_OUT`; the leader's ends
  the party.
- Every connection gets its party state right after its roster. `PartySync`
  remembers the server whose party it was in when its connection ended, so a
  state without a party from that server posts the disbanded notice.
- A lost connection clears the mirror: the party, the invitations, and the
  waiting requests.

## Health

- Health travels as per mille of the maximum (the permanent value plus its
  temporary modifier, so fortify effects count), at least 1 while health is
  above 0, so 0 means the member is [down](damage.md#down). The maximum travels
  with it in whole points.
- `PartySync::Sync` runs every pass, also in the main menu, so invitations and
  states are handled there too. In a party it sends
  `PartyVitals{health, maximum_health}` after joining, then on a change of 5
  per mille, on reaching 0 or 1000, or on a change of the maximum, at most
  every 0.25 s (`kVitalsIntervalSeconds`).
- The server keeps each seat's last values, full until the first, lists them in
  `PartyState`, and relays a change to the other members. Besides the panel, a
  member's stand-in holds them ([Member health](damage.md#member-health)).
- A maximum of 0 marks a health the member has not sent itself: the full one of
  a new seat, or the kept one after a reconnect, whose maximum `rejoinParty`
  clears since the member may have loaded another save. The panel does not show
  the step to the first sent health as damage.

## Level and race

The server keeps each seat's level and race from the member's latest
`Appearance` and lists them in `PartyState`; both change rarely, so no separate
message carries them. A connection taking its seat back keeps the last ones
until its appearance arrives. The race is a vampire's playable race
([Playable race](appearance-and-equipment.md#playable-race)).

## Location

- `PartyState` lists where each connected member is: the interior cell,
  worldspace, and location of its latest `Context`. The client could not work
  it out itself, since it receives no context of a member out of range.
- `PartySync` finds the names once per state (`Forms::GetLocationName`) into
  `Member::location`: empty for a location this game does not have, unset for a
  member out of the world or disconnected.
- The [panel](ui-overlay.md#party-panel) shows it instead of the health bar for
  a connected member that is not [nearby](network.md#nearby-players): health
  matters to those who can help, and a distant member's location says where to
  go.

## Party chat

`PARTY` chat reaches the sender's party's connected members, the sender
included; a sender in no party is rejected with `NOT_IN_PARTY`
([Network](network.md#chat)). The client refuses to send one while its mirror
has no party.

## Notices

`PartySync` posts [notices](ui-overlay.md#notices) for an invitation's outcome,
for members joining, leaving, being removed, disconnecting, or returning, for
the local player's own such changes, and for the party ending, also when it
ended while the player was disconnected. A refusal does not say whether the
player was busy or unavailable. Answering an invitation posts nothing.

## Party settings

Goal: a leader's choices hold for every party it leads, also after a restart of
the game. Non-goals: a preference taking effect in another player's party, and
the server keeping one.

Only the leader changes the settings, in the
[party preferences window](ui-overlay.md#party-preferences). Their defaults and
ranges are in [`[PartyPreferences]`](configuration.md#partypreferences):

| Setting | `PartyState` field | Described in |
| --- | --- | --- |
| Friendly fire | `friendly_fire` | [Friendly fire](#friendly-fire) |
| Shared time, shared weather | `shared_time`, `shared_weather` | [Shared weather and time](#shared-weather-and-time) |
| Shared enemies, enemy health | `shared_enemies`, `enemy_health` | [Shared enemies](shared-enemies.md#sharing), [Health scaling](shared-enemies.md#health-scaling) |
| Shared mechanisms | `shared_mechanisms` | [Shared mechanisms](shared-mechanisms.md) |

- **Preferences** are saved one at a time as the window changes them, so a
  setting the server overrides, such as friendly fire where it is forbidden,
  keeps its preference.
- **A new party** starts with the settings of the invitation that forms it.
  They travel with the invitation rather than as `PartySettings` once the party
  exists, since members would act on other settings until those arrived: hold
  their hostile actors, or move their clocks, which do not move back.
- **A change** sends `PartySettings` with all settings, the requested one
  changed. The server takes it from the leader only, and every member gets the
  settings in `PartyState`.

## Friendly fire

Where the server allows party damage (`combat.party_damage`, default true), the
leader turns friendly fire on or off; it is on by default. Every member gets
`PartyState.friendly_fire` (`UNAVAILABLE`, `OFF`, `ON`), so an attacker sends
nothing while it is off. It governs harm alone: members [heal](damage.md#heals)
each other whatever it says.

## Shared weather and time

Goal: party members play under the same sky and the same time of day. While the
party shares time, every member follows the leader's game hour wherever it is;
while it shares weather, every member follows the leader's weather while both
stand outdoors in the same worldspace. Time is shared by default and weather is
not, since a held weather overrides the member's own region and quest weather.

Non-goals:

- The date, the timescale, or a member's sleep or wait reaching the others:
  only the leader's clock counts, and a member's clock never runs back past
  midnight or more than two hours.
- Weather between different worldspaces, or for a leader indoors.

### The leader

`EnvironmentSync` sends `PartyEnvironment` while the local player leads a party
that shares either, with another connected member: the game hour, and while
outdoors in a party that shares weather the worldspace, the sky's current
weather as a form reference, and the weather's class (pleasant, cloudy, rainy,
snow, or none). It sends every 5 s (`kHeartbeatSeconds`), and after at least 1
s when the worldspace or weather changed, when the hour moved 0.25 h
(`kJumpHours`) by a wait, sleep, or load, or when a member joined or came back.

### A member

- **Clock**, once per message: a gap within 2 game minutes (`kDeadbandHours`)
  is left. A member ahead by at most 2 h (`kBackwardLimitHours`) is set back,
  unless that would pass midnight; one further ahead, or behind, moves forward
  to the leader's hour, the next day when needed, as a wait would. Nothing
  changes while the member's sleep or wait menu is open.
  `SkyControl::MoveClock` writes `GameHour` alone, from which
  `Calendar::Update` (AE 36291) rolls the date.
- **Weather**, every pass in an exterior: when the message names the member's
  worldspace, the member holds the leader's weather, or for one it does not
  have the most likely weather of the same class in its own climate
  (`FindClimateWeather`). Otherwise its own weather returns. Indoors the held
  weather stays until the member steps out.
- A leader not heard from for 15 s (`kStaleSeconds`), shared weather turned
  off, leaving, and a lost connection let the member's own weather return. The
  clock stays where it was.
- The weather is held as the sky's override (`Sky::SetWeather`), so region
  weather does not replace it. An override this plugin did not set, such as a
  quest script's, wins: the member stops holding until it is released.
- The Sky's save keeps the override, so a save made while holding would load
  with the leader's weather until the sky's next change is due, up to 23 game
  hours later. The SKSE co-save (`PHUB`, record `WTHR` version 1) keeps the
  held weather's form ID, so a loaded sky with that override counts as held
  again and is released once the member no longer follows it.

## Collision

Goal: party members bump into each other as into local NPCs, so they can stand
in formation, block a doorway, and stop each other's arrows. A member's actor
and mount are solid, and every other remote player is passed through; there is
no setting. Each pass, `SyncCoordinator` hands `PartySync::IsMember` for the
peer to `RemoteCollision::SetSolid`
([Remote actor](remote-actor.md#solid-remote-actors)).

## Kill moves

Goal: a lethal attack lands as a hit in every member's world, so the members
see the same fight. Non-goal: showing a kill move on peers. A peer cannot
replay one: the paired idle needs both actors' graphs, and a stand-in's graph
refuses the engine's events. A leader's kill move on its enemy would show on
members as a lone attack and a death, and a member's on a stand-in would spend
the swing on a pair the stand-in refuses.

While the local player is in a party, no kill move starts in its world, on or
by any actor; the attack runs as a plain swing. `PartySync` hands the
membership to `CombatIsolation::SetInParty`, and the `ShouldAttackKill`
condition answers 0 while it holds
([Remote actor](remote-actor.md#kill-moves)).

## Teleport

Goal: a party that is spread out gets back together without walking. Any member
moves its own player to any distant member. Non-goals: calling a member to
oneself, asking the member first (being in the party is consent), and the rules
of fast travel, since quest interiors, where a party most needs it, forbid
that.

- The [portal button](ui-overlay.md#party-panel) shows only for a connected
  member that is not [nearby](network.md#nearby-players), so a member in the
  same interior cannot be teleported to.
- `PartyTeleport::FindBlock` refuses while the player is
  [down](damage.md#down), in combat, mounted (the engine's move leaves the
  mount behind, [assumption 2](#engine-assumptions)), or without movement
  controls. A fight with the leader's enemies counts as combat
  (`EnemyMirror::IsFighting`), since stand-ins leave the member's own combat
  state alone. The other member's state does not matter, so a player can join a
  fight under way. The block is checked again when the answer comes. One text
  covers every block; the debug log names the reason.
- The client does not know where a distant member is, so it sends
  `PartyTeleport` and waits at most 10 s for a `PartyDestination`. The server
  names no space when the two are nearby or either is out of the world. A place
  this game does not have posts its own notice and moves nothing.
- `PlayerTeleport::Move` calls the function behind `TESObjectREFR::MoveTo` (AE
  56626, SE 56227) with the member's space, position, and heading. The engine
  moves the player at the start of the next frame, behind a loading screen, so
  everything that reacts to a door or fast travel works as there.
- That is exactly where the member stands, and its stand-in is solid. Once the
  player is there with the loading screen closed, `StepAside` moves it 110
  units off to the first free spot, behind the member first, turned to face it.
  A spot is free when rays at two heights reach past it and the ground under it
  is within a step. Without one the player stays.

## Party bot

`cmd/partybot` lets one player test parties against scripted members. Each bot
joins as a real client with a session from the admin API, kept in
`<user cache>/playerhub/partybot-<host>.json`, so it can only send what a
client may. `--bots` (1..10) runs several; more than the server's
`max_players_per_address` need it raised. The console's `help` lists the
commands, for every bot or for one by name or number.

- **Target:** a bot finds a player as the [trade bot](trade.md#trade-bot) does
  and appears in front of it. `--follow party` (default) runs after it while in
  its party, `always` or `never` otherwise; `never` keeps the bot in place, to
  teleport to it. Its hits and object messages pass the server's checks only
  while it is placed in the world.
- **Party:** it answers invitations (`--auto-answer`), invites, leaves, kicks,
  talks, changes the party's settings as its leader, reports health (`health`,
  `drain`), and drops its connection to test a kept seat (`drop`).
- **Hits:** `hit [name] <share> [kind]` sends a [`Hit`](network.md#hits) with
  the share in reference healths; received ones are printed.
- **World:** `sky`, `destroy`, and `use` send a `PartyEnvironment`, an
  `ObjectDestruction`, and a `MechanismState`, and received ones are printed.
- **Shared actors:** `enemies <n>` (up to 64) makes a leading bot share
  scripted enemies: bandits, wolves, a dragon, and bases that no player has,
  which show the [missing base](shared-actors.md#missing-base) rules. They
  patrol, attack, take hits, and die. `companions <n>` (up to 16) gives a bot
  scripted [companions](companions.md). A member bot prints the rosters it
  receives.

## Engine assumptions

1. SKSE calls the serialization save callback on the main thread, and the load
   callbacks before `kPostLoadGame`. A save off the main thread records
   nothing, and its load keeps the leader's weather until the sky's next change
   is due.
2. `TESObjectREFR::MoveTo` on the player only stores a target
   (`PLAYER_TARGET_LOC`), which the call `MainLoopHook` wraps (ID 40438) moves
   it to. Without a map marker that path moves the player alone, not its mount
   (read from the disassembly).
3. The arrival (ID 40744) lifts the player onto the landscape and steps it down
   until it stands or swims, with the fall height reset at each step, so a
   member in the air or on ground of another height is safe to teleport to
   (read from the disassembly).
4. Fast travel moves the actors following the player to it (ID 41347, called from
   ID 40445), but only for a target with a `fastTravelMarker`, which a teleport
   has none of. What may still bring followers along is the package location
   queue (`ProcessLists::ProcessPackageLocationQueue`, ID 41313), which the move
   runs either way (read from the disassembly). Whether they arrive was not
   checked in game.

## Acceptance criteria

1. A player invites another from the player menu; the other accepts from the
   prompt, and each sees a panel with the other, the inviter marked as leader.
   A member who does not lead can invite too. With five members and invitations
   counted, another invitation is refused.
2. An unanswered invitation expires after 30 s for both players; a declined one
   tells the inviter; one whose inviter left its party closes the prompt. A
   player who vanished the inviter never sees it.
3. A member who loses health shows a shorter bar on every nearby member's panel
   within about half a second. One that joins or reconnects wounded shows its
   health without a lost part. Its level and race show at any distance, and a
   level-up reaches the other panels.
4. A member leaving or removed disappears from every panel. When one member
   would be left, or the leader leaves, the party ends for everyone.
5. A member whose game disconnects shows as offline and is back with its health
   when it reconnects within a minute; after that it is gone, and a leader gone
   that long ends the party.
6. A Party chat line reaches every connected member and no one else.
7. Turning friendly fire off stops members' hits from landing but not their
   heals.
8. A member's actor and mount block the local player, stop its arrows, and are
   blocked by a walking NPC; a player outside the party is walked through.
9. With shared time on, a member joining at another hour has the leader's hour
   within a few seconds; the leader sleeping 8 hours moves every member's clock
   8 hours on; a member 30 minutes ahead is set back. With it off, no member's
   clock moves.
10. With shared weather on and both outdoors in the same worldspace, a member
    sees the leader's weather and its changes, or a vanilla weather of the same
    kind for one it lacks. Otherwise its own weather returns, also after
    loading a save made while following.
11. In a party, a lethal melee attack by or on any actor lands as a hit and
    never starts a kill move; outside one kill moves play as in vanilla.
12. A click on a distant member's portal button brings the player beside the
    member, facing it, indoors and outdoors. In combat, down, or riding, the
    button does nothing and says why. A member in a location the player's game
    does not have, or in a loading screen, posts a notice and moves nothing.
13. A distant member shows its location's name on the panel instead of its
    health bar, and the name follows it through a door. Back nearby, the bar
    returns.
14. A setting the leader changes holds for the next party it forms, also after
    a restart, from the moment the party forms.

## Known limitations

- The panel's nearby members lag up to about 1.7 s, so the portal button and
  the location can stay or show for that long as two members part or meet; the
  server refuses a teleport requested then. Accepted to keep one nearby scan
  for the panel and the player list.
- Teleporting skips what the way there would trigger, such as a quest's trigger
  boxes and scenes.
- A member's solid actor sets off local traps, pressure plates, and trigger
  volumes and pushes clutter, so it can change the other members' worlds
  ([Remote actor](remote-actor.md#known-limitations)).
- A paused game sends no health, so its bar holds its last value.
- A request whose answer is lost keeps its name waiting up to 10 s, and a
  refusal in that time names the wrong player.
- Two players who vanished one another can still share a party that a third
  member invited both into; the party lists them to each other.
- The client counts an invitation's seconds with the default
  `party.invite_seconds`; a server configured otherwise expires it at its own
  time.
- A member who sleeps or waits past 2 hours is moved on to the leader's hour
  the next day, so needs, timers, and respawns count up to a day. A clock jump
  skips what a wait would simulate, such as health regeneration.
- A save loaded without PlayerHub keeps the leader's weather until the sky's
  next change is due.
- Members with different timescales drift between messages and are pulled back
  in small steps.
