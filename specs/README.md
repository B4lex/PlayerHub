# Specs

A retroactive summary of the implementation, organized by system, so humans and
agents can pick up context quickly. The code is the authority when a spec
disagrees with it. `AGENTS.md` describes how to keep these files current.

## Verification baseline

Unless a spec's `Status` says otherwise, what it describes is built on Windows
and checked in game on Skyrim AE 1.7.104, and the server side is covered by
the Go tests in `server/`. Skyrim SE 1.5.97 is supported through Address
Library IDs; where a spec names an SE ID, it was matched against the 1.5.97
disassembly, and SE gets less play than AE. Skyrim VR is not supported: the
overlay logs a warning and does not install there. `Status` and
`Engine assumptions` name only what differs from this baseline.

## Systems

| Spec | System | Sources |
| --- | --- | --- |
| [sync-pipeline.md](sync-pipeline.md) | Main-loop pass, game thread, peer receive state, checkpoint publishing and playout, world presence, unsynced locations, actor lifecycle | `src/runtime/`, `src/sync/` (top level, `presence/`, `unsynced/`) |
| [network.md](network.md) | Wire protocol, client transport and connection, server connections, player sessions, roles, and validation | `proto/`, `src/protocol/`, `src/network/`, `server/internal/{session,auth,admission,validate,wire,world}` |
| [interest-and-delivery.md](interest-and-delivery.md) | Which peers each client receives, exclusions, per-recipient outboxes, ordering, batching, skeleton pose recipients | `server/internal/{interest,hub,delivery}` |
| [remote-actor.md](remote-actor.md) | Spawn, update order, registry, animation firewall, graph recovery, survival, combat and reaction isolation, world isolation, light budget, skeleton pose and face | `src/actor/`, `sync/skeleton/` |
| [locomotion.md](locomotion.md) | Transform, movement state, direction, turning, ground offset, jumps, swimming, beast graphs | `sync/movement/`, `sync/animation/`, `actor/ActorMovement`, `actor/GroundProbe`, `actor/ActorAnimation`, `actor/WeaponTransition`, `actor/GraphStance`, `actor/JumpSound` |
| [combat-presentation.md](combat-presentation.md) | Weapon stance, attack action stream, power attacks, bashes, blocking, bow draws, crossbow shots, spell and staff casts, spell look, shouts and powers, active effects, spell world isolation, reach, beast actions | `sync/combat/`, `sync/shapeshift/`, `sync/voice/`, `sync/effects/`, `actor/EffectPresentation`, `actor/SelfEffects`, `actor/AttackDispatch`, `actor/HandPresentation`, `actor/StaffSpell`, `actor/VoicePresentation`, `actor/ActorShapeshift`, `actor/BeastActions`, `actor/SpellIsolation`, `actor/GameplayPolicy`, `sync/equipment/SpellStandIn` |
| [appearance-and-equipment.md](appearance-and-equipment.md) | Appearance, actor base, RaceMenu overlays, body morphs, face sliders, shapeshifts, player label, equipment, fake lights, default look, item filter and catalog | `sync/appearance/`, `sync/equipment/`, `sync/look/`, `src/forms/`, `actor/SKEEInterfaces`, `actor/RaceMenuOverlays`, `actor/RaceMenuBodyMorphs`, `actor/RaceMenuSliderCatalog`, `actor/RaceMenuFaceSliders` |
| [idle-presentation.md](idle-presentation.md) | Vanilla idles (gestures, dances, seated and held idles, instruments): capture, held idle, receiver queue, ownership, release, re-entry | `sync/idle/`, `actor/IdlePresentation`, `protocol/IdleEvent.h` |
| [native-interactions.md](native-interactions.md) | Furniture, mounts and dragon flight, death: where Skyrim drives the actor | `sync/furniture/`, `sync/mount/`, `sync/death/`, `actor/ActorFurniture`, `actor/ActorMount`, `actor/ActorFlight`, `actor/ActorDeath` |
| [trade.md](trade.md) | Item exchange between two players: invitation, plugin check, offers, reports, acceptance, commit, cancelling, the trade bot; the only change a peer makes to the local world | `sync/trade/`, `forms/ItemInstance`, `protocol/TradeState.h`, `server/internal/hub/trade.go`, `server/cmd/tradebot` |
| [party.md](party.md) | Parties of up to five: invitations, the leader, seats kept through a disconnect, leaving and removal, members' health, party chat recipients, the party bot | `sync/party/`, `ui/party/`, `actor/ActorHealth`, `protocol/PartyState.h`, `server/internal/hub/party.go`, `server/cmd/partybot` |
| [damage.md](damage.md) | Party members' hits on each other: units and the reference health yardstick, capture on the stand-in, spell damage measured at the magic firewall, the server's checks and curve, native application to the local player, effect spells, weapon enchantments and poisons cast natively, native party spells with their health cut, a held ragdoll in place of every death, members' health on their stand-ins | `actor/DamageScale`, `actor/HitCapture`, `actor/HitApplication`, `actor/PartySpellHealth`, `actor/PlayerDown`, `forms/RuntimeMagicItem`, `sync/damage/`, `protocol/HitState.h`, `server/internal/hub/combat.go`, `server/internal/validate/combat.go` |
| [voice-chat.md](voice-chat.md) | Proximity voice: devices, capture, noise suppression, push-to-talk and voice activation, Opus, the datagram link to the relay, jitter buffers, spatial mix, occlusion, room reverb, lip sync, the relay | `src/audio/`, `network/VoiceTransport`, `sync/voicechat/`, `runtime/KeyState`, `runtime/GameReverbHook`, `actor/ActorLipSync`, `actor/VoiceOcclusion`, `server/internal/voice` |
| [configuration.md](configuration.md) | `PlayerHub.ini`, schema, snapshots, saving | `src/config/` |
| [ui-overlay.md](ui-overlay.md) | Overlay, input focus, backdrop, fonts, localization, theme, background opacity, menu frame, cursor, logo, nameplates, status panel, display name hint, notices, chat, friends, mute and vanish, role badges, player menu, player menu in the world, party prompt, panel, and manager, settings window, community links, item picker and preview | `src/ui/`, `src/text/`, `locale/`, `sync/chat/`, `sync/filters/`, `sync/nameplates/`, `sync/notices/`, `assets/` |
| [performance.md](performance.md) | Frame cost of the plugin and its growth with remote actors, what bounds it, Tracy profiling, the time breakdown | `runtime/Profiling.h`, `runtime/Profiling.cpp`, `runtime/ProfilingMemory.cpp`, `runtime/HookTiming`, `runtime/PluginTime` |
| [metrics.md](metrics.md) | Server history: connection log, refusals, minute samples, rollups, the statistics report and page | `server/internal/metrics`, `admin-ui/src/features/statistics/` |
| [plugin-api.md](plugin-api.md) | The interface other SKSE plugins call: retrieval, versioning, pose window holds | `include/PlayerHubAPI.h`, `src/api/` |
| [recording-and-replay.md](recording-and-replay.md) | Captures, virtual players, load testing, admin panel and its login | `server/internal/{recording,playback,loadtest,admin,adminauth,adminclient}`, `server/cmd/`, `admin-ui/` |

