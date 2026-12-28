# Terminology

Project-specific vocabulary. When the user uses a term defined here, use the same
meaning.

**If the user uses a non-standard term that is not defined here, ask what they mean by
it before acting on it.** Once its meaning is clear, add it to this file. Keep this
file up to date automatically: whenever the user introduces or clarifies a term, add or
amend the entry here.

**Keep every entry short: what the term is, and where to read more.** One or two
sentences, about 200 characters. Details, behaviour, option names, history and rationale
belong on the linked doc page. If that page doesn't exist and there is more to say, write
the page; don't grow the entry. When you amend an entry, trim it to this form instead of
appending. This file stays in context for the whole session.

## Terms

- **steamcompmgr** — the X11 window-manager subsystem inside gamescope (historically a standalone project this compositor absorbed); not the whole binary.
- **Backend** — the display-output abstraction (`IBackend`); one of DRM, SDL, OpenVR, Headless, Wayland, selected at startup. Not a "client backend".
- **Nested mode** — running gamescope as a window inside an existing desktop session (SDL/Wayland backend).
- **Nested window** — a client window inside gamescope's own Xwayland (`xwayland_ctx_t`/`steamcompmgr_win_t`), not gamescope's outer window (that is **Nested mode**). The "Force maximize nested window" toggle names this sense; see `superdoc/features/display-general.md`.
- **Embedded mode** — gamescope owning the physical display directly via DRM/KMS (the Steam Deck / console usecase).
- **Override window** — a window painted on top of the focused app window (e.g. the Steam overlay) without taking full focus.
- **Underlay window** — a window painted beneath the current override, preserved across override changes.
- **Look** — a `gamescope_control` protocol concept (`set_look`/`unset_look`) applying a display colour/visual profile.
- **FrameInfo_t** — the per-composite-pass description of every layer (windows, cursors, overrides) to be composited in one Vulkan pass.
- **Connector** — an `IBackendConnector`: an output port/display (a DRM connector, or a VR overlay "connector" under the OpenVR backend).
- **VirtualConnectorKey_t** — the key used to look up per-output focus state in `g_VirtualConnectorFocuses`; supports multi-display and multi-VR-overlay setups.
- **ConVar / ConCommand** — gamescope's runtime tunable-variable and debug-command system (`src/convar.h`), settable live from the script console.
- **EASU / RCAS** — the two FSR1 shader passes: edge-adaptive spatial upscale, and robust contrast-adaptive sharpen.
- **NIS** — NVIDIA Image Scaling, an alternative upscaling filter to FSR.
- **PQ (Perceptual Quantizer)** — the HDR10 EOTF gamescope converts to and from nits (`pq_to_nits` / `nits_to_pq`).
- **Xwayland ctx** — `xwayland_ctx_t`, one per spawned Xwayland server instance (gamescope can run several; `--xwayland-count`).
- **Reshade effect** — a post-process shader effect applied via the ReShade-compatible pipeline; distinct from the FSR/NIS *scaling* filters.
- **gamescope_control** — the primary custom Wayland protocol interface external tools (Steam, `gamescopectl`) use to query and drive gamescope.
- **WSI layer (FROG)** — the Vulkan layer games load to redirect their swapchain into gamescope; this fork ships its OWN, `VK_LAYER_RITZ_gamescope_wsi` (`ENABLE_GAMESCOPE_RITZ_WSI`), version-matched to the compositor since 2026-09-22. See `superdoc/features/build-and-tooling.md`.
- **Low-latency wake-up** — the Display > General switch (`display.low_latency_wakeup`, default On, 2026-10-04) sizing the vblank wake-up lead from the measured draw time instead of upstream's ~4 ms; not under VRR. See `superdoc/features/display-general.md`.
- **Low-latency output** — the Display > General switch `display.low_latency_output` (2026-12-22, default On) over this fork's changes that show new game frames sooner. See `superdoc/features/display-general.md`.
- **Ultra low latency** — the Display > General switch `display.ultra_low_latency` (2026-12-26, default Off): holds off everything drawn over the game (Shaders, HUD, Crosshair, Frame generation, Motion blur) without changing a setting. See `superdoc/features/display-general.md`.
- **Auto V-Sync** — the Display > General switch `display.auto_vsync` (2026-11-22, default Off, nested Wayland): limits the game, and frame generation's output, to the refresh while the host cannot show more (tearing off, or a host that does not tear). See `superdoc/features/display-general.md`.
- **mangoapp** — gamescope's integration point for the MangoHud-style performance overlay (`src/mangoapp.cpp`).
- **Command palette** — the menu's **search** (`Ctrl+F`): a ranked index over every registered Entry and Parameter (`src/Overlay/UI/CommandPalette.{h,cpp}`, drawn by `ShellSearch.cpp`). See `superdoc/features/command-palette.md`.
- **Launcher** — the command palette drawn **alone over the game**, no shell behind it (`LCtrl+RShift` while the overlay is closed; a toggle). The user's *"Launcher Style UI"*. See `superdoc/features/command-palette.md`.
- **Launcher-UI** — the user's own name for the **Launcher** (see that entry above); use interchangeably with it.
- **Shell** — the settings menu proper: one window with top bar, rail, page and right column (`src/Overlay/UI/Shell*.cpp`); the launcher is not part of it. Older pages call the window slab, the page sheet and the right column Inspector. See `superdoc/features/overlay-shell.md`.
- **Page** — one entry of the rail with its cards: an `Area` in the registry. See `superdoc/features/overlay-shell.md`.
- **Card** — a group of rows with one ground on a page; declared with `Area::Card()`, else one per registry group. See `superdoc/ui/THEME-API.md`.
- **Right column** — what the menu says about the selected row: the **Picture**, value, help, parameters, default. `Ctrl+I` switches it. See `superdoc/features/overlay-shell.md`.
- **Picture** — the 16:9 view on top of the **Right column**, one per page or row (`PictureKind`, `src/Overlay/Pane*.cpp`): a drawing, or the running game (**Live picture**). See `superdoc/ui/THEME-API.md`.
- **Live picture** — the running game as a texture inside the menu (`src/Overlay/LiveView.{h,cpp}`). See `superdoc/features/live-picture.md`.
- **Peek** — the menu clears away to show the game: right button on a slider, V held, or a press on a picture that is the game. See `superdoc/features/peek.md`.
- **Mark** — the small arrow behind a name whose value is not the default (or is set for this game); a press takes it back. See `superdoc/features/overlay-shell.md`.
- **Click-UI** — the user's own name for the **Shell** (see that entry above); use interchangeably with it.
- **Multiselector** — the user's name for a Choice shown as segments beside each other, not a dropdown. See `superdoc/ui/STYLING-GUIDE.md`.
- **Compatibility** — the menu's `system.diagnostics` page (Other, first; "Diagnostics" until 2026-11-08, id unchanged): machine-wide switches, detected environment and checks such as Hyprland direct scanout. Not the **Log**. See `superdoc/features/diagnostics.md`.
- **Rail group** — one of the eight folding headings of the menu's rail (Display, Motion, Overlay, Input, Audio, Misc, Settings, Other; `RailGroup`/`RailOrder()` in `src/Overlay/UI/Registry.{h,cpp}`). See `superdoc/features/overlay-shell.md`.
- **HUD** — the on-screen readout over the game (`FpsDisplay.cpp`'s `DrawReadout()`), the FPS number or a **HUD style**; area `system.hud`. Not the **Shell**, not the **Launcher**. See `superdoc/features/fps-display.md`.
- **HUD style** — `fps_display.style` (2026-12-24): Number (default, the plain FPS number), Strip (one line) or Panel (box with a graph); the last two show the **HUD**'s Modules. See `superdoc/features/hud-styles.md`.
- **Sharpener** — the Shaders effect `image.shaders.sharpener` (2026-12-24): this fork's own anti-aliasing, sharpening and texture detail in one; exclusive with Pre-Sharpen (RCAS). See `superdoc/features/shader-effects-sharpener.md`.
- **Color Boost** — the Shaders effect `image.shaders.color_boost` (2026-10-29): an inverted gamma curve on each colour's gamut fraction, so muted colours gain most and nothing clips; the opposite of **Vibrancy**. See `superdoc/features/shader-effects-color.md`.
- **Adaptive Gamma** — the Shaders effect `image.shaders.adaptive_gamma` (2026-09-08): one exponent `x^g` aimed at a target median, adjusting contrast without clipping; exclusive with Adaptive Brightness and V2. See `superdoc/features/shader-effects-adaptive-gamma.md`.
- **Adaptive Brightness V2** — `image.shaders.adaptive_brightness_v2` (2026-09-14): a third, exclusive choice beside Adaptive Brightness and Adaptive Gamma (toe-gamma curve, guided-filter detail, darkening); the original stays. See `superdoc/features/shader-effects-adaptive-brightness-v2.md`.
- **About** — the `system.changelog` area, labelled "About" since 2026-09-09 (the id is unchanged): version, upstream base commit, `CHANGELOG.md` and the compiled-in licences. See `superdoc/features/about.md`.
- **Brightness Map** — the experimental local-tone effect `image.shaders.brightness_map`, added 2026-09-09 and removed 2026-09-14 at the user's request; superseded by **Adaptive Brightness V2**. See `superdoc/features/shader-effects.md`.
- **Zoom** — this fork's compositor-drawn magnifier (2026-09-14; `src/Overlay/Zoom.{h,cpp}`, area `system.zoom`, keybind `zoom` = `RMB`), a staged reveal with a Fade duration. Not upstream's `zoomScaleRatio`. See `superdoc/features/zoom.md`.
- **Held action** — a **keybind action** flagged `bHeld` (`zoom`, `autoclicker`): fires when its **chord** is a subset of the held keys, reports the release, and never swallows a mouse button. See `superdoc/features/keybinds.md`.
- **Null binds** — the WASD SOCD-cleaning module (2026-09-27; `src/Overlay/NullBinds.{h,cpp}`, area `system.null_binds`): only the last-pressed of A/D (and W/S) reaches the game, with a Delay and a Randomize jitter; off by default. See `superdoc/features/null-binds.md`.
- **Motion blur** — this fork's interpolation-based motion blur (2026-10-04; area `image.motionblur`, config `motion_blur`): each shown frame averages several in-between frames; works with or without Frame generation. Not a **Reshade effect**. See `superdoc/features/motion-blur.md`.
- **Lag spike buffer** — disabled 2026-11-07 (forced off, no menu entry; code kept): runs the picture slightly behind real time so a repeated spike is bridged by generated frames. See `superdoc/features/lag-spike-buffer.md`.
- **Crosshair** — the compositor-drawn crosshair (`src/Overlay/Crosshair.{h,cpp}`, area `system.crosshair`, 2026-09-05), drawn into the **HUD**'s layer so frame generation cannot smear it. Not the **Cursor**. See `superdoc/features/crosshair.md`.
- **True Sens** — records the player's own mouse sensitivity (Low and High) once and scales mouse movement per game to match (2026-11-25; `src/Overlay/TrueSens.{h,cpp}`, area `system.true_sens`). See `superdoc/features/true-sens.md`.
- **Autoclicker** — this fork's paced synthetic click train (2026-09-18; `src/Overlay/Autoclicker.{h,cpp}`, area `system.autoclicker`, keybind `autoclicker` = `Mouse4`), injected through `wlserver_mousebutton()`; in the UI since 2026-09-22. See `superdoc/features/autoclicker.md`.
- **Caps Lock behavior** — `system.caps_lock`: Normal, Sync with system (follow the host's Caps Lock) or Disable state toggle (the key reaches games, never locks). See `superdoc/features/caps-lock.md`.
- **Profiler** — the perf-stats modules (CPU/GPU load, frametime graph, 1% lows, Now Playing) the **HUD** once carried; removed 2026-09-03 at the user's request, leaving the plain FPS integer; in part back since 2026-12-24 as a **HUD style**. See `superdoc/features/fps-display.md`.
- **Delay profiler** — the page Other > Delay profiler (`system.delay_profiler`, 2026-12-26; rows of **Compatibility** before): all delay Gamescope-Ritz adds while playing, **Frame generation** and **Motion blur** included, without the desktop's time and without this menu. Not the **Profiler**. See `superdoc/features/delay-profiler.md`.
- **Added delay** — the one number in the top bar, on General and in the **Delay profiler**: from the moment a picture shows until it is handed on. See `superdoc/features/delay-profiler.md`.
- **Profile** — the settings file being edited (`~/.config/gamescope-ritz/profiles/<Name>.json`), saved on every change; **general** (`Comp`) or **game** (bound to one app id, `[Game] Rust`). See `superdoc/features/profiles.md`.
- **Inherits** — a game profile's link to one general profile: it stores only differing values and follows the parent live for the rest; two levels, no chains. See `superdoc/features/profiles.md`.
- **Selected profile** — the outlined line in the Profiles list (`profiles.list`); selecting it loads it and is the assignment the current game remembers (`games.<AppId>.selected`). No load or save button. See `superdoc/features/profiles.md`.
- **Session profile** — the profile this session edits (`config::SessionProfile()`): the `--profile` / `GS_RITZ_PROFILE` override (created EMPTY if missing), else the game's selected profile, else `Default` (no app id: `last_general` first). See `superdoc/features/profiles.md`.
- **App id** — a game profile's identity key (`ProfileMeta::app_id`, `games.<AppId>` in `global.json`): an opaque string, not necessarily a Steam app id, resolved by `config::ResolveAppId()` (`RITZ_GS_APPID` first). See `superdoc/features/profiles.md`.
- **Chord** — a keybind in this project's grammar: an unordered `+`-separated set of keys held together (`Ctrl+Shift+O`, `LCtrl+RShift`); a modifiers-only chord is a **tap**. `src/Keybinds.{h,cpp}`; see `superdoc/features/keybinds.md`.
- **Keybind action** — one thing a **chord** can be bound to; seven (`shell`, `shell_alt`, `launcher`, `mixer`, `zoom`, `autoclicker`, `force_quit`), all global, stored in `global.json`'s `overlay.keybinds`. Not a `gamescope_action_binding`. See `superdoc/features/keybinds.md`.
- **Reserved chord** — `Ctrl+Alt+Shift+O`: always toggles the **Shell**, cannot be rebound and is no **keybind action**, so a lost binding never locks the user out. `gamescopectl ritz_keybinds_reset` is the other way back. See `superdoc/features/keybinds.md`.
- **Nested resolution / refresh** — the game's own resolution and paced refresh (`-w`/`-h`/`-r`; `g_nNestedWidth`/`g_nNestedHeight`/`g_nNestedRefresh`), not **Nested mode**. Defaults to the screen's resolution. See `superdoc/features/resolution-and-refresh.md`.
- **Output resolution / refresh** — the size and refresh the host granted gamescope's own window (`g_nOutputWidth`/`g_nOutputHeight`/`g_nOutputRefresh`), read-only, paired with the **Nested resolution / refresh**. See `superdoc/features/resolution-and-refresh.md`.
- **Sync with window size** — Display > Resolution switch `display.resolution.sync_window` (2026-11-25, default Off): the **Nested resolution** always equals the **Output resolution** and follows window resizes. See `superdoc/features/resolution-and-refresh.md`.
- **Preview split** — the Shaders area's `image.shaders.preview_split` switch (2026-09-14): applies the effects to one half only so you can judge them; display-only, every effect still runs on the whole frame. See `superdoc/features/shader-effects-pipeline.md`.
- **Friends list** — this fork's own same-game friends list (`system.friends`, 2026-09-08), removed 2026-11-27 at the user's request ("It isnt needed anymore, and its broken anyways"); superseded by the Steam overlay dummy window. See `superdoc/features/steam-overlay.md`.
- **Frame generation** — this fork's in-compositor frame interpolation (2026-10-04; area `image.framegen`, `src/FrameGen/`), optical flow paced per vblank, off by default; not a Shaders effect, not an external layer. See `superdoc/features/frame-generation.md`.
- **Dynamic** — the Multiplier choice of **Frame generation** that makes as many frames as the Target fps needs (`framegen.mode` = `target`; called "Target fps" until 2026-12-25). See `superdoc/features/frame-generation-pacing.md`.
- **Motion version 2** — the FrameGen library's second motion algorithm (V2, 2026-10-22; `framegen.motion_version`), a "morphing" interpolator with no per-pixel hold; falls back to V1 if unsupported. Not **Crosshair V2**. See `superdoc/features/frame-generation-motion-v2.md`.
- **Expert settings** — Frame generation's switch (`framegen.expert`, 2026-11-20) over the tuning rows of the selected Motion version; while off their defaults act, stored values are kept. See `superdoc/features/frame-generation-settings.md`.
- **Motion version 3** — the library's V3 (`MotionVersion::V3`, 2026-11-19; `framegen.motion_version` = `v3`): fills hidden areas, smears where unsure, ~3x V1's cost; four own settings. See `superdoc/features/frame-generation-motion-v3.md`.
- **Learned motion** — the library's third motion version (`MotionVersion::Learned`, 2026-10-26, opt-in): V1 with its motion search replaced by a small neural net (one net; Quality is its precision). See `superdoc/features/frame-generation-learned.md`.
- **V3.5** — experimental Motion versions `v3_5` and `v3_5_hybrid` (2026-11-25): V3 with the library's improved motion detection (`v3Motion` = 1), plain or with V3 Hybrid's blend. See `superdoc/features/frame-generation-v3-5.md`.
- **V4** (called "V4.0" until 2026-12-23) — experimental Motion versions `v4` and `v4_hybrid` (2026-12-22): the library's `MotionVersion::V4`; falls back to V3. See `superdoc/features/frame-generation-v4.md`.
- **Advanced edge detection** — V4's setting `framegen.v4_edge_detection` (2026-12-28, experimental): Off / Performance / Quality, keeping the player's figure whole in fast turns. Not **Quality** (flow scale). See `superdoc/features/frame-generation-v4.md`.
- **Mouse warp** — experimental switch (2026-12-22, `framegen.mouse_warp`, V4 only): turns the finished picture by the mouse movement since. The library calls it "mouse turn". See `superdoc/features/frame-generation-mouse-warp.md`.
- **V3 Hybrid** — experimental Motion version (2026-11-23; `framegen.motion_version` = `v3_hybrid`, two variants, Fluidity and Consistency): Motion version 3 with a learned blend instead of its colour rule. See `superdoc/features/frame-generation-v3-hybrid.md`.
- **Motion guard** — the Motion version 3 setting `framegen.v3_guard` (2026-11-20; Off / Guard / V2 motion): V2's motion search corrects or replaces V3's motion; default Off, shown above Artifact safety while V3 is selected (2026-11-23). See `superdoc/features/frame-generation-motion-v3.md`.
- **Debug options** — Frame generation's switch `framegen.debug` (2026-11-23) over the Debug group (Only generated frames, Stats overlay); everything in it is off while the switch is off. See `superdoc/features/frame-generation-debug.md`.
- **Whole screen V2** — UI protection mode `whole_screen_v2` (2026-11-23): Crosshair V2's method with a box covering the whole picture. See `superdoc/features/frame-generation-ui-protection.md`.
- **Crosshair V2** — Frame generation's UI-protection detector V2 (2026-10-05, `UiProtection::CrosshairV2`) for the **Crosshair box** (`framegen.ui_box_height`); V1 is kept to compare. See `superdoc/features/frame-generation-ui-protection.md`.
- **FrameGen** — the frame-interpolation *library* (`subprojects/FrameGen`, submodule of frame-gen-ritz, MIT), compiled into the binary; **Frame generation** is the feature built on it. See `superdoc/features/frame-generation.md`.
- **Capture sink** — this fork's private per-session PipeWire sink the hosted game's audio is captured into (2026-10-07; `src/Audio/Capture.{h,cpp}`, config `audio.capture`, default on). See `superdoc/features/audio-capture.md`.
- **Dynamics** — the Mixer's compressor/limiter on the captured game audio (2026-10-21; `src/Audio/Dynamics.{h,cpp}`, **Effects** area, config `audio.dynamics.*`, default Off); needs the **Capture sink**. See `superdoc/features/audio-dynamics.md`.
- **Compress output images** — the global, Wayland-only Compatibility switch (`display.compress_output_images`, 2026-11-07; default from the detected desktop) letting the driver pick AMD DCC; applies next launch ("Restart to apply"). See `superdoc/features/diagnostics.md`.
- **Block direct scanout** — the global, Wayland-only Compatibility switch (`display.block_direct_scanout`, 2026-11-07; default from the detected desktop) keeping the host from putting gamescope's window on a display plane. See `superdoc/features/diagnostics.md`.
- **Settings export** — copying chosen setting groups of the selected profile as JSON text to the clipboard (Profiles > Export, 2026-11-07); no files. See `superdoc/features/profile-export.md`.
- **Settings import** — pasting such JSON into a new or an existing profile, with a Changes preview and a `.json.bak` backup (Profiles > Import, 2026-11-07). See `superdoc/features/profile-export.md`.
- **Dummy window** — the helper process `gamescopesteamoverlay` (2026-11-27): a see-through full-screen X window that carries Steam's overlay for the game. Started by **Steam overlay control**, live-toggled by **Enable Steam Overlay**. See `superdoc/features/steam-overlay.md`.
- **Steam overlay control** — the global switch `overlay.steam_overlay_control` (default Off, 2026-11-27): Off leaves the Steam overlay with the game as before, On hands it to the **Dummy window**. Read at launch ("Restart to apply"). See `superdoc/features/steam-overlay.md`.
- **Enable Steam Overlay** — the global switch `overlay.steam_overlay_enabled` (default On, 2026-11-27), shown in Misc > Steam Overlay only while **Steam overlay control** is On; starts and stops the **Dummy window** live. See `superdoc/features/steam-overlay.md`.
- **Taskbar icon** — gamescope's window icon, set per game via a generated `gamescope-ritz-<hash>` app_id plus `.desktop` entry (Name = the game's title), else the project icon; `GAMESCOPE_APP_ID` overrides. See `superdoc/features/backend-wayland.md`.
- **Pixel fonts** — the HUD Font values "3x5" and "5x7" (2026-11-30; `fps_display.font`): two separate monospaced bitmap fonts, each with its own 1-4x size, hard-edged; names provisional. See `superdoc/features/hud-pixel-font.md`.
- **Peek** — the menu, its blur and its darkening fade away while a value visible in the game is dragged or V is held (2026-12-24); only the row stays. See `superdoc/features/peek.md`.
- **Automatic scale** — the overlay's base size from the output size (2026-12-24, `UI/AutoScale.h`), multiplied by the user's UI scale. See `superdoc/ui/THEME-API.md`.
- **Theme default** — a design's own default for an overlay setting, used while the stored value equals the compiled default (`src/Config/ThemeDefaults.h`). See `superdoc/ui/THEME-API.md`.
- **Live picture** — the running game as a texture inside the menu (2026-12-24, `src/Overlay/LiveView.h`). Not the before/after strip, which is one frozen frame. See `superdoc/features/live-picture.md`.
- **Card** — a named group of rows on a page (2026-12-25): `Area::Card()`, or without one the registry group. See `superdoc/ui/THEME-API.md` section 12.
- **Part** — a row shown under another row in the right column instead of on the page (`Entry::PartOf()`, 2026-12-25); it keeps its own id. See `superdoc/ui/THEME-API.md` section 12.
