# Party

## Status

Engine assumptions 1 and 2 are unchecked. The release of a weather saved
while following the leader, after a load
([shared weather and time](#shared-weather-and-time), acceptance criterion 18),
has not run in game. [Teleport](#teleport) has not run in game either; engine
assumptions 3 and 4 are read from the disassembly alone. Neither have the
distant members' [locations](#location) in the panel, or a new party starting
with its leader's saved [settings](#party-settings).

## Scope

Players group into a party of up to five. Any member, or a player in no
party, invites another connected player from the
[player menu](ui-overlay.md#player-menu); the other accepts from a prompt.
The player whose invitation formed the party leads it until it ends. Members
see each other's names, races, and levels, the leader, who is disconnected, and each nearby member's
health or distant one's [location](#location) in the [party panel](ui-overlay.md#party-panel),
tell members from other players by their [nameplates](ui-overlay.md#nameplates)' color, find those
out of sight by the distance under their names, and talk on the
Party [chat](ui-overlay.md#chat) channel, whatever the distance between them.

This system owns the party's membership and its rules: invitations, the
leader, joining, leaving, removing a member, the seat a disconnected member
keeps, ending the party, and each member's health. The server holds the
party and relays it; each client mirrors the server's state in `PartySync`
and posts [notices](#notices). The messages and their validation are in
[Network](network.md#party); the prompt, panel, menu items, and
the channel's controls are in [UI overlay](ui-overlay.md#party-panel).

The party is scaffolding for later shared play. Outside [friendly
fire](#friendly-fire), which lets members damage each other through
[Damage](damage.md), a [ragdoll down](damage.md#down) in place of every death
while in a party, [collision](#collision) between members, [shared weather and
time](#shared-weather-and-time), which sets a member's clock and sky to the
leader's, [companions](companions.md), which show members each other's summons
and followers, [shared enemies](shared-enemies.md), which, while the leader
turns it on, holds a member's own hostile actors out of play and shows it the
leader's enemies near the leader, and members' swings and spells, which damage
objects in each other's worlds, with each destruction stage a member's side
reaches reached in the others' worlds, so object scripts advance quests there
([Object damage](remote-actor.md#object-damage)), [shared
mechanisms](shared-mechanisms.md), which move the doors, levers, and puzzles a
member uses in the others' worlds, no [kill
moves](#kill-moves), and the [teleport](#teleport) a player makes to a distant
member, it changes nothing in a player's world.

Goal: a player can form a party with up to four other connected players, see
who is in it, who leads it, and who is away, see each member's health or, when
it is far, where it is, talk
to the members, leave it, or as the leader remove a member, and keep its
place through a short disconnect.

Non-goals:

- Handing the lead to another member, by the leader or when it leaves: the
  leader leaving, or staying away past the reconnect time, ends the party.
- A party that survives a server restart, or a reconnect after
  `party.reconnect_seconds`.
- A notice to members when the leader changes friendly fire.
- Shared quests, experience, or loot; a party marker on the map or
  the compass; magicka or stamina in the panel;
  a distant member's health in the panel, whose [location](#location) stands there.

## Components

| Module | Responsibility |
| --- | --- |
| `server/internal/hub/party.go` | Parties, seats by session, invitations: requests, answers, withdrawals, leaving, kicks, health, ending a party, disconnects, reconnects, expiry, party chat recipients |
| `server/internal/validate/party.go` | The client messages' fields, `MaximumPartyMembers`, `MaximumPartyHealth` |
| `src/protocol/PartyState.h` | Plain party values: invitations, closes, the state, vitals, the member limit |
| `sync/party/PartySync` | The local mirror of the party, invitations sent and received, requests waiting for an answer, notices, publishing the local player's health, the `View` the overlay draws, membership by peer slot (`IsMember`), which also colors [nameplates](ui-overlay.md#nameplates) and keeps members' in view through walls |
| `sync/party/PartyActors` | A party member or its companion by session and companion ID (`Multiplayer::PartyActor`): whom an actor of this world is, and the actor here for an ID |
| `actor/ActorHealth` | The local player's maximum health and its health per mille of it; a stand-in's health and maximum held ([Damage](damage.md#member-health)) |
| `ui/party/PartyPrompt` | The invitation prompt ([UI overlay](ui-overlay.md#party-prompt)) |
| `ui/party/PartyPanel` | The members and their health or location on screen ([UI overlay](ui-overlay.md#party-panel)) |
| `ui/party/RacePortrait` | A member's race, offline, or down mark at the start of its panel row ([UI overlay](ui-overlay.md#party-panel)) |
| `ui/party/PartyPosition` | The panel's place on screen and the drag that moves it ([UI overlay](ui-overlay.md#party-panel-position)) |
| `ui/party/PartyButtons` | The buttons in the panel framed for the open chat: preferences, for the leader, and leave or disband ([UI overlay](ui-overlay.md#party-panel)) |
| `sync/party/PartyTeleport` | The local player's [teleport](#teleport): what blocks it, the request waiting for the server's answer, the move, and the arrival |
| `actor/PlayerTeleport` | The engine side: the player's move to any place, whether it arrived, and the step aside |
| `ui/party/PortalButton` | The button that teleports to a member ([UI overlay](ui-overlay.md#party-panel)) |
| `server/internal/hub/teleport.go` | A `PartyTeleport` answered with where the member stands |
| `ui/party/PartyPreferences` | The leader's party preferences window that the preferences button opens ([UI overlay](ui-overlay.md#party-preferences)) |
| `server/internal/hub/combat.go` | The leader's `PartySettings`: friendly fire, shared time, shared weather, shared enemies, enemy health, and shared mechanisms, which each `PartyState` carries ([Party settings](#party-settings)) |
| `server/internal/hub/environment.go` | The leader's `PartyEnvironment` relayed to the other members ([Shared weather and time](#shared-weather-and-time)) |
| `sync/environment/EnvironmentSync` | The leader's weather and hour sent, a member's clock and weather following them ([Shared weather and time](#shared-weather-and-time)) |
| `server/internal/hub/destruction.go` | A member's `ObjectDestruction` relayed to the other members in its space ([Destruction stages](remote-actor.md#destruction-stages)) |
| `sync/environment/SkyControl` | The engine side: the game hour read and moved, the sky's weather read, classified, and held as its override, and the held override kept in the SKSE co-save |
| `actor/CombatIsolation` | The kill move condition, refused in a party ([Kill moves](#kill-moves)) |
| `server/cmd/partybot` | Scripted party members ([Party bot](#party-bot)) |

## Invitation

- A client with a session sends `PartyRequest{slot, settings}`, the settings
  being its preferences ([Party settings](#party-settings)). Any member may invite,
  and a player in no party may too. The server refuses with
  `PartyInviteClose{0, reason}` to the sender only: `UNAVAILABLE` for an
  unknown or unlisted slot, oneself, a player the sender vanished, or over
  the rate limit; `BUSY` for a player in a party, one with another
  invitation waiting for its answer, or one the sender already invited;
  `FULL` when the party's members and the invitations waiting to join it
  would pass five. Otherwise both players get `PartyInvite`. There is no
  range.
- An invitation joins the party its sender is in when it is accepted; a
  sender in no party forms one with the invitation's settings and leads it. A
  sender's other invitations
  join that party too. When the sender leaves its party, the party ends, or
  a sender in no party joins another, its invitations close with
  `CANCELLED`.
- A player who vanished the sender is never told: the invitation waits
  until it expires and leaves that player free to be invited, as a trade
  invitation does ([Trade](trade.md#invitation)). A muted sender's
  invitation is dropped by the client, unanswered.
- A player holds one received invitation. It answers with
  `PartyAnswer{invite_id, accept}`, from the prompt's keys or the sender's
  player menu. Declining closes it with `DECLINED` for both. Accepting
  closes it with `ACCEPTED` and the player joins; it closes instead with
  `BUSY` when the player joined a party meanwhile and `FULL` when the party
  has five members. The client keeps an answered invitation, hidden, until
  its close arrives, so a failed join still posts its notice.
- The sender withdraws an invitation from the invited player's menu, which
  sends `PartyAnswer{invite_id, false}`; both get `CANCELLED`.
- An invitation lasts `party.invite_seconds` (30) and closes with
  `EXPIRED`. A disconnect of either player closes it with `DISCONNECTED`.
- `PartySync::Invite` keeps each request until the server answers it: an
  outgoing `PartyInvite` takes the request for its recipient, a refusal the
  oldest, since it names no player. Requests are dropped after 10 s and
  invitations 5 s after their 30, of clamped frame time, as for a lost
  message. A request while disconnected posts that the player is not
  connected.

## Membership

- `PartyState` is the recipient's whole party after every change: the party
  ID, the leader's session, the members in joining order with the leader
  first, each a `PlayerIdentity` with its health, the change (`JOINED`,
  `LEFT`, `KICKED`, `DISCONNECTED`, `RECONNECTED`, `TIMED_OUT`,
  `DISBANDED`, or `NONE` for a refresh), and the session it is about. A
  party ID of 0 means the recipient is in none, with the change that ended
  its membership.
- Seats are kept by session, so the leader and a member are named by
  session, and a disconnected member is listed with slot 0.
- `PartyLeave` takes the sender out of its party; outside one it does
  nothing. `PartyKick{session_id}` from the leader removes that member,
  connected or not; from anyone else, for oneself, or for a session outside
  the party, it is rejected.
- A party ends when its leader leaves or its seat times out (`DISBANDED`,
  naming the leader), or when one member would be left (the change that
  left it alone). Every remaining connected member gets a state without a
  party. The player leaving or removed gets a state without a party naming
  itself.
- A role change of a member ([Network](network.md#roles)) refreshes its
  party with `NONE`.

## Reconnect

- A disconnect keeps the member's seat for `party.reconnect_seconds` (60):
  the others get `DISCONNECTED`, and the member is listed without a slot. Its
  invitations, sent and received, close with `DISCONNECTED`.
- The next connection of the same session within that time takes the seat
  back: every member, the returning one included, gets `RECONNECTED` with
  the new slot, after the returning client's roster. A session replaced by a
  new connection ([Network](network.md#sessions)) takes its seat back at
  once, and the members get only a `NONE` refresh with the new slot.
- A seat not taken back in time is removed with `TIMED_OUT`; the leader's
  ends the party with `DISBANDED`. While the leader is away, the members
  still talk and invite.
- Every connection gets its party state right after its roster, a state
  without a party (`NONE`) when its session holds no seat. `PartySync`
  remembers the server whose party it was in when its connection ended, and a
  state without a party from that server on the reconnect posts the disbanded
  notice.
- A lost connection or a new connection generation clears the mirror: the
  party, the invitations both ways, and the waiting requests, so the panel
  hides until the server's state arrives.

## Health

- Health travels as per mille of the maximum, `0..1000` (`ActorHealth`):
  the permanent health value plus its temporary modifier
  ([assumption 1](#engine-assumptions)), rounded, but at least 1 while health
  is above 0, so 0 means the member is [down](damage.md#down); without a
  positive maximum the player counts as full. The maximum travels with it in whole points, 0
  without a positive maximum.
- `PartySync::Sync` runs every pass, before the player check
  ([Sync pipeline](sync-pipeline.md#frame-sequence)), so invitations and
  states are handled in the main menu too. While the local player is in a
  party, it reads the player's health and, while connected, sends
  `PartyVitals{health, maximum_health}`: at once after joining, then on a
  change of at least 5 per mille, on reaching 0 or 1000, or on any change of
  the maximum, at most every 0.25 s of clamped frame time
  (`kVitalsIntervalSeconds`).
- The server keeps each seat's last health, full until the first, and its
  maximum, 0 until the first, lists them in `PartyState`, and relays a change
  of either to the other connected members with the sender's session. It
  allows 5 per second, burst 10.
- The [panel](ui-overlay.md#party-panel) shows each member's health as a
  bar. Besides the panel, a member's stand-in holds the member's health and
  maximum, so the vanilla enemy health meter and health bar mods show them
  ([Damage](damage.md#member-health)).

## Level and race

- The server keeps each seat's level and race from the member's latest
  `Appearance`, 0 and unset before the first, and lists them in
  `PartyState`. A connection taking its seat back keeps the last ones until
  its appearance arrives, since that comes after the welcome. An appearance
  whose level or race differs from the seat's sends the party a `NONE`
  refresh (`refreshPartyAppearance`), as a role change does; both change
  rarely, so no separate message carries them. The race is the one the
  appearance carries: a vampire's playable race
  ([Playable race](appearance-and-equipment.md#playable-race)).
- The [panel](ui-overlay.md#party-panel) shows the level at the end of each
  member's name line and the race as a portrait at the row's start, whatever
  the distance, unlike the [player menu](ui-overlay.md#player-menu), which asks for the
  level when it opens.

## Location

- `PartyState` lists where each connected member is: the interior cell,
  worldspace, and location of its latest `Context`, read when the state is
  built, so the seat keeps none. A context that changes any of them, and
  `Exit`, which clears the context, send the party a `NONE` refresh
  (`refreshPartyLocation`). They change at a door, a load, or a location's
  border, so no separate message carries them. The client could not work a
  location out itself, since it receives no context of a member out of range.
- `PartySync` finds the names once per state (`Forms::GetLocationName`,
  [Player menu](ui-overlay.md#player-menu)) into `Member::location`: empty for
  a location this game does not have, unset for a member out of the world, as in
  a loading screen or at the main menu, or disconnected.
- The [panel](ui-overlay.md#party-panel) shows it instead of the health bar
  for a connected member that is not [nearby](network.md#nearby-players), the
  same members the portal button of [teleport](#teleport) shows for, but with
  the chat closed too: health matters to those who can help, and a distant
  member's location says where to go.

## Party chat

`PARTY` chat reaches the sender's party's connected members, the sender
included; a sender in no party is rejected with `NOT_IN_PARTY`
([Network](network.md#chat)). The client refuses to send one while its
mirror has no party.

## Notices

`PartySync` posts [notices](ui-overlay.md#notices), naming the other player
where there is one: an invitation sent; an invitation declined, unanswered,
refused, or ended by a disconnect, where a full party has its own notice and
`BUSY` and `UNAVAILABLE` share one that the player cannot be invited; a received
invitation that expired, was withdrawn, could not be joined (one notice for
`BUSY`, `FULL`, and `UNAVAILABLE`), or ended by a disconnect; joining a
party; a member joining, leaving (also when its seat timed out), being
removed, disconnecting, or returning; the local player leaving, being removed,
or returning; and the party being disbanded, one notice that names no player or reason, also posted
when the party ended while the player was disconnected.
The first member to join forms the party and posts the same notice as any
later one. Answering an invitation and withdrawing one post nothing.

## Party settings

Goal: a leader's choices hold for every party it leads, also after a restart of
the game. Non-goals: a preference taking effect in another player's party, and
the server keeping one.

A party has six settings, which only its leader changes, in the
[party preferences window](ui-overlay.md#party-preferences):
[friendly fire](#friendly-fire),
[shared time and shared weather](#shared-weather-and-time),
[shared enemies](shared-enemies.md#sharing),
[enemy health](shared-enemies.md#health-scaling), and
[shared mechanisms](shared-mechanisms.md).

- **Preferences:** the leader's client keeps them in
  [`[PartyPreferences]`](configuration.md#partypreferences), which also holds
  their defaults. Each change in the party preferences window saves that one
  setting, so a setting the server overrides, such as friendly fire where it is
  forbidden, keeps its preference.
- **A new party:** every `PartyRequest` carries the sender's preferences
  (`PartySync`, `GetPreferredSettings`), and the party an invitation forms
  starts with that invitation's. The server drops them when the sender is in a
  party already. They travel with the invitation rather than as `PartySettings`
  once the party exists, since members would act on other settings until those
  arrived: hold their hostile actors, or move their clocks, which do not move
  back.
- **A change:** `PartySync::SetFriendlyFire`, `SetSharedTime`,
  `SetSharedWeather`, `SetSharedEnemies`, `SetEnemyHealth`, and `SetSharedMechanisms` send
  `PartySettings` (`Multiplayer::PartySettings`) with all settings, the
  requested one changed and the others as the last state had them (or as last
  requested before that state's answer). The server takes it from the leader
  only, and every member gets the settings in `PartyState`
  ([Network](network.md#party)).
- A leader back in its party within `party.reconnect_seconds`, also after a
  restart of the game, finds the party's settings as they were.

## Friendly fire

Where the server allows party damage (`combat.party_damage`, default true), the
leader turns friendly fire on or off for the party from the
[party preferences window](ui-overlay.md#party-preferences)
([Party settings](#party-settings)); by default it is on. Every member gets the
setting in `PartyState.friendly_fire` (`UNAVAILABLE`, `OFF`, `ON`), so an
attacker sends nothing while it is off, but
no notice is posted; a change is logged (`Party <id> friendly fire`). It
governs harm alone: members heal each other whatever it says
([Damage](damage.md#heals)).
`PartySync::GetParty` gives the game thread the party with it for
[Damage](damage.md#capture); `View::friendlyFire` gives it to the overlay.

## Shared weather and time

Goal: party members play under the same sky and the same time of day, so a
party travels at night together and sees the same storm. Time and weather are
shared separately: while the party shares time, every member follows the
leader's game hour wherever it is; while it shares weather, every member
follows the leader's weather while both stand outdoors in the same worldspace.

Non-goals:

- The date, the timescale, or a member's sleep or wait reaching the others:
  only the leader's clock counts, and a member's clock never runs back past
  midnight or more than two hours.
- Weather between different worldspaces, or for a leader indoors: the member's
  own weather runs then.
- A notice when the leader changes a setting, as for friendly fire.

### Settings

The leader turns shared time and shared weather on or off with two switches
in the [party preferences window](ui-overlay.md#party-preferences)
([Party settings](#party-settings)); by default shared time is on and shared
weather off, since a held weather overrides the member's own region and quest
weather, which is the more intrusive of the two. Every member gets them in
`PartyState.shared_time` and `shared_weather` ([Network](network.md#party)); a
change is logged at debug (`Party <id> shared time`). Unlike friendly fire, no
server option turns them off.

### The leader

`EnvironmentSync::Sync` runs right after `PartySync::Sync` every pass
([Sync pipeline](sync-pipeline.md#frame-sequence)). While the local player
leads a party that shares time or weather, has another connected member, is
connected, and stands in a cell, it sends `PartyEnvironment`: the game hour
(`GameHour`, wrapped into `0..24`), and while outdoors in a party that shares
weather the worldspace, the
sky's current weather (`Sky::currentWeather`, the weather it is moving to
during a transition) as a form reference, unset for a dynamic weather, and the
weather's class by its lowest flag (pleasant, cloudy, rainy, snow, or none).
It sends every 5 s (`kHeartbeatSeconds`), and after at least 1 s
(`kMinimumIntervalSeconds`) when the worldspace, being outdoors, or the
weather changed, when the hour moved 0.25 h (`kJumpHours`) or more from the
last message by a wait, sleep, or load, or when a member joined or came back.
All intervals are of clamped frame time.

### A member

While the local player is in a party that shares time or weather and does
not lead it, `EnvironmentSync` takes the latest `PartyEnvironment` of the pass
(`PartySync::TakeLeaderEnvironment`) and resolves its worldspace and weather.

- **Clock**, once per message while the party shares time: from the member's hour to the leader's, a gap
  within 2 game minutes (`kDeadbandHours`) either way is left. A member ahead
  by at most 2 h (`kBackwardLimitHours`) is set back, unless that would pass
  midnight, which waits for a message after it; one further ahead, or behind,
  moves forward to the leader's hour, the next day when needed, as a wait
  would. Nothing changes while the member's sleep or wait menu is open. The
  clock follows wherever the member is, indoors and in another worldspace too.
  `SkyControl::MoveClock` writes `GameHour` alone: `Calendar::Update` (AE
  36291) sets `GameDaysPassed` from its own day count and `GameHour` every
  update and rolls the day, month, and year once `GameHour` passes 24.
- **Weather**, every pass while the party shares weather and the member
  stands in an exterior: when the
  leader's message names the member's worldspace, the member holds the
  leader's weather, or for one it does not have (a missing plugin or a
  dynamic weather) the most likely weather of the same class in its own
  current climate (`SkyControl::FindClimateWeather`, cached per climate). The
  first held weather moves in with an accelerated transition, a later one with
  the usual one. Without such a weather, outside that worldspace, or when the
  leader is indoors, the member's own weather returns. Indoors the held
  weather stays as it is until the member steps out.
- A leader not heard from for 15 s (`kStaleSeconds`), shared weather turned off,
  leaving or the end of the party, and a lost connection let the member's own
  weather return. The clock stays where it was.
- `SkyControl::HoldWeather` holds the weather as the sky's override
  (`Sky::SetWeather` with override set, which only stores the override for
  the sky's update to move to), so the member's region weather does not
  replace it. An override this plugin did not set, such as a quest
  script's, wins: the member stops holding and waits until it is released.
  `SkyControl::ReleaseWeather` releases the override only while it is the one
  held.
- The Sky's save writes the climate, the current, last, default, and override
  weathers, and the region, so a save made while holding a weather would load
  with the leader's weather until the sky's update (SE 25684, AE 26231) drops
  the override, once a change is due: 1 to 23 game hours after the last one, by
  the climate's volatility. The SKSE co-save (`PHUB`, record
  `WTHR` version 1) keeps the held weather's form ID; on `kPostLoadGame` a
  loaded sky whose override is that weather counts as held again, and the
  member's next pass keeps it while it still follows that weather or releases
  it. `kNewGame` and `kPreLoadGame` forget the held weather.
- Following and stopping are logged at info; clock moves, weather holds,
  releases, and a stale leader at debug.

## Collision

Goal: party members bump into each other as into local NPCs, so they can
stand in formation, block a doorway, and stop each other's arrows. A remote
actor and its mount are solid while their player is in the local player's
party, and every other remote actor is passed through; there is no setting.
Each pass, `SyncCoordinator` hands `PartySync::IsMember` for the peer to
`RemoteCollision::SetSolid` for its actor and mount, which takes effect on the
actor's next network placement
([Remote actor](remote-actor.md#solid-remote-actors)). Joining, leaving, a
removal, and the party ending change it on the next pass.

## Kill moves

Goal: a lethal attack lands as a hit in every member's world, so the members
see the same fight. Non-goal: showing a kill move on peers. A peer cannot
replay one: the paired idle needs both actors' graphs, a stand-in's graph
refuses the engine's events ([Animation firewall](remote-actor.md#animation-firewall)),
and enemy replay drops paired events ([Shared enemies](shared-enemies.md#replay)).
A leader's kill move on its enemy would show on members as a lone attack and
a death, and a member's kill move on a stand-in would spend the swing on a
pair the stand-in refuses, landing nothing.

While the local player is in a party, no kill move starts in its world, on or
by any actor; the attack runs as a plain swing. `PartySync` hands the
membership to `CombatIsolation::SetInParty` whenever it publishes the party
view, and the `ShouldAttackKill` condition answers 0 while it holds
([Remote actor](remote-actor.md#kill-moves)).

## Teleport

Goal: a party that is spread out gets back together without walking. Any
member moves its own player to any distant member, whatever the leader does.
Non-goals: calling a member to oneself, asking the member first, or telling it
(being in the party is consent, and its arrival is seen), and the rules of
fast travel (a cost in time, discovered places, carried weight, places that
forbid it), since quest interiors, where a party most needs it, forbid fast
travel.

- The [portal button](ui-overlay.md#party-panel) before a member's location calls
  `PartySync::Teleport`. It shows only for a connected member that is not
  [nearby](network.md#nearby-players), so a member within Nearby chat, which
  is a whole interior, cannot be teleported to.
- `PartyTeleport::FindBlock` runs every pass in a party and its result is in
  `View::teleportBlock`: `kDown` ([down](damage.md#down) or dead), `kCombat`,
  `kMounted`, or `kControls` (movement controls disabled, as in a scene). A
  member fights the leader's enemies as stand-ins that leave its own combat
  state alone, so `EnemyMirror::IsFighting`, an enemy shown here being in
  combat in the leader's world, counts as combat too. The other member's state
  does not matter, so a player can join a fight under way. Any mount blocks it,
  not only a dragon, since the engine's move leaves the mount behind
  ([assumption 3](#engine-assumptions)).
- The client does not know where a distant member is, so `Request` sends
  `PartyTeleport` and keeps one request until its `PartyDestination`, at most
  10 s. The server checks again that the two are not nearby and names no space
  otherwise, or while either is out of the world; the client then posts that
  the member cannot be reached. The block is checked again when the answer
  comes, and a block then is posted as a notice.
- The place is a form reference and a position. A cell or worldspace this game
  does not have, as with a modded location, posts its own notice and moves
  nothing.
- `PlayerTeleport::Move` calls the function behind `TESObjectREFR::MoveTo` (AE
  56626, SE 56227) with no reference, the cell or worldspace, and the member's
  position and heading. The engine moves the player at the start of the next
  frame, behind a loading screen, so everything that reacts to a door or fast
  travel works as there: the player exits and enters the server's world, and a
  member releases its [held actors](shared-enemies.md#hold).
- That is exactly where the member stood, and its stand-in is
  [solid](#collision). Once the player is there with the loading screen closed
  (`HasArrived`), `StepAside` moves it 110 units off to the first free spot,
  behind the member's heading first, turned to face it. A spot is free when
  rays at two heights reach past it without a hit (`GroundProbe::IsClear`) and
  the ground under it lies within a step of the player's. Without one the
  player stays. A player not there after 5 s of game time is logged and left
  where it is.
- A request and an arrival are forgotten when the party or the connection ends,
  a save loads, or there is no player.

## Party bot

`cmd/partybot` lets one player test parties against scripted members. Each
bot joins as a real client with a session from the admin API (`--admin`, kept
in `<user cache>/playerhub/partybot-<host>.json`), so it can only send what a
client may. `--bots` (1..10) runs that many from one process, named `--name`
(`PartyBot`) with a number from 1 when there are several; more than the
server's `max_players_per_address` need it raised.

- A bot finds its target in the admin state as the [trade bot](trade.md#trade-bot)
  does: the only other non-virtual player in the world that is not one of its
  bots, or `--target` by display name. It copies the target's space and
  appears in front of it, the bots side by side. Accepting an invitation from
  a player who is not one of its bots makes that player the target.
- `--follow` decides when a bot runs after the target: `party` (default)
  while it is in a party, `always`, or `never`. Outside a party in `party`
  mode it only jumps next to the target from another space or past 2500
  units; `never` keeps it where it is, to [teleport](#teleport) to it. The first bot keeps `--distance` (200) units and each next one
  `--spacing` (100) more, running at the target's speed or `--speed` (350).
  Its checkpoints are `GROUNDED`, so receivers put it on their own ground.
- `--auto-answer` (on) accepts an invitation at once. In a party a bot sends
  `PartyVitals` as `PartySync` does: at once after joining, then on a change
  of 5 per mille or reaching 0 or 1000, at most every 0.25 s, with a fixed
  maximum of 250 (`maximumHealth`).
- The console (`help`) drives the rest, for every bot or, with a bot's name or
  number first, one: `invite` (the target or a named player, another bot
  too; a party it forms starts with the plugin's default preferences), `withdraw`, `accept`, `decline`, `auto`, `leave`, `kick`, `say` on the
  Party channel, `health` in percent, `drain` (falls to 10 % and refills at
  15 % per second), `drop` (disconnects and connects again after the given
  seconds, to test a kept seat or its time-out), `follow`, `target`, and
  `status`. A party state, with its friendly fire, and a party chat line every
  bot receives are printed once; a refresh that changes nothing the line shows,
  as for a member's new location, is not printed.
- `ff on|off` sets the party's friendly fire as its leader. `hit [name] <share>
  [melee|bash|arrow|spell|heal] [power] [poison]` sends a
  [`Hit`](network.md#hits) to the target or a named member, the share in
  reference healths (0.2 is a fifth), with a
  sequence per connection; a `spell` hit carries the share as one instant
  `FIRE` effect and a `heal` as one instant `HEALTH` effect, and neither takes
  `power`. `poison`, on a melee hit or arrow, adds a player-made poison item of
  `AlchParalysis` (5 s) and `AlchDamageStaminaRavage` (50), which the victim
  casts natively ([Weapon items](damage.md#weapon-items)). A hit the bot
  receives is printed with its attacker, kind, shares, effects, flags, items,
  stagger, and age.
  A bot is placed only while it follows a target in the world, so its hits pass
  the server's checks only then.
- `share time|weather|enemies on|off` sets the party's shared time, weather,
  or enemies ([Shared weather and time](#shared-weather-and-time),
  [Shared enemies](shared-enemies.md#sharing)) as its leader, and `enemies
  health <percent>` its enemy health
  ([Health scaling](shared-enemies.md#health-scaling)).
  `sky <hour> [weather] [class]` makes a leading bot send
  `PartyEnvironment` with that hour every 5 s while the party shares either, the
  hour running at timescale 20, and while the party shares weather and the bot
  is outdoors (in the target's worldspace) a `Skyrim.esm` weather by hex form
  ID and its class; `sky off`
  stops. A bot in another's party prints the leader's weather and time when its
  place or weather changes, and `status` shows both.
- `destroy <id> [health] [plugin]` sends an
  [`ObjectDestruction`](network.md#party) for the placed reference with that
  hex form ID in the plugin (`Skyrim.esm` by default) at that health per mille
  (0, destroyed, by default), to test the receiving side alone; it passes the
  server's checks only while the bot is placed. A destruction the bot receives
  is printed with its sender, object, and health.
- `share doors on|off` sets the party's [shared
  mechanisms](shared-mechanisms.md) as its leader. `use <id> [open|closed]
  [unlocked] [settled] [<script>=<state>...] [plugin]` sends a
  [`MechanismState`](network.md#party) for a placed reference, named as for
  `destroy`: a door with the state it ends in, a lock alone with `unlocked`, a
  puzzle piece with its script's state before the use, or with `settled` the
  state it ended in. A received one is printed with its sender and fields.
- `enemies <n>` (0..64) makes a leading bot a scripted shared-enemy leader, to
  test the member side alone; its party must share enemies, as a new one does.
  By turns its enemies are `EncBandit01Melee1HTankNordM` in iron gear,
  `EncWolf`, a base and race from `PartyBotEnemies.esp`, which no player has,
  `EncDragon01Fire`, and a `TrollRace` and an iron-geared `NordRace` enemy whose
  bases are from that plugin, so members show the third and the last two as for
  a [missing base](shared-enemies.md#missing-base). IDs are `0xFF…`, like
  references created at run time, so no member hides a reference of its own.
  They patrol rings around the bot, run at the target while it is a party member
  (`target` another bot to fight it), and attack it. The dragon instead circles
  2500 units out and 1200 up, lands beside the target, or beside the bot without
  one, bites it for 12 s, and takes off again, with the fly states and flight
  events of a vanilla dragon, and the target it fights as its `look_target`. Each attack sends graph events the vanilla graph
  accepts and a `Hit` of a tenth of the reference health with
  `attacker_enemy_id`. The bot sends the roster at each audience epoch,
  `SharedActorStates` every tick (every 0.5 s while paused), and
  `SharedActorActions` after each batch. A member's hit takes its share of
  health, divided by the party's enemy health factor; a stagger or power attack
  staggers any but the dragon, and health 0 sets `DEAD`. A corpse is replaced by
  a new enemy after 20 s. `enemies attack|hits|pause on|off` switch the attacks,
  their hits, and the `paused` flag; while paused, enemies freeze and members'
  hits are dropped. A member bot prints its enemy scope and, on a roster or
  pause change, the leader's roster with its rates; `hit enemy <share> [kind]
  [power]` hits the leader's nearest live enemy.
- `companions <n>` (0..16) gives a bot scripted
  [companions](companions.md), by turns `EncAtronachFlame`, `EncSummonFamiliar`,
  and `HousecarlWhiterun`, which follow the bot. `companions attack on|off` makes
  them run at the leader's nearest enemy and hit it with
  `attacker_companion_id`; an enemy's hit takes its share of their health, is
  printed, and kills them at 0. A bot also prints the companions of the members
  whose scope it is in.
- A bot reconnects 5 s after losing its connection, except after a close that
  would refuse it again or take its session from a new holder (protocol
  mismatch, name taken or invalid, replaced, banned, kicked).

## Engine assumptions

1. A player's maximum health is `GetPermanentActorValue(kHealth)` plus
   `GetActorValueModifier(kTemporary, kHealth)`, so fortify effects count.
   Not checked in the disassembly or in game.
2. SKSE calls the serialization save callback on the main thread, and the load
   callbacks before `kPostLoadGame`. A save off the main thread records
   nothing, and its load keeps the leader's weather as the override until the
   sky's next change is due.
3. `TESObjectREFR::MoveTo` on the player only stores a target
   (`PLAYER_TARGET_LOC`), which the call `MainLoopHook` wraps (ID 40438) moves
   it to. Without a map marker that path moves the player alone, not its mount.
4. The arrival (ID 40744) lifts the player onto the landscape and then steps it
   down until it stands or swims, up to 100 steps of 0.16 s with the fall
   height reset at each, so a member in the air, on a dragon, or on ground of
   another height is safe to teleport to.
5. The player's followers come along, as after fast travel. Not checked in the
   disassembly or in game.

## Acceptance criteria

1. A player invites another from the player menu; the other sees the prompt
   with the inviter's name, accepts with the accept key, and each sees a
   panel with the other's name, the inviter's marked as leader.
2. A member who is not the leader invites a third player into the same
   party. With five members and invitations counted, another invitation is
   refused because the party is full.
3. A member who loses health shows a shorter bar on every nearby member's
   panel within about half a second.
4. Each member's level stands at the end of its name line and its race's mark
   before it on the panel at any distance, and a level-up shows on the other members'
   panels.
5. A member leaving or removed disappears from every panel; the removed
   member is told. When one member would be left, the party ends for it too.
6. The leader leaving ends the party for everyone.
7. A member whose game disconnects shows as offline to the others and is back
   in the party, with its health, when it reconnects within a minute; after a
   minute it is gone, and a leader gone that long ends the party.
8. An unanswered invitation expires after 30 s for both players; a declined
   one tells the inviter; a withdrawn one closes the prompt.
9. A player who vanished the inviter never sees the invitation.
10. A Party chat line reaches every connected member and no one else.
11. With the chat open, a member's name in the panel has its role mark,
    whispers the member on a click, and opens its player menu on a right
    click, as in the chat's player list. The player menu has no party item
    for a member.
12. With the chat open, the leader's panel shows a close icon on each
    member's row, an offline member's too, and a click on it removes that
    member; a member who does not lead sees no icon.
13. With the chat open, the leader's panel shows a preferences button and a
    disband button side by side; the first opens the party preferences window
    ([UI overlay](ui-overlay.md#party-preferences)), and disbanding ends the
    party for everyone;
    a member's panel shows only a leave button, which takes that member out.
14. On a server that allows party damage, the leader's party preferences window
    has a friendly fire switch, on by default; turning it off stops members'
    hits from landing but not their heals
    ([Damage](damage.md#acceptance-criteria)). A member sees
    no switch and no notice. On a server that forbids it, no switch shows.
15. A member's actor and mount block the local player, stop the player's
    arrows, and are blocked by a walking NPC; a player outside the party,
    and a member after leaving or being removed, is walked through.
16. The leader's party preferences window has a shared time switch, on by
    default. With it on, a member joining at another hour has the leader's hour within
    a few seconds; the leader sleeping 8 hours moves every member's clock 8
    hours on; a member 30 minutes ahead is set back. With it off, no member's
    clock moves.
17. The leader's party preferences window has a shared weather switch, off by
    default. With it on and both outdoors in the same worldspace, a member sees
    the leader's weather and its changes; with the leader indoors, in another
    worldspace, or the switch off, the member's own weather returns. A member
    without the leader's weather mod gets a vanilla weather of the same kind.
    Either switch works without the other.
18. A member who leaves the party keeps the hour, and its own weather returns.
    A member who saves while holding the leader's weather and loads that save
    outside a party gets its own weather back too.
19. In a party, a lethal melee attack by the local player or by a local
    actor, on any actor, lands as a hit and never starts a kill move; outside
    a party kill moves play as in vanilla.
20. With the chat open, a member in another location, or in the same worldspace
    beyond `chat.nearby_radius`, has a portal button before its location, and
    a nearby or offline member's does not. A click brings the player beside
    the member, facing it, indoors and outdoors, and the member gets no notice.
    In combat, down, or riding, the button is dimmed, says why, and does
    nothing.
21. Teleporting to a member in a location the player's game does not have, or
    in a loading screen, posts a notice and moves nothing.
22. A member in another location, or in the same worldspace beyond
    `chat.nearby_radius`, shows its location's name on the panel instead of its
    health bar, with the chat open or closed, and the name follows it through
    a door. In a loading screen it shows as out of the world, and in a location
    the player's game does not have as unknown. Back nearby, the bar returns.
    A disconnected member shows the empty bar.
23. A setting the leader changes in the party preferences window holds for the
    next party it forms, also after a restart of the game, from the moment the
    party forms: with shared time saved off, a joining member's clock does not
    move.
    A player who joins that leader's party and later forms one of its own
    starts with its own saved settings.

## Known limitations

- The portal button and the location in the panel follow the server's nearby
  players, which lag up to about 1.2 s ([Network](network.md#nearby-players)),
  and the panel copies them every 0.5 s, so they can stay or show for up to
  about 1.7 s as two members part or meet, such as after a teleport or a door
  both went through; the server refuses a teleport requested then. Accepted
  to keep one nearby scan for the panel and the player list.
- Teleporting skips what the way there would trigger, such as a quest's trigger
  boxes and scenes.
- A bleedout kill move (`KillMoveBleedOutRoot`), which needs no
  `ShouldAttackKill`, can still finish an actor in bleedout that is not
  essential, which in vanilla only a protected NPC is
  ([Remote actor](remote-actor.md#kill-moves)).
- A member's solid actor sets off local traps, pressure plates, and trigger
  volumes and pushes clutter, so it can change the other members' worlds
  ([Remote actor](remote-actor.md#known-limitations)).

- A trade invitation and a party invitation share the answer keys, so the
  party prompt waits while a trade is under way, its seconds still counting
  ([UI overlay](ui-overlay.md#party-prompt)).
- A paused game sends no health, so its bar holds its last value.
- A request refused before the server sees it, by a dropped message, keeps
  its name waiting up to 10 s, and a refusal in that time names the wrong
  player.
- Two players who vanished one another can still share a party that a third
  member invited both into; the party lists them to each other.
- The client's invitation seconds count from its arrival with the server's
  default `party.invite_seconds`; a server configured otherwise expires the
  invitation at its own time.
- A member who sleeps or waits past 2 hours is moved on to the leader's hour
  the next day, so its world gains up to a day: needs, timers, and respawns
  count it.
- A member's clock jump skips what a wait would simulate, such as health
  regeneration over the hours.
- A save loaded without PlayerHub keeps the leader's weather it was saved with,
  in every region, until the sky's next change is due.
- Members with different timescales drift between messages and are pulled back
  in small steps every 5 s.
