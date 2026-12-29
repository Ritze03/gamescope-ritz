# Changelog

All notable user-facing changes, newest first. Categories: 

**Added** (new features), 
**Fixed** (bug and behaviour fixes), 
**Removed** (things taken out), 
**Info** (notes worth knowing). 

## 2026-12-29

### Info
- **Shorter descriptions**: the longest setting descriptions are rewritten to say in a
  few sentences why you would want the setting and whether you need it.
- **Advanced edge detection**: the menu now says that Quality can break up fine details,
  such as parts of a game's HUD, and that Performance is the way back.

## 2026-12-28

### Added
- **Advanced edge detection**: a new setting for Motion version V4 and V4 Hybrid that keeps
  your character whole in fast camera turns in third-person games, off unless you pick
  Performance or Quality.
- **Faster Quality**: Advanced edge detection's Quality is now much faster with nearly
  the same picture.

### Fixed
- **Advanced edge detection**: with Motion version V4 it is now an on/off switch, which
  avoids ghosts around moving figures; Quality stays with V4 Hybrid, or can be unlocked.

## 2026-12-27

### Fixed
- **Frame generation**: pictures come at a steadier pace, one for each refresh of the
  screen, so motion looks smoother; the old pace is still there under Pacing, as Extra
  pictures (Legacy).

## 2026-12-26

### Added
- **Ultra low latency**: one switch in Display > General turns off everything drawn over
  the game, and FSR and NIS, for the least delay; your settings come back when you turn
  it off.
- **Delay profiler page**: Other > Delay profiler shows live what adds delay; click a
  cause such as Drawing to see each step in it and the setting that changes it.
- **Start animation**: blurs the game, and its opening window wipes the blur away.
- **Selecting in the log**: click, Shift, Ctrl, Ctrl+A or drag with the mouse to select
  lines, and copy them with Ctrl+C, now with their time and level.
- **Audio effects**: a switch for the whole page that keeps your preset, and Custom keeps
  its own values whichever preset you try in between.
- **Frame generation quality**: Quality and Performance is now one choice for every
  Motion version; with Learned, Performance uses half precision.
- **Switching profiles**: a right click on the profile at the top right opens the list
  of your profiles.
- **Force-quit game**: holding Ctrl+Alt+Shift+Q now shows a message with a line that fills
  for three seconds before the game is closed; let go to cancel.
- **Back and forward**: the side buttons of the mouse, or Alt+Left and Alt+Right, walk
  through the pages you had open in this menu, like in a browser.
- **Smoother movement**: scrolling, opening cards, bars and the pictures in the menu now
  glide by fractions of a pixel instead of hopping from pixel to pixel.

### Fixed
- **Smoother with the HUD or this menu**: neither can hold up a game frame any more,
  also when the graphics card is fully busy.
- **Hiccups with the HUD, a message or this menu**: finished pictures no longer reach the
  screen late because of them while the graphics card is fully busy.
- **Frame generation with Smoothness**: it no longer asks for tearing with Adaptive
  sync.
- **Typing a number**: every digit stays in view while you type, not only the last one.
- **In-game HUD**: at margin 0 the number and its outline really touch the edge of the
  screen; at some sizes they stood one pixel above it.
- **Audio effects**: shots and explosions are turned down at once and keep their sound,
  and deep bass no longer turns footsteps down with it.
- **Audio effects**: switching presets, or turning them on, no longer makes the sound jump up
  or drop out for a moment.
- **Added delay**: is measured while this menu is open, always without what the menu
  itself costs, and Frame generation and Motion blur are part of the one number now.
- **Added delay at the top**: stands still while its value changes, is measured again right
  after you change a setting, and its bar redistributes smoothly.
- **Start animation**: the edge of its opening window no longer tears while Allow tearing
  is on; the game itself runs as before.
- **Closing the game**: Gamescope-Ritz ends properly after Autoclicker or Null binds was
  used, instead of staying behind unseen.
- **Log**: new lines glide into view instead of jumping, and the text you are reading
  stays where it is.
- **Log over a still game**: new lines arrive there as well, and a game's colour codes no
  longer show as odd characters.
- **Dragging out of the window**: the menu keeps following the mouse when you drag
  beyond the edge of the window.
- **Text after a change of size**: thin stray lines beside letters after changing UI scale
  or the window's size are gone.
- **Export and import**: their windows are much larger, so you see more of the groups,
  the text and the changes at once.
- **Export and import on a small screen**: with a large UI scale nothing overlaps any
  more, and the hint about clipboard sync is shown there too.
- **Scroll bars**: can be dragged and clicked on every page, in the log, in the search
  and in the launcher.
- **Switches on the right of the menu**: effects and other settings that are off can now
  be turned on there too, not only turned off.
- **Shaders comparison**: with an effect selected the left half now shows the game with
  all your other effects, so you see what this one does.
- **Frame generation picture**: both rows of frames now show your effects.
- **Frame generation picture**: what it says about made frames now always fits what you
  see, and it moves smoothly to new values.
- **Frame generation numbers**: delay, cost and frame rate no longer flicker and show
  what really happens.
- **Frame generation cost with V2**: is the graphics card's real work now, not the waiting
  in between, so Limit to GPU speed no longer slows V2 down for nothing.
- **Audio effects**: the switch of the page is greyed out like the rest, with the reason,
  while game audio is not captured.
- **Soft cursor**: has the same size as the default one now.
- **Highlight behind tiles**: is equally wide on all sides.
- **HUD at the screen's edge**: is no longer cut off at the bottom, and the margin is
  exact with every font, size and outline.
- **HUD picture**: you can drag the HUD in it only while Placement is selected.
- **Question mark in the pictures**: moves to a free corner instead of covering
  something.
- **Crosshair opacity**: a see-through crosshair is now as strong as set, not much too
  faint.
- **Own effects**: an effect file without any settings of its own no longer crashes at
  the start.
- **mpv and similar programs**: they no longer stop right away when they draw with
  Vulkan.

## 2026-12-25

### Added
- **New menu**: calmer and easier to read, with cards instead of long lists and only
  the settings that matter right now.
- **Pictures**: every page shows what it does next to the settings, most of them on
  your running game, and they follow each change.
- **Live comparison**: the running game moves smoothly in the menu, is sharp in
  close-up, and HDR games are shown too.
- **Things to touch**: drag the HUD to its place, click a cursor shape, a message
  corner or a Motion version right in the picture.
- **See the game while adjusting**: drag a slider with the right mouse button and only
  that row stays over your game; holding V clears everything.
- **Search**: opens with Ctrl+F, lets you change settings right in the list, and also
  finds settings that are hidden right now.
- **Launcher**: it leaves your game bright and sharp behind it.
- **Messages**: they show above the open menu instead of behind it.
- **Profiles**: a copy starts with a free name, and Delete says what will be lost.
- **Short explanations**: every setting has a short line and a short text in plain
  words; the full text is still there.
- **Colour picker**: one for all colours, as simple swatches, RGBA or HSVA, with the
  code to type or copy.
- **Menu look**: new settings for compact pages, separator lines, open categories and
  how you pick a colour.
- **Any screen**: the menu fits from 1280x720 to 4K and ultrawide, and UI scale
  changes only what is inside the window.
- **Added delay**: General and the top bar show it while you set things up, and
  Compatibility names each cause with the setting that changes it.
- **Delay profiler shows savings**: it says how much delay Low-latency wake-up and
  Low-latency output save, or would save.
- **Shaders switch**: turns all effects off and on together, your own ReShade file
  included; your choice is kept.
- **Frame limiter**: it has a switch now, and your number stays when you turn it off.
- **Resolution**: with Native you can pick the smaller sizes of your screen's shape
  right away.
- **Frame generation**: Artifact safety and Static HUD protection can be switched off
  and on without losing their level, and the Crosshair box size is set in pixels of
  the game.
- **Cursor**: a switch for the custom cursor, and a new shape, Soft, with round
  corners.
- **Keyboard picture**: Keybinds shows your own keyboard with every key in use, in
  ANSI or ISO shape.
- **True Sens**: the page names the next step, always shows the best value for your
  game, and the recording shows its three steps over the game.
- **Start animation**: a new one with the icon and the name, which then opens onto
  your game.

### Fixed
- **Opening and closing**: the menu fades in and out more softly.
- **Small steps**: Shift with the arrow keys now takes small steps for whole numbers
  too, and always at least one.
- **Damaged settings file**: it is kept as a copy before anything is saved over it.
- **Force grab cursor**: switching it from a command no longer crashes now and then.
- **Messages over a still picture**: they appear at once and leave again, even when the
  game draws nothing.
- **Bright games**: messages, the Launcher and the menu's shadow are as dark over a
  bright game as over a dark one.
- **Opening a card**: what opens at the bottom of a page scrolls into view.
- **Import**: the list of changes uses the words of the menu and names every change
  once.
- **True Sens**: a typed In-game sensitivity can be reset like every other value.
- **Changed marks**: a value that reads the same as its default is no longer marked as
  changed.
- **Odd values in a settings file**: a number that is out of range is shown as what it
  really does.
- **Quick clicks**: moving and clicking very fast in the menu no longer loses the
  click.
- **Keybinds**: the left mouse button alone can no longer become the key that opens
  the menu.
- **Frame generation**: the Precision of Learned works without Expert settings.
- **Motion blur**: the Frame generation settings it uses too can be changed while
  Frame generation is off.
- **Own colours**: the HUD's number and the cursor's outline get your own colour back
  when you switch Custom colour off and on again.

### Info
- **Window size**: the menu starts with a smaller margin; a margin you chose yourself
  stays.
- **Added delay reads lower**: the time your desktop needs is no longer counted,
  because it is also there without Gamescope-Ritz.
- **Status lines**: what the pages only report is now together in Compatibility >
  Current state.
- **Frame generation**: Target fps is now called Dynamic, Priority is called Pacing,
  and fine tuning sits under Expert settings.
- **HUD**: one Margin setting for both edges instead of two.
- **HUD and crosshair**: hidden behind the open menu; they come back while you look at
  the game with V or a picture.
- **Backdrop blur**: stronger at the same setting, so the text is easier to read.
- **Project icon**: it now has the same light blue as the menu instead of purple.

## 2026-12-24

### Added
- **Search finds readouts**: search and the Launcher now also find information rows,
  such as the delay profiler, below the settings.
- **Automatic size**: the menu and the toasts now fit your screen by themselves; UI
  scale is on top of that, and your current size is kept.
- **See the game**: hold V to fade the menu away and look at the game at any time.
- **Animations**: a new choice in Appearance: Full, Reduced or Off.
- **Live shader comparison**: Shaders > Preview shows the running game without and
  with the effects, right inside the menu.
- **Delay monitor**: the Compatibility page opens with a picture of how much delay is
  added in total and by which feature, with estimates kept apart.
- **Pictures for settings**: scaling, the frame limiter, frame generation, motion blur,
  the crosshair, zoom, cursor, HDR, audio effects and more now show what they do.
- **Comparison divider**: drag the line in the Shaders picture to compare; the Sharpener
  shows real pixels.
- **HUD styles**: the HUD can now be a slim strip or a small panel instead of just the
  number, with 1% low, frame time and graph, CPU, GPU, power and memory.
- **HUD placement**: place the HUD on a small picture of your screen, by clicking a spot
  or dragging it.
- **HUD preview**: the HUD's settings show what it looks like while you change them.
- **HUD font size**: goes up to 96 px, for 4K screens.
- **Sharpener**: a new effect in Display > Shaders smooths jagged edges, sharpens the
  picture and brings out surface detail.

### Fixed
- **Out-of-range values**: a value typed on the console is now kept inside the setting's
  range.
- **HUD number colour**: the setting now shows the colour the number really has, and
  switching to a custom colour starts from it.
- **Placement by keyboard**: the left and right arrow keys now reach all nine positions.

## 2026-12-23

### Added
- **Mouse warp Dynamic Catch-up**: a new setting can fade out Catch-up, or all of Mouse
  warp, when the game runs below 95 FPS (nothing left at 60).

### Fixed
- **Mouse warp near the HUD**: the top and bottom of the picture should now turn at the same
  speed as the middle.
- **Mouse warp around your weapon**: ground right beside a held weapon should now turn
  with the view instead of standing still.
- **Mouse warp next to walls**: it should now stay on while you walk close to a wall.
- **FPS limit delay**: an FPS limit no longer adds much delay when VRR is off.
- **Stats overlay**: it no longer shows while frame generation is off.
- **Debug view**: it stays on when you change other frame generation settings.
- **Missing mouse pointer**: the pointer no longer goes missing in some games' menus in
  fullscreen.
- **Shift in games**: Shift, AltGr and Caps Lock work again when typing in games after a
  recent system update.