## Features

Where each feature is described. The first spec owns its goal and acceptance
criteria.

| Feature | Specs |
| --- | --- |
| Movement and locomotion | [locomotion](locomotion.md), [network](network.md#checkpoint-and-context), [sync-pipeline](sync-pipeline.md#local-publishing) |
| Checkpoint playout (smooth remote movement) | [sync-pipeline](sync-pipeline.md#checkpoint-playout), [locomotion](locomotion.md#coalescing), [network](network.md#checkpoint-and-context), [interest-and-delivery](interest-and-delivery.md#batching) |
| Swimming | [locomotion](locomotion.md#swimming), [remote-actor](remote-actor.md#swimming) |
| Ground offset (different landscape mods) | [locomotion](locomotion.md#ground-offset), [network](network.md#checkpoint-and-context) |
| Weapon stance and attacks | [combat-presentation](combat-presentation.md), [network](network.md#actions) |
| Bow draws, crossbow shots and reloads, spell casts, and staff casts (native cast clips per spell, releases, dual and ritual casts, aimed up and down where the source looks, native spell fire for spells the receiver has, isolated from the local world except a party member's while friendly fire is on, which reaches the local player, objects, and local enemies) | [combat-presentation](combat-presentation.md#hand-presentation), [combat-presentation](combat-presentation.md#staves), [combat-presentation](combat-presentation.md#aim), [combat-presentation](combat-presentation.md#spell-world-isolation), [appearance-and-equipment](appearance-and-equipment.md#equipment), [network](network.md#checkpoint-and-context), [remote-actor](remote-actor.md#animation-firewall) |
| Shouts and powers (native shouts with the source's word count and spoken words, powers' self effects, a vanilla stand-in for a missing shout, isolated from the local world except a party member's while friendly fire is on, which reaches the local player, objects, and local enemies) | [combat-presentation](combat-presentation.md#shouts-and-powers), [combat-presentation](combat-presentation.md#spell-world-isolation), [appearance-and-equipment](appearance-and-equipment.md#capture), [appearance-and-equipment](appearance-and-equipment.md#actor-base), [appearance-and-equipment](appearance-and-equipment.md#reconciliation), [network](network.md#checkpoint-and-context), [network](network.md#actions), [remote-actor](remote-actor.md#animation-firewall), [remote-actor](remote-actor.md#reaction-suppression) |
| Active effects (invisibility, lights, and the shaders and art of spells, potions, abilities, and enchantments on the player, shown from the source's active effects to late joiners and across space changes) | [combat-presentation](combat-presentation.md#active-effects), [combat-presentation](combat-presentation.md#spell-world-isolation), [network](network.md#effects), [interest-and-delivery](interest-and-delivery.md#ordering), [sync-pipeline](sync-pipeline.md#frame-sequence), [recording-and-replay](recording-and-replay.md#virtual-player), [configuration](configuration.md#gameplay) |
| Spell look in hand | [combat-presentation](combat-presentation.md#spell-look), [appearance-and-equipment](appearance-and-equipment.md#equipment), [network](network.md#equipment) |
| Blocking, bashes, power attacks | [combat-presentation](combat-presentation.md) |
| Appearance and player labels | [appearance-and-equipment](appearance-and-equipment.md#appearance), [network](network.md#appearance-and-equipment) |
| War paint textures and RaceMenu overlays | [appearance-and-equipment](appearance-and-equipment.md#overlays), [network](network.md#texture-paths), [remote-actor](remote-actor.md#components) |
| RaceMenu body morphs (body sliders, OBody, BodyGen) | [appearance-and-equipment](appearance-and-equipment.md#body-morphs), [network](network.md#bodymorph), [remote-actor](remote-actor.md#components) |
| RaceMenu face sliders (extra face morphs) | [appearance-and-equipment](appearance-and-equipment.md#face-sliders), [network](network.md#faceslider), [sync-pipeline](sync-pipeline.md#actor-lifecycle) |
| Sessions and display names | [network](network.md#sessions), [appearance-and-equipment](appearance-and-equipment.md#display-name), [configuration](configuration.md#connection), [ui-overlay](ui-overlay.md#connection-controls) |
| Equipment and default look | [appearance-and-equipment](appearance-and-equipment.md#equipment), [network](network.md#equipment), [configuration](configuration.md#defaultlook) |
| Default look face from a RaceMenu preset | [appearance-and-equipment](appearance-and-equipment.md#preset-face), [network](network.md#defaultface), [configuration](configuration.md#defaultlook), [ui-overlay](ui-overlay.md#settings-window) |
| Idles and emotes (any vanilla `Idle*` event, such as the Idle Animations Wheel Menu's) | [idle-presentation](idle-presentation.md), [network](network.md#actions), [network](network.md#checkpoint-and-context), [remote-actor](remote-actor.md#animation-firewall), [locomotion](locomotion.md#stance-reconciliation), [sync-pipeline](sync-pipeline.md#frame-sequence), [recording-and-replay](recording-and-replay.md#virtual-player) |
| Furniture | [native-interactions](native-interactions.md#furniture), [remote-actor](remote-actor.md#placement-ownership) |
| Mounts (horses, and dragons flying their vanilla flight graph) | [native-interactions](native-interactions.md#mounts), [native-interactions](native-interactions.md#dragon-flight), [network](network.md#checkpoint-and-context), [remote-actor](remote-actor.md#graph-channels), [locomotion](locomotion.md#source-capture), [sync-pipeline](sync-pipeline.md#actor-lifecycle) |
| Death | [native-interactions](native-interactions.md#death) |
| Shapeshifts (werewolf, vampire lord, werebear) and beast actions | [appearance-and-equipment](appearance-and-equipment.md#shapeshifts), [combat-presentation](combat-presentation.md#beast-actions), [locomotion](locomotion.md#beast-graphs), [network](network.md#actions), [sync-pipeline](sync-pipeline.md#actor-lifecycle), [trade](trade.md#invitation) |
| World presence, fast travel, spawn throttling | [sync-pipeline](sync-pipeline.md) |
| Unsynced locations (interiors where the player sees and hears no other players, picked in the settings) | [sync-pipeline](sync-pipeline.md#unsynced-locations), [ui-overlay](ui-overlay.md#unsynced-locations), [configuration](configuration.md#gameplay), [voice-chat](voice-chat.md#playback) |
| Combat and reaction isolation, Precision compatibility | [remote-actor](remote-actor.md#combat-isolation), [remote-actor](remote-actor.md#precision), [sync-pipeline](sync-pipeline.md#frame-sequence) |
| World isolation and collision | [remote-actor](remote-actor.md#world-isolation), [native-interactions](native-interactions.md#collision) |
| Gameplay settings (showing remote spell and shout effects) and the reach of remote spells and shouts | [configuration](configuration.md#gameplay), [combat-presentation](combat-presentation.md#reach), [ui-overlay](ui-overlay.md#settings-window) |
| Pose windows held by other mods (another SKSE plugin streams the player's pose while it plays an animation) | [plugin-api](plugin-api.md#pose-window-holds), [remote-actor](remote-actor.md#source-window) |
| Custom animations (modded graph behavior, modded idles, staggers, kill moves, and knockdowns shown through skeleton poses during pose windows) | [remote-actor](remote-actor.md#skeleton-pose), [network](network.md#skeleton-pose-encoding), [sync-pipeline](sync-pipeline.md#local-publishing), [interest-and-delivery](interest-and-delivery.md#skeleton-poses), [idle-presentation](idle-presentation.md#capture), [locomotion](locomotion.md#ground-offset) |
| Facial animation during pose windows (expressions, brows, blinks, mouth shapes set through `BSFaceGenAnimationData`, as MFG console functions do) | [remote-actor](remote-actor.md#face), [network](network.md#face-weights), [interest-and-delivery](interest-and-delivery.md#skeleton-poses), [voice-chat](voice-chat.md#speaking-levels-and-lip-sync) |
| Light budget for remote players' torches and spells | [remote-actor](remote-actor.md#light-budget), [configuration](configuration.md#advanced), [sync-pipeline](sync-pipeline.md#frame-sequence) |
| Fake lights for remote torches and spell hand lights | [appearance-and-equipment](appearance-and-equipment.md#fake-lights), [combat-presentation](combat-presentation.md#spell-look), [remote-actor](remote-actor.md#light-budget) |
| Performance and profiling | [performance](performance.md), [ui-overlay](ui-overlay.md#plugin-time), [status panel](ui-overlay.md#status-panel), [time breakdown panel](ui-overlay.md#time-breakdown-panel), [interest-and-delivery](interest-and-delivery.md#measurements) |
| Connection, latency, traffic | [network](network.md#connection), [ui-overlay](ui-overlay.md#status-panel) |
| No connection during the vanilla Helgen intro | [network](network.md#vanilla-intro-hold), [sync-pipeline](sync-pipeline.md#vanilla-intro), [ui-overlay](ui-overlay.md#connection-controls), [ui-overlay](ui-overlay.md#display-name-hint) |
| Display name hint | [ui-overlay](ui-overlay.md#display-name-hint), [configuration](configuration.md#controls) |
| Official and custom server, official server gateways | [configuration](configuration.md#official-and-custom-server), [configuration](configuration.md#gateways), [network](network.md#connection), [network](network.md#server-keys), [ui-overlay](ui-overlay.md#settings-window) |
| Player cap and join limits | [network](network.md#admission), [ui-overlay](ui-overlay.md#connection-controls) |
| Admin panel login (one password from `admin_password_hash`, in-memory logins) | [recording-and-replay](recording-and-replay.md#admin-login) |
| Session management in the admin panel (list, rename, delete) | [network](network.md#sessions), [recording-and-replay](recording-and-replay.md#admin-api) |
| Player roles (a name and a color given in the admin panel, shown in game as a badge by the holder's name) | [network](network.md#roles), [ui-overlay](ui-overlay.md#roles), [recording-and-replay](recording-and-replay.md#admin-api) |
| Statistics in the admin panel (players online, players per day, play times, returns, when people play, bandwidth, hub load, refusals, disconnects) | [metrics](metrics.md), [network](network.md#server), [recording-and-replay](recording-and-replay.md#panel-pages) |
| Kicks and bans | [network](network.md#kicks-and-bans), [recording-and-replay](recording-and-replay.md#admin-api), [ui-overlay](ui-overlay.md#notices), [ui-overlay](ui-overlay.md#connection-controls) |
| Proximity, exclusions, late join, peer enter and leave, batching | [interest-and-delivery](interest-and-delivery.md), [network](network.md#server-messages), [sync-pipeline](sync-pipeline.md#receive-state) |
| Chat (Global, Nearby, Whisper, and Party channels) | [ui-overlay](ui-overlay.md#chat), [network](network.md#chat), [party](party.md#party-chat) |
| Chat mentions (`@` and a name picked from a list, highlighted for the mentioned player) | [ui-overlay](ui-overlay.md#mentions), [ui-overlay](ui-overlay.md#name-list) |
| Chat docked in the trade window | [ui-overlay](ui-overlay.md#chat-in-a-trade), [ui-overlay](ui-overlay.md#window) |
| Nameplates above players' heads | [ui-overlay](ui-overlay.md#nameplates), [sync-pipeline](sync-pipeline.md#frame-sequence), [configuration](configuration.md#ui), [appearance-and-equipment](appearance-and-equipment.md#player-label) |
| Notices (toasts on the right) and chat notes | [ui-overlay](ui-overlay.md#notices), [ui-overlay](ui-overlay.md#notes), [trade](trade.md#notices) |
| Players online list | [ui-overlay](ui-overlay.md#player-list), [network](network.md#roster), [network](network.md#nearby-players) |
| Friends | [ui-overlay](ui-overlay.md#friends), [network](network.md#player-filters) |
| Mute and vanish | [ui-overlay](ui-overlay.md#mute-and-vanish), [network](network.md#vanish), [interest-and-delivery](interest-and-delivery.md#subscriptions), [voice-chat](voice-chat.md#playback) |
| Per-player voice volume (manage submenu of the player menu) | [ui-overlay](ui-overlay.md#player-voice-volume), [voice-chat](voice-chat.md#playback), [network](network.md#player-filters) |
| Proximity voice chat (push-to-talk or voice activation, positional and occluded voices, room reverb, noise suppression, speaking indicators, lip sync) | [voice-chat](voice-chat.md), [network](network.md#voice), [interest-and-delivery](interest-and-delivery.md#voice-listeners), [ui-overlay](ui-overlay.md#voice-chat), [remote-actor](remote-actor.md#voice), [configuration](configuration.md#voice), [sync-pipeline](sync-pipeline.md#frame-sequence) |
| Player menu in the world (Activate on a player) | [ui-overlay](ui-overlay.md#player-menu-in-the-world), [remote-actor](remote-actor.md#spawn), [sync-pipeline](sync-pipeline.md#frame-sequence) |
| Player menu heading (name, level, place; inspection) | [ui-overlay](ui-overlay.md#player-menu), [network](network.md#inspection), [network](network.md#checkpoint-and-context), [sync-pipeline](sync-pipeline.md#frame-sequence), [sync-pipeline](sync-pipeline.md#coordinate-spaces) |
| Settings | [ui-overlay](ui-overlay.md#settings-window), [configuration](configuration.md) |
| Discord invitation and Ko-fi link on the Connection page | [ui-overlay](ui-overlay.md#community-links) |
| Accent color | [ui-overlay](ui-overlay.md#accent-color), [configuration](configuration.md#ui) |
| Scale | [ui-overlay](ui-overlay.md#scale), [configuration](configuration.md#ui) |
| Background opacity and blur | [ui-overlay](ui-overlay.md#background-opacity), [configuration](configuration.md#ui) |
| Key bindings | [ui-overlay](ui-overlay.md#key-bindings), [ui-overlay](ui-overlay.md#input-focus), [configuration](configuration.md#controls), [voice-chat](voice-chat.md#activation) |
| Input language switching while typing | [ui-overlay](ui-overlay.md#input-language) |
| Localization and the language setting (the plugin's text in the game's or a picked language, from translation files anyone can add) | [ui-overlay](ui-overlay.md#localization), [ui-overlay](ui-overlay.md#translation-files), [configuration](configuration.md#ui), [configuration](configuration.md#schema), [trade](trade.md#item-details) |
| Party (invitations, a leader, up to five members, health bars, members' health on their stand-ins for the enemy health meter and health bar mods, seats kept through a short disconnect, members solid to each other) | [party](party.md), [damage](damage.md#member-health), [remote-actor](remote-actor.md#solid-remote-actors), [network](network.md#party), [ui-overlay](ui-overlay.md#party), [ui-overlay](ui-overlay.md#party-items), [sync-pipeline](sync-pipeline.md#frame-sequence), [interest-and-delivery](interest-and-delivery.md#ordering), [configuration](configuration.md#controls) |
| Party damage (friendly fire set by the leader, melee and arrow hits with enchantment and poison damage, spell, staff, and shout damage, with a member's spells, shouts, and weapon enchantments and poisons acting natively on the victim and its world, their health damage cut, and a member's spells and shouts always shown whatever the `[Gameplay]` settings) | [damage](damage.md), [party](party.md#friendly-fire), [network](network.md#hits), [remote-actor](remote-actor.md#combat-isolation), [combat-presentation](combat-presentation.md#spell-world-isolation), [configuration](configuration.md#gameplay), [ui-overlay](ui-overlay.md#party-manager), [metrics](metrics.md#recording), [remote-actor](remote-actor.md#source-window) |
| Party down (every death while in a party becomes a paralysis-style ragdoll held for a fixed downtime, getting up with part of the health, resumed from a save made while down) | [damage](damage.md#down), [party](party.md), [remote-actor](remote-actor.md#source-window), [native-interactions](native-interactions.md#death) |
| Item trade | [trade](trade.md), [network](network.md#trade), [ui-overlay](ui-overlay.md#trade-window), [sync-pipeline](sync-pipeline.md#frame-sequence), [interest-and-delivery](interest-and-delivery.md#ordering), [configuration](configuration.md#controls) |
| Item picker and preview | [ui-overlay](ui-overlay.md#item-picker), [appearance-and-equipment](appearance-and-equipment.md#item-filter-and-catalog) |
| Replay and load testing | [recording-and-replay](recording-and-replay.md) |
