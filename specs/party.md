# Party

## Status

Not built on Windows and not run in game, server side aside. Engine
assumption 1 is unchecked.

## Scope

Players group into a party of up to five. Any member, or a player in no
party, invites another connected player from the
[player menu](ui-overlay.md#player-menu); the other accepts from a prompt.
The player whose invitation formed the party leads it until it ends. Members
see each other's names, races, and levels, the leader, who is disconnected, and each member's
health in the [party panel](ui-overlay.md#party-panel), and talk on the
Party [chat](ui-overlay.md#chat) channel, whatever the distance between them.

This system owns the party's membership and its rules: invitations, the
leader, joining, leaving, removing a member, the seat a disconnected member
keeps, ending the party, and each member's health. The server holds the
party and relays it; each client mirrors the server's state in `PartySync`
and posts [notices](#notices). The messages and their validation are in
[Network](network.md#party); the prompt, panel, menu items, and
the channel's controls are in [UI overlay](ui-overlay.md#party-panel).

The party is scaffolding for later shared play. Outside
[friendly fire](#friendly-fire), which lets members damage each other through
[Damage](damage.md), a [ragdoll down](damage.md#down) in place of every death
while in a party, and [collision](#collision) between members, it changes
nothing in a player's world.

Goal: a player can form a party with up to four other connected players, see
who is in it, who leads it, and who is away, see each member's health, talk
to the members, leave it, or as the leader remove a member, and keep its
place through a short disconnect.

Non-goals:

- Handing the lead to another member, by the leader or when it leaves: the
  leader leaving, or staying away past the reconnect time, ends the party.
- A party that survives a server restart, or a reconnect after
  `party.reconnect_seconds`.
- A notice to members when the leader changes friendly fire.
- Shared quests, experience, loot, or enemies; a party marker on the map or
  the compass; nameplates marked by party; magicka, stamina, or place in the
  panel.

## Components

| Module | Responsibility |
| --- | --- |
| `server/internal/hub/party.go` | Parties, seats by session, invitations: requests, answers, withdrawals, leaving, kicks, health, ending a party, disconnects, reconnects, expiry, party chat recipients |
| `server/internal/validate/party.go` | The client messages' fields, `MaximumPartyMembers`, `MaximumPartyHealth` |
| `src/protocol/PartyState.h` | Plain party values: invitations, closes, the state, vitals, the member limit |
| `sync/party/PartySync` | The local mirror of the party, invitations sent and received, requests waiting for an answer, notices, publishing the local player's health, the `View` the overlay draws, membership by peer slot (`IsMember`) |
| `actor/ActorHealth` | The local player's maximum health and its health per mille of it; a stand-in's health and maximum held ([Damage](damage.md#member-health)) |
| `ui/party/PartyPrompt` | The invitation prompt ([UI overlay](ui-overlay.md#party-prompt)) |
| `ui/party/PartyPanel` | The members and their health on screen ([UI overlay](ui-overlay.md#party-panel)) |
| `ui/party/RacePortrait` | A member's race mark at the start of its panel row ([UI overlay](ui-overlay.md#party-panel)) |
| `ui/party/PartyPosition` | The panel's place on screen and the drag that moves it ([UI overlay](ui-overlay.md#party-panel-position)) |
| `ui/party/PartyManage` | The buttons in the panel framed for the open chat: manage, for the leader, and leave or disband ([UI overlay](ui-overlay.md#party-panel)) |
| `ui/party/PartyManager` | The leader's party manager window that manage opens ([UI overlay](ui-overlay.md#party-manager)) |
| `server/internal/hub/combat.go` | The leader's `PartySettings` and the friendly fire each `PartyState` carries ([Friendly fire](#friendly-fire)) |
| `server/cmd/partybot` | Scripted party members ([Party bot](#party-bot)) |

## Invitation

- A client with a session sends `PartyRequest{slot}`. Any member may invite,
  and a player in no party may too. The server refuses with
  `PartyInviteClose{0, reason}` to the sender only: `UNAVAILABLE` for an
  unknown or unlisted slot, oneself, a player the sender vanished, or over
  the rate limit; `BUSY` for a player in a party, one with another
  invitation waiting for its answer, or one the sender already invited;
  `FULL` when the party's members and the invitations waiting to join it
  would pass five. Otherwise both players get `PartyInvite`. There is no
  range.
- An invitation joins the party its sender is in when it is accepted; a
  sender in no party forms one and leads it. A sender's other invitations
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
- The [panel](ui-overlay.md#party-panel) shows each member's health with
  its maximum. Besides the panel, a member's stand-in holds the member's health and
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
- The [panel](ui-overlay.md#party-panel) shows the level after each member's
  name and the race as a portrait at the row's start, whatever the distance,
  unlike the [player menu](ui-overlay.md#player-menu), which asks for the
  level when it opens.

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

## Friendly fire

Where the server allows party damage (`combat.party_damage`, default true), the
leader turns friendly fire on or off for the party from the
[party manager](ui-overlay.md#party-manager); `PartySync::SetFriendlyFire`
sends `PartySettings`, which the server takes from the leader only. A new party
starts with it on. Every member gets the setting in `PartyState.friendly_fire`
(`UNAVAILABLE`, `OFF`, `ON`), so an attacker sends nothing while it is off, but
no notice is posted; a change is logged (`Party <id> friendly fire`). It
governs harm alone: members heal each other whatever it says
([Damage](damage.md#heals)).
`PartySync::GetParty` gives the game thread the party with it for
[Damage](damage.md#capture); `View::friendlyFire` gives it to the overlay.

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
  units. The first bot keeps `--distance` (200) units and each next one
  `--spacing` (100) more, running at the target's speed or `--speed` (350).
  Its checkpoints are `GROUNDED`, so receivers put it on their own ground.
- `--auto-answer` (on) accepts an invitation at once. In a party a bot sends
  `PartyVitals` as `PartySync` does: at once after joining, then on a change
  of 5 per mille or reaching 0 or 1000, at most every 0.25 s, with a fixed
  maximum of 250 (`maximumHealth`).
- The console (`help`) drives the rest, for every bot or, with a bot's name or
  number first, one: `invite` (the target or a named player, another bot
  too), `withdraw`, `accept`, `decline`, `auto`, `leave`, `kick`, `say` on the
  Party channel, `health` in percent, `drain` (falls to 10 % and refills at
  15 % per second), `drop` (disconnects and connects again after the given
  seconds, to test a kept seat or its time-out), `follow`, `target`, and
  `status`. A party state, with its friendly fire, and a party chat line every
  bot receives are printed once.
- `ff on|off` sets the party's friendly fire as its leader. `hit [name] <share>
  [melee|bash|arrow|spell|heal] [power] [poison]` sends a
  [`Hit`](network.md#hits) to the target or a named member, the share in
  reference healths (0.2 is a fifth), with the `REFERENCE_HEALTH` basis and a
  sequence per connection; a `spell` hit carries the share as one instant
  `FIRE` effect and a `heal` as one instant `HEALTH` effect, and neither takes
  `power`. `poison`, on a melee hit or arrow, adds a player-made poison item of
  `AlchParalysis` (5 s) and `AlchDamageStaminaRavage` (50), which the victim
  casts natively ([Weapon items](damage.md#weapon-items)). A hit the bot
  receives is printed with its attacker, kind, shares, effects, flags, items,
  stagger, and age.
  A bot is placed only while it follows a target in the world, so its hits pass
  the server's checks only then.
- A bot reconnects 5 s after losing its connection, except after a close that
  would refuse it again or take its session from a new holder (protocol
  mismatch, name taken or invalid, replaced, banned, kicked).

## Engine assumptions

1. A player's maximum health is `GetPermanentActorValue(kHealth)` plus
   `GetActorValueModifier(kTemporary, kHealth)`, so fortify effects count.
   Not checked in the disassembly or in game.

## Acceptance criteria

1. A player invites another from the player menu; the other sees the prompt
   with the inviter's name, accepts with the accept key, and each sees a
   panel with the other's name, the inviter's marked as leader.
2. A member who is not the leader invites a third player into the same
   party. With five members and invitations counted, another invitation is
   refused because the party is full.
3. A member who loses health shows a shorter bar on every other member's
   panel within about half a second.
4. Each member's level stands after its name and its race's mark before it
   on the panel at any distance, and a level-up shows on the other members'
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
13. With the chat open, the leader's panel shows a manage button and a
    disband button side by side; manage opens the party manager
    ([UI overlay](ui-overlay.md#party-manager)), and disbanding ends the
    party for everyone;
    a member's panel shows only a leave button, which takes that member out.
14. On a server that allows party damage, the leader's party manager has a
    friendly fire switch, on for a new party; turning it off stops members'
    hits from landing but not their heals
    ([Damage](damage.md#acceptance-criteria)). A member sees
    no switch and no notice. On a server that forbids it, no switch shows.
15. A member's actor and mount block the local player, stop the player's
    arrows, and are blocked by a walking NPC; a player outside the party,
    and a member after leaving or being removed, is walked through.

## Known limitations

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