### Info
- **Frame generation V4**: V4.0 and V4.0 Hybrid are now called V4 and V4 Hybrid; your
  settings stay as they are.

## 2026-12-22

### Added
- **Low-latency output**: a new switch in Display > General turns off the changes that
  show new frames sooner, in case a game stutters.
- **Delay profiler**: Other > Compatibility now shows how much delay gamescope adds
  while you play, and which features it comes from.
- **Frame generation V4.0**: two experimental Motion versions, V4.0 and V4.0 Hybrid, can
  now be selected.
- **Mouse warp**: experimental and off by default, V4.0 only; turns the picture by your
  mouse movement so the view reacts sooner.
- **Sharpening when downscaling**: FSR and NIS now also shrink and sharpen a game that
  renders above your screen resolution (not for HDR games).
- **Caps Lock behavior**: a new System setting can sync Caps Lock with your desktop, or
  disable its state toggle so games still get the key but you never type in capitals.

### Fixed
- **Delay with tearing**: with Allow tearing on a screen that tears, new game frames now
  show sooner while the HUD, crosshair, a filter or an effect is on.
- **Double sharpening with V-Sync**: with FSR or NIS, games using V-Sync are no longer
  sharpened twice (they may look slightly softer than before).
- **V4.0 around the crosshair**: with Crosshair V2, V4.0 should no longer drag the
  picture around the crosshair.

### Info
- **Mouse warp**: its settings now have their own group and are always shown.

## 2026-12-15

### Added
- **Force-quit game**: hold Ctrl+Alt+Shift+Q for two seconds to close a frozen game.
- **Force grab only in fullscreen**: a new Input switch keeps the cursor and keyboard
  grab off while gamescope is windowed.
- **Export and import choices**: the settings you can pick when exporting or importing a
  profile now follow the Shell's own sections and cover every setting, with each shader
  effect and the force-grab switches listed on their own.
- **New game profile name**: creating a game-specific profile now fills in the name
  from the game ID.

### Fixed
- **Settings undoing each other**: changing a setting on one page no longer undoes one
  changed on another page (for example "Only in fullscreen" switching itself off).
- **FPS display with variable refresh rate**: the display no longer makes the
  monitor's refresh rate jump every second.

### Info

- **Vibrancy range**: the Vibrancy strength slider now goes up to 5 instead of 3.

## 2026-12-14

### Fixed
- **Launching from Heroic**: games started from Heroic and some other launchers no
  longer close instantly before showing anything.

## 2026-12-06

### Fixed
- **Quitting**: gamescope-ritz no longer stays running after you close it, so the
  launcher sees the game as ended.

## 2026-12-05

### Fixed
- **Mixer**: audio streams are now only checked while the Mixer is open, not all the
  time.

## 2026-12-03

### Added
- **mango support**: Compatibility recognises the mango desktop, uses Hyprland's
  recommended settings for it and links mango's game docs on direct scanout.

### Fixed
- **Frame generation target mode**: when the game's fps drops back below the target,
  generation now resumes within a few frames instead of after about a second.

### Info
- **Steam overlay control**: with it on, in-game shops and links that should open in the
  Steam overlay do not work; joining and inviting friends does.

## 2026-12-01

### Added
- **HUD font size**: each HUD font remembers its own size, and the pixel fonts are sized
  with a 1x to 4x slider.
- **HUD leading zeros**: a new HUD switch pads the FPS number with zeros to three digits.

### Fixed
- **HUD pixel fonts**: both pixel fonts can now be set to their smallest size.

## 2026-11-30

### Added
- **HUD pixel fonts**: the HUD has a Font dropdown with two new sharp pixel fonts, 3x5
  and 5x7.

## 2026-11-28

### Fixed
- **Steam overlay**: with a game that captures the mouse, the game now lets go of it
  while the overlay is open, so the mouse works in the overlay and goes back to the game
  when it closes.

## 2026-11-27

### Added
- **Steam overlay**: new Misc > Steam Overlay tab; with "Steam overlay control" on, the
  Steam overlay is shown in its own window instead of inside the game.

### Removed
- **Friends list**: removed the Steam friends list and its keybind.

## 2026-11-26

### Fixed
- **Frame generation V3.5**: V3.5 and V3.5 Hybrid need less GPU time per frame.

## 2026-11-25

### Added
- **V3.5 and V3.5 Hybrid**: two new experimental Motion versions for Frame generation
  with improved motion detection.
- **Sync with window size**: new switch in Display > Resolution that keeps the game's
  resolution equal to gamescope's window and follows it when you resize the window.
- **Appearance**: new slider "Outside margin" sets how much space is left around the
  settings window.
- **True Sens**: new Input area that records your own mouse sensitivity once and gives
  you the same feel in every game, with a calculator for the in-game value.

### Fixed
- **Zoom**: slow mouse movement is no longer lost while Match mouse speed is on.

### Removed
- **Learned motion**: the "Learned net" choice is gone; Learned always uses its default
  network.

### Info
- **Appearance**: Window transparency now starts at 0.95; an existing setup keeps its
  value.

## 2026-11-24

### Info
- **V3 Hybrid**: the variants are now two, Fluidity (was A-C) and Consistency; saved
  profiles move to one of them.

## 2026-11-23

### Added
- **Debug view**: a new row under Debug options marks what UI protection treats as UI,
  shows the picture with it removed, or maps the detected motion.
- **Debug options**: a new switch in Frame generation with test views, starting with
  Only generated frames and a stats overlay.
- **Whole screen V2**: a new UI protection mode that uses Crosshair V2's method on the
  whole picture.
- **V3 Hybrid**: a new experimental Motion version, Motion version 3 with a learned
  blend, in three variants to compare.
- **V3 Hybrid**: three more variants to compare, A-A, A-B and A-C.

### Fixed
- **Frame pacing**: the frame timer no longer runs ahead of the display, so fewer frames
  are shown late or dropped.

### Info
- **Profiles**: a game started for the first time now uses the `Default` profile instead
  of the general profile selected last.
- **Motion guard**: the setting now shows whenever Motion version 3 is selected, above
  Artifact safety, and is off by default.
- **Color Boost**: the default strength is now 0.5.

## 2026-11-22

### Added
- **Auto V-Sync**: a new switch under Display > General limits the game, and frame
  generation's output, to the refresh rate while frames faster than that cannot be shown.

### Fixed
- **Frame limiter**: the frame limit now holds for games started through Steam's runtime
  container.

### Info
- **Motion guard**: Motion version 3 now uses the Guard setting by default.
- **Frame generation**: it is no longer limited to the refresh rate unless Auto V-Sync
  is on.

## 2026-11-21

### Added
- **Frame generation**: a troubleshooting command can record the frames around a
  moment to files.
- **Frame generation**: the troubleshooting recorder can watch for a faulty generated
  frame and save it by itself.

### Fixed
- **Motion version 3**: fast motion near the picture's edge can no longer darken a
  moving area with the border's colour.
- **Frame generation**: after a short stutter of the game the frames around it are no
  longer blended into one distorted frame; the real frame is shown.
- **Frame generation**: a game frame that arrives with the picture of an earlier frame
  is no longer used; it caused single distorted frames.
- **Motion version 3**: when two frames do not belong together, a real frame is shown
  instead of a distorted one.
- **Game frames**: a game's frame is no longer handed back to the game while it is
  still being shown; this caused single distorted frames and short hitches.
- **Settings crash**: opening the settings no longer closes gamescope.
- **Frame generation**: in a window that the desktop does not let tear, the generated
  frames no longer stutter in motion at the display's refresh rate.

## 2026-11-20

### Added
- **Crosshair box size**: the slider now goes up to 20% instead of 10%.
- **Frame generation**: V3 has an experimental Motion guard setting that can reduce
  its large artifacts.
- **Expert settings**: Frame generation's tuning rows are hidden until you turn on
  Expert settings, which then shows only those of the selected Motion version; while
  it is off their defaults are used.

### Fixed
- **Settings**: fixed a rare crash when a setting was changed for the first time after
  start.
- **Settings overlay**: fixed a crash when changing Motion guard, Motion version or
  Expert settings in the Frame generation area.
- **Expert settings**: is now off for every profile that did not turn it on itself,
  also for profiles saved before the switch existed.

### Info
- **Frame generation**: the groups were reordered, with Pausing and limits and Status
  now above the tuning groups.

## 2026-11-19

### Added
- **Frame generation**: new expert settings for how far the motion search reaches
  (search radius, coarsest-level radius, pyramid depth and search penalty).
- **Frame generation**: new motion version V3, the most fluid one, also for Motion blur,
  with its own settings (smear, occlusion softness, unsure sensitivity, scene cut
  threshold).
- **Frame generation**: two experimental switches for V3, colour-weighted matching
  and detail from one frame, to compare on and off while playing.
- **Frame generation**: Static HUD protection now also works with V3, steadying fixed
  overlays against fast scene motion.

### Fixed
- **Frame generation**: V3 no longer shows repeated frames on fast motion; its scene
  cut detection is now off by default.
- **Frame generation**: the Motion version options are now ordered V1, V2, V3, Learned.

## 2026-11-14

### Added
- **Taskbar name**: taskbars and docks now show the running game's name instead of
  "Gamescope".
- **Taskbar icon**: gamescope's window now shows the running game's icon in taskbars,
  or its own icon when the game has none.
- **Custom app id**: set GAMESCOPE_APP_ID to make gamescope's window match an existing
  launcher shortcut.

### Fixed
- **Window name**: gamescope's window now shows the running game's name instead of
  "gamescope".

## 2026-11-13

### Added
- **Direct scanout warning**: the Direct scanout row in Compatibility shows the yellow
  dot when scanout is off.

### Fixed
- **Text fields at UI scale**: typing into a text or number field now uses the scaled
  font instead of tiny unscaled text.

## 2026-11-12

### Info
- **Changelog dates**: new changes are listed by date instead of version number, and the
  About page shows that date as the version.

## [0.14.14] – 2026-11-09

### Fixed
- **Autoclicker stuck button**: the clicked mouse button no longer stays held down in
  the game after you click it yourself while the autoclicker runs; clicks the system
  can't keep up with are now skipped instead of piling up.

## [0.14.13] – 2026-11-08

### Added
- **Compatibility area**: Other > Compatibility shows your desktop, GPU and backend,
  holds the machine-wide host switches and can pick the recommended settings for them.
- **Restart to apply**: Compress output images shows an orange "Restart to apply" while
  it differs from the value this run started with.
- **Import from another profile**: The Import dialog's Source can now be a profile from
  the list instead of pasted JSON, so settings copy from one profile to another
  directly.
- **Import into several profiles**: Ctrl+click in the Import destination list selects
  more than one profile, so one set of settings can go into all of them at once.
- **Cursor style**: The Cursor area has a new Style choice, Default or Pointy, for a
  slimmer, sharper arrow pointer.
- **Range select in Import destinations**: Shift+click (or Shift+Up/Down) selects every
  profile between two rows, Ctrl+Shift+click adds the range, like in a file manager.

### Fixed
- **Audio capture shutdown**: Closing gamescope no longer risks a crash while the game-audio
  capture shuts down.
- **Import Source switch**: It was a dropdown that would not open; it is now always the
  two-button switch, fully readable.
- **Bigger Export and Import dialogs**: Both dialogs are about 20% larger.
- **Lists scroll with the wheel**: A list, like the Import destinations, now scrolls
  when the pointer is over it, without clicking it first.
- **Empty space in the Import dialog**: The paste field and the destination list now
  fill their panes instead of leaving a blank strip below them.
- **Right defaults on first launch**: Block direct scanout and Compress output images
  now start from a recommendation for your desktop (Hyprland: both Off), with no
  restart.
- **Shaders summary**: The area now reads "n of 9 effects on" instead of "of 8".

### Info
- **Diagnostics is now Compatibility**: The area is renamed and is the first entry under
  Other.
- **Host switches moved**: Block direct scanout and Compress output images moved from
  Display > General to Other > Compatibility.
- **Shaders regrouped**: The effect switches now sit under Colour, Post-processing and
  Brightness control, each with its own on-count.
- **HUD settings layout**: The HUD area now has two columns, and the margins and the
  hide-above Threshold are ordinary rows instead of sub-settings.
- **Clearer FPS shown names**: The options are now Game, Frame gen and Game + FG (were
  Game, Output and Both); your saved choice is unchanged.

## [0.14.12] – 2026-11-07

### Added
- **Motion blur: Pause while cursor visible**: A switch, off by default, that shows the
  game's frames without blur while its mouse cursor is visible and resumes by itself.
- **Compress output images**: A Display > General switch, shown on Wayland only, for
  AMD's image compression (DCC) on gamescope's output images; it is on by default, so
  output images are compressed again, and turning it off, on the next launch, avoids
  display trouble with Hyprland's direct scanout on RDNA 3.
