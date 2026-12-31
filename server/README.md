# Skyrim Multiplayer server

Go server for the SKSE plugin: binary WebSocket with protobuf messages for
players, a REST API and event feed for the admin panel. The wire protocol and
its validation are in `../specs/network.md`; recordings, replays, and load
testing in `../specs/recording-and-replay.md`.

## Run

From this directory, with Go 1.25 or newer:

```sh
go run ./cmd/server                       # players on 0.0.0.0:14201, admin on 127.0.0.1:3001
go run ./cmd/server --listen 127.0.0.1:3100 --admin-listen 127.0.0.1:3101 --config server.toml --verbose
```

Without `--config`, the server reads `config.toml` from the working directory
if there is one, and otherwise runs on the defaults. A file named by
`--config` must exist. The log names the file that was read.

`--verbose` logs every rejected message and virtual-player detail at debug
level. A plugin built without `xmake f --server_address=...` takes
`127.0.0.1:14201` without TLS as its official server and connects to `/ws`
([Configuration](../specs/configuration.md#official-and-custom-server)).

On `listen`:

- `GET /ws` is the player WebSocket. Upgrades from web pages are refused: an
  `Origin` header must be absent or name a `ws://` or `wss://` origin, as the
  plugin's does.
- `GET /health` returns `{"status":"ok"}`.

On `voice.listen`, UDP: the voice relay's encrypted datagrams
(`../specs/voice-chat.md`). Voice travels only this way. Behind a reverse proxy
that does not carry UDP, such as Cloudflare's, set `voice.public_host` to a host
that reaches it directly; players whose datagrams do not get through have no
voice.

On `admin_listen` only:

- `/admin/` serves the built admin panel; `/api` is its API.
- `/debug/pprof/` with `--pprof`.

With `admin_password_hash` set, the API, its event feed, and pprof need a
login (see [Admin login](#admin-login)); without it, the server logs a warning
at startup and they are open to everyone who reaches `admin_listen`.

To run it in Docker, see [Docker](../README.md#docker). Each GitHub release
has a built server with the admin panel as one archive for Linux and one for
Windows; see
[Server archive](../README.md#server-archive).

## Configuration

Every key is optional. Link-dependent limits live here, so servers on
different links differ only in this file.

```toml
listen = "0.0.0.0:14201"
admin_listen = "127.0.0.1:3001"   # admin panel, API, and pprof; "" serves none of them
admin_hosts = []            # host names besides localhost and IP addresses that may reach admin_listen, e.g. ["panel.lan"]
admin_password_hash = ""    # from cmd/hashpassword; "" leaves the admin panel and API without a login
trusted_proxies = []        # e.g. ["127.0.0.1"] behind a local proxy; X-Forwarded-For or a PROXY protocol header then names the player
recordings_directory = "recordings"
admin_ui_directory = "../admin-ui/dist"
# Batches per second to each client, at most one tick of batching delay.
# Clients play checkpoints back at their sampled spacing, so 20 is smooth.
send_rate_hz = 20

[limits]
messages_per_second = 120   # per connection; exceeding it closes the connection
message_burst = 240
actions_per_second = 10     # per player; extra attacks are rejected
action_burst = 10
ordered_backlog = 4096      # unsent ordered messages before a slow client is dropped
hello_timeout_seconds = 5
max_players = 100           # connected at once; 0 is no cap; replays and bots do not count
max_players_per_address = 3 # the same from one address (IPv6 per /64); 0 is no cap
max_pending_hellos = 64     # connections still waiting for their hello; over it, upgrades answer 503
max_pending_hellos_per_address = 8  # the same from one address (IPv6 per /64); over it, 429; 0 is no cap
new_sessions_per_address_per_month = 10  # refilled over 30 days; IPv6 per /64; 0 is no limit; resuming is never limited

[liveness]
ping_interval_seconds = 5   # WebSocket pings, answered by the client's transport thread
timeout_seconds = 10

[interest]
enter_radius = 8192         # game units, horizontal
leave_radius = 9830
min_dwell_seconds = 1       # time in view before a peer can leave for range
update_hz = 5               # periodic reevaluation; hard rules apply at once
max_visible = 64            # peers per client, nearest first; 0 is no cap
max_posed = 32              # posed peers per client sent skeleton poses, nearest first; 0 sends none
cap_hysteresis = 1024       # a newcomer must be this much nearer to displace a peer in view
near_distance = 4096        # peers beyond it get far_rate_hz
far_rate_hz = 10            # 0 sends every checkpoint to every peer
minimum_view_radius = 1024  # the smallest radius a client may ask for

[budget]
enabled = false             # true for an uplink that cannot carry everything
uplink_bytes_per_second = 6250000   # the link; 80% of it is used
per_recipient_bytes_per_second = 0  # caps one client's share; 0 is an equal share only
enters_per_second = 20      # new peers per client and second, nearest first

[chat]
nearby_radius = 8192        # game units, horizontal; an interior is heard whole

[trade]
request_radius = 400        # game units, horizontal; both players for an invitation
keep_radius = 1000          # an invited or open trade closes beyond it
invite_seconds = 30         # an unanswered invitation expires

[party]
invite_seconds = 30         # an unanswered invitation expires
reconnect_seconds = 60      # a disconnected member's seat is kept this long

[combat]
party_damage = true         # false keeps friendly fire off in every party
pvp_scale = 1               # a hit's share of a reference enemy's health, times this, is the target's
pvp_exponent = 1            # below 1 compresses gaps between strong and weak hits; 1 is off
pvp_pivot = 0.1             # the share the exponent leaves unchanged
pvp_hit_cap = 1             # the largest share one hit deals, at most 10
melee_reach = 400           # game units between the players' last checkpoints, swings and bashes
arrow_reach = 10000         # the same for arrows
spell_reach = 10000         # the same for spells, staves, and shouts
reach_speed = 800           # units per second of latency and checkpoint age added to reach
melee_hits_per_second = 4   # per attacker, swings and bashes together
melee_hit_burst = 6
arrow_hits_per_second = 2
arrow_hit_burst = 3
spell_hits_per_second = 6   # a concentration spell sends one every half second per target
spell_hit_burst = 10

[enemies]
share_distance = 12288      # game units, horizontal; members within it of their leader outdoors get its enemies, and within it of any member its companions

[sessions]
database = "sessions.db"    # SQLite file of player sessions; "" keeps them in memory
lifetime_days = 30          # a session unused for this long is gone, with its display name

[metrics]
database = "metrics.db"     # SQLite file of the history the Statistics page shows; "" keeps it in memory
retention_days = 365        # connections and hourly figures older than this are deleted; minutes go after 14 days

[voice]
enabled = true              # false gives clients no voice
listen = "0.0.0.0:14201"    # UDP; the same port number as the TCP listen is fine
public_host = ""            # where clients send datagrams; "" is the host they connected to
public_port = 0             # 0 is listen's port; set it when a router forwards another one
radius = 3072               # game units, horizontal; listeners beyond it get none of a speaker's voice
packets_per_second = 60     # per speaker; a speaker sends 50; extra frames are dropped
packet_burst = 25
```

Players are identified by sessions (`../specs/network.md`, Sessions). The
session database is created on first start, with its write-ahead log next to
it. Deleting it gives every player a new session and frees every display name.
The metrics database is created the same way and copies each kept session's
creation time on first start; deleting it only clears the history
(`../specs/metrics.md`).

`config.example.toml` is a starting point for a 50 Mbit/s upload behind a
proxy on the same host: copy it to an untracked `*.toml` in this directory,
as `config.toml` to have it read without `--config`. It
listens only on loopback, so players reach the game port through the proxy; it
turns the budget on and shows 32 visible peers, which keeps the nearest peers'
p99 under 60 ms with 250 players in one crowd.

`--pprof` serves `net/http/pprof` under `/debug/pprof/` on the admin address
for profiling under loadgen.

Unknown keys are an error, so a typo does not silently keep a default.

## Admin login

Make a hash of the admin password (at least 12 characters) on any machine
with this checkout and put the line it prints into the server's
configuration. The hash holds its own random salt and the server keeps no
secret of its own, so it works on whichever server it is copied to:

```sh
go run ./cmd/hashpassword                # asks twice without echo; or pipe one line in
```

The panel then shows a login page. A login lasts 7 days from logging in and
ends at once with the panel's log-out control. Logins are kept only in memory,
so a restart, which is also how a new hash takes effect, logs everyone out. Login
attempts are limited to 5 per address, refilled at 5 a minute, and 2 a second
over all addresses, since each one runs the hash.

The password and the session cookie cross the network as sent. Reach a remote
`admin_listen` through TLS: a reverse proxy on the same host that ends TLS and
sends `X-Forwarded-Proto: https`, which makes the cookie `Secure`, with the
proxy's host name in `admin_hosts` and its address in `trusted_proxies`, so
login limits count each client's own address. An SSH tunnel works too.

`loadgen`, `tradebot`, and `partybot` log in with the password in the
`PLAYERHUB_ADMIN_PASSWORD` environment variable, read from the environment so
that it does not show in the process list.

## Tests and tools

```sh
go test ./...                             # unit and black-box WebSocket tests
go test -race ./...
go run ./cmd/loadgen --bots 250 --server-pid <pid>
go run ./cmd/tradebot --kit
go run ./cmd/partybot --bots 4
```

- `cmd/loadgen` gets its bots' sessions from the admin API (`--admin`,
  `http://127.0.0.1:3001`, logged in with `PLAYERHUB_ADMIN_PASSWORD` when the
  server has a password), which skips the per-address allowance for new
  sessions, and keeps their tokens in a file (`--sessions`, by default
  `loadgen-<host>.json` in the user cache directory), so later runs resume the
  same sessions under the same names. Two runs at once against one server need
  different `--sessions` files. More bots than `max_players` need it raised,
  and more than `max_players_per_address` need `max_players_per_address = 0`,
  since every bot connects from the same address.
  `--admin ""` takes new sessions as a player does, which needs
  `new_sessions_per_address_per_month = 0`.
- `cmd/loadgen` connects bots as real WebSocket clients, walking in a square
  (`--spread`, `--speed`, `--idle` for a share standing still, `--view-radius`)
  or replaying a recording (`--recording`). Each bot
  sends its send time in microseconds as the checkpoint sequence, so receivers
  on the same host measure latency across processes. It reports entries and
  bytes received per second, latency percentiles overall and for peers within
  `--near` (4096), and with `--server-pid` the server's CPU.
- `cmd/tradebot` is a scripted trade partner for testing trades from the game
  without a second player: it joins as a real client, follows the only other
  player in the world (`--target` picks one), and is driven from its console
  (`help`). See `../specs/trade.md`, Trade bot.
- `cmd/partybot` runs scripted party members (`--bots`, up to 10) for testing
  parties alone: each accepts invitations, follows the player who invited it
  while in the party, reports its health, and is driven from the console
  (`help`). More bots than `max_players_per_address` need it raised. See
  `../specs/party.md`, Party bot.
- `../proto/generate.sh` regenerates `internal/wire/pb` and the plugin's
  nanopb code from `../proto/`.

## Layout

| Package | Responsibility |
| --- | --- |
| `cmd/server` | Entry point and wiring |
| `cmd/loadgen`, `cmd/tradebot`, `cmd/partybot` | Networked bots: load testing, a trade partner, party members |
| `cmd/hashpassword` | Makes an `admin_password_hash`; not shipped with the server |
| `internal/adminclient` | The admin API for tools: logging in, issuing and keeping sessions, reading players |
| `internal/testbot` | What `cmd/tradebot` and `cmd/partybot` share: connecting, following a target, the console |
| `internal/config` | TOML configuration and defaults |
| `internal/session` | WebSocket accept, hello and session authentication, reader, writer, liveness, limits |
| `internal/auth` | Session store: tokens, unique display names, expiry |
| `internal/admission` | Player cap, pending hello cap, new sessions per address, client address behind proxies |
| `internal/validate` | Field validation of client messages |
| `internal/hub` | The one goroutine that owns world state, subscriptions, and delivery order |
| `internal/interest` | Interest rules, exclusions, spatial grid |
| `internal/world` | Player state and ordering rules, display name lookup |
| `internal/delivery` | Per-recipient outboxes and batch writing |
| `internal/voice` | Voice relay: UDP datagrams, per-connection keys, listeners |
| `internal/wire` | Hand-written encoding of hot messages, quantization, generated `pb` |
| `internal/recording` | Format version 4, store, captures, timeline markers |
| `internal/playback` | Virtual players and replay sessions |
| `internal/loadtest` | In-server bot batches |
| `internal/metrics` | Connection log, refusals, minute samples, the statistics report |
| `internal/admin` | REST API, event feed, panel files |
| `internal/httpjson` | The JSON replies of the admin API and its login |
| `internal/sqlite` | Opening the session and metrics databases, transactions |

## Admin panel

The panel (`admin-ui/`, see its README) shows connected players, live Global
chat, the server's history, sessions, roles, captures, replays, and load-test batches. Commands are REST
calls under `/api`; live state is a server-sent event stream at `/api/events`
that pushes a full snapshot on connect and after changes, at most twice a
second, and each Global chat line as it is relayed.

| Endpoint | |
| --- | --- |
| `GET /api/login` | `{required, signedIn}`: whether the server has a password, and whether this request carries a live login |
| `POST /api/login` `{password}` | Log in: 204 with the `playerhub_admin` cookie, 401 for a wrong password, 429 with `Retry-After` past the attempt limits; 204 without a cookie when there is no password |
| `POST /api/logout` | End this login and clear its cookie |
| `GET /api/state` | Everything the panel shows |
| `GET /api/events` | Event stream of the same snapshot (`state`) and Global chat lines (`chat`) |
| `GET /api/statistics?range=&tz=` | History over `24h`, `7d` (default), `30d`, `90d`, or `all`, with days in the IANA zone `tz` (default UTC); see `../specs/metrics.md` |
| `GET /api/recordings/{id}` | One recording with its timeline markers |
| `POST /api/recordings` `{playerId, label?}` | Start capturing a connected player |
| `POST /api/recordings/{id}/stop` | Stop a capture |
| `DELETE /api/recordings/{id}` | Delete a recording that is not being captured |
| `POST /api/playbacks` `{recordingId, autoplay?, rate?, loop?, startMs?}` | Replay a recording |
| `POST /api/playbacks/{id}/play`, `/pause` | Resume or pause |
| `POST /api/playbacks/{id}/seek` `{positionMs}` | Jump to a time |
| `PATCH /api/playbacks/{id}` `{rate?, loop?}` | Speed (0.1 to 4) and looping |
| `DELETE /api/playbacks/{id}` | Stop a replay and remove its virtual player |
| `GET /api/sessions?search=&role=&offset=&limit=` | One page (`limit` 1 to 200, default 50) of live and banned sessions, most recently used first; `search` matches part of a display name or a whole session ID, and `role` leaves the holders of that role ID; answers `{sessions, total}` |
| `PATCH /api/sessions/{id}` `{displayName}` | Rename a session whose player is not connected |
| `DELETE /api/sessions/{id}` | Delete a session with its bans, disconnecting its player as a kick |
| `PUT /api/sessions/{id}/role` `{roleId}` | Give a session a role in place of its own, or with `null` none; a connected player shows it at once |
| `POST /api/roles` `{name, color}` | Create a role: a name of 1 to 24 characters and a `#rrggbb` color, shown in game as a badge by its holders' names; at most 32 |
| `PATCH /api/roles/{id}` `{name, color}` | Change a role's name and color |
| `DELETE /api/roles/{id}` | Delete a role, leaving its holders without one |
| `POST /api/sessions` `{displayName, token?}` | Resume the session of a base64 `token`, or issue one under `displayName` without the per-address allowance; answers `{sessionId, displayName, token}` |
| `PUT /api/players/{id}/hidden` `{hidden}` | Hide a player from everyone, or show it again |
| `POST /api/players/{id}/kick` | Disconnect a player; their game waits for them to connect again |
| `POST /api/players/{id}/ban` `{address}` | Disconnect a player and refuse their session until lifted, with `address` also everyone from their address (IPv4, or IPv6 /64) |
| `DELETE /api/bans/{id}` | Lift a ban |
| `POST /api/exclusions`, `DELETE /api/exclusions` `{viewerId, targetId}` | Add or lift a directed exclusion |
| `POST /api/batches` `{recordingId, players, seed?, jitter?, rateSpread?, rampUpSeconds?}` | Start a batch of in-server bots (1 to 500) |
| `POST /api/batches/{id}/pause`, `/resume` | Pause or resume every bot |
| `DELETE /api/batches/{id}` | Stop a batch and remove its bots |

Errors answer `{"detail": "..."}`. Player IDs are slots as decimal strings.
Request bodies must be sent as `Content-Type: application/json`. With a
password set, every request other than the login routes and the panel's files
needs the login's cookie and gets 401 without it. Requests that
name the address by a host other than an IP address, `localhost`, or one in
`admin_hosts`, and any request from another site's web page, links
included, get 403.

## Connecting from another computer

On the remote player's machine, switch on `Custom Server` in the settings
window's Connection section and enter the server's reachable address, `host`
or `host:port` (port 14201 when omitted), or set it in `PlayerHub.ini` next to
`PlayerHub.dll`:

```ini
[Connection]
CustomServer = true
ServerAddress = 192.168.1.20
```

Allow inbound TCP port 14201 through the server machine's firewall. Sessions
identify players. The admin panel and API listen on `admin_listen`,
`127.0.0.1:3001` by default, apart from players. Without
`admin_password_hash` they have no login and trust every program and device
that reaches them, so keep that address off the public Internet; with it, put
TLS in front before reaching it from another machine
([Admin login](#admin-login)). Either way they refuse web pages from other
sites.
For a remote server, terminate TLS in a reverse proxy, enter its address with
the proxy's port, such as `example.org:443`, and switch on TLS (`ServerTls =
true`); the plugin connects with `wss://` at `/ws`, so the proxy must pass that
path through unchanged. Add the proxy's address to
`trusted_proxies` (`127.0.0.1` for `cloudflared` or nginx on the same host),
or every player shares the proxy's allowance of new sessions per month. With
the proxy on the same host, set `listen = "127.0.0.1:14201"` and leave port 14201
closed, so players cannot connect around the proxy.

A TCP tunnel that cannot add `X-Forwarded-For`, such as a game-server tunnel
agent, can name the player with a PROXY protocol header instead: switch the
header on (v1 or v2) for the tunnel to `listen` and list the agent's address in
`trusted_proxies`. Only trusted peers may send one. Do not switch it on for the
voice tunnel: the relay reads bare datagrams and needs no player address. If
the voice tunnel's public host or port differs from the game tunnel's, set
`voice.public_host` and `voice.public_port` to it.
