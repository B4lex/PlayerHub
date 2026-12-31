# UI Overlay

## Scope

The plugin's own UI layer: [nameplates](#nameplates), a status panel, the
[display name hint](#display-name-hint), [notices](#notices), chat, the
settings window, the [trade window and prompt](#trade-window), the
[party panel](#party) and prompt, the [voice chat](#voice-chat) indicators, and
the reusable item picker with a 3D preview. `ui/` never changes the game; it
reaches the network only through the feature modules it presents, such as
`ChatSync`, and the configuration through `Config`. Its text, and the notices
the feature modules post, come from the string tables in `src/text/`
([Localization](#localization)).

## Technology

Dear ImGui on Skyrim's D3D11 device: one static library whose only runtime
files are the optional [themed fonts](#themed-faces) and the
[menu frame](#menu-frame). Immediate-mode code keeps a settings screen next to
the values it edits, and many SKSE plugins draw this way, so it gets along with
ENB, ReShade, and Community Shaders. Scaleform menus would look native but need
SWF tools, ActionScript, and Papyrus glue; an embedded Chromium needs a runtime
over 100 MB with fragile Wine and Proton behavior.

## Components

| Module | Responsibility |
| --- | --- |
| `ui/Overlay` | Renderer hook, ImGui context and backends, window registration |
| `ui/Window`, `ui/WindowManager` | The interface every window implements; registered windows, draw order, input focus |
| `ui/InputCapture`, `ui/InputLanguage` | The input dispatch hook: focus keys and routing to ImGui; typed characters in the game window's keyboard layout |
| `ui/Fonts`, `ui/Theme`, `ui/MenuFrame`, `ui/Cursor` | System and shipped fonts; the look of the interactive windows; Skyrim's menu frame; the overlay's cursors |
| `ui/DraggedPosition` | A corner the player drags, stored as percentages of the screen: the chat's and the party panel's |
| `ui/render/` | `GPU` (frame target, runtime-compiled passes, shaded draws), `Backdrop` (the blurred game frame), `WindowFade` |
| `ui/widgets/` | `Controls`, `ItemPicker`, `RoleBadge`, `LocationLabel`, `PromptLine`, `NameSearch` (the search field over a list of players or locations), `TextShadow` |
| `ui/preview/ItemPreview` | 3D item models and cached thumbnails |
| `ui/hud/` | `NameplateLayer`, `StatusPanel`, `TimeBreakdownPanel`, `DisplayNameHint`, `NoticeStack`, `VoiceIndicator`, and `GameView`, which tells whether the world is on screen |
| `ui/chat/` | `ChatWindow` (open and closed chat, focus by its keys), `ChatHistory`, `ChatInput`, `ChatSize`, `ChatPosition`, `ChatPlayers`, `ChatPlayerManager`, `ChatPlayerMenu`, `WorldPlayerMenu` |
| `ui/party/` | `PartyPrompt`, `PartyPanel` with its parts (`HealthBar`, `RacePortrait`, `PortalButton`, `PartyShadow`, `PartyButtons`), `PartyPosition`, `PartyPreferences` |
| `ui/trade/` | `TradePrompt`, `TradeWindow`, `TradeDock` (the trade layout's chat column), `ItemCard` |
| `ui/settings/` | `SettingsWindow`, `ConnectionControls`, `CommunityLinks`, `UnsyncedLocations` |
| `sync/chat/` | `ChatSync` (send, rejections, lines), `ChatRoster` (connected players, completion, mentions, whisper partners, roles), `ChatComposer` (send target, name list, notes, sent lines), `PlayerActivation`, `PlayerDetails` |
| `sync/notices/Notices`, `sync/nameplates/NameplateSync`, `sync/filters/PlayerFilters` | The notices queue; the pass's plates; friends, muted and vanished players, and voice volumes of the current server |
| `forms/LocationName` | The local name of where a player's context says it is |
| `text/Text`, `text/Gettext`, `text/UTF8Case` | Languages, lookup, and formatting; PO parsing; Latin and Cyrillic capitals |
| `locale/`, `assets/` | The English template, translations, and their generator; fonts, icons, logo, cursors, and the frame's shape |

Every screen is an independent `UI::Window`. `Overlay::Install` registers each
with `WindowManager`, and `Overlay::DrawFrame` draws them in registration
order. Windows never reference each other, and a window's header exposes only a
factory, so its state stays in its `.cpp`. The trade window places the chat
through `trade/TradeDock`, which both include.

`ui/chat/` draws and forwards keys; what they mean is in `sync/chat/`, which
has no Dear ImGui and no engine access.

## Rendering

- `UI::Overlay::Install` replaces the `call` at `+0x9` in
  `BSGraphics::Renderer::End` (IDs 75461/77246), which later presents. The
  thunk calls the original first, then draws.
- The ImGui context is created on the first hooked frame with a device,
  context, window, and swap chain. A backend that fails to initialize turns the
  overlay off for the session.
- `io.DisplaySize` comes from the swap chain's back buffer, not the window's
  client rectangle. Sizes and fonts are written for 1080p and scaled by
  `backBufferHeight / 1080` (at least 0.5) times the [scale](#scale).
- When the frame has no vertices and no texture waits for the backend
  (`Overlay::HasWork`), the blur, the draw, and the render target swap are
  skipped.
- The overlay draws on the frame target (`GPU::GetFrameTarget`): the engine's
  `kFRAMEBUFFER` render target view, where the menus draw, or the swap chain's
  view when that is null. In vanilla both are the back buffer. Community
  Shaders' HDR output and frame generation point `kFRAMEBUFFER` at a UI texture
  they composite at Present, so anything drawn on the back buffer itself would
  never show or would be interpolated.
- The DX11 backend does not save the output merger, so the overlay binds the
  frame target, draws, and restores the previous targets.

### Scale

`[UI] Scale` ([Configuration](configuration.md#ui)) multiplies the overlay
scale (`Overlay::ApplyScale`) from the next frame after it applies. Almost
every length in the overlay is in font sizes, so the setting resizes the whole
overlay with the text, cursor and menu frame included. The cursor's speed stays
on the display's scale alone. The trade window draws at a smaller font size
where the display cannot hold its layout at the scale.

### Window fade

Goal: every overlay window, popup and tooltip included, fades in when it opens
and out when it closes, without the window doing anything for it. Non-goals: a
setting for it, moving or scaling windows, and fading what is not a window: the
[cursor](#cursor), and [nameplates](#nameplates), which fade each on their own.

`WindowFade::Apply` runs on the draw data right after `ImGui::Render` and keeps
a `Fade` per displayed window, which moves linearly between 0 and 1 over
`Fade::kSeconds` of clamped frame time.

- An opening window's vertices are scaled in place by its opacity, which also
  covers images and shaded draws that `ImGuiStyleVar_Alpha` would not.
- A closed window is not drawn by its owner any more. `Apply` takes over the
  draw lists Dear ImGui last drew for it and adds them to the draw data until
  they have faded out. A window therefore closes at once for its own state,
  input, and focus, and only its picture lingers, just above the windows that
  were below it.
- The closed window's owner may free the textures it drew, so `Apply` holds a
  reference to every texture in the last frame's draw data.
- A window that is about to jump calls `WindowFade::Detach` before its `Begin`:
  its picture fades out where it was, and it fades in where it goes. The chat
  does when a trade [docks](#chat-in-a-trade) or releases it.
- What is drawn on Dear ImGui's shared background and foreground lists is in no
  window, so its owner keeps its own opacity: the [backdrop](#backdrop), the
  [microphone](#voice-chat), and [notices](#notices).
- With nothing fading, it costs one pass over Dear ImGui's windows and
  allocates nothing.

### Backdrop

`Backdrop::GetBlur` gives the finished game frame, blurred, as a texture.
`Backdrop::Draw` covers the display behind every overlay window with it,
darkened, for the [trade window](#trade-window); `Backdrop::DrawBlur` and
`BlurPopups` put it under [translucent surfaces](#background-blur). The game
keeps running, so the blur is made again each frame it is asked for, at most
once.

- It copies the scene, reduces it to a quarter in each dimension, and blurs
  that with a separable Gaussian, so the blur scales with the resolution. The
  textures are freed when nothing asked for the blur in the last frame.
- `GPU` holds what the overlay's own passes share: the frame target and the
  scene, pixel shaders compiled at runtime by `D3DCompile`, `AddImage` with an
  opaque or premultiplied blend callback, and `AddShaded`, a rectangle in a
  draw list drawn by a caller's pixel shader. `ShadedShader` compiles such a
  shader on first use, with the input and noise function they share.
  `PassScope` restores every pipeline state it touched, since the engine tracks
  what it bound.
- A multisampled back buffer, a shader that does not compile, or textures that
  cannot be created turn the blur off for the session with one warning; the
  backdrop is then a plain dark fill.
- A frame target that is not the swap chain's back buffer holds the UI but not
  the scene. Community Shaders' frame generation leaves the scene in the swap
  chain's buffer, which is then blurred without the HUD; its HDR output without
  frame generation writes that buffer only at Present, so there is no scene to
  blur and the backdrop is the plain fill. Only a buffer shared with D3D12, the
  frame generation proxy's, is blurred.

### Fonts

`Fonts::Load` reads from the system fonts folder. The first file found is the
main font, and each later one is merged and only supplies glyphs the earlier
lack: Segoe UI or Arial, then Tahoma, Nirmala, the Chinese, Japanese, and
Korean faces, and Segoe UI Symbol. Missing files are skipped, as in Proton
prefixes; without any, ImGui's default font covers Latin only.

- Each file is memory-mapped and given to the atlas with
  `FontDataOwnedByAtlas = false`, which since 1.92 means the atlas reads it in
  place for as long as it has the font, so the views are unmapped only after
  `ImFontAtlas::Clear`. Only pages with drawn glyphs are read, and glyphs are
  rasterized on demand.
- Han characters take their shapes from the first Han font loaded, so
  `GetHanOrder` puts the text language's own first. The language is therefore
  selected before `Fonts::Load` ([Localization](#localization)).
- `Fonts::GetSystemBold` is one more atlas font for the
  [status panel](#status-panel).

#### Themed faces

The [themed](#theme) windows use Sovngarde 8.9 by mjorka in two more atlas
fonts: `Fonts::GetText` is `Sovngarde Light.ttf` and `Fonts::GetHeading` is
`Sovngarde Bold.ttf`.

- The files are in `assets/fonts/`, unmodified from the
  [standalone release](https://mjorka.itch.io/sovngarde), with their license,
  and are deployed by `xmake.lua` to `PlayerHub/fonts/` under
  `Config::GetDirectory` ([Configuration](configuration.md#file)). They are
  separate files rather than data in the DLL because Sovngarde is under the SIL
  Open Font License 1.1 and the plugin under GPL-3.0-or-later. The license text
  belongs in any release archive.
- Each face has the loaded system files merged after it, so a character
  Sovngarde lacks, such as `Ґ` or most of Latin Extended-A, comes from the
  system font.
- Sovngarde's letters are small for its line height, so `kShippedGlyphScale`
  enlarges glyphs and advances and leaves the line height: layouts in font
  sizes hold.
- `Fonts::FindTextBounds` and `Fonts::FindHeadingBounds` give a glyph's outline
  bounds per pixel of font size, since the atlas keeps only each baked glyph's
  whole-pixel box.
- A missing file logs a warning, and the window shows in the system font.

#### Logo

`PlayerHub.ttf` (`Fonts::GetLogo`) holds the PlayerHUB logo and the overlay's
icons and [cursors](#cursor) as glyphs from U+E000, so they stay sharp at every
scale. `assets/logo/generate.py`, run with `uv run --script`, builds it from
the SVGs in `assets/logo/`, `assets/icons/` (`ICONS` maps them to code points),
and `assets/cursor/` (`CURSORS`). The SVGs are the source; an icon SVG holds
only untransformed paths in black or white, black adding to the glyph and white
cutting it away. Without the file, the sidebar shows a text title and the marks
drawn from it are left out.

### Theme

`UI::Theme::Scope` gives every window and popup begun while it lives the look
of the plugin's interactive windows, by pushing ImGui style colors and
variables. The settings window, the open chat, the recent lines, and the
notices are each drawn in one, with text in `Fonts::GetText` and headings in
`Fonts::GetHeading`.

- The accent is `[UI] AccentColor` ([Accent color](#accent-color)), given by
  `Theme::GetAccent`. It marks what the player can act on or has selected. Body
  text is never the accent, so warnings stay distinct. Text on the accent fill
  is `Theme::GetOnAccent`, whichever of two colors has the higher WCAG
  contrast.
- A state is `Theme::kPositive`, `kWarning`, or `kNegative`, which do not
  follow the accent.
- `Theme` works its colors out again only when `Config::GetRevision` changes,
  so a call costs one atomic load. These calls and `Scope` are for the overlay
  thread.
- Style sizes are stored in font sizes, then floored to whole pixels and kept
  at 1 px or more.

`UI::Controls` holds the small widgets the themed windows share: `Toggle`,
`PrimaryButton`, `DangerButton`, `IconButton`, `GroupHeading`, `StripedBox`,
and `Rule`. Every horizontal line between two parts of a window, menu, or page,
except the [connection divider](#connection-controls), has the same gap above
and below it, `Controls::GetRuleGap`; `Controls::RuleAboveRow` is for a row
that centers its text in a frame, where the gap ends at the text.

### Background opacity

Goal: one background opacity, set by the player, for every overlay surface the
player reads or acts in. Non-goal: an opacity per window.

- `[UI] BackgroundOpacity` ([Configuration](configuration.md#ui)) has a floor
  of 25, below which text over a bright scene is hard to read.
- `Theme::Scope` pushes the window and popup background colors with it as their
  alpha, so everything drawn from those colors follows it from the next frame:
  the backing of each [menu frame](#menu-frame), [notices](#notices), and Dear
  ImGui's popups, lists, and tooltips. The [party panel](#party-panel)'s shadow
  scales its alpha by it.
- Not affected: the [status panel](#status-panel) and the closed chat's recent
  lines, which have only a text shadow; the trade cells' wells, which must be
  opaque ([3D preview](#3d-preview)); and the trade [backdrop](#backdrop).

#### Background blur

Goal: a translucent surface shows the game blurred behind it rather than sharp.
Non-goals: a blur strength or switch of its own, and blurring other overlay
windows behind a surface.

- While `[UI] BackgroundOpacity` is below 100, every surface it applies to
  draws the [backdrop](#backdrop)'s blurred frame under its background. At 100
  nothing is blurred and the frame is not copied.
- Popups and tooltips are windows Dear ImGui begins, so nothing in the plugin
  draws before their background. After `ImGui::Render`, `Backdrop::BlurPopups`
  inserts a draw list of its own, holding the blurred frame in the window's
  rectangle, just before each popup's list.
- While the full-screen backdrop is drawn in the same frame, the blur is tinted
  as it is, so a surface over the trade window matches what is around it.
- It costs a full-resolution copy of the back buffer and three
  quarter-resolution passes once per frame while any translucent surface is
  shown.

### Menu frame

The settings window, the trade windows, the prompts, the open chat with its
windows, and the framed party panel are framed as the game frames its message
boxes. `UI::MenuFrame` draws the frame from a file, so the game's art is not
part of the plugin.

- `PlayerHub/frame/menu-frame.shape`, deployed by `xmake.lua`, is an export of
  shape 10 of the game's `Interface/messagebox.swf` with its curves flattened:
  the silhouette and the line pieces as polygons. The file is the source;
  nothing in the repository regenerates it. It is a file rather than data in
  the DLL because the art is Bethesda's and the plugin is under
  GPL-3.0-or-later.
- A point is measured from the two sides of the framed rectangle nearest to it,
  so the corners keep their shape and the lines stretch at any size, as the
  game's 9-slice does. The file also gives `inset`, how far the lines reach in
  from a side, and `corner`, how far the knots do; `MenuFrame::GetMetrics`
  gives them in pixels, so a window keeps its content clear of the knots.
- `MenuFrame::Load` validates the file once when the overlay initializes. A
  file that is missing or malformed logs a warning; `Draw` then fills the
  style's rounded rectangle with a plain border.
- `MenuFrame::Draw(line, backing)` fills the current window's rectangle: the
  [blurred frame](#background-blur) under a translucent backing, the
  silhouette, then the pieces. Triangulating them is most of what a frame costs
  (about 30 µs), so `Draw` keeps the triangles of the 4 frames it drew last.
  The line color must be opaque, since the anti-aliased fill overlaps some
  triangles.
- The art's scale follows the font size times `[UI] BorderThickness`, where 100
  is the size the game draws the frame at. The line color,
  `Theme::GetFrameColor`, follows `[UI] BorderColor`.
- `MenuFrame::BeginWindow` begins the settings and trade windows: centered the
  first time they are shown, then kept where the player left them. A resizable
  window whose font size changed is resized around its center and clamped to
  the display. Dear ImGui resizes a window from its edges and lower corners
  only, so `BeginWindow` adds grips on the upper corners.
- `MenuFrame::BeginPrompt` begins the [trade prompt](#prompt), the
  [party prompt](#party-prompt), and the
  [display name hint](#display-name-hint): sized to the content, without inputs
  or focus, centered near the top under the compass. On the frame it reappears
  it lays out but is not rendered, since ImGui sizes a reappearing auto-resized
  window from the contents it last had.

### Cursor

The overlay draws its own cursors in place of Dear ImGui's software cursor, as
glyphs of the [logo font](#logo), in the style of the game's menu cursor.

- `Cursor::Draw` runs after the windows and before `ImGui::Render`, while
  `InputCapture::ShowsCursor` holds, on the foreground draw list, so it is
  above every window. `io.MouseDrawCursor` stays off.
- Shapes: the normal cursor, an I-beam for `TextInput`, a resize shape for each
  direction, and a move shape for `ResizeAll`. Each glyph places the hot spot
  at the text position.
- Without `PlayerHub.ttf`, it draws Dear ImGui's own cursor shapes.
- `Cursor::PlaceTooltips` sets `ImGuiStyle::MouseCursorScale` each frame, by
  which Dear ImGui keeps a tooltip clear of the cursor.

## Input focus

At most one window holds input focus. While one does, ImGui receives the
keyboard and the game receives no keyboard or mouse input.

**Taking focus**

- A window names its focus keys with `Window::IsFocusKey` (`KeyState` key
  codes, [Configuration](configuration.md#controls)); the middle and side mouse
  buttons count as keys. `InputCapture` gives it focus when such a key is
  pressed during gameplay with no window focused, and the game never sees that
  press.
- Gameplay means the game is not paused and `kGameplay` is the active input
  context, the last entry of `ControlMap::contextPriorityStack`. Any menu, the
  console, dialogue, or a loading screen therefore blocks focus keys, and a
  context taking over input releases a focused window.
- `Window::OnFocusKey` tells the window which of its keys gave it focus, before
  the focus is published, so the overlay thread never draws the window focused
  without the key. The first `CharEvent` while that key is still held is
  dropped, so a letter key does not start the text.
- A window that opens without a key, such as the
  [player menu in the world](#player-menu-in-the-world), takes focus with
  `WindowManager::Focus`, only while no window holds it. The
  [trade window](#trade-window), which the player must see when the other
  player accepts, takes it from any window with `TakeFocus`.
- A focused window whose `Window::LendsFocus` is true lends focus to a window
  whose `Window::IsBorrowKey` takes the pressed key, or that calls
  `WindowManager::Borrow` for a click: the trade window lends it to the docked
  chat ([Chat in a trade](#chat-in-a-trade)). The borrower releasing gives
  focus back to the lender rather than to the game.

**Releasing focus**

- A window gives focus back with `WindowManager::ReleaseFocus(*this)`, or names
  release keys with `Window::IsReleaseKey`; neither the window nor the game
  sees that press. A release key that edits text goes to a text field instead
  while one is active.
- While the focused window returns true from `Window::CapturesKeys`, each key
  pressed goes to its `Window::OnCapturedKey`, ahead of release keys, as the
  settings window's [key bindings](#key-bindings) do.

**Routing**

- `InputCapture` replaces the `call` at `+0x7B` in
  `BSInputDeviceManager::PollInputDevices` (IDs 67315/68617), which sends the
  input events to the menu and player-control sinks. The engine resets each
  event's `next` when it queues them, so the thunk relinks the list to drop the
  events the game must not see.
- Other plugins with ImGui menus, such as Open Animation Replacer, detour the
  same `call`, and whichever detours last runs first. After each dispatch the
  thunk therefore compares the call's destination with its own and detours the
  call again when it differs, at most 8 times. That leaves the thunk on both
  sides of the other plugin: its outermost call routes the events and the
  nested ones pass them on.
- Focus keys do nothing while another plugin's menu holds input. Community
  Shaders and SKSE Menu Framework hold it by dispatching an empty list in place
  of the events. `InputCapture` prepends a sink to the dispatch's source, which
  records after each list led by a keyboard or mouse event whether the game
  received an empty one (`s_inputHeldElsewhere`).
- Every event of a key or button goes where its press went: a key held while a
  window takes focus is still released to the game. Each press and release is
  also recorded in `KeyState` ([Sync pipeline](sync-pipeline.md#components))
  for [voice chat](voice-chat.md#activation), whoever owns the key.
- Typed text comes from Skyrim's `CharEvent`s. Tab is forwarded only to a
  window that returns true from `Window::UsesTab`, the chat. Gamepad input
  always reaches the game.
- A window that returns true from `Window::UsesMouse` gets the mouse through
  ImGui, with an absolute cursor moved by DirectInput's relative counts,
  starting at `Window::GetCursorStart` or centered. One that also returns true
  from `Window::HidesIdleCursor`, the chat, starts each focus without a cursor
  until the mouse first moves.
- Events are queued under a lock and applied in `Overlay::DrawFrame`, since the
  renderer hook is not guaranteed to run on the main-loop thread.

### Input language

Goal: switching the Windows input language while the game has focus changes the
layout typed into a window's text field at once.

- `BSWin32KeyboardDevice::Poll` (ID 68782, SE 67472) builds `CharEvent`s with
  `MapVirtualKeyA` and `ToUnicode`, so they follow the layout of the thread
  that polls. Windows switches the language only for the thread that owns the
  game window, while the poll runs on other threads while a window holds focus.
- `InputLanguage::Install` replaces both calls with `MapVirtualKeyExA` and
  `ToUnicodeEx` for `GetKeyboardLayout` of the game window's thread. The game's
  menus follow the language the same way.
- The plugin never activates a layout: `ActivateKeyboardLayout` from the input
  dispatch hangs the game on Windows.

## Status panel

`StatusPanel`, in the top-right corner, takes no input. It is drawn only during
a game (`GameSession::IsInGame`) and while `[Advanced] StatusPanel` is on. It
has no background; its lines are drawn over a soft shadow (`TextShadow::Draw`).
It shows the disconnected state, or the ping colored by
`kGoodLatencyMilliseconds` (80) and `kFairLatencyMilliseconds` (150) and the
traffic in each direction ([Network](network.md#traffic)), then the
[plugin time](#plugin-time).

The panel is a debugging readout, not player guidance: why a connection is down
needs a sentence and an action, which are on the settings window's
`[Connection]` page ([Connection controls](#connection-controls)).

### Time breakdown panel

Only in a build with the `time_breakdown` xmake option, `TimeBreakdownPanel`
shows the [time breakdown](performance.md#time-breakdown) below the status
panel, under the same conditions: the stage rows first, in a fixed order, then
the hook rows, which change every window. Row names come from code and are not
translated.

### Plugin time

`PLUGIN_TIME_SCOPE` (a `PluginTime::Scope`) wraps the plugin's work in the
main-loop hook, the renderer hook, and input routing, adding its duration to a
shared atomic total. Once at least 100 ms of wall-clock time has passed
(`kAverageWindowSeconds`), the total divided by the passes in the window
becomes the published average. It is always compiled in and costs two clock
reads per scope. By default it leaves out the engine hooks; the
`time_breakdown` option adds the hook time on the main-loop thread outside the
scopes ([Performance](performance.md#time-breakdown)).

## Display name hint

Goal: a player without a display name, who therefore cannot connect
([Network](network.md#sessions)), learns where to set one. Non-goals: a dismiss
control or a timeout.

- `DisplayNameHint` draws while a game is loaded, the
  [vanilla intro](network.md#vanilla-intro-hold) does not hold the connection,
  the applied `[Connection] DisplayName` is empty, no overlay window holds
  focus, and `UI::IsGameViewShown` holds. It therefore shows exactly when
  `OpenSettings` would open the settings window, on whose `[Connection]` page
  the keyboard is then in the field.
- It is a prompt panel ([Menu frame](#menu-frame)) naming the
  `[Controls] OpenSettings` key and the `[Connection]` page.
- `UI::IsGameViewShown` (`ui/hud/GameView`) is true while menus are shown, the
  game is not paused, no menu on `UI::menuStack` has `kPausesGame`,
  `kUsesMenuContext`, or `kUsesCursor`, and neither the dialogue nor the race
  menu is open. The flags hide the overlay's HUD layers under menus an
  unpaused-menu mod keeps running: Skyrim Souls RE clears `kPausesGame` on the
  menus it unpauses, which keep one of the other two.

## Nameplates

Goal: show each other player's display name above their character's head while
the character is within `[UI] NameplateDistance` of the player and in sight. In
a [party](party.md), the other members' names are in the accent, and a
[role](#roles)'s mark stands before its holder's name. A member out of sight or
beyond the distance keeps its plate with a marker, a second line of a diamond
and how far it is in meters, as long as the member's character is in the local
world. Non-goals: a mark for [friends](#friends), a level, health bar, or other
detail on the plate, plates for players without a character in the local world,
whose [location](party.md#location) the party panel shows instead, plates
through walls outside the party, a marker at the screen's edge, and a setting
for the marker alone.

- `NameplateSync` (`sync/nameplates/`) runs on the game thread at the end of
  each pass ([Sync pipeline](sync-pipeline.md#frame-sequence)). `Clear` at the
  pass's start empties the plates, so a pass that returns early leaves none.
- A peer has a plate only while its remote actor is `ready` and its third
  person 3D has a head node, named by the race's body part data and looked up
  once per 3D root. The root and the head are held as `NiPointer`s, so a new 3D
  at the same address cannot be mistaken for the old one. A mounted player's
  plate follows the rider's head.
- Within the distance, `PlayerCharacter::HasLineOfSight` decides sight: it
  tests the actor against the camera's frustum and casts a ray only for one
  inside it. An in-frustum result is kept for 0.2 s; an actor outside the
  frustum is tested again after 0.05 s, so a plate appears soon after the
  camera turns to it. At most 8 rays are cast per pass; a peer over that budget
  is tested in a later pass.
- A party member has a plate whatever its sight and distance. The marker shows
  once the member has been out of sight for `kMarkerDelaySeconds` (0.5 s), so
  one passing behind trees keeps the plain name. The distance is in meters at
  `kUnitsPerMeter` (70). `NameplateDistance = 0` hides members too, as
  `Nameplates = false` does.
- A living peer whose actor is the crosshair's target has no plate, since the
  HUD's activation prompt names it.
- Each plate fades over 0.2 s of clamped frame time. Its label is the peer's
  roster name, or the appearance's name for a player the roster lacks, read
  again only when the roster's revision or the language changes.
- `NameplateLayer`, registered before every other window, draws the plates on
  Dear ImGui's background draw list, under every window and the
  [backdrop](#backdrop), while `UI::IsGameViewShown` holds. A plate's anchor
  above the head is projected each frame with `Main::WorldRootCamera`.
  `NiCamera::WorldPtToScreenPt3` divides by the depth's absolute value, so the
  layer computes the depth first and skips a point behind the camera. The name
  shrinks toward the range and fades out over its last part, except a party
  member's, which goes on beyond it at the smallest size.
- Per pass the cost is one distance and a look through the party's members per
  peer with a character, and the budgeted rays; nothing allocates once the
  plates vector has grown.

## Notices

Goal: tell the player what happened outside the chat's input, such as a friend
connecting or a trade ending, briefly and without filling the chat. Non-goals:
a log of past notices, notices in the chat's lines, and an action on a notice.
What answers the chat's own input is a [note](#notes) instead.

- `Notices` (`sync/notices/`) is a queue of sentences any thread posts to with
  `Notices::Post`, keeping the 32 newest. Its posters are
  [trade](trade.md#notices), [party](party.md#notices),
  [mute and vanish](#mute-and-vanish), the
  [unsynced locations](sync-pipeline.md#unsynced-locations), and `ChatWindow`
  for a server's rejection while the chat is closed.
- `NoticeStack` drains it every frame, with the [friends](#friends) coming
  online, and keeps at most 4: a fifth drops the oldest. Every notice is its
  own toast, a repeat too.
- `NoticeStack` also announces each connection the server welcomes, automatic
  reconnects included, and the end of each connection it announced, with the
  same notice whatever ended it. An end found outside a game, as when the
  player leaves for the main menu, is not announced.
- It also announces a `kAddressFull` ([Network](network.md#admission)) or
  `kClientOutdated` refusal, since either can refuse a connection while the
  settings window is closed. Other refusals show only in the
  [connection controls](#connection-controls).
- A notice shows for a time that grows with its length, between fixed bounds,
  timed by `ImGui::GetTime`. Notices keep their time while none is drawn,
  outside a game; in a game they show in menus too.
- They stack on the right edge, the oldest on top, on Dear ImGui's foreground
  draw list over every window, so they take no input and are seen while
  trading.

## Chat

Players talk in plain text on four channels. Chat is presentation only. The
wire, the roster, routing, and server rules are in [Network](network.md#chat).

Goal: talk to everyone, to players nearby, to the party, or to one player;
always see where the next line goes and change it with a key or a click; keep
whispering the same player without naming it again; see who is online and
whisper one from a list; [mention](#mentions) a player by a few letters of its
name; tell the channels apart at a glance, and turn each off and on; and size
and place the chat freely. Non-goals: chat commands (text starting with `/` is
sent as written), a whisper by an `@` prefix (`@` mentions instead), chat
history for late joiners, and a saved log.

| Channel | Reaches |
| --- | --- |
| Nearby | placed players within `chat.nearby_radius` (8192) in the same worldspace, or in the same interior |
| Global | every connected player |
| Whisper | one player |
| Party | the connected members of the player's [party](party.md#party-chat) |

### Send target

`ChatSync::Composer` holds the target: a channel, and for a whisper a player by
slot and name. It starts as Nearby, survives closing the chat, and is not
saved. `ChatInput` shows it as a chip in the channel's color beside the
[text field](#text-field).

| Input | Effect |
| --- | --- |
| Tab, Shift+Tab | The next or previous of Global, Nearby, Party while in a party, and the 3 latest whisper partners, most recent first |
| A click on the chip | A menu of Global, Nearby, Party while in a party, and the 5 latest partners |
| A click on a sender's name, or the whisper item in a line's menu | A whisper to that player |

- A Party target falls back to Nearby once the player is in no party
  (`Composer::DropStaleTarget`).
- `ChatRoster` keeps the whisper partners, at most 8, moved to the front by
  every whisper sent or received, and compared by name as well as slot, since a
  player who connects again has another slot.

### Text field

`ChatInput::Draw` draws a word-wrapped multi-line field that holds one
paragraph: a pasted line break becomes a space, and Shift+Enter and Ctrl+Enter
send as Enter does.

- It grows upward as the text wraps, up to `kMaximumFieldLines` (7), then
  scrolls inside. The chat window keeps its height, and the history gives up
  the room.
- The text holds at most `Multiplayer::kMaximumChatTextCharacters` (512 code
  points); `ChatInput::FilterCharacter` drops every character past it, typed or
  pasted.
- Up and Down move the caret between wrapped lines; on the first line Up, and
  on the last line Down, [recall](#sending) sent lines instead.
- While the field is not active, `ChatInput::Draw` clears the ID of Dear
  ImGui's retained edit state when it still belongs to the field. Dear ImGui
  (1.92.9 through at least 1.93.1) lays out an inactive word-wrapped field
  whose wrap width changed with the caret of that old state; a caret past the
  text's end loops forever in `ImFontCalcTextSizeEx`. The docked and the open
  chat draw the same field at different widths, so without this the game hangs
  when a trade ends.

### Name list

While the caret ends a [mention](#mentions) being typed, a list above the field
offers the connected players whose names start with what is typed after the
`@`, at most 8.

- `ChatRoster::Complete` returns the player named exactly as typed, then
  whisper partners, then players within Nearby chat
  ([Network](network.md#nearby-players)), then the rest by name, without the
  local player. The channel does not narrow it. Names are folded by a table for
  Latin, Greek, and Cyrillic on both sides of every comparison.
- The list shows only while it has a name to offer, so with a name typed in
  full that no other name continues, Enter sends. A recalled line lists nothing
  until the caret moves or the text changes, so Up and Down keep recalling.
- Up and Down move the selection; Tab, Enter, or a click accept it, which
  replaces the whole mention with `@` and the name, then a space. Escape hides
  the list until the text changes.

### Sending

- Enter sends the text to the target and closes the chat; Enter in the empty
  field only closes. With `[UI] CloseChatOnSend = false`, Enter sends and the
  chat stays open, and Enter in an empty field does nothing.
- `ChatSync::Send` trims and validates the text (`protocol/ChatMessage.h`) and
  sends it with the channel and a request ID. A whisper resolves its player
  with `ChatRoster::Resolve`: the slot while that connection lasts, otherwise
  the connection that has the name now.
- When nothing was handed to the server, `ChatSync::Send` returns why, and the
  chat stays open with the text, the target, and a [note](#notes). A server's
  rejection is a note while the chat is open, otherwise a [notice](#notices).
- Up on the field's first line and Down on its last step through the last 50
  lines sent in this game session. A recalled line restores its target. Down
  past the newest returns the text and target that were being written.

### Notes

What the chat answers to the player's own input is a note above the field,
never a line, so the history holds only what players said. Every note is a
failure. Any edit, a recalled line, a new target, and opening the chat clear
them.

### Lines and filters

- `ChatHistory` keeps the latest 100 lines of each channel, so a busy channel
  only pushes out its own lines. A line carries its label and the other player:
  the sender, or the recipient of the local player's own whisper.
- A row above the lines has a filter chip for each channel; Party's shows only
  while the player is in a party or party lines are kept. Each turns its
  channel's lines off or on, in the open chat and among the closed chat's
  lines. `ChatHistory` keeps collecting the lines of a channel that is off,
  which is marked unread.
- A filter does not change the send target. A channel that is off turns on when
  the target changes to it, and when a line the local player sent arrives in
  it, so where the next line goes and what the player said stay in view.
- A line's label takes the channel's color and the heading face, with the
  player's [role](#roles) mark before the name. A click whispers the player; a
  right click opens its [player menu](#player-menu).
- A line wider than the chat wraps at words, starting beside its label and
  continuing from the chat's left edge under it. `FindRowEnd` breaks rows as
  Dear ImGui's word wrap would, except that a word that only a whole row has
  room for starts the next row whole, and one wider than a whole row is cut by
  character.

### Mentions

A mention is `@` and a connected player's name in a line's text. It is plain
text on the wire, so only how it is drawn differs.

- `ChatRoster::FindMentions` finds them once, when a line arrives, against the
  roster of that moment. An `@` counts when it does not follow a name
  character, as in an address. Its name is the longest folded match of a roster
  name that ends before a character that is not a name character.
- `ChatHistory` draws every mention in the heading face, and one of the local
  player in the [accent](#accent-color).
- A mention does nothing on its own: no notice, sound, or unread mark.

### Player list

- The filters' row ends with a chip button showing the number of connected
  players, the local one included. A click opens or closes the list, a window
  of its own beside the open chat, on the side with room, as high as the chat.
- A search field keeps names that contain its text, folded as the
  [name list](#name-list) folds them. Players Nearby chat reaches come first in
  the Nearby color; the others follow. The local player is left out. A role
  mark stands before a name; speaking, muted, and vanished marks stand at the
  right edge.
- A name acts as a sender's name does in the lines: a click whispers the
  player, and a right click opens its [player menu](#player-menu).
- A button at the list's bottom opens the [player manager](#player-manager).
  Party members are not marked; the [party panel](#party-panel) lists them. The
  [chat in a trade](#chat-in-a-trade) has no list.
- Only the button closes the list. A chat closed by Escape, Enter, or a menu
  shows the list again when it opens.
- `ChatRoster::CopyPlayersIfChanged` copies the roster only when its revision
  changes, the players nearby are copied every 0.5 s, and only the rows in view
  are drawn, so the list's cost does not grow with the number of players.

### Size

- The open chat's lines are `[UI] ChatWidth` font sizes wide and `ChatLines`
  lines high ([Configuration](configuration.md#ui)), so the chat follows the
  overlay scale. A configured size the screen has no room for is drawn at that
  room and stays in the file.
- The player drags any of the open chat's four edges or four corners, which are
  the strips the menu frame runs in; the opposite edge stays in place.
  `ChatSize::FindEdges` finds them by position, since Dear ImGui items there
  would add to the window's content size.
- During a drag the size follows the cursor by the pixel, in the same frame
  (`ChatSize::Follow` runs before `ImGui::Begin`). Releasing the button settles
  it on the nearest whole font size and line and applies it with
  `Config::Apply`, once and only if it changed; a chat that loses focus
  mid-drag does the same.
- While the size changes, the latest line stays at the lines' bottom if it was
  in view. A frame whose wrap width differs lays the lines out twice, since
  Dear ImGui scrolls by what the lines took a frame ago.

### Position

- `[UI] ChatPositionHorizontal` and `ChatPositionVertical` place the lower left
  corner of the open chat's frame at a percentage of the screen's width from
  its left edge and of its height from its bottom edge, so the place is the
  same share of any resolution.
- The chat stays at its position: its [size](#size) is limited to the room from
  that corner. Only a chat at its minimum size, which the room does not hold,
  is moved until it fits. The recent lines are placed from the same corner.
- The settings window shows both as sliders in whole percents. The player also
  moves the open chat by dragging any part inside the frame that takes no click
  itself (`ChatPosition::Grab`, past Dear ImGui's drag threshold); the corner
  stops where the chat touches a screen edge, and releasing stores exact
  percentages.

### Window and input

- `[Controls] OpenChat` during gameplay opens the chat and focuses its field.
  The key only opens: the chat closes by Enter and Escape. The
  [player menu in the world](#player-menu-in-the-world) opens it too, to
  whisper. Keys already held keep acting until released.
- Escape closes an open menu, else the [player manager](#player-manager) or the
  [party preferences](#party-preferences), else hides the name list, else
  discards the text typed since opening or since the last line sent and closes
  the chat. A menu that opens by itself closes the chat and keeps the text.
- The chat uses the mouse, with the cursor hidden until the mouse moves
  ([Input focus](#input-focus)). After any click the keyboard returns to the
  field, except one in a search field.
- Closed, the newest lines (at most 6) show for 10 s without a background and
  fade out. They follow the filters, and stay in the open chat's column over a
  soft shadow (`TextShadow::Draw`).
- The recent lines' box is fitted by Dear ImGui from the previous frame's
  content, so for the frame after a line leaves or arrives the lines are moved
  or clipped to it (`KeepContentAtBottom`, `PushContentClip`) rather than
  jumping.
- Escape makes Dear ImGui put back the text the field had when it took the
  keyboard before the field's callback runs, so the callback ignores a frame
  with Escape pressed and the field is refilled from the composer's text.

## Mute and vanish

Goal: a player can stop seeing another player without leaving: mute hides what
it says, vanish removes its character from this world. Either is chosen from a
[player menu](#player-menu), can be undone there or in the
[player manager](#player-manager), also while the player is offline, and lasts
across games on the same server. Non-goals: telling the player, a mutual
vanish, muting or vanishing by name, a vanished player's Nearby chat (mute
covers chat), and admin moderation.

- `PlayerFilters` (`sync/filters/`) holds the current server's entries by
  session ID: a name, `friended` ([Friends](#friends)), `muted`, `vanished`,
  and the [voice volume](#player-voice-volume). It reads them from
  `Network::PlayerFilterStore` for `Network::GetServerKey` whenever the
  connection generation changes, so a session is never looked up on another
  server's list ([Network](network.md#player-filters)). A revision tells
  readers when to copy again; volume changes count apart (`GetVolumeRevision`),
  so a dragged volume does not make the chat copy every frame.
- `SetMuted` and `SetVanished` change one flag and save the entry, and
  `SetVanished` publishes it ([Network](network.md#vanish)). A player without a
  session cannot be either. The 1024 limit on vanished players and a failed
  save post a notice.
- Muting hides the player's lines on every channel, whispers and earlier lines
  included; unmuting shows every line still held. A muted line marks no filter
  unread, and a muted player's whisper does not make it a whisper partner.
- Both also silence the player's voice ([Voice chat](voice-chat.md#playback)).
- Vanishing is the server's: the client stops receiving the player, so its
  remote actor leaves as for any `EXCLUDED` peer ([Interest and
  delivery](interest-and-delivery.md#subscriptions)). It does not hide the
  player's chat.

### Player manager

Where the friends, muted, and vanished players of the current server are
listed, offline ones included, and undone.

- `ChatPlayerManager` draws it and `ChatWindow` places it, in the middle of the
  screen at every opening, draggable by any empty part. It has a chip tab each
  for friends, muted, and vanished players, a search field, and a row per
  player, the connected ones first: an online dot, the name, and a button that
  undoes the state and removes the row at once.
- A name acts as a sender's name does in the chat's lines: a click whispers the
  player while it is online, and a right click opens its
  [player menu](#player-menu), offline too, with whisper disabled.
- It copies the roster and `PlayerFilters` only when their revisions change,
  and draws only the rows in view.
- Escape closes it before the chat, and closing the chat closes it too.
- `[Controls] ManagePlayers` during gameplay opens it alone, without the chat
  (`managerOnly`), with the cursor shown at once. A whisper from it closes it
  and opens the chat with that player as the target.

## Friends

Goal: a player can keep other players to find again: added from a
[player menu](#player-menu), listed with whether they are online in the
[player manager](#player-manager), kept across games on the same server, and
announced by a [notice](#notices) when they connect. Friendship is one way: the
player is not told and need not add back. Non-goals: requests or mutual
friendship, a mark for friends in the player list, chat lines, or nameplates, a
notice when a friend leaves, friends across servers, and a limit, since nothing
about friends is sent.

- `SetFriend` sets `friended` and saves the entry. A friend may also be muted
  or vanished.
- `PlayerFilters::CollectArrivedFriends`, called by the notice stack every
  frame, copies the roster only when its revision changes and compares it with
  the previous copy. A connection's first roster lists who was already online,
  so it announces nobody.
- The same pass refreshes the kept name of any entry whose player appears with
  another name, so an offline row shows the name last seen.

## Roles

How the game shows the [role](network.md#roles) a server's admin gave a player,
which owns the feature's goal and acceptance criteria. Non-goals: a name in the
role's color in chat, since it would hide the line's channel; a mark in the
[name list](#name-list), the trade window, or notices; and a setting that hides
roles.

- `ChatRoster` holds the server's roles with the roster and makes every role's
  `RoleMark`: the role's color and its letter, the name's first character in
  upper case.
- `RoleBadge` (`ui/widgets/`) draws both forms: the mark, a square chip holding
  the letter, before a name in the chat's lines, the player list, the party
  panel, and on nameplates; and the whole badge, the role's name in a chip, in
  the [player menu](#player-menu). The letter is centered by its outline's
  exact bounds (`Fonts::FindHeadingBounds`), since the baked glyph's box widens
  to whole pixels.
- A role given, taken, renamed, recolored, or deleted shows without a
  reconnect: each arrives as a roster change ([Network](network.md#roles)), and
  every reader keys on the roster's revision.

## Player menu

Goal: wherever another player's menu opens, a right click on its name in the
chat's lines, the [player list](#player-list), or the framed
[party panel](#party-panel), or Activate on its character
([below](#player-menu-in-the-world)), it looks the same and says who the player
is and where: its name, level, role, and location, then whisper,
[trade](#trade-window), [party](#party-items), and [friend](#friends) items,
and a manage submenu with the player's [voice volume](#player-voice-volume) and
[mute and vanish](#mute-and-vanish). Non-goals: the player's race, the name of
a location whose plugin the local game lacks (names are not on the wire), and
following a level-up or a move while the menu is open.

- `ChatPlayerMenu` is the menu's content. Each window that opens it holds one,
  calls `Open` with the roster entry, and `Draw` inside its popup, which
  reports a whisper for the window to handle.
- `Open` asks `PlayerDetails` (`sync/chat/`) for the player's slot, replacing
  any earlier request. The next pass serves it on the game thread
  ([Sync pipeline](sync-pipeline.md#frame-sequence)): a peer with an actor from
  its latest appearance and checkpoint; any other player is asked of the server
  with `Network::RequestInspection` ([Network](network.md#inspection)), since
  an appearance kept after a peer left range may be old.
- The location's name (`Forms::GetLocationName`) is the first full name found
  among the interior cell, the location, and the worldspace. None resolving, as
  when the player's plugins are not loaded, shows as unknown; a player outside
  the world shows as out of the world.
- The local answer also says whether the player's character is near enough to
  trade (`Details::inTradeRange`, [Trade](trade.md#invitation)).
- `PlayerDetails` keeps the level and location of each answer by session for
  the rest of the run, so `Open` shows the known details at once and still asks
  for fresh ones. With nothing known the menu holds the location line's height,
  so it does not grow under the cursor. After `kDetailsWaitSeconds` (2) it
  stops waiting.
- Whisper is disabled for a player without a slot, which only an offline row
  opens the menu for; the submenu works for such a player too, since its
  settings are kept by session. The local player and a player without a session
  get no friend item or submenu.
- `BeginSubmenu` draws the submenu's label and a rounded chevron of its own in
  place of `ImGui::BeginMenu`'s triangle.

### Party items

`ChatPlayerMenu::DrawPartyItems` shows what the local player can do about the
menu's player in [Party](party.md), from a `PartySync::View` copied when its
revision changes, for any other player with a session:

| The menu's player | Items |
| --- | --- |
| Its invitation waits for the local player's answer | Accept and decline, as the [prompt](#party-prompt)'s keys do |
| A member of the local player's party | None: the leader removes members from the [party panel](#party-panel), and leaving is on it |
| Anyone else | Invite, disabled for a player without a slot, while the local player's invitation to that player is unanswered (`View::IsInvited`), and while the party's members and invitations out fill it |

## Player menu in the world

Goal: activating another player's character, or the mount it rides, with
Skyrim's Activate key opens that player's [player menu](#player-menu) at the
crosshair. Non-goals: another crosshair prompt and gamepad navigation.

- `RemoteActorActivation` (`runtime/`) is a `TESActivateEvent` sink. Remote
  actors keep their blocked activation, so Skyrim starts no dialogue, but the
  event is still sent ([Remote actor](remote-actor.md#spawn)). It queues the
  form ID of a registered remote actor that is not dead, the latest one
  winning, since Skyrim activates on a worker thread.
- The next pass finds the peer whose actor or mount has that handle and gives
  its slot to `PlayerActivation::Activate`. A player the roster does not list
  opens nothing.
- `WorldPlayerMenu` takes the request when no window holds focus and takes
  focus; otherwise the request is dropped. The menu opens with its corner in
  the middle of the screen. The chat stays closed.
- Picking an item, a click outside the menu, Escape, and the keyboard key
  mapped to Activate close it and give input back to the game. Escape and
  Activate are release keys, so Escape does not open the journal, and Activate
  does not activate again.
- Whisper releases focus and leaves the player with
  `PlayerActivation::RequestWhisper`, which the chat takes, opening with the
  whisper as its [send target](#send-target).

## Trade window

Goal: the overlay half of [Trade](trade.md): an invitation shows without taking
control from the player, and an open trade takes the screen: one fixed panel
with the player's items and both offers, beside the hovered item's model and
numbers as the vanilla inventory shows them. Non-goals: gamepad navigation, an
offer's total weight and value, sorting the peer's offer, placing items in the
grids, item sizes on the grid (every line takes one cell), and zooming the
model.

The windows read `TradeSync::View`, copied when its revision changes, and send
commands (`RequestTrade`, `AnswerInvitation`, `Cancel`, `SetOfferCount`,
`Accept`) that the next pass applies on the game thread; neither touches an
engine object.

### Prompt

- `TradePrompt` draws while a trade is requested, invited, or inviting, as a
  `MenuFrame::BeginPrompt` panel under the compass, with a message, the key
  hints, and the seconds left. It never takes focus to show.
- Requesting and inviting look the same, so the prompt keeps its size when the
  server's invitation arrives. An unbound action's hint is left out; the
  invited player then answers from the player menu.
- `IsFocusKey` takes `AcceptInvitation` while invited and `DeclineInvitation`
  while invited or inviting, and nothing otherwise, so the keys stay the
  game's. The key that gave focus answers, and the prompt gives focus back in
  the same frame.

### Window

- `TradeWindow` takes focus with `TakeFocus` once the view is open, also from
  the chat or the player menu, and takes the whole display over the
  [backdrop](#backdrop). A window kept from focus by a game menu retries each
  frame and gives the trade up with `FAILED` after `kFocusWaitSeconds` (2); one
  that had focus and loses it, other than by
  [lending it to the chat](#chat-in-a-trade), cancels with `MENU`.
- The window is laid out as three columns centered together on the display: the
  [chat](#chat-in-a-trade); the trade itself, a framed panel that cannot be
  moved or resized; and the [preview column](#preview-column). The layout is
  drawn at the overlay's font size where the display holds it, and otherwise at
  the largest that does (`GetLayoutFontSize`), so it looks the same on 16:9 and
  every wider display.
- The panel holds the player's items on the left, and on the right the peer's
  offer above the player's own, each a grid of 5 × 3 cells, one line per cell
  in offer order, which holds a full offer of 15 lines
  ([Trade](trade.md#offers-and-acceptance)).
- A cell shows the item's [thumbnail](#3d-preview) and the count above one, or
  the name while thumbnails are off or unavailable. Hovering a cell shows the
  item in the preview column at once.
- Clicking an own cell that offers one item removes its line; one that offers
  more opens a popup with a count field and a remove button. Typed text applies
  only on Enter or focus loss, so a 0 on the way to another count does not
  remove the line.
- The peer's offer shows names as the local game resolves them, without lines
  it cannot receive.
- While a player has accepted, its grid is marked in `Theme::kPositive` and its
  heading says so, so the state does not rest on color alone.
- The player's items have a search field and a category, matched again only
  when either or the inventory changes. A click on a single item offers it, and
  on a stack opens a popup whose button or Enter offers the count; it closes
  when the inventory changes, since its row may then be another item. Disabled:
  rows not yet offered while the offer is full, rows that cannot be offered or
  the other game [cannot receive](trade.md#offers-and-acceptance), and rows
  whose plugins it has not yet reported on (`InventoryLine::checking`,
  [plugin check](trade.md#plugin-check)).
- The footer holds Accept, disabled while blocked or accepted, and Cancel,
  which Escape repeats when no field or popup claims it. `TradeSync`'s reason
  Accept is unavailable is the disabled button's tooltip rather than a line,
  since it mostly lasts a round trip after each edit and would flicker.

### Chat in a trade

Goal: players can talk while trading without cancelling it, with the chat in
view beside the trade. Non-goals: the [player list](#player-list) and the
[player manager](#player-manager) during a trade, and resizing or moving the
docked chat.

- In each frame the trade window draws its panel, it gives the chat its
  layout's left column and font size (`TradeDock::Set`). The chat window,
  registered after it, draws there in the same frame, whether or not it holds
  focus.
- The trade lends the chat focus ([Input focus](#input-focus)) on
  `[Controls] OpenChat` while no trade field or popup has the keyboard, and on
  a click on the docked chat, which goes on to what it hit. Without focus the
  docked chat only shows.
- When the docked chat appears, the send target becomes a whisper to the other
  trader (`TradeSync::GetOpenPeer`).
- While lent, the trade handles no Escape, so the Escape that leaves the chat
  does not cancel the trade. A line sent keeps the docked chat focused,
  whatever `[UI] CloseChatOnSend` says. A click on any of the trade's windows
  takes focus back, keeping the chat's text.
- A game menu taking input releases both, and the trade cancels with `MENU`. A
  trade that ends while the chat holds focus leaves the chat open at its own
  position and size.

### Preview column

The vanilla inventory's item display, right of the panel: the item's model
above a card with its numbers.

- It shows the item last hovered in the item list or either grid, and keeps it
  while the cursor is elsewhere. A row of the player's is found again by form
  and name when the inventory changes, since rows can move, and a peer line by
  `PeerLine::id`; the column empties when it is gone.
- The model spins and can be turned by dragging ([3D preview](#3d-preview)).
  With `[UI] ItemPreview` off its square stays empty.
- The card (`ui/trade/ItemCard`) is laid out as the vanilla inventory's item
  card and shows the item's [details](trade.md#item-details): the name with its
  count; why a row cannot be offered; damage or armor rating of one item, and
  weight and value of the whole count; each effect as the game words it; and
  the charge. `MeasureItemCard` lays it out without drawing before the window
  begins, and the window is that tall, up to the panel's bottom, where a longer
  card scrolls.

## Party

The overlay half of [Party](party.md): the invitation prompt, the panel with
its buttons, and the leader's party preferences window. They read
`PartySync::View`, copied when its revision changes, and send commands that the
next pass applies on the game thread. The [player menu](#party-items) carries
the rest.

### Party prompt

`PartyPrompt` draws while another player's party invitation waits for an answer
and no trade is under way: both use the place under the compass and the answer
keys, so a party invitation waits behind a trade. It works as the
[trade prompt](#prompt) does, with `[Controls] AcceptInvitation` and
`DeclineInvitation` taken only while it is shown (`PartySync::HasInvitation`).

### Party panel

- `PartyPanel` draws while the player is in a party, in a game with the world
  on screen (`IsGameViewShown`), at its [position](#party-panel-position). One
  row per other member, leader first, in joining order; the local player is
  left out, so a panel with no crown tells the local player that it leads.
- Each row has the member's race portrait (`RacePortrait`), its name with the
  leader's crown and the [role](#roles) mark, its
  [level](party.md#level-and-race), and its health bar. A disconnected member
  shows the offline mark in the portrait, and a connected member at 0 health,
  which in a party means [down](damage.md#down), the down mark. Only the ten
  playable races of `Skyrim.esm` have marks (`kRaceGlyphs`); any other race
  shows the unknown mark, since a modded race has no known vanilla counterpart.
- **Health bar:** it follows `PartyVitals` ([Party](party.md#health)) without
  numbers. Its fill, lost part, and texture are laid per pixel by one pixel
  shader (`HealthBar::Draw`, `GPU::AddShaded`), with plain rectangles while the
  shader is unavailable. When health drops, the lost part stays for
  `kTrailHoldSeconds` and then drains; a rise fills the bar faster, since
  health arrives in steps up to four times a second. Any health above zero
  fills at least one pixel, so only a member that is down or disconnected has a
  bar without a fill. The panel keeps this per session (`UpdateShownHealth`),
  and takes a member's first sent health at once, with neither a lost part nor
  a rise ([Party](party.md#health)).
- **Shadow:** unframed, the panel has no background of its own;
  `PartyShadow::Draw` lays one dark smoke-like shape behind all rows, evaluated
  by a pixel shader over one rectangle, so the CPU does no per-row work. The
  smoke rises with time (`kRiseCellsPerSecond`); the two noise reads that shape
  it rise at different speeds, so it changes shape instead of sliding up as one
  picture. While the shader is unavailable the panel has no shadow.
- **Location:** a connected member that is not
  [nearby](network.md#nearby-players) has its [location](party.md#location)
  where the others have the bar (`DrawLocation`), cut to the bar's width. The
  panel copies the nearby players every 0.5 s.
- **Framed:** without the open [chat](#chat), the panel takes no input and goes
  behind every other window. While the chat is open, not docked in a trade or
  showing the player manager alone, `ChatWindow` calls `FramePartyPanel` in
  each pass, and the panel is framed as the chat is, in front of the chat's
  windows, with buttons under the rows. The rows keep their place on screen.
  Framed and unframed are two Dear ImGui windows, so the panel
  [cross-fades](#window-fade) between them. Framed it has:
  - for the leader, a button for the [party preferences](#party-preferences),
    one that disbands the party, and a close icon on each row that removes the
    member at once, offline too (`PartySync::Kick`); for a member, a button
    that leaves. Leaving and disbanding (`PartySync::Leave`) ask no
    confirmation;
  - a portal button (`PortalButton::Draw`) before each location shown, which
    calls `PartySync::Teleport` ([Party](party.md#teleport)); while
    `PartySync::View::teleportBlock` keeps the player from teleporting it is
    disabled, and its tooltip says so;
  - a click on a connected member's name that whispers it, and a right click
    that opens its [player menu](#player-menu), offline too. The panel draws
    after the chat, so a whisper waits until the chat's next open pass takes it
    (`TakePartyPanelWhisper`).

#### Party panel position

`[UI] PartyPositionHorizontal` and `PartyPositionVertical`
([Configuration](configuration.md#ui)) place the upper left corner of the
panel's window, as the chat's [position](#position) does. The settings window
shows no slider for them, and its Defaults keep them. The corner is moved back
onto the screen for the window's current size without changing the stored
value. Only the framed panel moves, dragged by any part that takes no click
itself, as the open chat moves.

### Party preferences

The leader's window for the party's settings, over the open chat, in three
groups: `kPartyGroupEnemies`, `kPartyGroupWorld`, and `kPartyGroupOther`.

| Row | Follows | Sends |
| --- | --- | --- |
| Shared enemies ([Sharing](shared-enemies.md#sharing)) | `View::sharedEnemies` | `PartySync::SetSharedEnemies` |
| Enemy health ([Health scaling](shared-enemies.md#health-scaling)), a slider over `0..100` percent in steps of 10, shown while shared enemies is on | `View::enemyHealth` | `PartySync::SetEnemyHealth`, once on release |
| Shared time and shared weather ([Shared weather and time](party.md#shared-weather-and-time)) | `View::sharedTime`, `View::sharedWeather` | `PartySync::SetSharedTime`, `SetSharedWeather` |
| [Shared mechanisms](shared-mechanisms.md) | `View::sharedMechanisms` | `PartySync::SetSharedMechanisms` |
| [Friendly fire](party.md#friendly-fire), hidden with its group while the server forbids party damage | `View::friendlyFire` | `PartySync::SetFriendlyFire` |

- A click disables its own switch for 3 s (`Change::kCooldownSeconds`), also
  when the window is closed and opened again, so a setting cannot be flipped
  back and forth for the whole party. The slider has no cooldown, since only
  the leader's game applies its value.
- Every control shows its new value for those 3 s, since a view copied for
  another reason may come before the server's answer; then it shows the party's
  again.
- Each change also saves that setting as the player's preference for the
  parties it forms later
  ([`[PartyPreferences]`](configuration.md#partypreferences)). The window shows
  the party's current settings, not the saved ones.
- `ChatWindow` places it as it does the [player manager](#player-manager), and
  opening either closes the other. Escape closes it before the chat. It also
  closes with the chat, when the chat docks in a trade, and once the local
  player no longer leads (`PartyPreferences::Refresh`).

## Voice chat

Goal: a player sees who is speaking, whether it is heard itself, and can set
how loud each player is, without leaving the game. How voice is captured,
carried, and played is in [Voice chat](voice-chat.md).

- A speaking peer's nameplate and its row in the [player list](#player-list)
  have the [logo](#logo) font's speaker glyph. It shows whether the peer is
  heard, not how loud.
- `VoiceIndicator` shows the microphone glyph while the player is heard, on the
  background draw list, over the trade's [backdrop](#backdrop) and under every
  window. It shows nothing outside a game, while `UI::IsGameViewShown` is
  false, or with `[Voice] Indicator` off. `[Voice] IndicatorPositionHorizontal`
  and `IndicatorPositionVertical` place its lower left corner as the chat's
  [position](#position) settings place the chat's. While the pointer is over
  either slider, the settings window calls `UI::PreviewVoiceIndicator` with its
  draft's positions, and the indicator draws there, heard or not.
- The `[Voice]` page has rows of its own: an audio device combo
  (`SettingsVisitor::AudioDevice`) of the system's default, `None` for the
  input, and the devices `VoiceChatSync::CopyDeviceNames` lists, with a saved
  device that is not plugged in kept; and the input meter
  (`SettingsVisitor::InputMeter`), a bar of the microphone's level with a mark
  at `ActivationLevel`. While the voice relay cannot be reached
  (`LocalStatus::relayUnreachable`, [Voice chat](voice-chat.md#relay-link)), a
  line at the top of the page says so.

### Player voice volume

Goal: a player can set how loud it hears each other player's voice, from that
player's [player menu](#player-menu), and the setting lasts across games on the
same server. Non-goals: telling the other player, a list of changed volumes,
and a volume for the local player.

- The manage submenu starts with a slider from 0 to
  `PlayerFilters::kMaximumVolume` (200) percent in steps of 5, at 100 until
  set. A drag applies each step at once with `PlayerFilters::SetVolume` without
  saving; the release saves it once (`SaveVolume`), rather than writing the
  file every frame.
- `VoiceChatSync` scales the speaker's gain and reverb send by it; at 0 the
  voice is left out as a muted one is ([Voice chat](voice-chat.md#playback)).

## Settings window

Players change `PlayerHub.ini` ([Configuration](configuration.md)) in game and
see the result at once. The game is not paused; the world keeps running and
peers keep seeing the player.

- `[Controls] OpenSettings` opens it during gameplay as a focus key and closes
  it again as a release key. The close button or Escape also closes it; Escape
  first goes to an active text field, open list, or a
  [key binding](#key-bindings) waiting for a key. Any menu taking input closes
  it too.
- Every opening starts from the live configuration; closing discards unapplied
  default look edits and text still being typed. The section that was open
  stays open, except that an opening with no display name applied shows
  `[Connection]` with the keyboard in its field.
- It is centered the first time it opens in a game session; later openings keep
  its position and size, which live in ImGui's window state only.
- A sidebar under the [logo](#logo) lists one item per file section in schema
  order, with the connection status at its bottom
  (`ConnectionControls::DrawSummary`). The page beside it shows the open
  section's title, comment, and settings; only the settings scroll.
  `[PartyPreferences]`, a `FileSection`, has no item.
- Widgets come from the same `Config::Describe` visitor that reads and writes
  the file ([Schema](configuration.md#schema)), so a new setting appears
  without UI code: a switch for a bool, a slider for an unsigned value or a
  percentage, a text field for a string, an [item picker](#item-picker) for a
  form, a combo for a choice, a button for a key
  ([Key bindings](#key-bindings)), and swatches for a color
  ([Accent color](#accent-color)). A setting's comment is its row's tooltip. A
  row the schema shows only while a value is true (`ShowNextIf`) is left out
  while it is false, and its invalid text is dropped. A `Layout` setting is not
  drawn.
- Edits in every section but `[DefaultLook]` take effect and are saved as they
  are made, with no button: a slider when it is released, so a drag neither
  saves the file every frame nor resizes the window's content under the cursor,
  and text when editing ends, so a half-typed address never reconnects. Text
  that does not parse is marked invalid and leaves the setting at its last
  valid value. A line appears while the file could not be saved.
- Each page but `[Connection]` has a Defaults button that restores the settings
  the page shows. `[UI]` keeps the chat's [size](#size), which the page does
  not show.
- `[DefaultLook]` keeps its edits until Apply, since a look is put together
  from several picks and each apply can publish new equipment and appearance
  revisions to peers. Its footer has Defaults, Revert, and Apply, none of which
  touches the other sections.
- `[DefaultLook] Preset` (`SettingsVisitor::Preset`) is a combo of a none row,
  then the presets `LookPreset::List` finds; opening it lists the folder again,
  so a preset saved in RaceMenu meanwhile appears. Lines under it report
  `DefaultLook::GetPresetOutcome` for the staged preset and race: that it could
  not be read, or how many parts were replaced or left out.
- `SettingsWindow` holds one draft `Config::PluginConfig` and applies the
  draft's other sections whenever they differ and no slider or color picker is
  active.
- The page is drawn before the sidebar, in one `Config::Describe` pass that
  also collects the section names, so a picked section shows from the next
  frame, after a text field being edited has seen its editing end.

### Accent color

The `[UI] AccentColor` row has the swatches
`Config::UISettings::kAccentSwatches`, then a custom swatch that opens a picker
with a hex field. A click on a swatch applies its color; the picker applies on
release or when the hex field's editing ends, since each apply saves the file.
The new accent shows everywhere from the next frame, including the `Accent`
[frame](#menu-frame).

### Unsynced locations

The `[Gameplay]` page ends with a button
(`Config::SettingsVisitor::UnsyncedLocations`) that opens the list of
[unsynced locations](sync-pipeline.md#unsynced-locations), which is not in
`PlayerHub.ini`.

- `UnsyncedLocations` draws the list as a window of its own, owned by
  `SettingsWindow`: a search field, a row per location with a button that
  removes it (`UnsyncedCells::Remove`), and a button that adds the player's
  current interior (`UnsyncedCells::AddLocalCell`), disabled outside an
  interior and while it is already listed.
- It copies the list only when `UnsyncedCells::GetRevision` changes.
- Escape closes it before the settings, and closing the settings closes it.

### Key bindings

The `[Controls]` page binds each key
([Configuration](configuration.md#controls)) by pressing it.

- A row's button shows its key's label. A click makes it listen; the next key
  or middle or side mouse button pressed is bound and applied at once. Escape,
  the key it already has, and a left or right click end it without a change.
- Backspace unbinds the action. `OpenSettings` and `OpenChat` are the only ways
  to open their windows, so Backspace there restores the default instead
  (`SettingsVisitor::Key`'s `a_cleared`).
- A reserved key, and a key another action has, show a line saying so, and
  listening goes on.
- While a binding listens, `SettingsWindow` returns true from
  `Window::CapturesKeys` ([Input focus](#input-focus)), and keeps the first key
  in an atomic until the overlay's next frame takes it, since the input thread
  writes it.

### Connection controls

`[Connection]` is one step: the name peers see, and joining with it.
`SettingsWindow` draws `[Connection] DisplayName` as a field with the
connection button beside it (`ConnectionControls::DrawButton`), and one line
under the two (`DrawNotice`).

- The field takes only the characters a display name may hold and at most
  `Multiplayer::kMaximumDisplayNameLength` of them. Applying it by a click
  elsewhere never connects; Enter applies its text and connects like a press of
  the button when that could connect (`CanConnect`).
- The field is editable only while disconnected, because a session takes its
  display name from the hello ([Network](network.md#sessions)).

The button and Enter in the field are the only controls that connect. The
button follows `Network::GetConnectionState`, so it never claims a state the
transport has not reached:

| State | Button | Press |
| --- | --- | --- |
| Connected, connecting | disconnect, cancel | stops wanting a connection |
| Disconnecting | disabled | — |
| Disconnected, the field holds a display name | connect | wants a connection |
| Disconnected, the field is empty or invalid, `CustomServer` is on without an address, or the [vanilla intro](network.md#vanilla-intro-hold) holds the connection | connect, disabled, with the reason as its tooltip (`GetButtonLock`) for the last two | — |

Connecting goes by the field's text: pressing the button ends the field's
editing, which applies the text before the press lands, so a name that was only
typed connects with one click.

The line under the field tells that the name is too short, else, while
disconnected, why the server refused the connection
(`Network::GetConnectionRefusal`, `FormatRefusal`) until the button connects
again; `kKicked` shows nothing there, since the disconnect [notice](#notices)
told the player. Otherwise it keeps its height empty, so the rows below do not
move.

Not wanting a connection closes it and removes every remote player until the
next connect. Applying an address or switching `CustomServer` or `ServerTls`
keeps a live connection on its server; the next connect goes to the server they
now name ([Network](network.md#connection)).

### Community links

The bottom of the `[Connection]` page holds buttons to the mod's community
pages (`CommunityLinks`), a Discord invitation and a Ko-fi page, each opening
the default browser. The URLs come from the `discord_invite` and `kofi_url`
xmake options (default empty), passed as the `PLAYERHUB_DISCORD_INVITE` and
`PLAYERHUB_KOFI_URL` defines; a build without one has no button for it. The
defines are present even when empty, because xmake 3.0.6 recompiles for a
changed define but not for one that was added. A value that does not start with
`https://`, or that holds whitespace, a quote, or a backslash, fails the
configuration. `ShellExecuteW` runs on a detached thread, because it waits for
the browser to take the URL.

## Item picker

`UI::ItemPicker::Draw(id, value, default, filter, allowNone)` draws one form
field as a searchable dropdown of loaded items that fit the setting's filter,
instead of typing `Plugin|FormID`. The catalog and filters are in [Appearance
and equipment](appearance-and-equipment.md#item-filter-and-catalog).

- The closed field shows the item's name, or its `Plugin|0xID` marked for a
  missing plugin or an item the filter rejects. A value for a plugin that is
  not loaded can still be written to the file.
- The open list has a search field and a two-column table of name and plugin;
  only visible rows are drawn. A setting that may be empty (`allowNone`) has a
  none row first.
- While the value differs from the setting's default, a reset button beside it
  sets the default.
- With `[UI] ItemPreview`, a panel beside the list shows the hovered item's
  model. Race lists have none, since the inventory renderer shows only items
  (`Forms::HasModel`).

### 3D preview

`UI::ItemPreview` renders one item at a time through the game's own inventory
renderer (`Inventory3DManager`): as the model of one panel (`DrawModel`, the
trade window's [preview column](#preview-column) and the item picker's panel)
or as cached thumbnails for many cells (`DrawThumbnail`).

- **Scheduling:** `Update` runs before `ImGui::NewFrame`, when the game frame
  is finished and the overlay has not drawn, and picks one form to have loaded
  (`ChooseWork`): the model's when its first capture, a turn, or a new size is
  due, then stills waiting for their first capture, then refreshes, animation,
  and the spin. A load serves its whole form (`ServeLoaded`), so adding the
  hovered item to an offer captures its cell's still without loading again.
  When no window drew a model or a thumbnail in the previous frame, it unloads
  the item and calls `End3D`; if an item menu opened meanwhile, that menu owns
  the renderer, so the state is dropped without calling it.
- **Rendering while unpaused:** `Render` (ID 52727) draws nothing unless
  `UI::numDisablePauseMenu` is positive, as it is while an inventory menu is
  open. The overlay is not a menu, and opening one would take input focus, so
  `ItemPreview` sets the count for the call and restores it.
- **Capture:** a job captures once the model is attached, one more update pass
  has run, and every diffuse and normal texture of its lighting materials has a
  D3D view. It saves a rectangle of the frame target, clears it, renders,
  copies the rectangle out, and puts the saved pixels back. A model that has
  not rendered within `kCaptureTimeoutSeconds` (5) fails; one whose textures
  are still missing then is captured as it is. Each capture is repeated
  `kRefreshDelaySeconds` (1.5) later from a fresh load, for textures that
  complete by a path the readiness check does not see.
- **Coverage:** the model is rendered twice, cleared to black and to white, so
  its coverage can be told from the difference, since the frame target's alpha
  is not coverage. It then floats over the backdrop with a premultiplied blend.
  A thumbnail is captured once on its cell's opaque background and drawn with
  blending off.
- **Anti-aliasing:** the model is fitted and captured at twice the pixels it is
  drawn at (`kSupersample`), and a thumbnail reduced through its mips. Captures
  render with the game's TAA off (`ImageSpaceManager`'s `taaEnabled`), which
  converges over the inventory menu's frames but leaves a single capture soft.
- **Light:** the inventory scene sets no directional ambient, so the lighting
  shader would take the world's. `CaptureAmbientScope` sets a uniform one with
  ID 105643 (SE 98989), as MistMenu's render does, and restores the state's
  fields, so an item looks the same wherever it is captured.
- **Turning:** a turn calls the inventory menu's own rotation (ID 51778, SE
  50902) with the angles dragged since the last capture. The model spins about
  its vertical axis at `kSpinRadiansPerSecond`, captured at most 30 times a
  second (`kSpinCaptureIntervalSeconds`), since each capture renders the
  inventory scene twice on the main thread. A light does not spin, since ID
  51778 does not turn it.
- **Shared loads:** `LoadInventoryItem` (ID 51758) reuses a model still in
  `loadedModels` as it was left, so `ItemPreview` keeps the game's transform of
  each form at its first attach (`gameTransforms`) and starts each still from
  it, and each model capture from the model's kept transform.
- **Animated models:** a model with a time controller or effect data on a
  shader property, such as an enchantment's glow, is captured on every update
  that has no other job. The game attaches the glow shortly after the model, so
  a form with its own enchantment is watched for `kEffectWatchSeconds` (0.5),
  and its still waits for effect data for at most `kStillEffectWaitSeconds`
  (0.25).
- **Thumbnails** are kept per form and background in 64 slots of one atlas; a
  new one takes a free slot, else the one drawn longest ago that no window drew
  this frame. `DrawThumbnail` returns `kLoading` or `kUnavailable` for the
  caller to draw something else.
- The preview turns itself off for the session with one warning when the
  overlay does not run on the bound main-loop thread
  (`GameThread::IsAuthoritative`), the inventory renderer is missing, or its
  textures cannot be created. `Item preview` and `Item thumbnail` lines log
  each capture and why one failed.

## Localization

The overlay's text and the notices are in English, compiled into the plugin, or
in a translation read at startup from a gettext PO file in `PlayerHub/locale/`
beside the DLL. The distribution ships the game's official languages there:
French, German, Italian, Spanish, Polish, Russian, Japanese, and Traditional
Chinese. Anyone can add a language by putting another `<code>.po` there and
restarting ([Translation files](#translation-files)). Until the player picks
one with `[UI] Language` ([Configuration](configuration.md#ui)), the language
is the game's: the translation whose `X-Skyrim-Language` header matches
`sLanguage:General` from the game's INI, or English when none does.

- The `[UI] Language` combo lists English and then every loaded translation
  (`Text::GetLanguages`), each by its own name (its `LanguageName` text). A
  code with no loaded file uses the game's language and logs so once.
- `Text::Select` applies the setting before `Fonts::Load` and then in every
  frame where `Config::GetRevision` has changed, before `ImGui::NewFrame`. When
  the new language puts another Han font first ([Fonts](#fonts)),
  `Fonts::Update` calls `ImFontAtlas::Clear` and loads the fonts again. `Clear`
  rather than `ClearFonts`, after which ImGui packs the new glyphs into the
  same texture without erasing it.
- Every displayed text has a `Text::ID`. Its text comes from `Text::Get`,
  `Format`, or `FormatPlural`. English is complete and is the fallback for any
  ID a translation leaves untranslated, marks fuzzy, or has rejected. Selecting
  publishes a table through an atomic pointer, so `Get` from any thread is an
  index into the current table.
- `Text::Initialize` runs once, on the overlay's first frame before the fonts
  load, and again when the game's data loads in case the overlay never started.
- A text is a `std::format` string. Each translated text is checked against the
  English one when its file loads: it may use only fields the English has, with
  the same index and format spec, and a text that is not a plural form must use
  all of them. So formatting cannot throw, and a translation can reorder its
  arguments with `{0}` and `{1}`.
- A plural text has as many forms as its file's `Plural-Forms` header gives, up
  to `kMaximumPluralForms` (6). `Text::GetPlural` picks the form with the rule
  of the file the text came from (`Text::Gettext::PluralRule`), and
  `FormatPlural` passes the count as argument 0.
- A sentence that draws an argument in another color is a format whose fields
  `Text::Split` cuts out, so a translation places the name or key where its
  word order needs.
- What stays English: the INI file's comments and header, so the file is the
  same whatever the language ([Schema](configuration.md#schema)); config keys
  and values; wire values; and log lines. Item, race, and effect names, and the
  tempering tiers (`sHealthDataPrefixWeap1`–`6`, `sHealthDataPrefixArmo1`–`6`),
  come from the game's own data.
- The [item card](#preview-column) lets lines break between Japanese and
  Chinese characters, which have no spaces between words.

### Translation files

The texts are gettext PO files, so standard tools (`msgmerge`, `msgfmt -c`, PO
editors) work on them. The translations are read at startup rather than
compiled in, so a community translator can make, fix, and share a language
without a plugin build.

- `locale/playerhub.pot` is the English source and the list of IDs. Each
  entry's `msgctxt` is its `Text::ID` without the `k` prefix, and a `#.`
  comment tells translators what each field is. An entry with fields needs the
  `c++-format` flag.
- A translation is `<code>.po`, and the file name is its code. Its `Language`
  header is the same code; its `X-Skyrim-Language` header, for a language the
  game has, names the `sLanguage:General` value that selects it. The build's
  `after_build` step copies `locale/*.po` and the template to
  `PlayerHub/locale/`.
- `Text::Initialize` skips a file, logging
  `Localization: skipping <file>: <reason>`, when its name is not a language
  code (`Text::IsLanguageCode`) or is `en`, when another file has the same
  code, past 254 translations, over 4 MiB, when it does not parse, or when its
  `Plural-Forms` is missing or invalid.
- Within a file, an entry with an unknown or repeated `msgctxt` is skipped, and
  one that translates another English text than the template's, has the wrong
  number of forms, or has fields that differ from English is rejected with a
  warning naming its file and line.
- The `locale` rule (`locale/xmake.lua`) runs `generate.lua` in xmake's prepare
  stage and writes `TextID.h`, `English.h`, and `English.cpp` to the target's
  autogen directory. Nothing generated is committed. The generator is xmake Lua
  because the Windows build runs under wine without Python.
- The build checks every `locale/*.po` as the plugin does when it loads one,
  and fails, naming the file and line, on anything the plugin would skip or
  reject, on a `fuzzy` entry, and on a `Language` header other than the file's
  code. It warns of a file that translates only some texts.
  `xmake l locale/generate.lua [outdir]` runs the same checks without a build.
- To change a text, edit the template, run
  `msgmerge -U <code>.po playerhub.pot` for each translation, update the
  entries it marks `fuzzy`, and build. To add a language, make `<code>.po` from
  the template, set its headers, translate it, and put it in
  `PlayerHub/locale/`, or in `locale/` to ship it with the plugin.

## Engine assumptions

IDs are 1.7.104's, read from its disassembly, with SE IDs matched against
1.5.97 where given.

1. `BSShaderManager::GetTexture` (ID 105640) reads a texture file synchronously
   on the model loader thread. Some first captures still lack textures although
   every lighting texture has its `rendererTexture`; what they miss is not
   identified, and the refresh capture covers it.
2. `LoadedInventoryModel::itemBase` of the model `LoadInventoryItem` attaches
   is the form passed to it. A reused entry is found by its model object (ID
   51771) and keeps its `itemBase`, so two forms sharing one model object
   within a run would leave the second waiting until its capture timeout.
3. ID 51778 turns the last loaded model about its bound's center by changing
   its local transform, which `Render` does not reset. `NiAVObject::Update` (ID
   70251) with a time of zero brings the world bound up to date without a
   visible step of the model's controllers.
4. ID 105643 writes only the ambient fields `CaptureAmbientScope` restores and
   its color copy at ID 414646 (SE 527705), and nothing else in the frame reads
   `taaEnabled` while a capture has it cleared.
5. What attaches an enchanted item's glow is not traced. Only forms with their
   own enchantment get one, and `Render` with the count at zero still lets it
   attach.
6. The state `PassScope` puts back is all the engine's state tracking relies
   on.
7. Dead keys compose in the polling thread's own keyboard state, so a dead key
   pressed while the poll changes threads may be lost.
8. `Actor::HasLineOfSight` (ID 53829, SE 53029) on the player calls ID 40520
   (SE 39444), which casts its ray on collision layer `0x29` from the camera.
   Other remote actors and the target's own collision do not block it.
   `WorldRootCamera`'s `worldToCam` at the overlay hook is the matrix the frame
   was rendered with, and its fourth row gives a depth that is positive in
   front of the camera.
9. A character the engine culls, as behind an interior's walls, keeps its
   head's last pose while its root still moves all bones, so a party member's
   marker follows it.
10. `sLanguage:General` holds `ENGLISH`, `FRENCH`, `GERMAN`, `ITALIAN`,
    `SPANISH`, `POLISH`, `RUSSIAN`, `JAPANESE`, or `CHINESE` (Traditional) by
    the overlay's first frame.
11. Under Community Shaders' HDR output, item captures draw on the UI texture
    that `kFRAMEBUFFER` then names. Its frame generation proxy's swap chain
    buffer has both D3D12 sharing flags, and a real swap chain's buffer has
    neither (read from its source).
12. `BSTEventSource<InputEvent*>::SendEvent` calls its sinks with an empty list
    as with any other, and stops at the first sink that returns `kStop`.
13. No menu that stays open during play has `kUsesMenuContext` or
    `kUsesCursor`, and every menu an unpaused-menu mod keeps running has one of
    them.

## Acceptance criteria

General:

1. `OpenSettings`, `OpenChat`, and `ManagePlayers` open their windows only with
   no menu open, the game receives no input until they close, and a key held
   from before keeps acting until released. With another plugin's ImGui menu
   bound to a letter or Delete, typing it into a field does not open that menu;
   while that menu is open, focus keys reach it and open no overlay window.
2. Every window, list, menu, and tooltip fades in when it opens and out when it
   closes, and the game has its input back as soon as a window starts to close.
3. The themed windows are in Sovngarde and the game's menu frame, and content
   never touches a knot at any size, `Scale`, or `BorderThickness`. With
   `PlayerHub/fonts/` or `PlayerHub/frame/` removed, the log warns and the
   windows use the system font and a plain border.
4. Below full `BackgroundOpacity`, every translucent surface shows the scene
   blurred behind it; at full opacity nothing is blurred. The frame rate with
   the chat open does not drop noticeably.
5. Switching the Windows input language while a field is open changes the
   layout of the next letters.
6. With `sLanguage=GERMAN` the overlay's text is German and `PlayerHub.ini`
   keeps its English comments. Picking another language switches the open
   windows in the next frame and survives a restart. A community `.po` appears
   in the combo after a restart, with untranslated texts in English.

Nameplates, notices, and hints:

7. Another player in view within `NameplateDistance` has their name above their
   head in every stance and mounted, and it fades behind a wall. A party
   member's stays there with its distance in meters until its character leaves
   the world. No name shows in menus, dialogue, with the HUD hidden, or with
   `Nameplates` off. Many players in view do not lower the frame rate
   noticeably.
8. Each notice fades after a time that grows with its length, over menus and
   the trade window, and a fifth pushes out the oldest. Connecting,
   reconnecting, and losing a connection each show one; quitting to the main
   menu shows none.
9. In a game with no display name, the hint names the `OpenSettings` key, which
   opens `[Connection]` with the keyboard in the field.

Chat:

10. Enter sends, the line appears for both players, and the chat closes, or
    with `CloseChatOnSend` off stays open. Escape closes without sending and
    does not open the journal. Sending while disconnected shows a note and
    keeps the text.
11. Each channel reaches the players in the [table](#chat), and `/g hi` is sent
    as written. A click on a name whispers only that player, and the next line
    whispers it too.
12. With `Ulf` and `Ulfar` online, `hi @u` lists both, and accepting one writes
    its name with the caret after it. The sent line sets `@Ulf` apart for every
    player, in the accent for `Ulf`; `mail@Ulf` stays plain.
13. A long text wraps and the field grows while the chat keeps its size. Typing
    or pasting stops at the character limit, in Cyrillic too.
14. A filter hides and shows only its channel's lines, marks new ones unread,
    and turns on by itself when the player sends there.
15. The chat resizes from every edge and corner with the opposite one in place,
    and moves by any part that takes no click; both survive a restart, and the
    chat stays on screen at any resolution.
16. A muted player's lines, earlier ones and whispers included, do not show,
    and unmuting shows every held line. A vanished player's character
    disappears at once, and stays gone after either game restarts; the player
    is told nothing. The player manager lists friends, muted, and vanished
    players of the connected server only, offline ones included.
17. A friend who connects is announced, and friends already online when this
    game connects are not.
18. A player's menu looks the same wherever it opens, also for a player far
    away, whose details fill in without the menu changing height. Activate on
    another player's character or its horse opens it at the crosshair without a
    dialogue, and closing it neither opens the journal nor activates anything.
19. With hundreds of players online the frame rate with the player list open is
    the same as with it closed.

Trade and party:

20. A trade invitation shows both players the prompt, which the trade keys
    answer without moving the character. Accepting opens the trade window on
    both screens, also over an open chat. Offer changes show in the other
    window within a moment. Escape, Cancel, and a message box or dialogue a
    script opens each close both windows.
21. The docked chat whispers the other player; `OpenChat` or a click lets the
    player type there, and Escape returns to the trade.
22. Both grids fill with textured thumbnails within a second or two and keep
    them. Hovering an item shows its model at once, anti-aliased over the blur,
    spinning evenly, and turned by dragging, equally bright in any light. The
    inventory and the world's lighting look normal afterwards. The layout is
    the same at 16:9 and 21:9 and at any `Scale`.
23. With the chat open, the party panel is framed and can be dragged; only
    distant connected members have the portal button. The leader's preferences
    open and close as the player manager does, a clicked switch takes no click
    for 3 s, and each change survives a restart as the player's preference.

Settings:

24. Settings apply and save as they are edited, sliders on release and text
    when editing ends; an invalid value is marked and never saved. Each page's
    Defaults restores only its own settings. `[DefaultLook]` applies only on
    Apply.
25. A typed name connects with one click on the button or Enter, and a click
    elsewhere only saves it. Connected, the button disconnects and the field is
    locked. A refusal shows under the field until the next connect.
26. A new install connects to the official server, whose address appears
    nowhere in the settings window or `PlayerHub.ini`. Switching `CustomServer`
    keeps a live connection; the next connect joins the server it then names.
27. A pressed key binds and saves at once; a key another action has is refused
    by name; Backspace unbinds, or restores the default for `OpenSettings` and
    `OpenChat`. Neither the game nor the window reacts to a key while a binding
    listens.
28. The item picker lists only matching items; nothing stays on screen after it
    closes.

Voice:

29. While the player is heard, the microphone shows at its configured position,
    also over an open trade's backdrop, and never with `Indicator` off. A
    player's voice volume applies while dragging and stays after either game
    restarts, only for that server.

## Known limitations

- Another plugin's [held input](#input-focus) is learned from the last list of
  keyboard or mouse input it dispatched, so a focus key pressed in the dispatch
  that opens that plugin's menu gets the previous state. The
  [trade window](#trade-window) still takes focus while another plugin holds
  input. A focused window keeps its keys only from plugins that take them from
  the input dispatch call.
- Under Community Shaders' frame generation the [backdrop](#backdrop) and
  [translucent surfaces](#background-blur) blur the scene without the HUD or
  menus. Under its HDR output without frame generation they are not blurred.
- A blurred popup over an overlay window shows the game behind that window, not
  the window. When one combo list or tooltip closes and another opens in the
  same frame, the first vanishes without fading out, since Dear ImGui reuses
  one window for them.
- After a [language switch](#localization), text composed before it, such as
  chat lines and notices, stays in the earlier language. The shipped
  translations are machine drafts. Dear ImGui draws neither right-to-left
  layout nor glyph shaping, so a translation into Arabic, Hebrew, or an Indic
  script does not display correctly. A new or edited file needs a restart.
- Opening more than five player menus within a few seconds can exceed the
  server's [inspection limit](network.md#inspection), and those menus show the
  known details, or the name alone.
- Any accent is accepted, so one close to the surfaces makes selection and
  hover marks hard to see.
- Nameplates are tested from the camera to the actor, so a name stays shown
  while only part of the character is in sight. Plates of players standing
  close together overlap.
- The menu frame is exported ahead of time from the vanilla art, so a mod that
  replaces it does not change the overlay's.
- The gamepad and keys with a modifier cannot be bound. Labels are a US
  layout's, since scan codes are positions, and editing shortcut letters
  (Ctrl+A/C/V/X/Y/Z) follow physical QWERTY positions. A key a mod or the game
  also uses is bound without a warning.
- A script none of the system fonts cover shows placeholders; emoji and an
  input method editor's composition cannot be typed, since Skyrim keeps only
  single `ToUnicode` characters.
- Chat lines and player names cannot be selected or copied. A mention is found
  against the players online when its line arrives. The send target, the
  filters, the whisper partners, and the sent lines last until the game exits.
- The player list sorts by folded bytes, so `Aela 194` comes before `Aela 2`.
  Names in scripts other than Latin, Greek, and Cyrillic match only in the case
  they are written in.
- Friends, mutes, vanishes, and volumes are kept per
  [server key](network.md#server-keys), so a custom server reached under
  another address starts with none.
- A gamepad's Activate opens the player menu, but the menu takes the mouse and
  keyboard only.
- A trade thumbnail or model shows the base form's model, without a player
  enchantment's glow. The atlas holds 64 thumbnails; more distinct items in
  view than that show names. A display narrower than about 1.07 times its
  height leaves no room for the preview column.
