# Interest and Delivery

## Scope

This system decides which peers each client receives and delivers them in an
order the client can rely on. It owns the hub goroutine that applies every
accepted message, subscriptions, the per-pair record of presentation revisions,
and the per-recipient outbox that batches checkpoints. Wire messages and
validation are in [Network](network.md); how a client applies them is in
[Sync pipeline](sync-pipeline.md#receive-state). Nearby chat uses the same
spaces and horizontal distance without subscriptions
([Network](network.md#chat), [nearby players](network.md#nearby-players)).
Voice follows the subscriptions within a radius
([Voice listeners](#voice-listeners)).

## Components

| Module | Responsibility |
| --- | --- |
| `interest.Rules` | Decides one (viewer, target) pair: space, exclusions, enter and leave radius, time in view |
| `interest.Grid` | Placed players by space and square cell of the leave radius |
| `interest.Hidden`, `interest.Pairs` | The admin exclusion rules |
| `hub.Hub` | All world state; subscriptions; turns accepted messages into outbox traffic. Methods run on one goroutine and take an injectable clock |
| `hub.Loop` | Runs a hub: submitted work in order, a tick per send phase, and the interest pass at `interest.update_hz`; measures its working time for [metrics](metrics.md#recording) |
| `delivery.Outbox` | One recipient's pending traffic: latest-wins checkpoints, ordered messages, latest-wins presentation; rate classes, the budget's choice of checkpoints, per-peer pose references |
| `voice.Relay`, `voice.Endpoint` | Forwards a speaker's frames to the listeners the hub sets ([Voice listeners](#voice-listeners)) |
| `delivery.Budget` | The uplink shared by every recipient |
| `delivery.Batch` | One drain of an outbox, written as WebSocket messages |
| `session` writer | Waits for its outbox, drains it, and writes |

Connections, replays, and in-server bots enter through the same hub methods
(`Connect`, `Handle`, `Disconnect`), so replayed players follow every rule here.

## Subscriptions

- A player is placed once it is in the world and has a context and a
  checkpoint ([Network](network.md#checkpoint-and-context)). Only placed
  viewers and placed targets are compared; an unplaced viewer receives nobody.
- A recipient is a connection with an outbox; replays and bots receive nothing
  but are seen like any peer.
- The rules for a pair, in order:
  1. Different coordinate spaces never see each other. A worldspace compares
     by its form reference and an interior by its cell's, plugin names without
     case (`interest.Space`, recomputed when the context changes;
     [Network](network.md#form-references)).
  2. Exclusions: a player hidden by an admin is seen by nobody (it still sees
     others), an excluded directed pair never sees, and a viewer never sees a
     session it vanished (`interest.Vanished`, from `View.Vanished`, matched
     against the target's `View.Session`;
     [Network](network.md#vanish)). Only the vanish follows a session across
     its connections; the admin rules are keyed by slot.
  3. Distance is horizontal (x, y), since Skyrim loads cells as a horizontal
     grid. A target enters within `interest.enter_radius` (8192) and leaves
     beyond `interest.leave_radius` (9830), but not before
     `interest.min_dwell_seconds` (1) in view, so it does not flap at the edge.
     A client may ask for a smaller radius in `Hello.view_radius`
     (`[Advanced] ViewRadius`), clamped to `interest.minimum_view_radius`
     (1024) and the server's enter radius; its leave radius keeps the server's
     ratio.
  4. The cap: a viewer receives at most `interest.max_visible` (64) peers,
     nearest first. A peer in view keeps its place unless a candidate is
     `interest.cap_hysteresis` (1024) nearer, and one within its minimum time
     in view is never evicted (evictions leave with `OUT_OF_RANGE`). The
     periodic pass ranks; an event that would overfill a view waits for it.
- Rules 1 and 2 take effect at once, whatever the time in view. Distance is
  applied by the periodic pass at `interest.update_hz` (5), which reevaluates
  each placed viewer against the players in the 3×3 grid cells around it; the
  cell size is the leave radius, so every pair within it is found.
- Events evaluate the affected pairs at once: a player becoming placed, hiding
  or showing a player, adding or lifting an exclusion, and a `Vanish`. A lifted
  vanish that finds the view full waits for the pass, as any newcomer does.
- A checkpoint moves the player's view (`Space`, `X`, `Y`) in place; its slot,
  session, radius, and vanished sessions are set on connect and by the hello.
- A context that changes the space unplaces the player until its next
  checkpoint, since the stored position belongs to the old space: its
  subscribers get `PeerLeave(OUT_OF_RANGE)`, its own subscriptions end with
  `VIEWER_UNPLACED`, and the next checkpoint places it in the new space.
  Sequences still have to rise across the gap.
- A player's `Exit` ends every subscription to it with `EXITED` and every
  subscription it has with `VIEWER_UNPLACED`.
- A peer's disconnect sends `PeerLeave(DISCONNECTED)` to every recipient that
  receives it or holds its presentation, which forgets its record of it, and
  drops its exclusions.

## Ordering

1. `Welcome` is the first message a client receives.
2. `PeerEnter` precedes everything else about a peer and carries, in order,
   the peer's appearance and equipment (only when newer than the recipient's
   record), context, and stored checkpoint. The peer's effects, when newer
   than the recipient's record, follow it as a `PeerEffects` queued like a
   replacement ([Network](network.md#server-messages)). A paused game
   publishes nothing, and the stored checkpoint still places the peer at once.
3. An ordered message about a peer (`PeerContext`, `PeerAction`, `PeerLeave`)
   is never overtaken by, and never overtakes, that peer's checkpoints. Before
   one is queued, the hub hands the peer's undistributed checkpoint to its
   subscribers' outboxes, and the outbox moves the peer's pending checkpoint
   into the ordered stream in front of it; `PeerLeave` discards it instead.
4. An action is preceded by the checkpoint it is anchored to: when the
   recipient's newest queued sequence for the peer is below the action's
   `checkpoint_sequence`, the peer's current checkpoint is queued in front of
   it. The client holds an attack or idle until its played checkpoint reaches
   it ([Combat presentation](combat-presentation.md#action-stream)).
5. `PeerLeave` resets the peer's action stream on the client, so the next
   action after a new `PeerEnter` starts a new boundary.
6. Appearance, equipment, and effects are latest-wins per (recipient, peer): a newer one
   drops the unsent one and is queued at the end, keeping the true order.
7. Chat, results, roster and local player changes, inspections, and trade and party messages are
   ordered with everything else in the outbox, so a player receives the
   other player's report before its acceptance and both before a commit
   ([Trade](trade.md#commit)).
8. An owner's [shared actors](shared-actors.md), a party leader's enemies or a
   member's companions, reach each member in its scope on the member's global
   stream, outside interest: `SharedActorScope` first, then every
   `SharedActorInfo` of the epoch, then the owner's messages as they arrive.
   `SharedActorInfo`, `SharedActorRemove`, and `SharedActorActions` keep their
   order; `SharedActorStates` is latest-wins per (member, owner, kind)
   (`delivery.ReplaceEnemyStates`, `ReplaceCompanionStates`): a newer batch
   drops one still queued and goes to the end, so actions may arrive before any
   states as new as they are. A member still receives an owner's sample times of
   a kind oldest first. The owner sends states at most every 0.05 s and actions
   after each batch; the server allows 25 batches of each per second, burst 40
   ([Network](network.md#shared-actors)).

## Records per pair

For each recipient the hub records the appearance, equipment, and effects
revision it has sent of each peer, subscribed now or not. `PeerEnter` and the
`PeerEffects` after it include them only when newer, matching the client, which
keeps presentation until `PeerLeave(DISCONNECTED)`. The record is dropped on
that leave and when the recipient disconnects.

## Rate classes and idle suppression

- A peer farther than `interest.near_distance` (4096) is written to the viewer
  at most `interest.far_rate_hz` (10) times a second; nearer peers get every
  checkpoint. The periodic pass sets each pair's class
  (`Outbox.SetClass`). A far peer's newer checkpoint waits in the outbox until
  due and is never lost; the writer's timer fires one send interval after the
  due time, so the recipient's phase usually carries it. An ordered message
  about the peer still takes its pending checkpoint along at once.
- A checkpoint equal to the last one distributed except for sequence and time
  is not distributed, so an idle player costs nothing on the wire. Positions
  compare rounded to whole units (`sameSample`), so sub-unit drift does not
  count; the skeleton pose compares byte for byte, so a player standing in a
  pose window streams its breathing. The stored checkpoint still advances, so
  `PeerEnter` and action anchors carry the newest. The checkpoint after a
  context change is always distributed, since clients apply a context with
  the next checkpoint.

## Skeleton poses

A posed peer, one whose stored checkpoint carries a
[skeleton pose](network.md#skeleton-pose-encoding), costs about four times the
bytes of a plain one with the pose sent as a [change](network.md#pose-changes),
eight with a whole pose. So each recipient is sent the poses of at most its
`interest.max_posed` (32) nearest posed subscribed peers within
`interest.near_distance` (4096); other subscribers get the checkpoint without
the pose, which their client reproduces from the graph
([Remote actor](remote-actor.md#receiver)). Far peers are written at the far
rate, where poses interpolated over 0.1 s were off by 9–10° in the trunk and
limbs at the 95th percentile on recorded climbs and paragliding, so they show
the vanilla reproduction instead.

- `world.Player` holds each posed checkpoint as two `wire.Entry` values,
  `Entry` with the pose and its [face](network.md#face-weights) and
  `PlainEntry` without either (`wire.WithoutSkeleton`); a
  plain checkpoint has one, shared by both. `distribute`, the checkpoint in
  front of an action, and `PeerEnter` pick by the pair's `subscription.pose`.
  `PeerEnter` always carries the checkpoint without the pose; poses follow from
  the subscription's first ranking.
- A posed `wire.Entry` keeps its fields encoded and its decoded pose
  (`wire.Pose`: a `wire.SkeletonPose` and an optional `wire.FacePose`, shared
  and immutable), and is encoded per recipient when the outbox drains it, the
  skeleton pose and face each as a change from the ones last written to that
  recipient (`Outbox.poses`). `Drain` encodes ordered items in order, dropping
  a peer's reference at its `PeerEnter` or `PeerLeave`, then the latest-wins
  entries. A latest-wins entry sets the reference only when written, so one the
  budget holds back is re-encoded from the reference then current, and a
  replaced entry is never a reference. Encodings live in the
  `delivery.Batch`'s scratch buffer until written.
- `Hub.assignPoses` ranks a recipient's posed subscribed peers by horizontal
  distance, scaling a peer already sent poses by `poseSlotHysteresis` (0.8) so
  peers at similar distances do not trade places and one at the edge keeps
  poses up to 5120 units, drops those beyond the near distance, and sets
  `pose` for the nearest `max_posed`. It runs at the end of each periodic pass,
  at once for every subscriber of a peer whose checkpoint starts or stops
  carrying a pose, and when an event subscribes the recipient to a posed peer.
  `0` sends no poses.
- A pair whose `pose` changes switches with the next distributed checkpoint;
  one already waiting in the outbox keeps its encoding.

## Budget

Optional (`budget.enabled`), for an uplink that cannot carry the unbudgeted
traffic, such as a 50 Mbit/s upload. The router's upload buffer must never be
what limits the rate, or every player's latency rises.

- The server sends at most 80% of `budget.uplink_bytes_per_second` (default
  6250000, 50 Mbit/s): a global token bucket with 0.1 s of burst. The rest is
  left for TCP acknowledgements, retransmits, and pings.
- Each recipient's share is the global rate divided by the connected
  recipients, capped by `budget.per_recipient_bytes_per_second` (0, no cap),
  with 0.2 s of burst. What an idle recipient does not use stays in the global
  bucket for the others.
- Every drain charges its ordered messages, which are always sent, to both,
  and 60 bytes per WebSocket message for IP, TCP, and WebSocket headers. The
  latest-wins checkpoints then go in order of priority until the allowance is
  spent: waiting time, starting at 0.025 s, times the pair's
  weight, which is 1 within 1024 units and falls as 1024 / distance, in
  eighths, to 1/8. A checkpoint that does not fit waits with its waiting time,
  so every peer is eventually sent; the writer retries after 25 ms.
- New subscriptions are spread: a viewer gets at most
  `budget.enters_per_second` (20) new peers per second, nearest first, so
  entering a crowd does not send dozens of appearances in one burst.

## Batching

- A checkpoint accepted by the hub is encoded once as a `PeerStates` entry
  (`wire.NewEntry`; a posed one per recipient, [above](#skeleton-poses)) and
  marked changed. Each send interval
  (`send_rate_hz`, default 20) is split into phases of about 5 ms
  (`sendPhaseSeconds`; 10 at 20 Hz, one at 200 Hz and above), and the loop
  ticks once per phase. Every tick sets each changed sender's entry in its
  subscribers' outboxes, replacing an unsent older one.
- Each recipient gets the phase with the fewest recipients when it connects and
  keeps it. A tick signals only the touched outboxes of its phase. Waking every
  writer on one tick would send egress in one burst per interval, which queues
  in the router's upload buffer and delays every player's traffic, pings
  included, even below the link's rate ([Measurements](#measurements)).
- The writer drains the outbox and writes consecutive ordered entries as one
  `PeerStates`, every other ordered message as its own WebSocket message, and
  the remaining latest-wins entries as one final `PeerStates`. A batch is the
  entries' bytes behind one header, so an entry without a pose is encoded once
  for all recipients.
- Ordered messages wake the writer at once and take every pending
  checkpoint along; otherwise checkpoints wait for the recipient's phase, so
  batching adds at most one send interval of delay. The ticker drops missed
  ticks instead of bursting after a stall; a dropped tick shifts the phases
  that follow but skips none.
- At 20 Hz the send interval matches the source's publishing rate, so some
  batches carry no checkpoint of a sender and the next only the newer of two;
  the [checkpoint playout](sync-pipeline.md#checkpoint-playout) absorbs this.
  40 Hz halves the batching delay at twice the batch count.
- A write that takes longer than `liveness.timeout_seconds` closes the
  connection. While a slow client writes, its outbox keeps only the newest
  checkpoint per peer; ordered messages accumulate until
  `limits.ordered_backlog`, which closes the connection with status 4002.

## Voice listeners

A speaker's voice reaches the clients that receive it as a peer within
`voice.radius` (3072, horizontal): `Hub.updateVoiceTargets` gives the speaker's
`voice.Endpoint` its subscribers with a voice endpoint within the radius
(`SetTargets`) when the set changes. A listener therefore always has the
speaker's character to place the voice at, and space, exclusions, hiding,
vanishing (one-way), and the visible cap apply to voice too. An unplaced
speaker has no listeners.

- The interest pass recomputes every speaker. A subscription that starts or
  ends, an exit, an unplacing context, and a disconnect mark the speaker
  (`Hub.markVoice`) for the next tick, so a vanished or departed listener stops
  hearing within a send phase.
- The relay reads each speaker's listeners as an atomically swapped slice and
  forwards on the UDP reader goroutine that read the frame (one per CPU), never
  on the hub's.
- Each listener whose address the relay knows gets the frame encrypted under
  its own key; one that has sent no authentic datagram yet gets nothing
  ([Network](network.md#voice)). Voice never passes through an outbox, so it
  neither counts towards `limits.ordered_backlog` nor spends the send budget.

## Admin controls

`PUT /api/players/{id}/hidden {hidden}` hides or shows a player;
`POST /api/exclusions` and `DELETE /api/exclusions` with `{viewerId, targetId}`
add or lift a directed exclusion. Both apply at once and last until the
player disconnects, keyed by slot, not session. The admin state lists each player's `visible` peers, `hidden`, `bytesPerSecond`
written to it, and `replacedPerSecond` (checkpoints replaced before they were
written, a sign of a slow link), and every exclusion.

## Measurements

Measured with `cmd/loadgen` on a 4-core host shared with the load generator,
with whole-unit positions; quarter units add about 4% to each relayed entry
([Network](network.md#checkpoint-and-context)). Latency runs from a
checkpoint sent to a peer receiving it. 500 bots connected within 2 s without
a failed bot or a server warning.

250 walking bots at 20 Hz; the dense layout relayed 1.24M entries/s:

| Scenario | Spread | Server CPU | Egress | p50 / p99 |
| --- | --- | --- | --- | --- |
| Sparse | ±100000 | 27% | 0.22 MB/s | 14 / 26 ms |
| Dense, all within one radius, no cap | ±3000 | 63–71% | 34 MB/s | 22 / 42 ms |
| Churn, 2000 units/s | ±20000 | 40% | 5 MB/s | 18 / 31 ms |

With the defaults (cap 64, far peers at 10 Hz) and idle suppression, "near
p99" counting only peers within 4096 units:

| Scenario | Spread | Server CPU | Egress | p50 / p99, near p99 |
| --- | --- | --- | --- | --- |
| Dense, all moving | ±3000 | 56% | 9.0 MB/s | 16 / 36 ms, 35 ms |
| Dense, 54% of bots idle | ±3000 | 50% | 4.1 MB/s | 18 / 31 ms, 31 ms |
| Wide, 54% idle | ±12000 | 48% | 2.4 MB/s | 21 / 58 ms, 34 ms |

With the cap and far rate off, idle suppression alone took the dense layout
with 54% idle bots from 34 to 15.7 MB/s. A far peer's latency includes its
deliberate hold of up to 100 ms.

With the budget for a 50 Mbit/s uplink (`budget.enabled`, 6250000 bytes/s),
all bots moving, "near" within 1024 units, and "gap" the longest time a
visible peer went without an update:

| Scenario | Cap | Server CPU | Egress | p50 / p99, near p99 | Gap p99 / max |
| --- | --- | --- | --- | --- | --- |
| Dense ±3000 | 64 | 68% | 4.45 MB/s | 27 / 68 ms, 68 ms | 274 / 576 ms |
| Dense ±3000 | 32 | 59% | 4.37 MB/s | 21 / 54 ms, 54 ms | 102 / 178 ms |
| Wide ±12000 | 64 | 64% | 4.35 MB/s | 27 / 57 ms, 52 ms | 223 / 327 ms |
| Dense ±3000, no cap or far rate | none | 104% | 4.89 MB/s | 36 / 80 ms | 602 ms / 1.2 s |

Egress stays under the 5 MB/s the budget allows. With 64 peers in view, the
nearest peers' p99 misses 60 ms by 8 ms because the budget is below demand; a
cap of 32 meets it.

Send phases were measured with 100 bots replaying the recording
`20261013-193225-f4d31e` over loopback with the 50 Mbit/s budget (cap 32),
bucketing the bots' received bytes per millisecond and feeding them through a
simulated FIFO uplink sized for each load:

| Ticks per interval | Peak 1 ms | Queue delay at 70% load, mean / p99 | At 85% | Entry p50 / p99 | Server CPU |
| --- | --- | --- | --- | --- | --- |
| 1 | 54× mean | 11.3 / 35.5 ms | 17.1 / 44.4 ms | 25 / 51 ms | 11% |
| 10 phases | 29× mean | 1.9 / 13.6 ms | 3.7 / 19.2 ms | 20 / 49 ms | 11% |

Egress was 1.7 MB/s in both. A probe connection answering `Ping` stayed near
0.1 ms throughout, so the server's reply path adds nothing; the gain is in the
bytes queued ahead of other traffic on a real uplink, which was not measured.

## Engine assumptions

1. A remote actor within 9830 units of the local player in the same worldspace
   stands in a loaded cell, so it can be spawned (`ActorSpawner::IsSpawnLocationLoaded`).
   A smaller `uGridsToLoad` than the default 5 may leave actors at the edge
   unplaceable until they come closer.

## Acceptance criteria

1. A peer that enters is shown with its look and position before anything else
   about it arrives, including when its game is paused.
2. Attacks play in order and are never held back by a checkpoint that did not
   arrive, including after a peer walks out of range and back.
3. A client that stops reading costs the server bounded memory and is
   disconnected.
4. A peer walking out of range despawns and respawns when it returns, without
   flapping at the edge; an excluded or hidden peer disappears at once.
5. A client receives skeleton poses only of its nearest `max_posed` posed peers
   within the near distance, and one that starts posing among them is shown
   posed from its first posed checkpoint.
6. Poses sent as changes show the same as whole ones, also after the peer
   leaves range and returns, after either player reconnects, and while the
   budget holds checkpoints back.

## Known limitations

- The budget counts WebSocket payload plus an estimated 60 bytes of headers
  per message; TLS adds about 22 bytes more per record.
- Idle suppression compares the pose, so a posed peer standing still sends its
  unchanged plain checkpoint to recipients not sent its pose
  ([Skeleton poses](#skeleton-poses)).
- Exclusions and hiding are keyed by slot and last only for a connection;
  product rules such as block lists, parties, or instances would key them by
  session.