- **Block direct scanout**: A Display > General switch, shown on Wayland only,
  that stops the host from putting the window straight on the screen; off by default.
- **Silence warning**: A switch in the Inspector of Diagnostics' Direct scanout row
  mutes its startup toast and rail dot while the area still shows the true state.
- **Export and import settings**: The Profiles area has Export and Import buttons that
  share chosen settings as text through the clipboard, for friends or between your own
  profiles; Import previews every change and keeps a backup of the profile it changes.
- **Environment variables in `--help`**: `--help` now lists the environment variables
  gamescope-ritz reads, such as `GS_RITZ_PROFILE` and `RITZ_GS_APPID`.

### Fixed
- **Direct scanout crash**: Fixed the GPU crash that could happen when entering
  fullscreen with the host's direct scanout on.
- **Diagnostics direct-scanout warning**: Diagnostics warns again when Hyprland's direct
  scanout is off, now that the crash is fixed.

### Removed
- **Lag spike buffer**: Switched off and removed from the settings menu because it
  barely worked; saved values are ignored.

### Info
- **Two-column settings**: Frame generation, Motion blur and Display > General are
  regrouped into two columns, and four rows (Priority, Quality, Measured against and
  Motion blur's Quality) now use buttons.

## [0.14.11] – 2026-11-06

### Fixed
- **Diagnostics direct-scanout warning**: Diagnostics no longer warns when Hyprland's
  direct scanout is off, or asks you to turn it on, because it can currently crash the
  GPU.

## [0.14.10] – 2026-11-05

### Added
- **Diagnostics**: a new tab under OTHER that checks whether Hyprland has direct
  scanout on, warns once at startup when it is off, says what to set, and has a Recheck
  button.

- **Diagnostics warning dot**: a yellow dot shows on OTHER and on the Diagnostics tab
  in the rail while a diagnostic is warning, and the Hyprland docs button is now on the
  right-hand inspector only.

### Fixed
- **Direct scanout under Hyprland**: with `render:direct_scanout = 2`, frame generation
  and FSR now reach the screen at nearly the full refresh rate instead of resetting the
  screen on every frame.

## [0.14.9] – 2026-11-04

### Fixed
- **Frame limiter at launch**: the saved limit now applies from the start and after a
  profile switch, instead of only once you touched the FPS limit setting.
- **HUD and Crosshair with Frame generation**: drawing them no longer makes every output
  frame wait for the game's own GPU work, so Frame generation reaches its target with
  the game uncapped.
- **Frame limiter**: Vulkan games now run at exactly the limit set, for example 120 on a
  280 Hz screen instead of 140, and leave Frame generation room to reach its target.

### Removed
- **Frame generation: Hold game while generating**: the switch is gone, because the
  stall it worked around is fixed and it could only ratchet the game down to its floor.

## [0.14.8] – 2026-11-03

### Added
- **Frame generation: Hold game while generating**: a new switch (off by default) makes
  the game wait to start its next frame until the generated frames are out, so frame
  generation gets GPU time on a saturated GPU without a fixed fps cap.

### Fixed
- **Hold game while generating**: it no longer collapses a GPU-bound game to 20-25 fps;
  it now slows the game only as far as needed for frame generation to keep up, and
  not at all while the GPU has room.
- **Frame generation at the display refresh**: on a backend that can show frames
  between refreshes (nested Wayland, tearing DRM), a target equal to the refresh now
  reaches it instead of losing an output every time a frame is drawn late.
- **Hold game while generating**: it now also holds games that bypass Xwayland's
  swapchain (X11 windows the layer cannot flip, native Wayland games such as Proton's
  Wayland driver), which it silently did not reach before.
- **Hold game while generating**: it now keeps holding the game after a slow wait
  instead of switching itself off, and the frame generation status line shows
  whether it is active.
- **Frame limiter**: it now also holds Vulkan games that present with vsync off
  (e.g. CS2, Forza, Minecraft), which used to run past the limit.

## [0.14.7] – 2026-11-02

### Added
- **Frame generation: Pause while cursor visible**: a new switch (off by default)
  shows the game's real frames while its mouse cursor is visible, so menus get no
  interpolation artifacts.

### Fixed
- **Desktop window drawing**: in a window on GNOME, gamescope no longer draws a new
  frame into a picture the desktop is still showing while the HUD or crosshair is up.
- **Force maximize nested window**: a game that moves its window after being maximized
  (e.g. Minecraft) no longer leaves part of the screen out of the mouse's reach.

## [0.14.6] – 2026-10-29

### Added
- **Color Boost**: a new Shaders effect that makes colours more vibrant, boosting dull
  colours the most while strong ones are left alone, so nothing blows out.

## [0.14.5] – 2026-10-28

### Added
- **Learned nets g2v2, g2v3, m2v2, m2v3**: four more opt-in networks for Learned motion
  (colour and learned-features, trained on games or all-round); e2v5 stays the default.
- **Artifact safety: Very low**: a fifth level with the latest, smoothest trust ramp;
  it rarely shows the real frame instead, but ghosts more where motion is wrong.

### Info
- **Saved test nets**: a profile that saved Colour or Features (test) now loads g2v2 or
  g2v3.
- **Artifact safety default**: new profiles start on Default instead of Off; saved
  profiles keep their setting.

## [0.14.4] – 2026-10-27

### Added
- **Learned motion nets e2v5 and e1v5**: Learned net now defaults to the retrained
  e2v5, with the retrained cheaper e1v5 as the small choice; profiles that already
  picked a net keep it.

## [0.14.3] – 2026-10-26

### Added
- **Learned motion (experimental)**: Frame generation and Motion blur can find motion
  with a small neural network instead of V1's search, under Motion version > Learned,
  with a choice of network (e2v4, or the cheaper e1v4) and precision, a zero-motion
  test that keeps still HUD text from warping (on by default) and an optional static
  guard.

## [0.14.2] – 2026-10-24

### Removed
- **Interactive installer**: `install.sh` no longer has a menu, `--update`, `--link` or
  `--copy`, and no longer copies the Ritz launcher extension into your Ritz settings.

### Info
- **Installing with ritz-get**: `ritz-get install gamescope-ritz` (or `./install.sh
  --install`) builds into `build/` and links `gamescope-ritz` into `~/.local/bin` and
  `/usr/local/bin`; the Vulkan layer is linked into your user Vulkan layer folder.

## [0.14.1] – 2026-10-23

### Fixed
- **Building without SDL2**: installing or updating on a system without the SDL2
  development package no longer fails at the final link step.

## [0.14.0] – 2026-10-22

### Added
- **Crosshair scale reference**: Apply scaling can scale from a resolution you pick
  instead of the game's, so the crosshair looks the same when you change resolution.
- **Frame generation V2**: a Motion version switch picks the new V2 interpolator, and
  one Quality setting serves both versions. It works in every game format, HDR and
  10-bit included.
- **Motion blur version**: Motion blur follows Frame generation's Motion version and
  Quality by default; turn off "Use Frame generation's settings" to give it its own.

### Fixed
- **Game resolution defaults to the screen's**: with no resolution set, a game starts
  at your monitor's resolution instead of the window's first size.
- **Dynamics applies at once**: changing the Mixer's Dynamics preset or sliders now
  takes effect immediately instead of only after a restart or profile switch.
- **Capture switch applies at once**: the Mixer's Capture game audio switch now turns
  game audio capture on or off right away instead of only after a restart.

### Info
- **Audio rail group**: Mixer and the new Effects area (with Dynamics) now have their
  own AUDIO group in the settings rail.

## [0.13.0] – 2026-10-21

### Added
- **Game audio dynamics**: the Mixer's new Dynamics group evens out or limits the game's
  sound (presets Off, Even out, Night, Limiter only, plus Advanced sliders), saved per
  profile.

## [0.12.1] – 2026-10-10

### Added
- **Saved game volume**: the Mixer's Game volume (with game audio capture on) is now
  remembered per game and restored on launch, even if games share a profile; mute is
  not saved.

## [0.12.0] – 2026-10-07

### Added
- **Game audio capture**: the game's audio is now routed into a private PipeWire sink
  that gamescope-ritz creates for the session, with no stream guessing; it is on by
  default and set per profile (`audio.capture`).
- **Captured audio keeps its route**: the captured game audio plays to wherever it was
  headed before (such as EasyEffects, when it processes all outputs), otherwise to the
  default output.
- **Mixer capture switch**: the Mixer has a "Capture game audio" switch, and while it is
  on "Game volume" and mute control the whole game's sound; Diagnostics shows the
  capture status.

### Fixed
- **Mixer volume scale**: per-app sliders now match what `wpctl` and pavucontrol show,
  instead of setting a far quieter volume than the slider said (50% was about 0.2%).

## [0.11.2] – 2026-10-06

### Fixed
- **Crosshair box**: a box that just fits the crosshair now protects its soft edge too,
  so the crosshair no longer smears with a small box or with motion blur.
- **Nested tearing**: the tearing request in a desktop window no longer flips on and
  off many times a second while frame generation runs above the refresh rate.
- **Target fps boost**: frame generation now boosts a game that runs a few percent under
  the target instead of only once it is about 9% under, and no longer gets stuck not
  boosting for a whole session.
- **Wake-up lead status**: the status line now says which wake-up lead is in use
  (measured, VRR or default).
- **Crosshair V2**: panning no longer drags a second copy of the crosshair across the
  screen.

### Info
- **Frame generation log**: the 5-second status line is now written to the normal log
  while frame generation, motion blur or the lag spike buffer is on.

## [0.11.1] – 2026-10-05

### Added
- **Crosshair V2**: a new UI protection choice that avoids the specks and moving
  patterns around the crosshair, next to the original Crosshair so you can compare.
- **Crosshair box size**: a new slider under UI protection sets the protected box, with
  a live picture of the game pixels under it in the Inspector.

### Fixed
- **Frame generation flicker**: it no longer switches on and off about once a second
  when the game's frame rate is close to the target.
- **HUD Both mode**: with Frame generation on it shows both numbers, `>` whenever
  generated frames are shown and `-` otherwise, so the readout stops jumping; with it
  off it shows just the game's number.
- **Frame generation timer**: it no longer stays on its above-refresh timer after the
  target is set back to the display refresh.
- **Lag spike buffer**: after a hitch bigger than the buffer, the buffer grows at once,
  so the next one is bridged instead of freezing again.
- **Pause at refresh rate**: grayed out and ignored in Target mode, where the target
  fps decides the output.
- **Smaller default crosshair box**: the protected box is now 2.5% of the game's height
  instead of 3% of its area, which removes most specks even with the original Crosshair.
- **Nested tearing**: frame generation's frames above the refresh rate now tear onto
  the screen in a desktop window instead of being dropped, even when the game itself
  is vsynced.

## [0.11.0] – 2026-10-04

### Added
- **Low-latency wake-up**: a new Display setting, on by default, wakes gamescope just
  in time for each refresh, cutting about 2 ms of delay.
- **Tearing in a desktop window**: the tearing setting now works when gamescope runs
  as a window, where the host compositor allows it.
- **HDR frame generation**: frame generation, motion blur and UI protection now also
  work in HDR and 10-bit games.
- **Lag spike buffer**: a new tab in the Motion group bridges repeating game stutters
  with generated frames, at the cost of a small, adaptive delay.
- **Motion blur**: a new Motion blur tab blends generated in-between frames into each
  shown frame, with or without frame generation.
- **Frame generation**: a new Frame generation area shows extra frames for every game
  frame, with Quality, Artifact safety and Static HUD protection settings and a live
  status line.
- **Target fps and Priority**: frame generation can aim at a target frame rate, with a
  Low latency or Smoothness priority, and fixed multipliers now go up to 8×.
- **UI protection**: frame generation keeps a still crosshair, or with Whole screen
  every solid HUD element, pixel-exact.
- **FPS shown**: the HUD can show the game's frame rate, the output rate including
  generated frames, or both as `game > output`.
- **Passes real frames through when it cannot help**: it keeps generating until the
  game reaches your refresh rate or target, and passes real frames through then, for
  video (YCbCr) surfaces, or (with the off-by-default "Limit to GPU speed") when the
  GPU is too slow.
- **Pause at refresh rate**: choose whether frame generation stops once the game
  reaches your refresh rate, or keeps generating above it.

### Fixed
- **Pause at refresh rate above 250 fps**: games running faster than 250 fps are now
  measured correctly, so frame generation pauses as intended.
- **UI protection after a pause**: the crosshair and HUD stay protected the moment
  frame generation resumes after passing frames through.
- **Frame generation latency**: Low latency adds much less delay again, and generated
  frames tear like real ones when tearing is on.
- **Lag spike buffer test mode**: Test mode is now Off or Force maximum; the
  non-existent Force minimum is gone, and Off follows the game with no buffer, which
  the Status line shows as `Off · buffer 0 ms`.
- **Pause at refresh rate help**: it now says generation also stops at your Target fps.
- **Slider handle**: the slider's handle now sits exactly where its filled track ends.
- **Motion blur sampling**: blur samples now sit in the middle of equal time slices, so
  real frames are no longer counted twice.

### Info
- **MOTION group**: Frame generation and Motion blur moved to a new MOTION group
  between Display and Overlay.
- **Vibrancy range**: the Vibrancy strength slider now goes up to 3 instead of 2.

## [0.10.2] – 2026-09-29

### Added
- **Settings set by a launch option are locked**: a value you passed as a launch option
  (filter, scaler, sharpness, resolution, refresh, VRR, tearing, HDR, cursor and
  keyboard grab, force maximize) now shows a yellow "LAUNCH OPTION" tag and can't be
  changed in the overlay or by a profile switch for that session.

### Fixed
- **HUD sits flush at the left and right edges**: with the outline on, some font
  sizes no longer leave a one-pixel gap at the side, and the number still never
  shifts as the value changes.
- **Settings rail no longer freezes mid-animation**: switching between the full and
  icon-only rail now always finishes its animation, instead of sometimes stopping
  halfway until you move the mouse.
- **Crosshair centres top-left, not bottom-right**: when the screen's middle falls
  between pixels, a 1px dot or line now lands on the top-left pixel, the way most
  games place their own crosshair.

## [0.10.1] – 2026-09-28

### Added
- **Crosshair: hide when cursor visible**: a new switch hides the crosshair whenever the
  game shows a mouse cursor, such as in menus, and brings it back once the game hides
  its cursor again.

### Fixed
- **HUD sits flush with the bottom edge**: at a 0 margin, a bottom-anchored FPS
  number no longer leaves a one-pixel gap below it.

## [0.10.0] – 2026-09-27

### Added
- **Null binds for WASD**: a new Null binds area (INPUT) makes only the most recently
  pressed key of A/D and W/S reach the game, with an adjustable delay and
  randomization between switches, off by default since some anti-cheat may flag it.
- **Input › General**: a new area holds Force grab cursor (moved out of Display ›
  General) and a new Force grab keyboard switch that stops the desktop's own
  shortcuts while gamescope has focus, works live on both nested backends, and
  reapplies automatically when you switch profiles.
- **Mixer hotkey**: a new `Ctrl+Shift+M` shortcut opens the settings on the Mixer, or
  closes them again if the Mixer is already showing.

### Fixed
- **Zoom: clicks land on what the projector shows**: while the zoom is up and the
  game's own cursor is visible, clicking now selects what the projector shows under
  the arrow, not whatever sits at the arrow's unmagnified position.
- **HUD: Inverted text colour follows the scene**: the FPS number's Inverted colour
  now samples the game underneath it and shows the plain inverse, instead of staying
  white.
- **Settings pages scroll with the mouse wheel**: long settings pages and the
  inspector panel now scroll with the wheel instead of cutting off rows at small
  window sizes.
- **Icon rail: group hover tooltip cleaned up**: hovering a collapsed category's icon
  now shows its name in a properly padded label instead of an unstyled sliver.
- **Keybinds: the autoclicker's hotkey is just "Autoclicker"**: it no longer says
  "toggle", since the autoclicker can be set to hold or toggle.
- **Rail: opening a category below the open one now animates too**: it eases open the
  same way opening one above it always has, instead of jumping straight open.
- **Rail: the open category's accent bar runs its full height**: it no longer stops
  short of the category's own rounded corners.
- **Rail: category headers are as tall as the pages under them**: the DISPLAY /
  OVERLAY / etc tabs match the height of the rows they contain, instead of reading
  smaller.
- **Mixer shows the detected stream's name**: while Stream is set to Automatic, the
  volume row is now titled after the stream it found instead of always reading "Game
  volume".

### Info
- **Settings rail has six groups now**: Display, Overlay, Input, Misc, Settings and
  Other, each an expandable tab that opens on its own so the rail no longer
  overflows; HUD, Crosshair, Zoom and Cursor moved into Overlay, Autoclicker and Null
  binds moved into Input, and Misc now holds only Friends and Mixer.

## [0.9.2] – 2026-09-25

### Added
- **Zoom: scale mouse speed only while the cursor is hidden**: a new switch under
  "Match mouse speed" leaves the mouse speed alone whenever the game shows its own
  cursor (menus, inventories), and only divides it while that cursor is hidden. Off
  by default, since it may misjudge some games.

### Fixed
- **Zoom: the settings overlay's own mouse no longer slows down**: opening the
  settings while zoomed with "Match mouse speed" on used to slow the overlay's
  own pointer along with the game's; the overlay's mouse now always moves at
  normal speed.

## [0.9.1] – 2026-09-23

### Info
- **Faster zoom outline**: the zoom's outline now fades in during the first 10% of the
  fade duration, leaving the other 90% for the zoom-in itself.

## [0.9.0] – 2026-09-22

### Added
- **wlroots 0.19 support**: gamescope-ritz now builds against a system wlroots 0.19
  install, in addition to the previously supported wlroots 0.20.
- **Its own Vulkan layer**: gamescope-ritz now ships and installs the layer games
  load, instead of relying on the one your distro's gamescope package provides —
  which on some distros was too old and made every game start and instantly quit.
  Your packaged gamescope keeps using its own and is unaffected.
- **`./install.sh --force`**: forces a full recompile instead of only rebuilding
  what changed, for when a build looks stale.
- **Autoclicker**: hold (or toggle) a key or mouse button to send 1–1000 clicks per
  second on left, right or middle click, set up under MISC › Autoclicker and bound to
  `Mouse4` by default; it starts switched off.
- **Set the zoom and autoclicker keys in their own tabs**: the Zoom and Autoclicker
  pages now let you rebind their hotkey directly, and the change also shows under
  Keybinds.
- **Zoom sharpening**: a new Sharpen slider in the Zoom settings sharpens the
  magnified picture inside the projector, so zoomed-in content looks less blurry.
- **FSR and NIS now sharpen at native resolution**: choosing FSR or NIS keeps sharpening
  the picture even when the game is already at the display's native resolution, instead
  of only doing anything while actually upscaling.

### Fixed
- **Install and update find wlroots again**: `install.sh --install` and
  `install.sh --update` now recognise either wlroots version instead of failing
  their dependency check with a nonsense package name.
- **Builds report the commit they were built from**: the build scripts now print
  the version the binary carries and warn when it has gone stale.
- **Missing build dependencies are named up front**: install and update now check
  for them before starting and tell you exactly what to install, instead of
  failing part-way through the build. This covers the build tools and the shader
  compiler as well as the libraries.
- **Switching the upscaling filter no longer resets Sharpness**: the slider keeps its
  value across FSR/NIS/Linear/Nearest/Pixel changes and just greys out while the current
  filter has no sharpening pass, instead of jumping to 0% on every switch.

### Info
- **Keybinds are split into two groups**: Global hotkeys (settings, launcher, friends
  list) and In-game hotkeys (zoom, autoclicker).
- **Dependencies are listed in the README**: copy-paste install commands for Arch
  and Fedora, plus which extra packages each optional feature needs.

## [0.8.3] – 2026-09-17

### Fixed
- **Launch profiles start empty**: a profile named at launch that does not exist yet is
  now created with nothing in it, so every setting starts at its default instead of
  arriving pre-filled with the values of the profile you would otherwise have used.

## [0.8.2] – 2026-09-16

### Added
- **Zoom fade**: the zoom now eases in — the outline appears at its final size
  first, then the picture inside it magnifies, and letting go plays the same thing
  backwards — over a new Fade duration slider on the Zoom area (0 zooms instantly).

### Fixed
- **Adaptive Brightness**: its "Leave dark scenes alone" slider is now one of the
  effect's own parameters in the Inspector, like every other tunable, instead of a
  separate dimmed row sitting under the switch.

## [0.8.1] – 2026-09-15

### Added
- **String app ids**: a game profile's app id can now be any text, not only digits —
  set it manually in the Profiles area's Create/Edit form for a non-Steam or
  otherwise undetected game.
- **Adaptive Brightness V2**: Darkening is now a true S-curve fixed exactly at Target
  brightness — highlights above Target can end up genuinely darker than the raw scene
  (previously they could only be pulled back toward it, never below).

### Info
- **App id env var renamed**: `GS_RITZ_APPID` is now `RITZ_GS_APPID`. The old name
  still works for now, with a one-time warning to rename it in your launch options.

## [0.8.0] – 2026-09-14

### Added
- **Zoom**: a new MISC area that magnifies the middle of the game (1.5–5×) while a key
  or mouse button is held or toggled, cut to a circle, rectangle or square with a
  one-pixel black outline, drawn after the shaders and never upscaled.
- **Zoom keybind**: a `Zoom` hotkey under Keybinds, right mouse button by default, that
  fires while other keys are held and never takes the button away from the game.
- **Mouse buttons as hotkeys**: `LMB`, `RMB`, `MMB`, `Mouse4` and `Mouse5` can now be
  part of any chord.
- **Match mouse speed**: an option on the Zoom area that divides the mouse speed by the
  zoom level while zoomed, on top of `--mouse-sensitivity`.
- **Zoom**: a "Keep the button from the game" switch that swallows the zoom chord's own
  mouse button entirely, so the game never receives the click.
- **Zoom**: a "Scroll to change zoom level" switch that lets the mouse wheel adjust the
  zoom level, in steps of 0.25, while zoomed.
- **Adaptive Brightness / Adaptive Gamma**: a new "Leave dark scenes alone" slider, one
  for each effect, fades it back to the untouched picture on a genuinely dark scene,
  instead of driving it to its brightness ceiling and washing the picture toward grey
  or white.
- **Adaptive Brightness V2**: a new Shaders effect, alongside Adaptive Brightness and
  Adaptive Gamma (not replacing either), that lifts dark scenes without ever binarising
  a near-black one — its lift is capped by a Max lift slider instead of an exponent
  with no bottom, plus a Detail control that keeps texture visible inside the lift, and
  a Clarity control that makes a silhouette's own outline pop without touching exposure.
- **Shaders**: a Diagnostics row and an `effects_timing` command now show how long the
  Shaders pre-pass actually takes on your GPU, in milliseconds.
- **Preview (split screen)**: a new switch at the top of the Shaders area shows the
  untouched game on the left half and every effect on the right half, so you can judge
  how strong an effect really is.
- **Adaptive Brightness V2**: two new sliders, Max darken and Darken, let it pull down a
  washed-out bright area (sky, a lit wall) while still lifting dark areas in the same
  frame, so a dark enemy silhouette keeps its contrast against the glare behind it.

### Fixed
- **Saturation slider**: dropped the "x" suffix from its value, since no other Shaders
  slider carries one.
- **Friends list**: a single click now only selects a friend; double-click, or the Join
  button, actually joins them, and either way closes the settings overlay right away.
- **Zoom**: pressing or releasing a keyboard key no longer closes the zoom while the
  mouse button held for it is still down.
- **Shell separator line**: Added the missing divider between the settings sheet and
  the inspector, and fixed rule lines drawing doubled where they crossed each other,
  a frame border, or tinted by a selected rail item.
- **FPS HUD**: the margin is now measured to the first row of the digits that can
  actually be seen, so the readout no longer sits one pixel further from the edge
  than configured at font sizes such as 12, 14, 18 and 36.

### Removed
- **Brightness Map**: removed the experimental shader that evened out bright and dark
  areas of the picture.

## [0.7.1] – 2026-09-10

### Added
- **Brightness Map's Radius reaches twice as far**: the slider now runs to 2.0, so the
  effect can be told to treat a much larger area as "here" -- useful when a scene's
  bright and dark regions are hundreds of pixels across.

### Fixed
- **Brightness Map's Radius 0 is much finer**: the smallest setting now averages half
  the area it used to, so it lifts small objects a player-model's size or below that it
  previously smeared into their background, and its halo is a thin outline instead of a
  glow. It cannot be made pixel-sharp -- the effect works by comparing the picture with
  a blurred copy of itself, so a sharp copy would flatten the frame to one colour.

### Info
- **Saved Brightness Map profiles are unaffected**: every Radius from 0.25 -- the
  default -- upwards produces exactly the picture it produced before, and only settings
  below it get finer.

## [0.7.0] – 2026-09-09

### Added
- **Brightness Map, an experimental new shader**: it measures how bright each small
  patch of the picture is and evens the frame out from that map, so a dark player model
  on a bright background stops sinking to black; Strength, Radius, Target brightness and
  a Min/Max brightness pair control it, and it can be used alongside Adaptive Brightness
  or Adaptive Gamma.
- **Adaptive Gamma has its own adaptation speed**: two sliders, Adapt to brighter and
  Adapt to darker, set how long it takes to settle after the scene changes, exactly as
  Adaptive Brightness's do, and can be set differently so it reacts quickly one way and
  eases slowly the other.
- **The display database now ships inside gamescope-ritz**: the bundled screen
  profiles that set HDR, colour and refresh timings for known handhelds are compiled
  into the program, so they are always there -- there is nothing to install beside it
  and nothing to remember to run.
- **Licences are readable in the overlay**: the Changelog page is now called About and
  prints, under the changelog, the licences of everything built into gamescope-ritz --
  gamescope itself, the ReShade effect compiler, Dear ImGui, sol2, stb, GLM,
  nlohmann/json, SPIRV-Headers and the Geist fonts.
- **The friends list shows who you can join, here, now**: it lists the friends who
  are in the game you are running and in a lobby you can walk into, alphabetically.
  Click one and Steam moves you in without relaunching anything.

### Fixed
- **Adaptive Gamma no longer adapts at Adaptive Brightness's speed**: it used to follow
  that effect's two speed sliders even though turning one effect on turns the other off,
  so the only way to change how fast it reacted was to switch effects, move a slider
  there and switch back. It now uses its own.
- **The friends list no longer moves under you**: the highlighted row now follows the
  person you picked when the list reorders itself, instead of staying on a row number
  and quietly selecting somebody else.
- **The About page's rail icon is an info symbol now**: the old changelog-style list
  icon stopped making sense once the page became About, so it was replaced with a
  circled "i".
- **Pressing Enter through the installer now gives a working install**: every prompt
  shows and defaults to the choice that finishes a normal install -- the top-level
  menu, the symlink/copy choice, and (when Ritz is detected) installing its launcher
  extension. A destination that already matched now says so plainly instead of
  reading like a step had just run, and the remove path's own prompts still default
  to declining, so Enter there deletes nothing.

### Removed
- **The "install extras" question**: the installer no longer asks whether to copy
  scripts and licences next to the binary, because nothing needs them there any more.
  The `--extras` and `--no-extras` options are gone with it, and removing
  gamescope-ritz now offers to clear the leftover folder an older install left behind.
- **Friends in other games, and friends you cannot join**: the list no longer shows
  them, and the whole Friends page is hidden when you are not in a Steam game. The
  Status line still says how many friends are in this game and how many of those you
  can join, so an empty list always tells you which it is.
- **The online game-name lookup**: every row is now the game you are already in, so
  the lookup, its saved list of names and the "Look up game names online" switch are
  gone -- gamescope-ritz makes no network request of any kind.
- **The Steam chat companion**: yesterday's `Ctrl+Shift+C` browser overlay for Steam's
  web chat is gone, superseded by the friends list above, which can actually join a
  friend. Its settings area, its keybind and its browser process are all removed.
- **The FPS HUD's backdrop**: the number no longer draws a box behind itself, and the
  Backdrop opacity slider is gone with it -- use Outline size to keep the digits
  readable over bright content. Lag spike detection now only reacts in Fixed text
  colour, since the reaction in Inverted mode was a tint on that box.

### Info
- **"Changelog" is now "About"**: same page, same place in the list, with the licences
  added underneath. Searching the command palette for either word finds it.
- **Invites are not in the friends list, and cannot be**: Steam offers no way to tell
  this list about an invite you have been sent, so there is no invite row and no
  accept/deny -- accept invites in Steam itself. The Friends area's Status says so
  too.

## [0.6.2] – 2026-09-08

### Added
- **Friends you can join**: Ctrl+Shift+Tab opens a list of the friends who are in a
  game, read straight from the Steam client already running on your machine -- no
  second sign-in, no browser and nothing to set up. A friend in a lobby you can join
  is marked, and clicking them asks Steam to move you in; joining somebody in the game
  you are already in happens straight away, while joining a different game asks first.
- **Bloom**: a new Shaders effect that adds a soft glow around bright areas -- a look
  for atmospheric games rather than for competitive clarity -- with Threshold, Intensity
  and Radius to tune it, off by default, and blended so it can never blow a bright area
  out to pure white however high Intensity goes.
- **Adaptive Gamma**: a new Shaders effect that adapts the picture's contrast with a
  single gamma curve instead of a brightness gain, so black and white stay exactly where
  they are and highlights can never blow out. Turning it on turns Adaptive Brightness
  off, since both aim the mid-tones at the same target.
- **Steam chat over the game**: Ctrl+Shift+C opens Steam's web chat in a browser
  gamescope runs on its own display, full screen over the game and fully clickable, and
  press it again to hand the keyboard straight back. It is a separate sign-in from the
  Steam client with no voice, invites or message alerts, and the browser, the page and
  the hotkey are all yours to change under Settings > System > Steam chat.
- **Editable keybinds**: a new Keybinds area under Settings changes the three chords
  gamescope-ritz binds for itself -- the one that opens the settings, its alternate,
  and the launcher -- by clicking a chord and pressing the one you want, saved once for
  every game and profile. Ctrl+Alt+Shift+O always opens the settings and can never be
  taken, so a binding you can no longer press is never a dead end.
- **`install.sh`**: a single install/update/remove entry point at the repo root
  (`--install` / `--update` / `--remove`, or no flag for an interactive menu). It
  checks that wlroots is actually usable before building -- not just that a package
  manager says it's installed -- and names the exact fix (`sudo pacman -S
  wlroots0.20` on Arch/CachyOS). Installing still offers a symlink instead of a
  copy, so later updates need no root.
- **SDR gamut wideness: Set manually**: a new switch beside the slider; off (the
  default) lets the screen decide how wide regular content's colours go, on uses the
  amount you set -- there was previously no way back once the slider had been touched.
- **Force maximize nested window**: a new Quick toggles switch in Display > General
  makes windows inside gamescope open maximized/fullscreen, filling the nested display
  instead of using their own requested size. Takes effect immediately, even on windows
  already open.
- **HUD number colour and text opacity**: two new rows under HUD > Text colour --
  "Number colour" locks the FPS number to a colour of your choice instead of following
  your UI's accent colour, and "Text opacity" fades the number itself. Both only apply
  while Text colour is set to Fixed.
- **Startup announcement can be turned off**: a new switch, Appearance > Startup, for
  the brief toast gamescope-ritz shows on launch. Takes effect the next time it starts.
- **Adaptive Brightness: Local adaptation**: a new slider on Adaptive Brightness's
  Dynamic mode adjusts each part of the picture for its own brightness instead of the
  whole frame's, so a dark room and a bright window are both readable at once; on a
  half-dark, half-bright scene the dark half's detail went from unreadable to clear at
  the 50% default, with no glow around dark objects.
- **Adaptive Brightness: a before/after preview**: selecting Adaptive Brightness now
  shows a small picture in the settings panel -- a frame from the game frozen the
  moment you open it, untouched on the left and with the effect applied on the right --
  which re-draws as you move the sliders, so you can judge a setting without hunting
  for a scene that shows it.
- **Ritz launcher module: Profile field**: the repo now carries a copy of the
  Gamescope-Ritz Ritz module with one field added -- a Profile text box right under
  the enable toggle -- so a Ritz launch can pick a gamescope-ritz settings profile, no
  command line needed. `install.sh` offers to install/update it, landing on the same
  filename Ritz already uses for that module so this updates it in place instead of
  adding a second one.
- **Vibrancy**: a new Shaders effect, right next to Saturation. It boosts an
  already-punchy colour's saturation further, in proportion to how saturated that
  colour already is, and leaves near-grey colours close to untouched -- the more a
  colour pops already, the more this pushes it. Off by default.

### Fixed
- **Appearance and Cursor settings no longer undo each other**: changing something in
  Appearance (accent colour, overlay scale, blur, opacity, notification size or
  placement) and then something in Cursor -- or the other way round -- no longer puts
  the first change back; both are kept.
- **Force grab cursor is applied again when gamescope starts**: the switch was saved but
  ignored at launch, so it came back off until you opened the Display settings; a saved
  on is now in force from the first frame.
- **Lock aspect ratio is remembered**: the Custom resolution steppers' switch keeps the
  setting you left it on instead of turning itself back on at every launch.
- **Mouse after a resolution change**: a game that keeps its window at the old size when
  the game resolution is lowered (Wine/Proton games do) no longer loses the mouse over
  the part of the picture past the new screen edge; the window is kept within the screen
  so where you point is where the game gets it.
- **Using a control selects its row**: pressing any control in the settings overlay now
  highlights that row and shows it in the inspector -- including the ones that did not
  before: opening a dropdown, and every colour, hue, placement-grid and list control.
- **Crosshair gap now means the total hole, not a per-side inset, and is always
  symmetric**: a gap of 1 leaves exactly one pixel missing at the centre, larger gaps
  split evenly on both sides with no stagger between the two arms of an axis, and a
  saved gap value now renders visibly tighter than before.
- **Adaptive Brightness: Target brightness and Max gain now change the picture across
  their whole range**: in Dynamic mode, raising Target brightness above about 0.5, or
  Max gain above 2.0, used to do nothing at all on a real dark scene -- both sliders ran
  into limits inside the maths that were not shown anywhere. Target brightness now moves
  the picture from one end of its travel to the other, Max gain sets how far the lift
  may go in Dynamic (1.0 really does mean "do not brighten" now), and the Shaders area's
  Pipeline readout says in plain words which limit is stopping it. Dark scenes come out
  brighter than before at the same settings; bright and mid scenes are unchanged.
- **Adaptive Brightness no longer pulses in Dynamic mode**: the picture no longer
  breathes brighter and darker on a dark scene with a few lights, or on a half-sky
  view, while the camera moves; the highlight, mid-tone and shadow readings the curve
  follows now change smoothly instead of jumping, and adaptation is as fast as before.
- **HUD margin now measures to the readout itself, not past it**: with the backdrop
  off, the FPS number used to sit several pixels further from the screen edge than
  the margin you set (worse on the top/bottom edges than the left/right ones); a
  saved margin now positions the readout snugly against the edge as configured. The
  backdrop, when on, was already exact and is unchanged.
- **Crosshair Apply Scaling verified to leave a native-resolution game untouched**:
  when the game isn't being stretched at all, turning Apply Scaling on now provably
  looks identical to off, arm for arm and pixel for pixel; a stretched game still
  gets a correctly, per-axis stretched crosshair, staying centred and confined to a
  letterboxed picture instead of the full screen.

### Info
- **The Steam chat hotkey moved to Ctrl+Shift+C**: Ctrl+Shift+Tab now opens the new
  friends list instead, since that is Steam's own friends-list shortcut and the web
  chat cannot join anybody. Both are yours to change under Settings > Setup >
  Keybinds.
- **Adaptive Brightness min/max gain range widened**: Min gain now goes down to 0.3
  (was 0.5) and Max gain up to 4.0 (was 2.0); both sliders now default to their new
  extreme instead of the old one. An existing config keeps whatever value it already
  had saved.
- **Vibrancy renamed to Saturation**: the existing colour-intensity effect -- a flat
  multiplier, the same relative boost for every pixel regardless of how saturated it
  already was -- is now called Saturation; "Vibrancy" names the new effect above
  instead. Behaviour, range and your saved value are unchanged, only the name moved;
  an existing config is updated automatically the first time it is next saved.

## [0.6.1] – 2026-09-06

### Added
- **Crosshair "Animate back"**: letting go of right-click now plays the auto-hide
  animation backwards from wherever it was instead of popping the crosshair straight
  back; a new switch under Auto-hide (on by default) turns this off.
- **Adaptive Brightness modes**: Shaders > Adaptive Brightness can now run in Whole
  image (the old single-gain behaviour) or Dynamic, a per-scene levels + gamma +
  soft-shoulder curve that lifts dark maps, tames bright ones and rolls the highlights
  off so nothing blows out; picked from the side panel when the row is selected.
- **Profiles area**: a list of every profile leads the sheet -- click a line to switch
  to it (that profile is then this game's, and every change is saved into it) -- with
  Create, Copy, Edit and Delete underneath, an Inherits dropdown for a game profile, a
  "Filter game profiles" switch and a Status row.
- **Profile inheritance**: a `[Game]` profile can inherit a general one, storing only
  what you change and following the parent for everything else, and `--profile` from
  another game shows as `launch option` in the list.
- **Inherited / overridden markers**: while a game profile inherits, a value you have
  changed for this game shows a small dot after its name in every area, and its
  Inspector page says `inherited from` or `overridden` with a Reset to inherited button;
  every area's header badge names the profile being edited.

### Fixed
- **CS2 mouse look no longer springs back to centre**: the in-match "joystick" drift --
  a jump when play starts, nothing while moving steadily, a kick back on every change of
  direction, in a match but not in the menus, with force grab cursor on or off -- is
  gone; every pointer movement now also carries relative motion, as on any other
  compositor, so the game reads its raw mouse deltas as deltas.
- **The first change you make in a session takes effect immediately**: an Upscaling,
  HDR, VRR, tearing, cursor-grab or Resolution change made first in a session -- or
  first after switching profile -- no longer needs a second, identical change before
  anything happens on screen.
- **Scaled crosshair really stretches**: with Apply scaling on, a stretched game gets a
  crosshair that is properly thicker, softly blurred at the edges and with the gap
  scaled to match, instead of a dimmer, thinner one with too wide a gap.
- **Crosshair Shrink hide runs at one speed**: the gap no longer closes at half the
  speed the arms then shrink at; the two phases share the hide time in proportion to
  how far each edge moves, so the whole animation moves at one pace.
- **Selecting a profile now takes effect**: clicking a profile in the list changes the
  picture at once (filter, sharpness, shaders, crosshair, HUD), and an edit made in
  one area is no longer undone on disk by the next edit made in another area -- the
  "edit, switch, switch back, nothing changed" case.
- **A settings area no longer overwrites others on its first edit**: changing
  Upscaling, Frame limiter or Resolution as the very first action of a session no
  longer resets crosshair, filter and other unrelated settings to their defaults in
  the profile.
- **Game profiles show their own name**: a game profile is listed as `[Game] <profile
  name>` everywhere (list, header badge, Status, toasts); the game's title and what it
  inherits sit in the line's muted text instead.
- **In-game mouse look no longer drifts back to the centre**: a game that has grabbed
  the mouse (CS2 in a match, any first-person game in play) no longer receives absolute
  pointer positions -- neither from a resolution or scaler change nor from the host
  pointer -- so the view stops snapping towards the host cursor; menus are unaffected.
- **Inherits is a dropdown, not a row of buttons**: picking the general profile a game
  profile inherits from now opens a real dropdown list instead of a row of segmented
  buttons.
- **One resolution list instead of four**: Display > Resolution now has a single
  Resolution dropdown whose sizes are the ones for the aspect ratio you picked, in place
  of the four per-aspect rows.
- **Changing the aspect ratio picks a size**: switching shape jumps straight to that
  shape's size closest in height to the one you are on, instead of leaving the picture
  unchanged.
- **Custom resolution belongs to Aspect, not the size list**: the Resolution dropdown no
  longer shows a "Custom" entry of its own; set Aspect to Custom to type a size, and a
  size that matches no preset switches Aspect to Custom for you.
- **Resolution's live line renamed**: the Live state row now reads "nested
  <res>@<refresh> · output <res>@<refresh>" in place of the old "paced at / window /
  host" wording, and includes the nested resolution, which that wording had dropped.
- **Slider handle is a constant width**: Outline Width, Dot > Size and Line > Width no
  longer draw an oversized grab handle -- every slider's handle is the same size now,
  whatever its range or step.
- **Window transparency slider now works**: Appearance's window transparency slider
  actually dims the settings window's background and side panel now, instead of doing
  nothing.
- **Selected item in a list is easier to see**: the Profiles list (and any other list)
  now fills the selected row with the accent colour instead of only outlining it.
- **Resolution rail icon redrawn again**: the icon is now two nested frames (a picture
  held inside a smaller one), replacing the double-headed diagonal arrow entirely
  rather than only straightening it.
- **Appearance is two columns again**: the tab had narrowed to one column; its
  Diagnostics readout is now three named rows (Routing, Font atlas, Config location)
  instead of one, which was enough on its own to bring the second column back.
- **Window transparency at maximum is now fully opaque**: the slider's top end used to
  still let a little of the game show through the settings window; at maximum the
  window background is now solid, with the game never visible behind it.
- **Typing into a number field no longer jumps to the side panel**: clicking a
  spinner's number in the main settings list to type a value could open the typing
  cursor in the side panel's copy of that row instead of where you clicked; typing now
  always happens where you clicked.
- **Accent colour has a ninth preset, and they line up with the slider**: a preset
  button was added for the rightmost colour, and every preset now sits centred under
  the slider rather than a half-step off, so the row and the presets finally align.
- **Inspector header no longer disagrees with itself**: a row with seven parameters
  (Adaptive Brightness) read "PARAMETERS 7 of 6"; it now reads "PARAMETERS 7 of 7".

### Removed
- **Window sizing rows**: Display > Resolution no longer asks your desktop to resize the
  gamescope window -- use your window manager's own rules for that.
- **"Game sees" in the Live state**: the Resolution area's Live state drops that line
  and keeps the rest; the same numbers are still in the area's summary.
- **Per-game area and the profile buttons**: the Per-game area, "Use this profile",
  "Restore previous settings", "Save changes to profile" and the Auto-save switch are
  gone -- a profile is the live settings now, so there is nothing to apply or save.
- **Separate window/dock transparency sliders**: Appearance's "Window (focused)",
  "Window (unfocused)" and "Dock" sliders are gone -- one working "Window transparency"
  slider replaces all three.

### Info
- **Crosshair settings order**: now Crosshair, Line, Dot on the left and Outline,
  Auto-hide, Scaling on the right.
- **Adaptive Brightness mode moved to the side panel**: the Shaders row is a plain
  on/off switch again; Whole image vs. Dynamic is now a setting inside the side panel
  when that row is selected, the same way its other options already work.
- **Profiles are rebuilt underneath**: your settings now live in a profile that saves
  every change straight away; an old config is moved into a `Default` profile and each
  game's separate settings into a `[Game]` profile on first launch, and
  `--profile <name>` picks a profile for that session only (creating it if missing).
- **Sidebar reorganised into groups**: the left sidebar now groups its areas under
  DISPLAY, MISC, SETTINGS and OTHER headings, with a new order within each group.
- **Editing a row selects it**: dragging a slider, pressing a spinner's -/+, typing a
  number, flipping a switch, or picking a segmented or dropdown value now selects that
  row -- and shows it in the side panel -- the same way clicking it already did.

## [0.6.0] – 2026-09-05

### Added
- **Type a value into any stepper**: click the number (or press Enter on the row), type,
  and Enter to set it -- kept exactly as typed within the row's range, so a custom
  width, refresh rate or FPS limit no longer takes hundreds of button presses.
- **Rail icons for Crosshair and Resolution**: the two areas now show drawn glyphs in
  the rail, a reticle and a screen with a resize arrow, instead of the letters C and R.
- **Resolution presets by aspect ratio**: Display > Resolution picks the shape first
  (Native, 16:9, 4:3, 16:10, 21:9, Custom), then a common size for it; picking a shape
  changes nothing on its own, and Custom still lets you type any size.
- **Nested resolution and refresh rate persist**: the game resolution and refresh rate
  chosen in Display > Resolution are remembered and reapplied on the next launch,
  unless an explicit `-w`/`-h`/`-r` flag overrides them.
- **Auto-save to profile**: an opt-in switch in Profiles that writes every setting you
  change straight into the active profile; off by default, so a profile only changes
  when you press Save.
- **Save changes to profile**: writes your current settings into the active profile,
  and the Status row now shows how many sections have changed since you applied it.
- **Rename and Delete profile**: manage the selected profile from the Profiles area;
  Delete asks for a second press, and never touches the settings you are running.
- **Clipboard sync is remembered**: the System tab's switch now survives a restart and
  can differ per game like every other setting.
- **Runtime resolution**: a new Display > Resolution area changes the resolution the
  game renders at while it runs, with presets from 720p to 4K, a custom size with an
  aspect lock, and no restart of gamescope or the game.
- **Runtime refresh rate**: the same area sets the refresh the game is paced at (60 to
  240 Hz or a custom value), or follows the host screen again.
- **Window size request**: the Resolution area can ask the desktop to resize the
  gamescope window; a tiling desktop may refuse, and the area shows the size it
  granted.
- **Smoothing update mode glides**: the HUD takes a reading once a second, glides to it
  over 0.3 s and holds still for 0.7 s, instead of easing continuously.
- **System tab**: a new System settings tab with a clipboard sync switch and a status
  row naming the protocol syncing with the host.
- **Profiles status**: the Profiles area now opens with what is in use -- which
  profile your settings came from, where edits are saved, and that every change is
  saved to disk immediately.
- **Restore previous settings**: using a profile keeps your previous settings as a
  backup, and a Restore button brings them back until you use another profile.
- **Per-game status**: the Per-game area now opens with the recognised game, whether
  it runs on its own settings, which profile they came from, and whether a saved
  file exists.
- **Start from profile**: one press in the Per-game area switches a game to its own
  settings and copies a chosen profile into them.
- **Crosshair**: a new Crosshair area draws a crosshair over the middle of the game
  -- four lines, an optional centre dot and an optional outline, each with its own
  colour and opacity -- so it stays sharp even when frame generation smears the
  game's own.
- **Crosshair 1px mode**: a line width of 1 is exactly one pixel wide with no soft
  edges, and the dot is a crisp square at every size.
- **Crosshair auto-hide**: optionally hides while the right mouse button is held,
  with Fade out, Focus or Shrink animations over a chosen time, and comes back the
  instant you let go.
- **Crosshair Apply scaling**: optionally stretches the crosshair exactly as the game
  is stretched, so a 4:3 game on a 16:9 screen gets the wide crosshair "stretch"
  players expect.
- **Adaptive Brightness**: the effect works again -- dark scenes brighten and
  bright scenes dim toward the target brightness over the chosen seconds, and it
  keeps tracking the scene while switched off so turning it back on is instant.
- **Launch with a profile**: `--profile <name>` (or `GS_RITZ_PROFILE=<name>`, e.g. in
  a Steam launch option) applies a saved profile at startup, the same as pressing
  Use this profile.

### Fixed
- **HUD and crosshair no longer compete for a layer slot**: with Inverted text colour
  and the crosshair on, the HUD used two of the compositor's six layers, so a busy
  frame could drop the crosshair or the whole HUD; they now share one, and the
  crosshair keeps its exact colour and opacity.
- **Custom aspect lock ratio**: typing a width or height while the aspect lock is on now
  keeps the ratio that was on screen when you turned the lock on, instead of sometimes
  locking to a wrong ratio on the very first edit.
- **FPS HUD Inverted colour readable over mid-tones**: the inverted digits no longer
  wash out to a faint light grey over mid-grey game scenes, and now stay at least a
  clear step darker or lighter than whatever is behind them.
- **Pointer under a stretched resolution**: with Force grab cursor off, the game's
  pointer now follows a runtime resolution change immediately instead of staying at
  the old position until the mouse next moves.
- **Crosshair scaling is linear**: with Apply Scaling on, the crosshair is now drawn at
  the game's resolution and stretched with a soft linear filter like a stretched in-game
  one, so its edges blur slightly and mix colours instead of snapping to hard pixels.
- **Delete / Use / Rename profile act on the profile shown**: with a profile that
  already existed when gamescope started, the picker showed it selected but the three
  buttons did nothing; they now act on the profile the picker shows.
- **Resolution change from the console no longer hangs**: `gamescopectl overlay_e2_set
  display.resolution.preset N` returns at once instead of freezing every later command.
- **Clipboard sync setting takes effect from launch**: turning clipboard sync off now
  stays off from the moment gamescope starts, not only after the settings overlay
  has been opened once.
- **Using a profile asks before discarding unsaved changes**: only when your settings
  differ from the active profile and auto-save is off; otherwise it is one press.
- **Fewer disk writes while dragging a slider**: settings writes are now coalesced, so
  a drag costs one write per pause instead of one per tick.
- **FPS counter no longer shows 999**: the HUD now counts the game's frames instead of
  timing them, so a game that hands over two frames at once (frame generation, or
  simply out-running the compositor) reads correctly rather than pinning at 999.
- **FPS counter shows four- and five-digit rates**: the 999 ceiling is gone, and the
  box only grows wider when the number actually needs more digits.
- **FPS HUD stays flush with its anchored edge**: with a left or right placement,
  the digits now sit flush against that edge instead of centred in their box, so
  they no longer drift sideways as the reading gains or loses a digit.
- **First toast no longer stutters**: the notification system's one-time setup and
  font baking now happen once at launch, before the startup splash, instead of on
  the first notification shown mid-game; the toast also no longer re-creates its
  offscreen texture or compiles a composite shader on its first frame after the
  window was resized at start-up.
- **New profiles appear immediately**: a freshly saved profile shows up in the picker
  at once, pre-selected and confirmed by a toast, instead of after a restart.
- **Profile picker with no profiles**: the picker is present and explains itself
  before the first profile exists, instead of being missing until a restart.
- **Adaptive Brightness re-enable ramp**: re-enabling Adaptive Brightness as the
  only active Shaders effect on a changed scene no longer ramps over several
  seconds; it adapts instantly.
- **Adaptive Brightness defaults**: the Shaders panel's "reset to default" values now
  match the compiled-in ones (1.0 s brighten, 1.0 s darken, min gain 0.5, max gain
  2.0) instead of the stale 1.5 s / 2.5 s / 0.8 / 1.6.
- **Shader effects always work**: Vibrancy, Shadow Control, Pre-Sharpen and Adaptive
  Brightness are now built into gamescope-ritz itself instead of loaded from a shader
  file on disk, so an old or missing file can no longer make a control do nothing.
- **Screenshots match the screen**: a `gamescopectl screenshot` (types 3 and 4) now
  applies the Shaders-area effects exactly once, the same as the presented frame.
- **Saved effects apply at launch**: effects saved in your config are on from the
  first frame instead of the first time the Shaders area is opened.

### Info
- **Crosshair Hide mode via console**: `overlay_e2_set crosshair.hide_mode` takes 0 for
  fade, 1 for focus, 2 for shrink; the saved setting keeps its readable name.
- **Plainer profile wording**: "Apply profile" is now "Use this profile" and says it
  replaces your current settings; "Override global config" is now "Use separate
  settings for this game"; "Save current settings" is now "Save as new profile".
- **Pre-Sharpen uses RCAS**: the pre-scale sharpen now uses the same FSR RCAS filter
  as the Upscaling sharpness, which sharpens without ringing on hard edges; slider
  values are unchanged.
- **Shader effect names**: Pre-Sharpen, Adaptive Brightness and Shadow Control
  (formerly "Shadow lift") are now capitalised consistently; saved settings are
  unaffected.
- **Layer budget drops now log**: if a frame's HUD, notification, crosshair, cursor,
  override or game layer is ever silently dropped for hitting the 6-layer limit, it's
  now logged and counted instead of just vanishing with no clue why; the new
  `layer_budget_stats` console command reports the running total.

### Removed
- **"Update every second" HUD mode**: folded into Smoothing, which now is a
  once-a-second reading; a saved "Update every second" setting loads as Smoothing.
- **Bundled `reshade/` shader folder**: no longer installed or shipped; your own
  ReShade `.fx` files via `--reshade-effect` keep working.

## [0.5.0] – 2026-09-04

### Added
- **Override game cursor**: a new opt-in Cursor setting that also replaces a
  cursor the game itself draws, not just one it never set. It still leaves a
  game's own crosshair alone while the pointer is locked, since there is no
  cursor layer to replace then.
- **Clipboard sync**: copy and paste now cross between games, gamescope's own
  windows and — when running nested — the rest of your desktop, updating the
  moment the clipboard changes rather than waiting for a window switch.
- **Shadow lift**: a new Shaders effect that brightens dark areas in dark games
  while leaving bright areas alone.

### Info
- **RGB colour pickers**: the cursor's outline and inlay colour pickers now use
  R/G/B sliders (0-255) instead of hue/saturation/lightness, which is easier to
  read for new users. The accent colour slider is unchanged.

### Fixed
- **Vibrancy is now a true multiplier**: the slider runs 0x (greyscale) to 3x
  (max boost) with 1x as unchanged, instead of an additive boost. An existing
  config's untouched value converts automatically, so it still opens looking the
  same rather than desaturated.
- **Copy to clipboard in the Log panel**: the button works now, putting the
  visible log lines on the real clipboard instead of nowhere.
- **Copying between games**: text copied in one game is now pastable in another
  when more than one Xwayland server is running.
- **Colour picker rail labels**: the cursor colour rails now show an R/G/B letter
  next to each strip instead of three unlabelled gradients.
- **Sub-pixel FPS outline**: outline sizes below 1px draw a faint outline again
  instead of nothing.
- **HUD outline alignment**: the FPS display's black outline no longer reads
  slightly up and to the left of the digits at larger font and outline sizes.

## [0.4.0] – 2026-09-03

### Added
- **HUD placement editor**: HUD settings now has an "Edit placement" button that opens
  a drag editor right over your game. Move the FPS, CPU, GPU, and Now Playing modules
  wherever you want them; each one snaps to the screen's edges and centre, and to the
  other modules, within a few pixels. Save keeps the new placement, Esc cancels.
- **HUD update mode**: choose Smoothing (eased, the default), Update every second
  (digits hold still), or Immediate (the latest frame, no easing).
- **HUD "Hide above X"**: the HUD can now hide itself while your frame rate stays
  comfortably above a threshold you set, and reappear once it drops.
- **HUD backdrop opacity**: the HUD's backdrop is now a single opacity slider, with 0
  turning it off entirely; it never rounds its corners.
- **HUD text colour modes**: Fixed keeps your accent colour and briefly inverts it
  during a lag spike; Inverted picks light or dark text to stay readable against its
  backdrop, which is also gentler on OLED screens.
- **Inverted HUD text now truly inverts the game underneath it**: Inverted mode no
  longer just picks light or dark text from the backdrop; it now inverts the actual
  game colours showing through each digit, with a safeguard so the text stays
  visible even over a plain mid-grey background.
- **HUD text shadow**: a small drop shadow behind the number, with a strength slider
  that turns it off at 0.
- **HUD lag-spike reaction**: a noticeably slow frame now briefly inverts the HUD's
  text colour (or tints its backdrop in Inverted mode) so a stutter is actually
  visible, not just felt.
- **HUD text outline**: a black outline around the number, sized from 0 to 4 pixels, so
  the readout stays legible over any background; 0 turns it off.
- **HUD lag spike detection switch**: the whole lag-spike reaction can now be turned
  off, leaving the number's colour and backdrop alone.

### Fixed
- **The HUD's module toggles work again**: Frame rate, Frametime readout, Frametime
  graph, Percentile row, CPU load, GPU load, Now playing, and the FPS module's "FPS"
  label switch now actually turn that part of the HUD on or off, instead of silently
  doing nothing.
- **HUD placement editor: modules in the top-left are grabbable again**: every module
  starts out placed there, and the editor's own Save/Cancel bar used to sit right on
  top of them, blocking the drag before it could start. The bar now sits bottom-centre
  and out of the way.
- **HUD placement editor: the live numbers no longer print through Save/Cancel**: while
  the editor is open, the running FPS/CPU/GPU readout now stays behind its own chrome
  instead of drawing over the buttons.
- **HUD placement editor: modules are now visible, readable targets**: each module is
  drawn as a proper outlined box with its name at the overlay's own text size and a
  minimum size big enough to see and aim at, instead of a few unreadable pixels in the
  top-left corner.
- **HUD placement editor: overlapping modules can each be picked up**: modules sitting
  in the same spot are now fanned out slightly and the smaller one wins a click, so a
  module hidden under a bigger one is no longer unreachable; the fan-out is only how
  they are drawn and never changes the placement that gets saved.
- **HUD placement editor: the game stays visible while you place things**: the
  background blur is switched off and the dimming is kept light for the duration of an
  edit, so you can see what you are placing the HUD over.
- **HUD placement editor: Save and Cancel are readable**: the editor's buttons and hint
  text now use the overlay's normal text size and scale with the overlay's display
  scale, instead of rendering at roughly ten pixels.
- **HUD placement editor: the screen's centre and margins are shown**: a faint centre
  cross and edge-margin frame are now always drawn, so it is clear where a module is
  being placed even before a snap guide appears.
- **The HUD shows something again on a fresh setup**: a config that has never had a HUD
  layout picked now shows the stock readout (frame rate, CPU, GPU, Now Playing) instead
  of a blank overlay, matching how the HUD looked before the layout editor existed.
- **FPS number is centred in its backdrop again**: a two-digit reading used to sit
  shoved against the right edge with an empty gutter on the left; the digits are now
  centred within the readout's stable-width box.
- **The FPS readout and toast notifications no longer draw over the settings
  overlay**: both now sit beneath the settings panel/Shell as intended, instead of
  covering it.
- **Inverted HUD text no longer inverts everything around the digits**: the outline
  now stays black and the backdrop draws in its normal colour, and turning backdrop
  opacity down to 0 really does remove the backdrop, even during a lag spike.
- **Inverted HUD text inverts the game again**: with a backdrop or an outline switched
  on it had stopped tracking what was behind it and always came out plain white.

### Removed
- **HUD performance modules**: CPU load, GPU load, the frametime readout, the frametime
  graph, the 1%/0.1% percentile row, and Now Playing are gone. The HUD is now a single
  FPS number, drawn cleanly over your game.
- **HUD placement editor**: the drag-and-drop layout editor is gone. HUD position is now
  set with a 9-point anchor picker plus horizontal and vertical margin sliders.
- **Named HUD layouts**: the HUD no longer supports separate saved layouts (such as
  "Simple" or "Advanced"). Placement is a single anchor and pair of margins instead.
- **HUD "FPS" unit label**: the readout is now a bare number, with no trailing "FPS"
  text next to it.
- **HUD text shadow**: the drop shadow behind the number is gone, replaced by the
  black outline above; an existing shadow setting is not carried over.

## [0.3.5] – 2026-08-27

### Added
- **Accent hue now tints text and the main surface**: your chosen hue reaches
  the base text colour and the panel surface, alongside the accent controls
  that already followed it.
- **Darker inspector panel**: the right-hand inspector now reads as a dark,
  subtly tinted surface matching the left sidebar, instead of a light wash.
- **Wider notification scale range**: the notification size slider now spans 0.5x to
  2x, matching the UI scale slider's range.
- **New pointer in the settings overlay**: a simple triangle outlined in your accent
  colour with a black inlay, so it stays readable over both dark and bright game
  content. It follows the accent-hue slider. Outside the overlay your game's own
  cursor is left alone.
- **New Cursor tab**: a Setup area for designing the overlay's own pointer — size,
  outline thickness, and outline/inlay colour, with an option to lock the outline
  to a fixed colour instead of following the accent hue. Every control now changes
  the pointer's on-screen look immediately.
- **"Use everywhere" cursor option**: off by default, so nothing changes unless you
  opt in. Turn it on and the overlay's pointer also becomes your game's default
  cursor, overlay open or closed — a game that sets its own cursor still shows
  that, this only replaces what's shown in its absence.
- **The Cursor tab has its own rail icon**: a small drawing of the pointer itself,
  instead of falling back to a plain "C".

### Fixed
- **Overlay text is no longer doubled**: every letter after the first in a label
  used to carry a faint ghost of itself about a pixel to the side, because glyph
  spacing was not aligned to whole pixels; text across the whole overlay is now
  crisp.
- **Ctrl+Shift+O opens the settings overlay again**: with the right-hand Shift it
  did nothing at all, because Left Ctrl + Right Shift already opened the launcher
  the moment Shift went down and the O then closed it again.
- **Left Ctrl + Right Shift no longer risks opening the overlay too**: both
  overlay hotkeys now act when Right Shift comes back up, so one press of the
  combo can only ever produce one surface.
- **Freeze after moving the mouse with Force Grab Cursor on**: with the cursor
  grabbed, sustained mouse movement steadily pinned the game's display buffers until
  the game stopped responding; they are now handed back correctly however long you
  play.
- **Right Ctrl opens the overlay again, without doubled text**: a modifier that got
  stuck as "held" — after switching windows, or by any other route — made every later
  lone Right Ctrl tap silently open the launcher instead of the settings overlay, and
  with both drawing at once every bit of on-screen text appeared doubled.
- **"Use everywhere" now shows the custom cursor with Force Grab Cursor off and
  the overlay open**: it previously fell back to the default pointer in that one
  combination while working correctly everywhere else.
- **Doubled mouse sensitivity while the cursor is grabbed is gone**: games that read
  raw mouse input were being sent every movement twice over, so look and aim were
  about twice as fast as they should be.
- **The overlay no longer freezes when the game stops drawing**: it now asks for its
  own frames, so moving the mouse, pressing a key and the open/close fade all show
  up immediately instead of waiting for the game to render something.
- **The FPS HUD keeps updating when the game goes idle**: it used to stall along
  with the game since it never asked for its own frames either; it now refreshes on
  its own roughly twice a second, so the readout doesn't freeze in a paused menu
  or a stalled loading screen.
- **A dropdown no longer opens under the wrong control**: in the narrow layout, a
  multiselect that had downgraded to a dropdown (e.g. Upscaling's Filter) could open
  its option list under the Inspector's copy of the same row instead of the one you
  clicked, showing whichever row's options happened to draw last. The Sheet and the
  Inspector now each own their own open/closed state for the same row.
- **Clicking an open dropdown's own control now closes it**: it previously reopened
  the same list instead of toggling it shut.
- **An open dropdown list now always closes on the next click**: clicking its own
  row, another row, empty space in the sheet, the inspector, the rail or the title
  bar all close it now; previously only some of those did, and the row that opened
  it was immune to every route.
- **Closing the Launcher with Left Ctrl + Right Ctrl keeps your search text**: reopen
  it the same way and what you typed is still there. Closing with Right Ctrl alone
  or Escape still clears it, as before.
- **Mouse movement reaches games again while the cursor is grabbed**: movement was
  not being delivered at all, so aiming and looking only updated when you clicked.
- **UI scale no longer resizes the overlay window**: adjusting UI scale now
  scales only the overlay's contents; the window itself stays a fixed
  size.
- **Notification text matches the rest of the overlay**: it used to render
  smaller than every other label.
- **Sliders no longer show `-0`** as a value distinct from `0`.
- **Stepping a float setting down and back up returns it exactly to where it
  started**: repeated arrow-key adjustment (in the launcher and the sheet
  alike) used to leave a tiny leftover instead of landing back on the exact
  original value.
- **A near-zero value never displays in scientific notation** (e.g.
  `-1.565e-07`): it now reads as a plain `0`.
- **The toggle-switch knob is centred**: it used to sit 1px left of centre,
  and land differently on and off.
- **The slider handle's glow follows its rounded shape** instead of drawing
  as a hard square box over it.
- **Slider handle reaches the ends**: the handle now sits flush with the
  track's outer edges at minimum and maximum instead of stopping 2px short
  of each.
- **The font atlas rebuilds correctly after startup at the default 1.0x UI
  scale**: it used to keep the provisional pre-init bake instead of
  replacing it, matching every other scale.
- **Sharper overlay text**: overlay text is no longer softened and speckled
  at 1.0x UI scale — every text size now renders at its true pixel size
  instead of a resampled one.
- **Left Ctrl + Right Ctrl now closes the launcher again**, not only opens
  it.
- **The left sidebar's right border is 1px**, not a doubled 2px.
- **The close X no longer disappears**: it shows even when no tab is
  selected.
- **Selecting a Facts, Meter or Graph row keeps the Inspector on
  Configure** instead of switching it to Details.
- **Row values sit next to their control again**: switch, stepper and
  placement-grid rows used to strand the value in the middle of the row;
  it now sits one gutter to the left of the control, like sliders already
  did.
- **The settings overlay now scales cleanly with your resolution**: its window
  is always 85% of the available width and height, instead of being capped at
  a fixed pixel size that read as too small on high-resolution displays and
  too large on low-resolution ones.
- **The pointer now clicks exactly at its drawn tip**: clicks used to land
  slightly inside the visible point, inset by roughly half the outline
  width, because the click point was set at the shape's underlying corner
  rather than the outline's actual outer edge.
- **Multi-line rows (Toast placement, Accent colour, and every other
  placement/colour/graph row) are now clickable across their whole
  height**: only the top line used to accept a click, leaving most of the
  row's visible area dead; the row's own grid cells and swatches still get
  first claim on a click, same as before.

### Removed
- **The Shell settings tab and its Inspector/Layout options**: close the
  overlay with the X instead.
- **The startup toast's second line advertising the launcher bind.**
- **The bottom navigation-key legend**, replaced by a single
  `L Ctrl + R Ctrl — Launcher` hint.
- **Read-only rows** (status readouts, meters, graphs) no longer appear in
  launcher search.
- **The HUD's old shared placement, margin, and module-spacing settings**:
  replaced by independent per-module positioning (see the Info note below).

### Info
- **The overlay's hotkeys moved off Ctrl**: the settings overlay now opens with
  **Right Shift** (tap) instead of Right Ctrl, and the launcher with
  **Left Ctrl + Right Shift** instead of Left Ctrl + Right Ctrl. Right Ctrl no
  longer does anything on its own.
- **Grabbed-cursor mouse speed is an upstream issue, not a fork change**: the
  attempted fix for doubled mouse speed under Force Grab Cursor has been taken back
  out, because the mouse code here is identical to stock gamescope's and the same
  doubling happens there; grabbing the cursor is simply something stock gamescope
  cannot switch on while it is running.
- **The overlay's open/close fade is twice as fast.**
- **Three setting IDs moved to match the settings tree**:
  `display.sharpness` → `display.filter.sharpness`, `display.scaler` →
  `display.filter.scaler`, `audio.volume` → `audio.stream.volume`. These
  are not stored in your saved config, so nothing you saved breaks.
- **Every option's explanation was rewritten in plain language**, across
  Display, Shaders, Audio, Config and Monitor.
- **The default cursor size is now 0.8x**, down from 1.0x. If you've already set
  your own size it is unaffected.
- **The performance HUD goes blank until you set up a new layout**: its
  modules (Frame Rate, CPU, GPU, Now Playing) now position independently
  instead of stacking together at one shared corner, so any placement you
  had is gone; there's no in-app way to set a new one yet, but a layout
  editor for it is coming.
- **The HUD's settings tab is renamed "HUD"**, from "Monitor," to avoid
  confusion with this project's own "Overlay" naming elsewhere.

## [0.3.1] – 2026-08-24

### Added
- **Changelog area**: a new rail area showing this file with its headings,
  categories and entries laid out, alongside the three things that identify
  a build — the gamescope-ritz version, the upstream gamescope commit it is
  built on, and the date it was built from.
- **A version number**: gamescope-ritz now reports a semantic version, taken
  from the newest entry below, so the number in the overlay and the number
  in this file cannot disagree.
- **Your system cursor in the overlay**: nested mode now uses your desktop's
  own cursor. The built-in arrow stays as the fallback for embedded, VR and
  pointer-grabbed modes, so there is still never zero cursor.
- **Log line numbers and timestamps**: selecting a line describes it in the
  Inspector, and gamescope and game output are interleaved in true arrival
  order rather than one stream after the other.
- **Log filters moved into the Inspector**: sources, severity, text filter,
  auto-scroll and capture diagnostics live there now, so the sheet is the
  log body at full height.

### Fixed
- **A notification's coloured edge sits inside the card**: it used to stand
  beside the card's rounded corners with a doubled seam, most visibly at
  larger notification sizes.
- **Text is bigger throughout the overlay**, most of all the Log and
  Changelog body.
- **Overlong text ends in `...`** instead of stopping mid-word.
- **The sheet scrolls**: the scrollbar used to move while the content stayed
  put.
- **Escape closes the overlay** instead of unwinding one level per press.
- **FSR sharpness ran backwards**: 0% selected maximum sharpening and 100%
  the minimum. Nothing on disk changed, but the stock setting now reads 90%
  rather than 10%.
- **Sliders land on round numbers**, each with a step suited to its own
  range, and at most about 100 positions per drag.
- **UI scale applies when you let go**, not mid-drag, so the track no longer
  slides out from under the pointer.
- **Sharpness is one setting again**, and resets to 0% when you change the
  upscaling filter.
- **Notification placement uses the 3x3 anchor grid** the System Monitor
  uses, instead of a nine-item dropdown.
- **The rebuilt UI is clickable**: switches, sliders, segmented controls,
  steppers, chips and every Inspector row were dead to the mouse.
- **The overlay opens on Right Ctrl** (tap) and the command palette on
  Left+Right Ctrl.
- **The launcher's search bar stays put** while you type. It is centred once,
  for a full list, and results now grow and shrink below it instead of
  sliding it up and down the screen.
- **Closing the launcher no longer flashes the full settings UI**: pressing
  Escape returns straight to the game instead of showing the whole overlay
  on the way out.

### Removed
- **Dock scale**: the dock it sized no longer exists, so the setting did
  nothing. Existing configs still load; the unused key is dropped the next
  time settings are saved.
- **The `settings` label in the title bar**, which restated the window's own
  purpose. The rule under the bar now follows your accent colour.

### Info
- **Notification scale moved** out of UI scale and into the Notifications
  group, beside toast placement and mute. Its saved value is unchanged.
- **New General area**: VRR, Allow Tearing and Force Grab Cursor moved above
  Upscaling. Config keys and entry ids are unchanged.
- **New console commands** `overlay_e2_pointer` and `overlay_e2_get` drive
  and read the overlay from a script without reaching any game window.
- **The overlay rebuild lives on `feature/overlay-e2`** until it merges;
  entries from 2026-08-23 on describe that branch where the two differ.

## [0.3.0] – 2026-08-23

### Added
- **A rebuilt settings overlay**: one fixed slab (rail, sheet, inspector)
  replaces the floating panels and dock. Every setting is declared once and
  drawn, hit-tested and saved from that one declaration.
- **Command palette** (`Ctrl+K`): search all 102 settings and parameters
  from anywhere in the overlay.
- **System Monitor sizing**: each module shrinks to its own content, all
  modules render at the width of the widest enabled one, and a long media
  track title is truncated instead of stretching the whole stack.
- **System Monitor toggles**: separate switches for the monitor itself, for
  FPS, for the FPS label, and for the numeric frametime readout.

### Fixed
- **Force Grab Cursor did nothing**: the toggle rendered correctly but never
  reached the backend until a restart.
- **A stray pointer event could steal focus**: an out-of-range coordinate
  mid-drag made a press on one panel's title bar move a different panel.
- **Panels shrank while being dragged** toward the right or bottom edge.
- **Panel resizing** is restricted to the bottom-right grip, with a hard
  250x250 floor and equal dock margins above and below.
- **Audio stream names** resolve the way `pactl` does, instead of showing
  raw identifiers like `bluez_input.98_0D_AF...`.
- **`Ctrl+/` was unreachable** from a real keyboard, and dropdowns never
  opened at all.
- **Disabled controls** painted at full brightness.

### Removed
- **The floating-panel UI and its dock**: five windows, all drag, resize,
  z-order and tiling, and nine custom widgets. There is no flag to fall back
  to.
- **The `overlay_e2` flag** that gated the rebuild while it was built.

### Info
- **System Monitor settings are six tabs** (General plus one per module)
  instead of one long scroll.
- **Checkboxes are switches** everywhere; no site in this UI has a genuine
  multi-select list.
- **HDR has its own tab**, and the frame limiter is 0 or 10-480 rather than
  a plain 0-480 continuum.

## [0.2.0] – 2026-08-22

### Added
- **The settings overlay**: Display, Shaders, Audio, Config and System
  Monitor panels, composited by gamescope itself.
- **Layered configuration**: global and per-game settings with atomic
  writes, plus a per-game override UI.
- **Audio volume control**: per-stream PipeWire volume, matching sandboxed
  and Proton games by process tree.
- **System Monitor**: FPS, CPU, GPU and media modules on a 3x3 placement
  grid, with a 60-second statistics tab. A module says "GPU unavailable"
  rather than inventing a number.
- **Vibrancy and Pre-Sharpen**: a combined ReShade effect, toggled live.
- **Accent colour picker**: one hue drives all ten accent tokens.
- **Background blur and darkening**, both on the compositor's own colour
  path so they work together.
- **UI scale**: a real 0.5x-2.0x range, with the font atlas rebuilt at the
  effective scale for crisp text at any zoom.
- **Real keyboard-layout text input** via xkbcommon, replacing a hardcoded
  US-QWERTY table.

### Fixed
- **Fullscreen VRR flicker**: both overlay textures were written and sampled
  on different Vulkan queue families with no ownership transfer. This
  reproduces on upstream gamescope; it is not a fork regression.
- **The frame limiter did nothing**: it displayed a value that was silently
  zeroed again every frame.
- **ReShade recompiled its pipeline every frame** under FSR and NIS: 3,216
  recompiles in 12 seconds, now 2.
- **UI scale was applied twice**, squaring itself once a non-default scale
  had been saved.
- **Per-game config is no longer deleted** when you toggle the override off;
  deletion sits behind a confirmed button.
- **The General tab reverted to stale defaults** whenever another panel
  saved.
- **Double-click timing** depended on the framerate.
- **`Ctrl+Shift+O` toggled the overlay twice** per press.
- **Orphaned `.tmp` config files** are swept on load, once the writing
  process is confirmed dead.

### Info
- **Data directories are namespaced** to `share/gamescope-ritz`, so this
  fork cannot overwrite a co-installed packaged gamescope.
- **Build tooling**: one `build-gamescope-ritz.sh` entry point and an
  interactive installer/updater.

## [0.1.0] – 2026-08-21

### Info
- **The fork starts here**, with the planning commit that added `superdoc/`,
  the project plan and the initial backlog.
- **The base is upstream `ValveSoftware/gamescope` `fcc1341`.** Upstream's
  own history is not reproduced in this file.
