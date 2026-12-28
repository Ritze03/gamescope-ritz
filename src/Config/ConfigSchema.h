#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

// Plain-data settings schema for gamescope-ritz's config system.
//
// Deliberately has no dependency on nlohmann::json (or any other JSON library) so
// that consumers elsewhere in the codebase (later milestones' overlay UI, live
// gamescope-option wiring, ReShade parameter feed, etc.) can include this header
// without pulling JSON parsing into their translation unit. (De)serialization
// lives in ConfigManager.cpp, the only place that needs to know about JSON.
//
// Field shapes/defaults/ranges mirror superdoc/planning/SPEC.md's "Config schema"
// section. Enum-like fields are plain strings here (matching the on-disk JSON)
// rather than gamescope's own enums (GamescopeUpscaleFilter, etc.) so this header
// stays independent of main.hpp too; ConfigManager's apply-to-startup-globals code
// is what bridges the two.

namespace gamescope::config
{
    // Bumped on any breaking rename/removal/type-change. See ConfigManager's
    // migration scaffolding.
    //
    // 1 -> 2 (2026-09-04, request #2): reshade.vibrancy.strength's meaning
    // changed from an additive boost (-1.0..+1.0, 0.0 neutral) to a true
    // saturation multiplier (0.0..3.0, 1.0 neutral). ConfigManager.cpp's
    // Migrate_1_to_2() shifts an old on-disk value onto the new scale
    // (+1.0, clamped) so a schema-1 file's neutral 0.0 does not get
    // silently reread as full greyscale. See superdoc/features/
    // shader-effects.md's "Vibrancy range" section for the full why.
    //
    // 2 -> 3 (2026-09-06, Profiles v2): a profile is the file being edited.
    // global.json keeps only `overlay` and the `profiles` pointers; every
    // per-layer section lives in profiles/<Name>.json; games/<AppId>.json is
    // no longer read. ConfigManager.cpp's MigrateV2ToV3() moves an old
    // global.json's sections into a general profile and each games/ file
    // into a game profile (see superdoc/features/profiles.md, "Migration").
    //
    // 3 -> 4 (2026-09-08): reshade.vibrancy renamed to reshade.saturation --
    // the effect's maths is UNCHANGED, only the name (the user's own
    // observation: it behaved like an iPhone "Saturation" slider, not a
    // "Vibrancy" one). A brand new "vibrancy" effect was added in the same
    // change (ReshadeVibrancySettings below), so the old key could not just
    // be left alone: it would be silently reread as the new effect's
    // settings once that key exists. ConfigManager.cpp's Migrate_3_to_4()
    // renames the JSON object in place, carrying an old file's
    // enabled/strength/protect_skin_tones forward exactly; the new Vibrancy
    // effect has no old data to migrate and takes its compiled-in defaults
    // (off, strength 0.0). See superdoc/features/shader-effects.md's
    // "Saturation / Vibrancy split" section.
    //
    // 4 -> 5 (2026-09-14, the user: "Make the 'Leave dark scenes alone' part
    // individual settings for both Adaptive Gamma and Adaptive Brightness"):
    // the shared reshade.dark_floor key (added earlier the SAME day, as
    // schema 4) splits into reshade.adaptive_brightness.dark_floor and
    // reshade.adaptive_gamma.dark_floor -- one field per effect instead of
    // one bare key both effects read. See ReshadeAdaptiveBrightnessSettings
    // / ReshadeAdaptiveGammaSettings below. ConfigManager.cpp's
    // Migrate_4_to_5() copies a schema-4 file's single value into BOTH new
    // keys, so whichever effect the user re-enables keeps exactly the
    // strength the shared slider had, rather than silently resetting to the
    // compiled-in default.
    inline constexpr int kCurrentSchemaVersion = 5;

    struct GamescopeSettings
    {
        std::string filter = "LINEAR";   // LINEAR | NEAREST | FSR | NIS | PIXEL
        std::string scaler = "AUTO";     // AUTO | INTEGER | FIT | FILL | STRETCH
        int sharpness = 2;               // raw 0..20, g_upscaleFilterSharpness value
        bool vrr_enabled = false;
        bool hdr_enabled = false;
        bool tearing_enabled = false;

        // GAMESCOPE panel additions (issue #25). All live via the same
        // mechanisms the fields above already use -- see PanelDisplay.cpp.
        int fps_limit = 0;                     // 0 = unlimited, matches g_nSteamCompMgrTargetFPS's own semantics; live via the GAMESCOPE_FPS_LIMIT X11 property
        // The number while the limiter is off (fps_limit = 0). Absent = 60; while a limit is
        // set it follows fps_limit.
        int fps_limit_kept = 60;
        bool force_grab_cursor = false;        // mirrors --force-grab-cursor's runtime effect on g_bForceRelativeMouse; genuinely live, not startup-only. Row lives in input.general (PanelInput.cpp) since 2026-09-27 -- moved out of display.general, see that file's own comment.
        // display.general "Low-latency wake-up" (2026-10-04): wake the vblank timer by the
        // measured draw time instead of upstream's ~4 ms heuristic, for all play. Mirrors
        // into the vblank_measured_lead ConVar. Additive, no schema bump: absent = true.
        bool low_latency_wakeup = true;
        // display.general "Auto V-Sync" (2026-11-22): on nested Wayland, limit the game to the
        // refresh while the output cannot show frames faster (AutoVsync.h). Mirrors into the
        // ritz_auto_vsync ConVar. Additive, no schema bump: absent = false.
        bool auto_vsync = false;
        // display.general "Low-latency output" (2026-12-22): this fork's changes that show new
        // game frames sooner (arrival paint, commit import order, HUD drawing). Mirrors into the
        // ritz_low_latency_output ConVar. Additive, no schema bump: absent = true.
        bool low_latency_output = true;
        // display.general "Ultra low latency" (2026-12-26): an override, see HoldOffForUltra().
        // Additive, no schema bump: absent = false.
        bool ultra_low_latency = false;
        bool force_windows_fullscreen = false; // mirrors --force-windows-fullscreen; per-Xwayland-ctx, genuinely live via steamcompmgr_set_force_windows_fullscreen()
        // input.general's other row (2026-09-27): mirrors -g/--grab's effect
        // on main.hpp's g_bGrabbed. Live on the SDL backend (PanelInput.cpp's
        // SDLBackend_SetKeyboardGrabbed(), SDLBackend.cpp) via
        // SDL_SetWindowKeyboardGrab(); on the Wayland backend it only seeds
        // g_bGrabbed (the "(grabbed)" window-title suffix) since WaylandBackend.cpp
        // never binds zwp_keyboard_shortcuts_inhibit_manager_v1 -- no host-shortcut
        // inhibition happens there yet. See superdoc/features/input-general.md.
        bool force_grab_keyboard = false;
        // input.general's "Only in fullscreen" (2026-12-15, ForceGrab.h): both force grabs act
        // only while the outer window is fullscreen. Additive: absent = false.
        bool force_grab_fullscreen_only = false;

        // HDR tab -- gamescope_color_mgmt_t fields (rendervulkan.hpp) via
        // their existing set_*() functions. Meaningless while hdr_enabled is
        // false; the panel greys these out accordingly.
        float sdr_gamut_wideness = -1.0f;      // 0..1, -1 = unset/display-native; gamescope_color_mgmt_t::sdrGamutWideness
        float sdr_on_hdr_brightness_nits = 203.0f; // gamescope_color_mgmt_t::flSDROnHDRBrightness
        float hdr_input_gain = 1.0f;           // gamescope_color_mgmt_t::flHDRInputGain
        float sdr_input_gain = 1.0f;           // gamescope_color_mgmt_t::flSDRInputGain

        // Nested resolution and refresh (requests-2026-09-05 item 7): the
        // game's internal size (-w/-h, what Xwayland reports via XRandR)
        // and the paced refresh (-r). 0 = "as launched" -- the CLI value,
        // or gamescope's own default, stays in force and nothing here is
        // applied. The OUTPUT window size (-W/-H) is deliberately NOT
        // persisted: a tiling host decides that, and window rules are the
        // right tool.
        //
        // SCHEMA ONLY here. The consumers are item 7's own work, in files
        // this schema change does not touch: main.cpp's
        // apply_ritz_config_to_startup_state() seeds g_nNestedWidth/Height/
        // Refresh from these before getopt runs (so an explicit CLI flag
        // still wins), and Overlay/PanelDisplay.cpp's `display.resolution`
        // setters write them back and call
        // wlserver_set_xwayland_server_mode() live.
        int nested_width = 0;
        int nested_height = 0;
        int nested_refresh_hz = 0;
        // The Custom size steppers' "Lock aspect ratio" switch (2026-09-07).
        // Persisted beside the size it constrains: it reads as one of that
        // row's settings, and the bool is its whole state -- the ratio it
        // holds is re-derived from nested_width/height when first needed
        // (PanelDisplay.cpp's EnsureLockedAspectReference()), never stored.
        // See superdoc/features/resolution-and-refresh.md, "Phase B".
        bool nested_lock_aspect = true;
        // "Sync with window size" (2026-11-25): while on, the game's resolution
        // follows the size the host granted gamescope's own window, live. While
        // it is on nested_width/height are stored as 0 ("as launched"); see
        // superdoc/features/resolution-and-refresh.md, "Sync with window size".
        bool nested_sync_window = false;
    };

    struct FpsDisplaySettings
    {
        bool enabled = false;
        float font_size = 18.0f;

        // ---- The HUD has no backdrop any more (2026-09-09) --------------
        // `backdrop_opacity` (Phase 2's plain rectangle behind the number,
        // 0 meaning "off") and `backdrop_padding` (never user-facing; it
        // only gave that rectangle breathing room around the text) both
        // lived here until the user asked for the backdrop to go. The HUD
        // now draws the digits and their outline and nothing else, so
        // opacity 0's behaviour is the only behaviour.
        //
        // The padding went with it rather than being kept at 6px: with
        // nothing drawn behind the text it had no job left. The readout's
        // invisible box grew by 2*padding and the draw origin moved in by
        // padding, so the padding cancelled out of every placement it took
        // part in -- exactly (see
        // hudstyle::LayOutNumber()) -- and removing it is a pixel-for-pixel
        // no-op on where the digits land.
        //
        // A stale `"backdrop_opacity"` / `"backdrop_padding"` in somebody's
        // profile is simply not read: Load() asks for the keys it knows and
        // ignores the rest, so the file loads unchanged and the keys drop
        // out the next time it is written -- the same precedent
        // `backdrop_enabled`, `backdrop_rounding`
        // and `shadow_strength` already set. Covered by test_config.cpp's
        // "a config carrying the removed backdrop keys loads and drops
        // them".
        float text_opacity = 1.0f;

        // The update-mode choice (FpsDisplay.cpp's UpdateAndGetDisplayFps(),
        // arithmetic in FpsDisplay.h's fpsmath). Two values since 2026-09-05:
        // "smoothing" (default) samples the commit count once a second,
        // glides the shown integer to it over 300 ms and holds 700 ms;
        // "immediate" shows the count over the last 100 ms. The former
        // "per_second" was subsumed by Smoothing -- a stored "per_second"
        // (or any unrecognised value) is read as "smoothing" by
        // fpsmath::UpdateModeToInt(), so old configs load unchanged.
        std::string update_mode = "smoothing"; // smoothing | immediate  (legacy: per_second -> smoothing)

        // Phase 2: "Hide if FPS above X" -- a Switch (hide_above_enabled)
        // with a threshold Param (hide_above_fps), the `.Param()` idiom
        // this file's own hud.anchor row already uses for margin_x/y. The
        // hysteresis band that stops this flickering at the threshold is
        // NOT a setting -- it lives as a fixed constant in
        // FpsDisplay.cpp's DrawReadout(), same "no user setting for a
        // deliberately lean feature" call as the lag-spike heuristic below.
        bool hide_above_enabled = false;
        float hide_above_fps = 120.0f;

        // Phase 2: the two-way text-colour choice. "fixed" keeps today's
        // look (the UI's own accent colour, color_fps below can override
        // it) and inverts briefly on a detected lag spike; "inverted" is a
        // true per-pixel invert of the game's own colour under each glyph
        // -- rendervulkan's ALPHA_BLENDING_MODE_INVERT, wired up in
        // FpsDisplay.cpp's FpsDisplay_AddLayer() and implemented in
        // src/shaders/alphamode.h's BlendLayer(). See
        // superdoc/features/fps-display.md for the mid-grey guard and the
        // blend-space/HDR caveats.
        std::string color_mode = "fixed"; // fixed | inverted

        // Outline thickness in PIXELS, 0 to 4, 0 = no outline drawn at
        // all. Replaced the former drop shadow (`shadow_strength`)
        // 2026-09-03: a black outline reads over any background, which a
        // single offset shadow does not, and -- unlike the shadow -- it
        // stays useful in Inverted mode, where it is the one part of the
        // readout that must stay black rather than invert. An old config
        // still carrying `shadow_strength` simply falls back to this
        // default (ConfigManager.cpp never reads that key any more).
        //
        // The name kept the `_strength` suffix on purpose. It was briefly
        // an opacity in 0..1 the same day, so a config written in that
        // window already holds this key; a 0..1 value is still a perfectly
        // valid thickness (a sub-pixel to 1px outline), so re-reading it
        // under the new meaning degrades gracefully instead of needing a
        // second dead key. The setting is labelled "Outline size" in the
        // UI, which is what the user actually sees.
        //
        // 4px is the top of the range because the user asked for exactly
        // that ("the max outline size should be 4.0"). It used to be
        // justified by backdrop_padding's 6px instead -- the outline stayed
        // inside the backdrop box at any setting -- but with the backdrop
        // gone (above) there is no box to stay inside, and nothing about
        // the range needs one: hudstyle::LayOutNumber() measures the outline
        // too, so a thicker outline
        // moves the digits in rather than pushing past the margin.
        float outline_strength = 0.0f;

        // Whether lag-spike detection does anything at all. Default on,
        // which is what this HUD has always done, so an existing config
        // keeps the behaviour it had. When off, Fixed mode never flips the
        // number's colour -- which is now the whole of the spike reaction,
        // since Inverted mode's own reaction was a tint on the backdrop and
        // went with it (2026-09-09). The frametime history
        // that feeds the detector keeps being collected either way (it is
        // a handful of floats per frame and is wanted for later work), so
        // switching this back on works immediately instead of needing to
        // refill a window of samples first -- see FpsDisplay.cpp's
        // PushFrametimeSample()/IsSpikeActive().
        bool lag_detection_enabled = true;

        // "Leading zeros" (2026-12-01): zero-pad each FPS number to three digits.
        bool leading_zeros = false;

        // "FPS shown" (2026-10-04): "game" (the game's own frame rate, the
        // default), "output" (the rate actually sent to the display, generated
        // frames included, while Frame generation is multiplying) or "both"
        // ("game->output" while generating). Replaces the short-lived bool
        // count_generated_frames, which is still READ on load (true with no
        // fps_shown -> "output") but never written again. Additive, no schema
        // bump. See superdoc/features/fps-display.md.
        std::string fps_shown = "game";

        // Typeface of the readout (2026-11-30): "current" (the overlay's
        // Hero font), "3x5" or "5x7" (the bitmap faces of Overlay/HudPixelFont.h,
        // each its own font). font_size is for "current" only; each pixel font has
        // its own 1-4x multiplier below. A stored "pixel" loads as "5x7".
        // See superdoc/features/hud-pixel-font.md.
        std::string font = "current";
        // Per-pixel-font size multipliers, 1..4 (2026-12-01); defaults are what
        // font_size 18 gave before: 3x5 x4 = 20 px, 5x7 x3 = 21 px.
        int font_scale_3x5 = 4;
        int font_scale_5x7 = 3;

        // "Style" (2026-12-24): "number" (just the FPS number, the default and the
        // only look before), "strip" (one line) or "panel" (a small box with a graph).
        // `background` is the opacity of the dark plate behind strip and panel, 0 = none;
        // `modules` what those two show. See superdoc/features/hud-styles.md.
        std::string style = "number";
        float background = 0.65f;
        struct Modules
        {
            bool fps = true, low = true, frametime = true, frametime_graph = true;
            bool cpu_load = true, cpu_temp = false;
            bool gpu_load = true, gpu_temp = false, gpu_power = false;
            bool vram = false, ram = false;
        } modules;

        // Issue #29: optional colour override for the FPS number's text.
        // std::optional, same nullable-field shape as OverlaySettings::
        // fade_ms -- unset (the common/default case) means "derive from
        // Palette.h's accent family" (FpsDisplay.cpp's ModuleColorVec4()),
        // so the default colour moves if #37's hue-selectable accent work
        // changes what that Palette.h token resolves to at runtime. A *set*
        // value is a deliberate, explicit user override and intentionally
        // does NOT track the accent hue. Packed 0xRRGGBB (24-bit, no stored
        // alpha -- text_opacity already governs alpha).
        //
        // color_cpu/color_gpu/color_media (the CPU/GPU/Media modules' own
        // colour overrides) were removed 2026-09-03 along with those
        // modules themselves -- see superdoc/meta/TERMINOLOGY.md's
        // "profiler" entry.
        std::optional<int> color_fps;

        // Placement (scope reduction 2026-09-03): a 9-point anchor plus
        // pixel margins -- FpsDisplay.cpp's kPlacements, hudlayout::PlaceAxis().
        // Replaces the named-layout system (HudLayout/HudLayoutModule/
        // HudLayoutFpsModule, and this field's own former `layout_name`),
        // removed the same day as the profiler modules it existed to place
        // independently -- with a single module left, per-module manual x/y
        // placement had no reason left to be more complex than the anchor+
        // margin model this whole rework had originally replaced. See
        // superdoc/meta/TERMINOLOGY.md's "profiler" entry and CHANGELOG.md.
        std::string anchor = "top-right"; // one of kPlacements' 9 strings (FpsDisplay.cpp)
        int margin_x = 24; // px, distance from the left/right edge
        int margin_y = 24; // px, distance from the top/bottom edge
        // One distance to both edges, 0..128 px, from the outermost drawn pixel (2026-12-25).
        // Unset = the two keys above decide, see FpsMargin(). Whoever sets it writes them too,
        // so a build that does not know this key shows about the same.
        std::optional<int> margin;
        // The last colour of the user's own while color_fps is null (the accent).
        std::optional<int> color_fps_own;
    };

    // The HUD's distance to the edges it is placed at. A config from before `margin` can hold two
    // different ones: both stay in force, and are shown, until the one margin is set.
    struct FpsMargins { int x, y; };
    inline FpsMargins FpsMarginsOf( const FpsDisplaySettings &f )
    {
        return f.margin ? FpsMargins{ *f.margin, *f.margin } : FpsMargins{ f.margin_x, f.margin_y };
    }
    inline bool FpsMarginsDiffer( const FpsDisplaySettings &f )   // in a corner, where both count
    {
        const FpsMargins m = FpsMarginsOf( f );
        return m.x != m.y && f.anchor.find( "center" ) == std::string::npos;
    }
    // The one number of the row. Of two that differ the one that is not the default, so the row counts as changed.
    inline int FpsMargin( const FpsDisplaySettings &f )
    {
        const FpsMargins m = FpsMarginsOf( f );
        const bool bY = f.anchor == "top-center" || f.anchor == "bottom-center" || ( FpsMarginsDiffer( f ) && m.x == FpsDisplaySettings{}.margin_x );
        return bY ? m.y : m.x;
    }

    // Compositor-drawn crosshair (2026-09-05, this fork's own addition --
    // see superdoc/features/crosshair.md). Drawn by Overlay/Crosshair.cpp
    // into the FPS HUD's own layer (Overlay/FpsDisplay.cpp), centred on
    // the game's on-screen rect, so it composites AFTER anything running
    // inside the game -- an external frame-generation layer
    // interpolates the game's own frame and smears whatever is drawn in
    // it, above all the in-game crosshair; this one cannot smear.
    //
    // A normal per-layer section, carried by every profile, exactly like
    // FpsDisplaySettings.
    // Colours are packed 0xRRGGBB ints (the same on-disk shape as
    // color_fps / cursor_inlay_color); every element's alpha is its own
    // separate 0..1 opacity so the RGB colour picker stays a colour picker.
    // Pixel sizes are ints: the whole point of the 1px mode is that a
    // "1" is exactly one pixel, so fractional sizes have no meaning here.
    struct CrosshairSettings
    {
        bool enabled = false; // master switch, default off -- nothing changes for anyone until they turn it on

        // Line: the four arms. length is each arm's own length, gap the
        // distance from the centre to where an arm starts, width the arm's
        // thickness. All in pixels (output pixels, or game pixels when
        // apply_scaling below is on).
        bool line_enabled = true;
        int line_length = 6;
        int line_width = 2;
        int line_gap = 3;
        int line_color = 0x00FF00;
        float line_opacity = 1.0f;

        // Dot: a centred square (always a square, at every size -- see
        // superdoc/features/crosshair.md's geometry section).
        bool dot_enabled = false;
        int dot_size = 2;
        int dot_color = 0x00FF00;
        float dot_opacity = 1.0f;

        // Outline: a stroke of outline_width px drawn AROUND every arm and
        // the dot, strictly outside their fill (never underneath it), so a
        // translucent line shows the game through it, not the outline.
        bool outline_enabled = true;
        int outline_width = 1;
        float outline_opacity = 0.6f;
        int outline_color = 0x000000;

        // Auto-hide while the right mouse button is held (aiming down
        // sights). hide_mode: "fade" (opacity only), "focus" (gap closes
        // over the first half of hide_time_ms, then fades over the second
        // half), "shrink" (gap closes, then the arms and the dot shrink to
        // nothing, the two phases sharing hide_time_ms in proportion to
        // gap : length so the visible edge moves at one speed).
        // hide_animate_back: on release the animation runs backwards from
        // wherever it was (default, 2026-09-06 request #13); off restores
        // the crosshair instantly -- Overlay/CrosshairMath.h.
        bool hide_on_right_click = false;
        std::string hide_mode = "fade"; // fade | focus | shrink
        int hide_time_ms = 200;
        bool hide_animate_back = true;

        // Hide while the game's own mouse cursor is visible -- a separate
        // switch from hide_on_right_click above, off by default (2026-09-28).
        // "Visible" is `wlserver.bCursorHasImage && !locked`, the same signal
        // Zoom's `mouse_scale_hidden_only` reads (Overlay/Zoom.cpp) and for
        // the same reason: it deliberately ignores `wlserver.bCursorHidden`,
        // which also covers gamescope's own idle auto-hide and would
        // wrongly bring the crosshair back over a menu whose cursor just sat
        // still for a few seconds. Binary, not animated, unlike the
        // right-click hide above -- see superdoc/features/crosshair.md.
        // ADDITIVE (like every other field in this struct), so no schema
        // bump: an older config simply has no "hide_when_cursor_visible" key
        // and resolves to false.
        bool hide_when_cursor_visible = false;

        // Off: every size above is in output pixels and the crosshair is
        // drawn square whatever the game's aspect. On: sizes are GAME
        // pixels, multiplied per axis by how gamescope stretches the game
        // onto the output -- a 4:3 game stretched to 16:9 gets a
        // horizontally stretched crosshair, the way a stretched in-game
        // one looks.
        bool apply_scaling = false;

        // What Apply Scaling measures "game pixels" against (2026-10-22): "game" =
        // the game's own committed resolution (the default, today's behaviour),
        // "custom" = scale_width x scale_height, so changing the game's resolution
        // leaves the on-screen crosshair unchanged. ADDITIVE: absent = "game".
        // Width/height are clamped on load (CrosshairMath.h kScaleRef*).
        std::string scale_from = "game"; // game | custom
        int scale_width = 1920;
        int scale_height = 1080;
    };

    // The zoom (2026-09-14, this fork's own addition -- see
    // superdoc/features/zoom.md): a magnified copy of the middle of the game,
    // drawn as its own layer right above the game and beneath everything
    // else, while its chord (Keybinds, `zoom`, RMB by default) is held or
    // toggled. Built inside vulkan_composite() from the base layer AFTER the
    // effects pre-pass, at output resolution, so it carries the shaders and
    // is not run through the upscaler. A normal per-layer section, like
    // CrosshairSettings.
    struct ZoomSettings
    {
        bool enabled = false;         // master switch, default off -- the chord does nothing until this is on
        std::string mode = "hold";    // "hold": zoomed while the chord is down; "toggle": press to zoom, press to leave
        std::string shape = "circle"; // "circle" | "rectangle" | "square"
        // Sizes are fractions of the game's on-screen rect, 0..1 (the user
        // asked for percentages "hidden behind 0 to 1 values"). `size` is
        // the circle's diameter and the square's side, as a fraction of the
        // on-screen HEIGHT; the rectangle uses width x height of the
        // on-screen width and height.
        float size = 0.5f;
        float width = 0.5f;
        float height = 0.5f;
        float factor = 2.0f;          // magnification, 1.5..5.0
        bool mouse_scale = false;     // divide mouse speed by `factor` while zoomed (on top of --mouse-sensitivity)
        // "Only while the cursor is hidden" (2026-09-25): when `mouse_scale`
        // is also on, only apply the divide while the game's own cursor is
        // hidden (a real FPS grab), never while it shows one (a menu). Off
        // by default -- opt-in because the hidden-cursor signal this reads
        // can misjudge a game. ADDITIVE (like every ZoomSettings field
        // above/below it), so no schema bump: an older config simply has no
        // "mouse_scale_hidden_only" key and resolves to false.
        bool mouse_scale_hidden_only = false;
        // "Keep the button from the game" (2026-09-14): the zoom chord's own
        // mouse button (RMB by default) is swallowed -- press AND release --
        // instead of reaching the game. Only ever applies to a mouse button;
        // a keyboard-key chord is already swallowed by the keybind engine,
        // and a modifier-only chord never is. See Zoom_ConsumesButton().
        bool consume_button = false;
        // "Scroll to change zoom level" (2026-09-14): while zoomed, the
        // mouse wheel steps `factor` by 0.25 per notch (1.5..5.0) instead of
        // reaching the game. See Zoom_OnScroll()/Zoom_ScrollAdjustEnabled().
        bool scroll_adjust = false;
        // "Fade duration" (2026-09-16): how long the staged reveal takes,
        // in milliseconds. ONE duration covers BOTH phases -- the shape and
        // its outline fade in at their final size over the first half, then
        // the magnification ramps 1.0 -> factor inside it over the second
        // (Overlay/Zoom.h's kZoomFadeSplit) -- because the two phases are
        // one reveal the user times as a whole, not two independent knobs.
        // 0 means instant, exactly the pre-2026-09-16 behaviour. A release
        // plays the same thing backwards from wherever it had got to.
        int fade_ms = 200;
        // "Sharpen" (2026-09-22, retuned 2026-09-22): a contrast-clamped
        // unsharp mask applied to the projector's own picture only, so the
        // magnified area looks less blurry than a plain bilinear fetch
        // leaves it. 0..1, default 0 (off, and byte-identical to the
        // pre-2026-09-22 shader). This stored value is the raw UI slider,
        // not shader units -- it is mapped through a nonlinear curve,
        // Zoom_SharpenAmount() (Overlay/Zoom.h, the one place that mapping
        // lives; superdoc/features/zoom.md has the measured table and why
        // a linear map left most of the slider doing almost nothing), and
        // scaled again, per frame, by the fade ramp (Overlay/Zoom.h's
        // Zoom_SharpenRamp) so it never applies while the fade's first
        // phase is still pinned at exactly 1.0x magnification.
        float sharpen = 0.0f;
    };

    // The autoclicker (2026-09-18, this fork's own addition -- see
    // Overlay/Autoclicker.h): a paced synthetic click train emitted while its
    // chord (Keybinds, `autoclicker`, Mouse4 by default) is held or toggled.
    // ADDITIVE, so no schema bump: every field has a compiled-in default, an
    // older config simply has no "autoclicker" object and resolves to them --
    // the same precedent ZoomSettings itself set.
    struct AutoclickerSettings
    {
        bool enabled = false;         // master switch, default off -- the chord does nothing until this is on
        int cps = 10;                 // clicks per second, 1..1000 (Autoclicker.h's kAutoclickerMin/MaxCps)
        std::string mode = "hold";    // "hold": clicking while the chord is down; "toggle": press to start, press to stop
        // Which button the GAME receives: "left" | "right" | "middle",
        // mapped to BTN_LEFT/BTN_RIGHT/BTN_MIDDLE. Deliberately independent
        // of the chord -- clicking LMB from a Mouse4 chord is the normal
        // case, not the exception.
        std::string button = "left";
    };

    // WASD null binds / SOCD cleaning (2026-09-27, this fork's own addition
    // -- see Overlay/NullBinds.h): while enabled, at most one key of each
    // fixed pair (A/D, W/S) is ever let through to the game at a time --
    // "last-input priority", the same rule the user's own reference,
    // wasiejen/Free-Snap-Tap, uses. ADDITIVE, so no schema bump: every field
    // has a compiled-in default, an older config simply has no "null_binds"
    // object and resolves to them -- the same precedent ZoomSettings and
    // AutoclickerSettings above already set.
    //
    // `Why delay + jitter:` the user's own request, quoting Free-Snap-Tap,
    // was for a delay between the old key's release and the new key's press
    // "plus the small randomizer just to make it feel a little more
    // natural" -- Free-Snap-Tap documents that delay existing so the input
    // still passes anti-cheat "if delays are not set too short". Separately,
    // Valve said (August 2024) it kicks players from VAC-secured CS2 servers
    // whose input looks like snap-tap/SOCD cleaning regardless of delay --
    // Overlay/NullBinds.cpp's settings-area help text says so and points at
    // this fork's own per-game profiles as the way to keep it off just for a
    // game that enforces that.
    struct NullBindsSettings
    {
        bool enabled = false;  // master switch, default off
        bool pair_ad = true;   // apply to A/D while the master switch is on
        bool pair_ws = true;   // apply to W/S while the master switch is on
        // Milliseconds between the old key's synthetic release and the new
        // key's synthetic press on a real switch (0..50,
        // Overlay/NullBinds.h's kMinDelayMs/kMaxDelayMs). 0 switches
        // instantly.
        int delay_ms = 5;
        // Plus/minus jitter added to delay_ms, 0..20
        // (kMinJitterMs/kMaxJitterMs); the actual gap is
        // clamp(delay_ms + uniform(-jitter_ms, jitter_ms), 0, 50+20).
        int jitter_ms = 3;
    };

    // Frame generation (2026-10-04, this fork's own addition -- see
    // Overlay/PanelFrameGen.cpp and FrameGen/FrameGenHost.h). Per profile.
    // ADDITIVE, so no schema bump: an older config has no "framegen" object
    // and resolves to these compiled-in defaults, the precedent
    // NullBindsSettings above set. The enums are stored as readable strings
    // (like AutoclickerSettings::mode) and mapped to fghost::Config by
    // PanelFrameGen.cpp -- this header deliberately knows nothing of the
    // renderer.
    struct FrameGenSettings
    {
        // The master switch (split out of `mode` 2026-10-04: "off" used to be a
        // mode). ConfigManager.cpp migrates a legacy mode "off" / absent mode.
        bool enabled = false;
        // "fixed" | "target": which kind of multiplier. Never "off" any more.
        std::string mode = "target";
        // Fixed mode: frames shown per real game frame, 2..8 (normalised on load).
        int multiplier = 2;
        // Target mode: the output frame rate to aim for, 30..1000. 0 = the
        // display's refresh rate.
        int target_fps = 0;
        // What pacing trades when the game's frame times jitter:
        // "low_latency" | "smoothness".
        std::string priority = "smoothness";
        // "Extra pictures (Legacy)" (2026-12-27): at the refresh rate 0.9 refreshes between two
        // pictures, as before that day, instead of one picture per refresh (FrameGen/AtRefreshExtra.h).
        // ADDITIVE: absent loads false, also for a profile from before.
        bool extra_pictures = false;
        // "Pause at refresh rate" (2026-10-04). true: output is capped at the
        // refresh rate and generation stops once the game alone reaches it.
        // false: no refresh cap (a fixed multiplier keeps generating, a target
        // may exceed the refresh); extra frames are presented between vblanks
        // where the backend can show them. ADDITIVE: an older config loads true.
        bool pause_at_refresh = true;
        // "Pause while cursor visible": real frames pass through while the game's
        // cursor is showing (menus). ADDITIVE: absent loads false, schema stays 5.
        bool pause_when_cursor_visible = false;
        // "Limit to GPU speed" (2026-10-04): the cost guard. true: when frame
        // generation costs too much of the GPU it lowers the output rate or passes
        // real frames through. false (default, the user's call). ADDITIVE: absent
        // loads false, schema stays 5.
        bool gpu_limit = false;
        // "quality" | "performance", for every motion_version. With "learned" performance is the
        // half precision net (2026-12-26). Stored in step with it: the older key `learned_half`,
        // which older builds read; which of the two wins on load: ConfigManager.cpp.
        std::string quality = "quality";
        // Artifact safety: "off" | "very_low" | "low" | "default" | "high". Default "default"
        // (trust ramp 12,40; 2026-10-28, was "off" since 2026-10-04: off never falls back to
        // the real frame). A saved profile keeps its stored value; only a missing key loads this.
        std::string safety = "default";
        // The level while the switch is off (safety / hud_protection = "off"). Absent = the
        // default; while the switch is on it follows the key itself.
        std::string safety_level = "default";
        std::string hud_protection_level = "strong";
        // Static HUD protection: "off" | "normal" | "strong"
        std::string hud_protection = "strong";
        // UI protection (the FrameGen library's static-UI protection, 2026-10-04):
        // "off" | "crosshair" | "crosshair_v2" | "whole_screen" | "whole_screen_v2" (2026-11-23). Independent of
        // hud_protection. ADDITIVE: an older config has none and resolves to
        // "crosshair" ("crosshair_v2" added 2026-10-05).
        std::string ui_protection = "crosshair";
        // "Crosshair box size" (2026-10-05): the side of the protected square, in
        // percent of the game's HEIGHT, 0.5..10 (clamped on load). ADDITIVE: absent
        // loads 2.5. The old fixed box was 3% of the frame's AREA (192 px at 1280x960).
        float ui_box_height = 2.5f;
        // Motion version (2026-10-22, the library's framegen-v2 branch): "v1" | "v2" | "learned" (2026-10-26) | "v3"
        // (2026-11-19) | "v3_hybrid" (2026-11-23: V3 with a learned blend; the variant is v3_hybrid_variant below)
        // | "v3_5" | "v3_5_hybrid" (2026-11-25: V3 with the library's improved motion detection, with the same variant for the Hybrid).
        // | "v4" | "v4_hybrid" (2026-12-22, experimental: the library's Motion version 4, with the same variant for the Hybrid).
        // ADDITIVE: absent loads "v1"; an unknown string keeps it. V2 is Rgba8-only:
        // other content stays on V1. Shared by Frame generation and Motion blur (one
        // interpolator), as is `quality` above, which on V2 picks its mode.
        std::string motion_version = "v1";
        // Learned motion (2026-10-26, experimental): "learned" is a third motion_version.
        // It needs the library's flowScale 2, so `quality` = "performance" changes only how its
        // activations are stored (half). `learned_zero_test` (default on: fixes most of the warped
        // static HUD, ~0.006 ms at 1080p) and `learned_static_guard` (default off: ~0.05 ms
        // per generated frame at 1080p). ADDITIVE: absent loads the defaults; an unknown
        // string keeps the default. Learned has one network (the library's e2v5; the former
        // `learned_net` choice was removed 2026-11-25): a stored `learned_net` key is
        // ignored on load and gone after the next save. Motion blur's own motion_version =
        // "learned" borrows these two (no copy of its own).
        bool learned_zero_test = true;
        bool learned_static_guard = false;
        // Motion search reach (2026-11-19, the library's Settings::searchRadius / searchRadiusTop /
        // pyramidMinSide / searchPenalty). Motion versions V1 and V2; Learned ignores the two radii and
        // pyramid_min_side only changes its buffer layout. Clamped on load to the library's full ranges:
        // radii 1..12, pyramid_min_side 16..256, search_penalty 0..255 (the overlay offers 0..4). Defaults are the
        // library's own and change nothing. ADDITIVE: absent loads the defaults. pyramid_min_side is structural
        // (the library re-creates its buffers); the other three apply live.
        int search_radius = 2;
        int search_radius_top = 6;
        int pyramid_min_side = 48;
        float search_penalty = 0.5f;
        // Motion version 3 (2026-11-19; the library's Settings::v3Smear / v3OcclSoft / v3Unsure / v3SceneCut): only
        // read while motion_version is "v3". Clamped on load to the library's ranges: smear 0..1, occl_soft 0.25..4,
        // unsure 0.25..4, scene_cut 0..4 (0 = never a scene cut); a non-finite value takes the default. Defaults are
        // the library's. ADDITIVE: absent loads the defaults. All four apply live (no re-creation of buffers).
        float v3_smear = 0.35f;
        float v3_occl_soft = 1.0f;
        float v3_unsure = 1.0f;
        float v3_scene_cut = 0.0f;   // 0 = never (default)
        bool v3_colour_window = false;   // Motion version 3 only: matching weighted by colour similarity
        bool v3_detail_split = false;    // Motion version 3 only: fine detail taken from one frame
        // Motion guard (2026-11-20; Settings::v3Guard): "off" | "guard" | "v2_motion". Motion version 3 only. An absent,
        // wrong-typed or unknown value loads the default "off" (it was "guard" for one day, 2026-11-22; back to "off"
        // 2026-11-23). Not an Expert tuning value since 2026-11-23: the stored value always acts. ADDITIVE. Applies live.
        std::string v3_guard = "off";
        // V3 Hybrid's variant (2026-11-23; library Settings::v3Blend 1..2): "fluidity" | "consistency" (fifteen strings "a" .. "ar4_c" until 2026-11-24).
        // Read only while motion_version is "v3_hybrid", "v3_5_hybrid" or "v4_hybrid" (every Motion version 3 row applies to it too). An absent, wrong-typed or
        // unknown value loads "fluidity"; the old "a_c" loads "fluidity" and "ar4_c" "consistency" (fghost::HybridKeyFromStored()).
        // ADDITIVE. Not an Expert tuning value: always in force, never reset by FrameGenEffective(). Applies live.
        std::string v3_hybrid_variant = "fluidity";
        // V4's advanced edge detection (2026-12-28, experimental; library Settings::v4Edges): "off" | "performance" | "quality" | "quality_plus". Read
        // only while motion_version is "v4" / "v4_hybrid". ADDITIVE: absent, wrong-typed or unknown loads "off"; an older build ignores
        // the key and runs plain V4. The test builds' motion_version "v4e..." loads as V4 with a choice here (ConfigManager.cpp).
        std::string v4_edge_detection = "off";
        // Offers every edge detection choice under plain V4 too (fghost::V4EdgesEffective()).
        bool v4_quality_unlock = false;
        // Mouse warp (2026-12-22, experimental; superdoc/features/frame-generation-mouse-warp.md): turns the finished picture by
        // the mouse's movement. Acts only under motion_version "v4" / "v4_hybrid". ADDITIVE: absent loads off, 100 and 90. Not an
        // Expert tuning value. mouse_catch_up: percent, 0..100 (the pacer's, how far the view runs ahead of the game's own
        // picture). mouse_fov: the game's field of view in degrees (horizontal at 4:3), 30..150.
        // mouse_dynamic (2026-12-23): "off" | "catch_up" | "whole", what fades out between 95 and 60 FPS of the game.
        // mouse_catch_up counts only while it is "off" (else Catch-up is 100 % before fading); it is kept. Absent, wrong-typed or unknown loads "off".
        bool mouse_warp = false;
        int mouse_catch_up = 100;
        int mouse_fov = 90;
        std::string mouse_dynamic = "off";
        // Expert settings (2026-11-20): the switch for the 13 tuning values above (learned_*, v3_* except v3_guard and
        // v3_hybrid_variant, search_radius, search_radius_top, pyramid_min_side, search_penalty). While it is false they are hidden in the overlay and
        // config::FrameGenEffective() hands the interpolator their DEFAULTS; the stored values are never touched.
        // ADDITIVE: absent loads false, also for a profile saved before the switch existed that holds changed
        // tuning values (ConfigManager.cpp; tests/test_config.cpp pins it): those then act only once it is on.
        bool expert = false;
        // Debug options (2026-11-23): the master switch of the test views below. While it is false the two children read
        // as false through config::FrameGenEffective() (stored values kept). ADDITIVE: absent loads false. Per profile.
        // superdoc/features/frame-generation-debug.md.
        bool debug = false;
        bool debug_only_generated = false;   // show only generated frames; real ones are skipped on screen
        bool debug_stats = false;            // stats overlay in the top left corner
        // Debug view (2026-11-23; library Settings::debugView): "off" | "ui_highlight" | "ui_removed" | "motion". An absent,
        // wrong-typed or unknown value loads "off". Read as "off" through FrameGenEffective() while `debug` is off (stored value kept).
        std::string debug_view = "off";
    };

    // Motion blur (2026-10-04, this fork's own addition -- see
    // Overlay/PanelMotionBlur.cpp and FrameGen/FrameGenHost.h's fghost::BlurConfig).
    // Per profile. ADDITIVE, so no schema bump: an older config has no
    // "motion_blur" object and resolves to these compiled-in defaults. The
    // library (frame-gen-ritz) does all the work; this is only the user's choices.
    struct MotionBlurSettings
    {
        bool enabled = false;
        // Sub-frames averaged per shown frame, 2..8 (clamped on load; the library
        // accepts 2..16, the UI offers every whole number up to 8).
        int samples = 4;
        // The shutter, in percent 0..100 (a fraction of one interval, see relative).
        int amount = 50;
        // What the shutter is measured against: "shown" (one SHOWN-frame interval,
        // subtle) | "game" (one GAME-frame interval, the film look).
        std::string relative = "shown";
        // Sub-frame weights: "even" (box shutter) | "gaussian" (softer).
        std::string weights = "gaussian";
        // "Use Frame generation's settings" (2026-10-22): on (default), the blur uses
        // Frame generation's motion_version / quality; off, it uses its own two below.
        // ADDITIVE: absent loads on / "v1" / "quality"; an unknown string keeps the default.
        // motion_version may be "learned" or "v3" too. `quality` is stored with its own
        // `motion_blur.learned_half` (2026-12-26), like framegen.quality.
        bool same_as_framegen = true;
        std::string motion_version = "v1";
        std::string quality = "quality";
        // "Pause while cursor visible" (2026-11-07): while the game's mouse cursor is
        // visible the blur stops and the game's own frames show. Independent of
        // framegen.pause_when_cursor_visible. ADDITIVE: absent loads off.
        bool pause_when_cursor_visible = false;
    };

    // Motion blur runs on Frame generation's interpolator, also while Frame generation is off, and has no
    // copy of most of its settings; Motion version and Quality only count while it has none of its own.
    inline bool MotionBlurUsesFrameGen( const MotionBlurSettings &m )        { return m.enabled; }
    inline bool MotionBlurUsesFrameGenVersion( const MotionBlurSettings &m ) { return m.enabled && m.same_as_framegen; }

    // Game audio capture (2026-10-07, Audio/Capture.{h,cpp}): the per-profile switch for
    // the private PipeWire sink the game's audio is captured into. ADDITIVE, so no schema
    // bump: an older config has no "audio" object (the pre-schema-3 `audio` section, which
    // held a stream pick, is gone and never read here) and resolves to on. Changing it
    // acts live: the sink is created or destroyed on the spot.
    // Dynamics (2026-10-21, Audio/Dynamics.{h,cpp}): the Mixer's compressor/limiter on the
    // captured audio. Also per profile and additive (absent = preset "off"). `preset` is
    // "off" | "even_out" | "night" | "limiter_only" | "custom"; the six values are Custom's
    // own and nothing but its sliders writes them. Clamped on load to the
    // ranges Dynamics.cpp enforces anyway. Defaults are the Even out values, so the first
    // "custom" starts somewhere sensible. Acts live on the capture node.
    // `enabled` (2026-12-26) is the page's switch. While it is off the FILE's "preset" says
    // "off", which is what an older build plays, and "preset_kept" holds the choice.
    struct AudioDynamicsSettings
    {
        bool enabled = true;
        std::string preset = "off";  // the choice, also while the switch is off
        float threshold_db = -24.0f; // -80..0
        float ratio = 3.0f;          // 1..20
        float attack_ms = 10.0f;     // 0.1..500
        float release_ms = 150.0f;   // 1..5000
        float makeup_db = 6.0f;      // -24..24
        float ceiling_db = -1.0f;    // -24..0

        bool Active() const { return enabled && preset != "off"; }
    };

    struct AudioSettings
    {
        bool capture = true;
        AudioDynamicsSettings dynamics;
    };

    // Lag spike buffer (2026-10-04, this fork's own addition -- see
    // Overlay/PanelLagBuffer.cpp and FrameGen/FrameGenHost.h's fghost::LagBufferConfig).
    // Per profile. ADDITIVE, so no schema bump: an older config has no "lag_buffer"
    // object and resolves to these compiled-in defaults. Independent of frame
    // generation (it fills gaps with generated frames whether or not the multiplier
    // is on). The library (frame-gen-ritz) does all the work.
    struct LagBufferSettings
    {
        bool enabled = false;
        // How far back spikes count, in minutes, 1..10 (clamped on load; the library
        // takes up to 600 s).
        int lookback_min = 5;
        // The cap on the buffer and the line between a spike and an outlier, in ms,
        // 0..250 (clamped on load).
        int max_ms = 50;
        // "off" | "max": "max" pins the buffer's target at max_ms so the user can feel
        // the worst case. There is no "min": the buffer's floor is 0 ms, which is what
        // "off" already means (the picture follows the game as it runs), so a stored
        // "min" from before 2026-10-04 loads as "off". An unknown string keeps "off".
        std::string test_mode = "off";
    };

    // Renamed from ReshadeVibrancySettings 2026-09-08 (kCurrentSchemaVersion's
    // 3->4 comment above): the user pointed out this effect behaves like an
    // iPhone "Saturation" slider (a flat multiplier, same relative boost for
    // every pixel regardless of how saturated it already is), not that
    // app's "Vibrancy" -- so the NAME moved to match what the effect
    // actually does, and "Vibrancy" was freed up for a new effect built to
    // the user's own definition (ReshadeVibrancySettings below). The maths
    // here is byte-for-byte unchanged by the rename.
    struct ReshadeSaturationSettings
    {
        bool enabled = false;
        // True saturation multiplier, 0.0..3.0, neutral (image unchanged) at
        // 1.0 -- 0.0 is greyscale, 3.0 is maximum boost. Changed from an
        // additive -1.0..+1.0 boost (0.0 neutral) 2026-09-04 (request #2);
        // see kCurrentSchemaVersion's 1->2 comment above and
        // superdoc/features/shader-effects.md for the migration this default
        // alone does NOT cover (a schema-1 file needs Migrate_1_to_2() in
        // ConfigManager.cpp; this default only governs a fresh install that
        // has no file to migrate at all).
        float strength = 1.0f;
        bool protect_skin_tones = true;
    };

    // NEW 2026-09-08 (superdoc/features/shader-effects.md's "Saturation /
    // Vibrancy split"): boosts a pixel's saturation in proportion to how
    // saturated it already is -- punchy colours get punchier, near-neutral
    // colours are left alone -- exactly the user's own stated definition of
    // "Vibrancy". FLAGGED, not silently resolved: this is the INVERSE of
    // Apple Photos' usual "Vibrance", which protects already-saturated
    // colours and boosts muted ones more (the shape ReshadeSaturationSettings
    // above already had, before this rename). Built exactly as asked; see
    // the doc for the full discrepancy note.
    struct ReshadeVibrancySettings
    {
        bool enabled = false;
        // 0.0..5.0, 0.0 neutral (identity, for every pixel, regardless of
        // its own saturation -- unlike Saturation's multiplier, 0.0 here is
        // NOT greyscale). Applied in src/shaders/cs_effects_layer0.comp
        // (effects_common.h's grade()) as:
        //   gain = 1.0 + strength * saturation      // saturation: 0..1, max(c)-min(c)
        //   out  = luma + (c - luma) * gain
        // A grey pixel (saturation 0) has c == luma already, so it is
        // untouched at any strength; a fully saturated pixel (1.0) gets the
        // full 1.0 + strength gain. See shader-effects.md for the range
        // choice and the measured numbers.
        float strength = 0.0f;
    };

    // NEW 2026-10-29 (the user: "Add another shader: \"Color Boost\". It should
    // make all of the colors more vibrant with a gamma (maybe inverted?) curve,
    // so low saturation stuff gets greatly boosted and already high saturation
    // stuff doesnt \"blow out\"."). The OPPOSITE direction to Vibrancy above:
    // muted colours gain most, colours already at the gamut edge gain nothing.
    // Additive key, no schema bump (Vibrancy's own precedent).
    struct ReshadeColorBoostSettings
    {
        bool enabled = false;
        // 0.0..3.0, 0.0 neutral (exact identity). Exponent k = 1 + strength of
        // the inverted gamma curve on the gamut fraction t (effects_common.h's
        // grade(), EFFECT_COLOR_BOOST block): t' = 1 - (1 - t)^k. The 0.5
        // default is what a freshly switched-on effect shows (k = 1.5).
        float strength = 0.5f;
    };

    // NEW 2026-09-08 (the user: "Add a bloom shader for more casual games").
    // A glow around bright areas -- aimed at looking good rather than at
    // competitive clarity, which is why it ships OFF and why its default
    // Intensity is well under the top of its range. The only SPATIAL effect
    // in the pre-pass: three extra compute dispatches build an
    // eighth-resolution blurred bright pass and cs_effects_layer0.comp
    // SCREENS it back onto the picture (so it cannot clip -- see
    // src/shaders/effects_curve.h's BLOOM block and
    // superdoc/features/shader-effects.md).
    //
    // Purely additive keys: an old config has none of them, gets these
    // compiled-in defaults, and needs no schema bump or migration -- the
    // same shape ReshadeShadowLiftSettings and ReshadeAdaptiveGammaSettings
    // were added in.
    struct ReshadeBloomSettings
    {
        bool enabled = false;
        // 0.0..1.0 -- the encoded luma at which a pixel starts to
        // contribute to the glow. A pixel's contribution is the SQUARE of
        // how far it is above this, as a fraction of the headroom left
        // (effects_curve.h's bloom_weight), so it is zero and flat at the
        // threshold itself -- which is what keeps a pixel sitting on the
        // boundary from flickering under a pan -- and reaches its full
        // colour only at pure white.
        //
        // 0.75 by default, and the reason it is high is that this pipeline
        // is SDR: in an HDR renderer only values above 1.0 emit, so a
        // threshold has something unambiguous to mean. Here every pixel is
        // already inside 0..1, so a low threshold makes an ordinary bright
        // wall emit as hard as a lamp. At 0.75 a 200-code surface
        // contributes about 2 % of its colour and a 240-code light about
        // 59 %.
        float threshold = 0.75f;
        // 0.0..2.0 -- how much of the blurred bright pass is screened back
        // on. 0.8 by default: enough to read clearly as a glow on a lamp
        // against a dark room, low enough that a uniformly bright scene
        // only warms rather than washing out.
        float intensity = 0.8f;
        // 0.0..1.0 -- how far the glow spreads. Maps to a blur sigma of
        // 1..3 glow-buffer texels (effects_curve.h's bloom_sigma), i.e.
        // 8..24 SOURCE pixels, a visible glow roughly 24..72 pixels across.
        float radius = 0.5f;
    };

    struct ReshadeShadowLiftSettings
    {
        // Request #3 (2026-09-04): "a darkness booster for dark games" --
        // decided as a shadow lift (brightens dark areas, leaves highlights
        // alone), not a global brightness control. Purely additive field
        // (new key, new struct), so an old config simply has neither and
        // resolves to these compiled-in defaults -- no migration needed, see
        // superdoc/features/shader-effects.md's "Shadow lift" section.
        bool enabled = false;
        // 0.0..1.0, 0.0 neutral (identity). Applied in
        // src/shaders/cs_effects_layer0.comp (the native effects pre-pass) as a
        // gamma curve on the low end: out = pow(color, 1.0 - 0.5*strength).
        // 0 and 1 are fixed points of any power curve, so black and white
        // never move; only the shape in between does, with the curve's
        // effect concentrated at the low end. See that file's own comment
        // for the reasoning and superdoc/features/shader-effects.md.
        float strength = 0.0f;
    };

    // NEW 2026-12-24 (the user: "implement a really good FSR grade style
    // sharpener. Write it custom. It should handle anti-aliasing, while
    // increasing sharpness and adding detail."). Every value 0.0..1.0;
    // src/shaders/effects_sharpen.h has the maths,
    // superdoc/features/shader-effects-sharpener.md what each one measures as.
    // Purely additive keys, no schema bump.
    struct ReshadeSharpenerSettings
    {
        bool enabled = false;
        // Sharpening. 0 leaves only the anti-aliasing.
        float strength = 0.5f;
        // How far jagged edges are smoothed; 0 skips the search.
        float antialiasing = 1.0f;
        // Extra lift for fine and mid-scale texture, scaled by strength.
        float detail = 0.5f;
        // How strictly a pixel is kept within its neighbours at an outline.
        float halo_protection = 0.8f;
        // How much film grain and noise is left out of the sharpening.
        float noise_protection = 0.5f;
    };

    struct ReshadePreSharpenSettings
    {
        bool enabled = false;
        // Unsharp-mask amount, range 0.0..2.0. Picked during M6 implementation
        // (SPEC.md Feature 2 flagged this TBD) - 0.5 matches the order of
        // magnitude of common reference ReShade sharpen defaults. Stays
        // std::optional so a config predating M6 (still null on disk) resolves
        // to this compiled-in default rather than a hard schema-version bump.
        std::optional<float> strength = 0.5f;
    };

    struct ReshadeAdaptiveBrightnessSettings
    {
        // Consumed by src/shaders/cs_effects_measure.comp (the adapt maths) and
        // cs_effects_layer0.comp (the gain). These are THE defaults: the panel's
        // .Default()s in Overlay/PanelShaders.cpp read this struct rather than
        // repeating the numbers, so change them here only.
        bool enabled = false;
        // "whole_image": one gain from the smoothed mean luma (the original
        // behaviour). "dynamic": a per-frame tone curve from smoothed
        // percentiles -- levels gain, median gamma, soft highlight shoulder
        // (src/shaders/effects_curve.h; request #16, 2026-09-06). Kept
        // separate from `enabled` so switching the effect off and on
        // remembers the mode. Additive key: an old config has none and
        // resolves to the original behaviour.
        std::string mode = "whole_image";   // whole_image | dynamic
        float target_luminance = 0.5f;   // 0.1..0.9 -- Whole image: the mean's target; Dynamic: the median's
        float adapt_up_speed = 1.0f;     // 0.1..5.0 seconds to ~63% of target
        float adapt_down_speed = 1.0f;   // 0.1..5.0
        float min_gain = 0.3f;           // 0.3..1.0 (was 0.5..1.0; widened 2026-09-07, request:
                                          // "make min gain 0.3, max gain 4.0" -- see
                                          // shader-effects.md for the re-measured curve)
        float max_gain = 4.0f;           // 1.0..4.0 (was 1.0..2.0, same request)
        float strength = 1.0f;           // 0.0..1.0 dry/wet mix
        // Local adaptation (2026-09-07): 0.0 = one curve for the whole
        // frame (exactly the pre-2026-09-07 behaviour), 1.0 = every pixel's
        // curve fitted to its own neighbourhood from the measure pass's
        // 16x16 luminance map. DYNAMIC MODE ONLY -- Whole image ignores it.
        // Additive key: an old config has none and gets this default.
        // The default is 0.5, chosen from captures, not taste: see
        // shader-effects.md's split-scene and halo tables.
        float local_strength = 0.5f;     // 0.0..1.0

        // Leave dark scenes alone (added 2026-09-14 as a SHARED
        // reshade.dark_floor key; split into this per-effect field the
        // SAME day, the user: "Make the 'Leave dark scenes alone' part
        // individual settings for both Adaptive Gamma and Adaptive
        // Brightness" -- see kCurrentSchemaVersion's 4->5 comment above).
        // Fades this effect toward the untouched picture once the smoothed
        // median is darker than this -- see src/shaders/effects_curve.h's
        // DARK FLOOR block for the formula and superdoc/features/
        // shader-effects.md for the measured default. Independent of
        // ReshadeAdaptiveGammaSettings::dark_floor below even though the
        // two effects are mutually exclusive and only one is ever read in
        // a frame (rendervulkan.cpp's EffectsPushData_t resolves "whichever
        // is running" into the shader's one shared uniform) -- a user who
        // tunes this while on Adaptive Brightness should not find Adaptive
        // Gamma's floor silently moved too when they switch.
        //
        // 0.0..1.0, encoded (the same units as p50/target_luminance). 0.0
        // disables it -- byte-identical to no floor at all. 0.03 by
        // default: measured small enough that neither of the existing
        // `dark` (median code 12) nor `texdark` (median code 20) reference
        // scenes loses any lift, while a genuinely near-black scene comes
        // out fully neutralised. See shader-effects.md's measured table.
        float dark_floor = 0.03f;
    };

    // NEW 2026-09-08 (the user: "Make something similar, but make it gamma
    // based. Call it adaptive gamma."). The same measured statistics
    // Adaptive Brightness uses, but the whole operator is ONE exponent:
    // g = ln(target)/ln(p50), clamped to the user's own two limits, applied
    // as x^g per channel and blended by strength. No levels gain, no white
    // point and no shoulder -- for an encoded 0..1 value a pure exponent
    // lands back in 0..1 with 0 and 1 as exact fixed points, so it cannot
    // clip and has nothing to protect the highlights FROM. See
    // src/shaders/effects_curve.h's ADAPTIVE GAMMA block and
    // superdoc/features/shader-effects.md.
    //
    // MUTUALLY EXCLUSIVE WITH adaptive_brightness: both aim the frame's
    // mid-tones at a target from the same pre-effect statistics, so both at
    // once would correct the picture twice. The panel's setters turn the
    // other one off, and the host drops this effect if a hand-edited config
    // asks for both (Adaptive Brightness wins).
    //
    // Purely additive keys: an old config has none of them, gets these
    // compiled-in defaults, and needs no schema bump or migration -- the
    // same shape ReshadeShadowLiftSettings was added in.
    struct ReshadeAdaptiveGammaSettings
    {
        bool enabled = false;
        // 0.1..0.9 -- where the smoothed MEDIAN is put, exactly as Adaptive
        // Brightness's Dynamic mode means it.
        float target_luminance = 0.5f;
        // The two bounds on the exponent, both 1.0 at their "do nothing in
        // this direction" end. They are USER-FACING on purpose: Target
        // reaches the picture only through the exponent, so whatever clamps
        // the exponent decides where Target stops working -- and a clamp the
        // user can neither see nor reach is exactly what cost a session on
        // 2026-09-08. max_lift 4.0 gives an exponent floor of 0.25 (the same
        // floor Adaptive Brightness's AB_DYN_GAMMA_MIN allows at max_gain
        // 4.0), which keeps Target live on a realistic dark frame.
        float max_lift = 4.0f;     // 1.0..4.0; exponent floor = 1 / max_lift
        // 1.5, not 4.0, by default: a darkening exponent crushes shadows by
        // nature and this operator has no shadow cap to hold them up (that
        // is Adaptive Brightness's min_gain, which does not exist here), so
        // the shipped default stops where Adaptive Brightness's GAMMA_MAX
        // stops. A user who wants a harder darken can have it.
        float max_darken = 1.5f;   // 1.0..4.0; exponent ceiling = max_darken
        float strength = 1.0f;     // 0.0..1.0 dry/wet mix
        // HOW FAST IT ADAPTS -- this effect's OWN pair, added 2026-09-09
        // ("For adaptive gamma, there should also be some value, to adjust
        // the speed of it"). Until then the measure pass's EMA was driven
        // unconditionally by adaptive_brightness's adapt_up_speed /
        // adapt_down_speed, so Adaptive Gamma's adaptation rate was set by
        // an effect that is MUTUALLY EXCLUSIVE with it -- i.e. by sliders
        // that are not even reachable while this row is the one running.
        // Two, not one, for the same reason Adaptive Brightness has two:
        // "react quickly when the scene gets brighter, ease slowly into
        // darkness" is a real setting a single number cannot express, and
        // this row already pairs its directions everywhere else (max_lift /
        // max_darken). Same range, same units and same defaults as
        // Adaptive Brightness's, so switching between the two effects does
        // not change how fast the picture follows the scene.
        // Additive keys: an old config has neither and gets these.
        float adapt_up_speed = 1.0f;     // 0.1..5.0 seconds to ~63% of target
        float adapt_down_speed = 1.0f;   // 0.1..5.0
        // The SAME local operator Adaptive Brightness uses (the measure
        // pass's 16x16 map, ab_local_shift), shifting the median each
        // pixel's exponent is fitted to. Defaults to 0, unlike Adaptive
        // Brightness's 0.5: this effect's whole identity is the cheap,
        // purely global exponent, so that is what it ships as; the local
        // path costs four texture fetches and a pow per pixel and is opted
        // into. See shader-effects.md.
        float local_strength = 0.0f;   // 0.0..1.0

        // Leave dark scenes alone (added 2026-09-14 as a SHARED
        // reshade.dark_floor key; split into this per-effect field the
        // SAME day, the user: "Make the 'Leave dark scenes alone' part
        // individual settings for both Adaptive Gamma and Adaptive
        // Brightness" -- see kCurrentSchemaVersion's 4->5 comment above).
        // The exponent's own copy of ReshadeAdaptiveBrightnessSettings::
        // dark_floor -- same formula, same units, same default -- kept as
        // an independent field even though the two effects are mutually
        // exclusive and only one is ever read in a frame
        // (rendervulkan.cpp's EffectsPushData_t resolves "whichever is
        // running" into the shader's one shared uniform), so tuning one
        // effect's floor never silently moves the other's.
        //
        // 0.0..1.0, encoded. 0.0 disables it -- byte-identical to no floor
        // at all. 0.03 by default -- see shader-effects.md's measured
        // table.
        float dark_floor = 0.03f;
    };

    // NEW 2026-09-14 (Adaptive Brightness V2, superdoc/planning/adaptive-
    // brightness-v2-plan.md). A NEW, ADDITIVE effect -- the user's decision,
    // verbatim: "Call it 'Adaptive brightness V2' in the GUI. Implement it
    // fully, so I can test it later. DO NOT REMOVE THE ORIGINAL!" -- so
    // ReshadeAdaptiveBrightnessSettings and ReshadeAdaptiveGammaSettings
    // above are UNCHANGED, and this sits alongside them as a THIRD,
    // mutually exclusive choice (PanelShaders.cpp's three-way exclusion).
    //
    // Where the older two fit gain/gamma to a WHOLE-frame statistic, this
    // one's curve has a bounded slope (never binarises a near-black scene,
    // the plan's whole reason for existing) and its own content-only anchor
    // (the median of the void is not the median of the content). See
    // src/shaders/effects_curve.h's "ADAPTIVE BRIGHTNESS V2" block for the
    // formulas and superdoc/features/shader-effects.md for the measured
    // numbers.
    //
    // Purely additive keys: an old config has none of them, gets these
    // compiled-in defaults (off), and needs no schema bump or migration --
    // the same shape ReshadeShadowLiftSettings/ReshadeAdaptiveGammaSettings
    // were added in, and the plan's own proposed schema bump (which assumed
    // this REPLACED the older two) is explicitly superseded by the user's
    // decision above -- see the plan page's own "Decisions" section.
    struct ReshadeAdaptiveBrightnessV2Settings
    {
        bool enabled = false;
        // Adaptation: "off" is a purely static shadow lift with zero
        // temporal behaviour (the mode a competitive player who hates any
        // exposure movement should use); "scene" lets a dark scene deepen
        // the lift toward target_luminance via the content-only anchor.
        std::string mode = "scene";   // off | scene
        // Shape: "toe" (default) compresses the WHOLE upper range by about
        // g (the film trade -- never clips, highlights lose a little
        // contrast); "knee" leaves highlights EXACTLY untouched and puts
        // the compression in the mid-tones just above the lifted shadows
        // instead (the monitor "Shadow Boost" trade). See
        // effects_curve.h's abv2_toe()/abv2_knee().
        std::string shape = "toe";   // toe | knee
        // 0.0..1.0 -> g_static = 1 - 0.6*lift (1.0..0.4). The lift that is
        // ALWAYS there regardless of Adaptation: how much a dark shape on a
        // bright world is raised (plan 3.5 -- no global statistic can find
        // a 1%-of-frame object; a static floor is the only thing that can).
        float lift = 0.5f;
        // 0.1..0.9 -- where the CONTENT median (black excluded) is put on a
        // dark scene, in "scene" mode. Lower than the older effects' 0.5
        // default: the anchor here is the content, not the void, and 0.5
        // reads milky on a corridor (plan 4.10).
        float target_luminance = 0.35f;
        // 1.0..8.0 -- the slope cap S: the hardest any dark step may be
        // amplified anywhere in the frame. THE anti-binarisation guarantee.
        // 1.0 = "do not lift at all"; wider than the older effects' 1..4
        // range because a bounded slope makes a harder ceiling safe (plan
        // 8.2 Q3 -- the lead's own resolution: 1..8, default 4).
        float max_lift = 4.0f;
        // 0.0..2.0 (Stage 2) -- texture/outline contrast inside lifted
        // regions relative to Weber-preserving: 1 keeps it exactly, > 1
        // boosts, 0 flattens to the base alone.
        float detail = 1.0f;
        // 0.5..4.0 (Stage 2, % of frame height) -- the guided filter's
        // radius: what counts as "an object's own level" vs its surround.
        // Converted to a box radius in quarter-resolution texels on the
        // host (rendervulkan.cpp's EffectsPushData_t, which is where the
        // frame's own height is known).
        float scale = 1.5f;
        // 0.1..5.0 seconds -- how fast a GRADUAL scene change is followed
        // ("scene" mode only). ONE number, not the older effects' up/down
        // pair: the operator is bounded, so a scene cut can safely SNAP
        // instead of sliding (plan 4.8), and the only thing left to tune is
        // how fast an ordinary gradual change is tracked. The brighten-off
        // direction uses this value; darken-on uses 2x it (fixed ratio,
        // computed on the host -- see EffectsPushData_t).
        float adapt_speed = 0.5f;
        // 0.0..1.0 (Stage 3), default 0.0/off -- the silhouette band
        // ("Clarity"): a second, FINER guided-filter coefficient pair
        // (r2 = r/4) gives a second base B2; M = B2 - B is the 4..16px
        // structure a limb or a weapon outline lives at, added into the
        // detail term with its own gain (plan 4.9). Edge-aware like Detail
        // above: a hard, already-visible edge has a ~= 1 in BOTH filters,
        // so M ~= 0 there and no rim is added -- only low-contrast
        // mid-scale structure is boosted. At 0.0, byte-identical to
        // Stage 2 (the fine filter is not even dispatched -- see
        // update_effects_v2_fine_images() in rendervulkan.cpp).
        float clarity = 0.0f;
        // DARKENING (NEW 2026-09-14) -- the user: "Make it able to make the
        // image darker (both full and on parts of the image)". The mirror
        // of max_lift/lift above: 1.0..4.0, default 1.0 (OFF -- effects_
        // curve.h's abv2_toe_dark() is then an exact identity, byte-
        // identical to before this feature). Bounds the hardest anything
        // may be darkened, anywhere in the frame -- see effects_curve.h's
        // DARKENING block for the exact secant proof (the mirror of Max
        // lift's own S bound).
        float max_darken = 1.0f;
        // 0.0..1.0, default 0.0 (off) -- the static darken floor that is
        // ALWAYS there regardless of Adaptation, mirroring Lift: how much a
        // bright shape (a washed-out sky, an overexposed wall) is pulled
        // down so a dark model or object in front of it keeps its own
        // contrast. Adaptation can only DEEPEN it (never relax it) toward
        // Target on a bright scene -- see abv2_g_dark() in effects_curve.h.
        float darken = 0.0f;
    };

    struct ReshadeSettings
    {
        ReshadeSaturationSettings saturation;
        ReshadeVibrancySettings vibrancy;
        ReshadeColorBoostSettings color_boost;
        ReshadePreSharpenSettings pre_sharpen;
        ReshadeSharpenerSettings sharpener;
        ReshadeBloomSettings bloom;
        ReshadeAdaptiveBrightnessSettings adaptive_brightness;
        ReshadeAdaptiveGammaSettings adaptive_gamma;
        ReshadeAdaptiveBrightnessV2Settings adaptive_brightness_v2;
        ReshadeShadowLiftSettings shadow_lift;

        // Preview (split screen) (NEW 2026-09-14) -- the user's own testing
        // aid: "Create a feature for the shaders itself, that's called
        // something like preview mode. It should only apply the shader to
        // the right half of the screen ... so you can judge what an effect
        // really does." A bare field here, not its own settings struct: it
        // has no tuning of its own, only on/off, and it applies to whatever
        // effect(s) above are already on rather than being an effect of its
        // own. Purely additive, compiled-in default off -- needs no schema
        // bump or migration, the same shape ReshadeBloomSettings/
        // ReshadeVibrancySettings were added in. See
        // rendervulkan.hpp's NativeEffectsState_t::bPreviewSplit and
        // effects_common.h's EFFECT_PREVIEW_SPLIT for where this actually
        // takes effect.
        bool preview_split = false;
        // The page's main switch (2026-12-25): off = no effect runs, neither these nor the
        // user's own effect file; what is chosen stays. Absent = on, as before.
        bool enabled = true;

        // HISTORY: "Leave dark scenes alone" (the user: "the adaptive
        // brightness and the adaptive gamma both completely destroy REALLY
        // dark images ...") shipped 2026-09-14 as a bare `dark_floor` field
        // HERE -- one number shared by the two adaptive effects above,
        // because they are mutually exclusive and the panel offered exactly
        // one row for it. Split, the SAME day, into a per-effect field on
        // EACH of the two structs above (ReshadeAdaptiveBrightnessSettings::
        // dark_floor / ReshadeAdaptiveGammaSettings::dark_floor) at the
        // user's own follow-up request: "Make the 'Leave dark scenes alone'
        // part individual settings for both Adaptive Gamma and Adaptive
        // Brightness." See kCurrentSchemaVersion's 4->5 comment for the
        // migration that carries an old shared value into both new keys.
        // rendervulkan.cpp's EffectsPushData_t still resolves "whichever
        // effect is running" into the shader's one shared uniform
        // (u_darkFloor) -- only the config-side storage split, not the
        // shader.
    };

    // Issue #35: one panel window's saved screen position/size, restored on
    // the next launch (Overlay/Chrome.cpp's BeginPanelWindow()). Keyed by a
    // stable string on OverlaySettings::panel_geometry below, deliberately
    // NOT Chrome.h's PanelId enum ordinal/name -- that enum has already been
    // renamed once (issue #27: Fps -> SystemMonitor) and may be again; a key
    // that survives a rename means an old config's entry for a since-renamed
    // panel is simply never looked up again (harmless -- see
    // panel_geometry's own comment) instead of a stale ordinal silently
    // landing on the wrong panel, or a schema-version bump being needed for
    // what is otherwise a purely additive, non-breaking change.
    struct PanelGeometry
    {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;

        // Issue #47: the overlay.display_scale in effect when w/h were saved.
        // BeginPanelWindow() rescales a restored size by
        // (current DisplayScale() / this) rather than reusing it verbatim --
        // without this, a size saved at 1.0x would reopen unchanged at 2.0x
        // and reintroduce #47's overflow through the persistence path. Default
        // 1.0f (and JGetFloat's own "key absent" fallback on parse, below)
        // deliberately matches every geometry saved before this field
        // existed: pre-#47, the window's own outer size never scaled with
        // display_scale in the first place, so an old entry's w/h really do
        // reflect a 1.0x-shaped window regardless of what display_scale was
        // live when it was saved.
        float scale = 1.0f;
    };

    struct OverlaySettings
    {
        // Motion timing TBD per SPEC.md Feature 1 - null until picked.
        // Process-level UI preference: present only in global.json, never in a
        // profile or per-game snapshot (see SPEC.md's config schema section).
        std::optional<int> fade_ms;

        // Toast notification system (this fork's own addition, see
        // Overlay/Notifications.h and DECISIONS.md #25): where toasts anchor
        // on screen. One of the 9 values Notifications.cpp's kPlacements
        // lists ("top-left" .. "bottom-right"). Deliberately placed here,
        // not on NotificationSettings below - like fade_ms above, this is a
        // process-level UI preference that is *always* global, by explicit
        // design (DECISIONS.md #25's "placement is global, muting is
        // per-game" split), so it gets fade_ms's same exemption from
        // profile/per-game snapshots (SettingsToJson's bIncludeOverlay)
        // rather than becoming a per-game-eligible field the way
        // NotificationSettings::muted is.
        std::string notification_placement = "top-right";
        // ---- window-chrome overhaul: General-tab scale/opacity/effects ----
        // (kept contiguous on purpose - a sibling worker is adding its own
        // fields to this struct concurrently and this block is the seam we
        // agreed to keep merge-clean). Same "process-level, global.json only"
        // rule as fade_ms above: ApplyProfile() never touches `overlay`, and
        // SettingsToJson()'s bIncludeOverlay is false for every profile/
        // per-game write - so a per-game override or an applied profile can
        // never change any of these. Every field here takes effect live (no
        // restart) - see Overlay/Chrome.cpp's EnsureLiveThemeLoaded() and
        // Overlay/PanelConfig.cpp's General tab for the read/write side, and
        // each field's own comment for who *consumes* it:
        // notification_scale/opacity_notifications are read live by
        // Notifications.cpp (gamescope::Notifications::g_LiveTheme, pushed
        // by PanelConfig.cpp's PushLiveTheme()); background_blur/
        // background_darkening are read live by SettingsOverlay.cpp
        // (gamescope::g_BackgroundLiveTheme, pushed the same way) -- see
        // SettingsOverlay.h's comment.
        //
        // dock_scale was removed 2026-08-24. It scaled Chrome.cpp's
        // DrawDock() geometry, and P5 deleted the dock, the floating
        // windows and all their chrome -- so the field controlled nothing
        // at all, and a slider for it was a control the user could move
        // with no effect anywhere on screen. Removed rather than left
        // dormant for exactly that reason. An old config carrying the key
        // parses fine: this file's read side (ConfigManager.cpp) only ever
        // looks keys up by name, never iterates-and-validates, so a
        // leftover key is simply never read -- the same graceful path
        // opacity_background's own removal note below describes. It is,
        // however, DROPPED the next time the file is written: the
        // serializer emits the struct's fields, so it cannot round-trip a
        // key the struct no longer has. That is accepted for a removed
        // feature, and stated here so it does not surprise anyone.
        float display_scale = 1.0f;              // 0.5..2.0 - overall UI scale (#24). Drives ImGuiIO::FontGlobalScale AND, on slider release, gamescope::fonts::RebuildAll() re-bakes the font atlas at the new effective size across all three ImGui contexts (#38), so text stays crisp across the whole range rather than resampling a fixed-size bake. Widget geometry in Widgets.cpp multiplies by this field too (#23), so controls and hit-tests scale together with the text across the whole 0.5..2.0 range instead of the text alone growing against fixed-pixel geometry.
        float notification_scale = 1.0f;         // 0.5..2.0 - Notifications.cpp's DrawToasts() GetUiScale(): scales toast card size/font/padding/slide distance.
        // The user's factors ON TOP of the automatic one from the output size
        // (src/Overlay/UI/AutoScale.h), for the overlay and for the toasts. Unset =
        // derived from the two keys above, which were the WHOLE scale. New keys
        // instead of a new meaning for the old ones, and nothing writes the old
        // ones any more: a build from before 2026-12-24 that opens this file keeps
        // its size. See Config/ThemeDefaults.h for all rules of this kind.
        std::optional<float> ui_scale;
        std::optional<float> toast_scale;
        // Keys the user set by hand while a theme's defaults were in force
        // (Config/ThemeDefaults.h): such a value stands even if it equals the
        // compiled default.
        std::vector<std::string> chosen;
        bool peek = true;                        // not used; kept as it is for builds that still read it
        std::string animations = "full";         // "full" / "reduced" / "off": ui::MotionDuration() (Overlay/UI/Tokens.h)
        // ---- the menu of 2026-12-25; all absent in older files, which read as these ----
        std::string compact_mode = "auto";       // "auto" / "disabled" / "enabled": the short explanations under the names
        bool rail_one_open = true;               // opening a category of the left column closes the others
        bool separator_lines = true;             // thin lines between the settings of a card
        std::string color_picker = "hsva";       // "simple" / "rgba" / "hsva"
        std::string keyboard_shape = "auto";     // "auto" / "ansi" / "iso": the keyboard picture (KeyboardLayout.h)
        // Off: the cursor of the system or the game, in the menu too; ours is only drawn
        // where there would be none.
        bool cursor_enabled = true;
        // The last colour of the user's own while cursor_outline_color is null (the accent).
        std::optional<int> cursor_outline_color_own;
        // opacity_background ("Background veil", an ImGui-drawn flat dim tint
        // behind the whole overlay) was removed 2026-08-22: with
        // background_darkening below now a real, working native-compositor
        // dim, a second control that also just dims the screen was exactly
        // the redundant-controls confusion the user flagged ("two controls
        // that dim the screen"). An old config on disk carrying this key
        // parses fine - ConfigManager.cpp's read side never looked it up by
        // iterating the JSON object, only by explicit named lookups, so a
        // leftover key is simply never read, not an error.
        // opacity_windows_focused, opacity_windows_unfocused and opacity_dock
        // were removed 2026-09-06 (requests-2026-09-06.md item 2), on the
        // same "removed feature, key just never read again" precedent as
        // dock_scale/opacity_background above. All three targeted surfaces
        // Chrome.cpp drew (per-window focus alpha, the dock container) that
        // P5 already deleted along with Chrome.cpp itself -- so, exactly
        // like dock_scale, the sliders moved a value nothing on screen ever
        // read: Palette.h's g_LiveTheme.flWindowAlphaFocused/Unfocused/
        // flDockAlpha were written on every edit and never read back by
        // anything. window_opacity below is their replacement: ONE slider,
        // wired to something that actually draws now.
        float window_opacity = 0.95f;            // 0.3..1 - how solid the menu's window is (Role::Surface) -- 1.0 is fully opaque, default 0.95 since 2026-11-25 (sets the final alpha, does not scale the surface's own baked-in alpha). Text is never dimmed by this -- only the surfaces behind it.
        // 2026-11-25: space between the Shell window and the surface edge, PER SIDE, in percent of the surface (0..25). Frame.cpp turns it into the window; the theme reads the stored default as 5 (ThemeDefaults.h).
        float outside_margin = 7.5f;
        float opacity_notifications = 0.9f;      // 0.3..1 - Notifications.cpp's DrawToasts() GetUiOpacity(): multiplies each toast card's bg/border/accent/text alpha uniformly.
        // Issue #37: hue-only accent picker. Degrees, OKLCH hue (0..360,
        // wraps). Saturation/lightness (OKLCH C/L) are NOT user-tunable -
        // every accent token in Overlay/Palette.h keeps its own spec'd C/L
        // and only rotates hue, so no combination can produce a muddy or
        // blown-out accent. Default 218 reproduces the spec's own #36BDDD
        // family exactly (Palette.cpp's per-token OKLCH table). Read live by
        // Overlay/Chrome.cpp's EnsureLiveThemeLoaded() into
        // gamescope::palette::g_LiveTheme.flAccentHue, then
        // gamescope::palette::UpdateAccentFamily() regenerates every
        // kAccent* token from it - same live, no-restart pattern as every
        // other field in this block.
        float accent_hue = 218.0f;
        float background_blur = 1.0f;            // 0..1 - drives FrameInfo_t::blurRadius (via blurLayer0), linearly mapped onto 0..k_nMaxOverlayBlurRadius in SettingsOverlay.cpp (0 == no blur pass requested at all, not a minimum blur).
        float background_darkening = 0.8f;       // 0..1 - a native-compositor dim multiply on the game layer (FrameInfo_t::Layer_t::ctm on layers[0]), SettingsOverlay.cpp's GetDarkeningCtmBlob(). Composes with background_blur above (blur.h's gaussian_blur() applies this ctm on its final/vertical pass too, see that file's comment) - both default on now that they compose correctly, so a fresh install shows the design's intended look immediately.

        // Whether the brief startup announcement (animated "gamescope-ritz is
        // active" toast, with the Ctrl+Shift+O hint) plays on process start.
        // Process-level UI preference, same rules as fade_ms above - read
        // once by SettingsOverlay.cpp directly via LoadGlobal(), never via
        // ResolveEffective()/a per-game override. Default true so a fresh
        // install still gets the hint at least once per launch; the
        // Appearance tab's "Startup" group surfaces this as a checkbox
        // (PanelConfig.cpp's BuildAppearanceArea(), overlay.startup_announce
        // -- added 2026-09-07, this comment previously said "the General
        // tab", which is this same area's own former/legacy name, not a
        // second tab). The checkbox only affects the NEXT launch: the flag
        // is latched by EnsureStartupAnnounceConfigLoaded() before the Shell
        // (and so this row) can ever be opened.
        bool startup_announce_enabled = true;

        // Diagnostics area's "Silence warning": no startup toast and no rail dot for
        // its checks. Global (the host setup is per machine); default off.
        bool diagnostics_silence_warning = false;

        // Compatibility's "Block direct scanout": gamescope keeps a transparent 1x1
        // subsurface on top so a nested Wayland host cannot scan its window out.
        // Global (the host setup is per machine). UNSET (key absent) until the user
        // sets it or "Pick recommended settings" writes it: unset takes the
        // recommendation for the host desktop (Diagnostics_*, DiagnosticsLogic.h).
        std::optional<bool> diagnostics_block_scanout;

        // Compatibility's "Compress output images": lets the driver pick an AMD DCC
        // modifier for gamescope's output images under a nested Wayland host (Off
        // filters them out). Global (the GPU and host are per machine); read once at
        // startup, so a change applies on the next launch. UNSET (key absent) until
        // the user sets it or "Pick recommended settings" writes it: unset takes the
        // recommendation for the host desktop, written to nowhere.
        std::optional<bool> compress_output_images;

        // Steam overlay area's two global switches (superdoc/features/steam-overlay.md).
        // steam_overlay_control (default Off): the dummy-window route handles the Steam
        // overlay instead of the game; read once at startup, so a change applies on the
        // next launch. steam_overlay_enabled (default On, only meaningful while control
        // was on at launch): whether the dummy window runs; applies live.
        bool steam_overlay_control = false;
        bool steam_overlay_enabled = true;

        // Keyboard-control toggles for the overlay's own input capture (M2)
        // while it is open - see wlserver.cpp's wlserver_dispatch_key() and
        // SettingsOverlay.cpp's SettingsOverlay_IsCapturingKeyboard(). Also
        // process-level, same rules as fade_ms above.
        //
        // capture_all_keyboard_input: true (default, matches M2's shipped
        // behavior) means every keystroke goes to the overlay while it's
        // open, none reach the game. false lets keyboard input pass straight
        // through to the game even while the overlay is open (mouse capture
        // is unaffected either way) - useful for a controller/mouse-only
        // overlay workflow where the player wants to keep typing/using
        // hotkeys in the game itself. Ctrl+Shift+O still always works to
        // close the overlay regardless of this setting, since the hotkey
        // check runs before this gate (wlserver_process_hotkeys()).
        bool capture_all_keyboard_input = true;

        // keyboard_navigation_enabled: whether Tab/arrow-key ImGui keyboard
        // navigation of the overlay's own widgets is enabled while it holds
        // keyboard capture (ImGuiConfigFlags_NavEnableKeyboard). Purely an
        // ImGui-side flag - never changes what wlserver.cpp routes where, so
        // toggling it carries none of capture_all_keyboard_input's release-
        // routing risk.
        bool keyboard_navigation_enabled = true;

        // Profiles v2 (2026-09-06): the Profiles area's "Filter game
        // profiles" switch -- on hides other games' game profiles from the
        // list (general ones always show). A VIEW preference about this
        // screen, not a setting a game could want differently, which is why
        // it lives here in global.json with the other overlay preferences
        // rather than in a profile (where it could hide the very profile it
        // rode in on).
        bool profiles_filter_other_games = true;

        // Issue #35: per-panel window position/size, restored on next
        // launch - replaces the "remembered only for the life of the ImGui
        // context" behavior ImGuiCond_FirstUseEver alone gives (Chrome.h's
        // IsPanelOpen() comment). Process-level UI preference, same
        // "global.json only, never profile/per-game" rule as every other
        // field in this struct - a window's screen position is about the
        // player's physical display setup, not the game running. Keyed by
        // a stable string (see PanelGeometry's own comment above); an entry
        // for a panel key this build no longer recognizes parses into the
        // map same as any other and is simply never looked up by
        // Chrome.cpp, not treated as a schema error - so one stale/renamed
        // key never costs the other panels their saved geometry. A panel
        // with no entry here (fresh install, or never moved/resized) falls
        // back to Chrome.cpp's TiledDefaultPos()/measured opening size,
        // unchanged from #34's own default-placement behavior.
        std::map<std::string, PanelGeometry> panel_geometry;

        // system_monitor_tab (which System Monitor sub-tab -- "modules" or
        // "statistics" -- was selected) was removed 2026-09-03 along with
        // the Statistics tab itself and the perf-stats modules it gated
        // collection for (superdoc/meta/TERMINOLOGY.md's "profiler" entry).
        // Nothing reads it any more; an old config's leftover key is simply
        // never looked up, same precedent as dock_scale/opacity_background's
        // own removal.

        // ---- Cursor tab -- Overlay/PanelCursor.{h,cpp} --------------------
        // Controls for the pointer the overlay draws for itself while it is
        // open (Overlay/CursorArt.cpp -- a triangle silhouette, outline over
        // a solid inlay). Process-level UI preference, same "global.json
        // only" rule as every other field in this struct: what the cursor
        // looks like is about the player's own overlay, not any one game.
        //
        // Every default below reproduces CursorArt.cpp's own compiled-in
        // look exactly, so nothing changes for anyone until they open this
        // tab and touch a control -- except cursor_scale, whose default was
        // moved to 0.8 at the user's request (2026-08-29); anyone who had
        // already set their own value keeps it, only the out-of-the-box size
        // changed. Read every draw by CursorArt_Draw() via PanelCursor.h's
        // GetCursorAppearance() accessor.
        // Pointer shape: "default" (the classic triangle) or "pointy" (a slimmer
        // arrow with a notch, 2026-11-08). Unknown strings load as "default".
        // A pointer shape that cursor_style's two values cannot name; empty = use
        // cursor_style. Its own key, because an older build reads an unknown
        // cursor_style as "default" and saves that.
        std::string cursor_shape;
        std::string cursor_style = "default";
        float cursor_scale = 0.8f;          // 0.5..3.0 -- multiplies CursorArt.cpp's whole silhouette (its kTipX/kFootY/kWingX geometry), same meaning as CursorArt_Draw()'s flScale parameter today. Default is 0.8, not 1.0 -- see comment above.
        float cursor_outline_width = 2.0f;  // 1.0..6.0 px -- stroke width before the scale above is applied; matches CursorArt.cpp's kOutlineWidth constant.
        // Unset (default) = the outline follows the live accent hue, exactly
        // like today (CursorArt_AccentRgb()); set = a fixed 0xRRGGBB colour
        // instead. Same nullable "follow app theme vs. explicit override"
        // shape as FpsDisplaySettings::color_fps/cpu/gpu/media above.
        std::optional<int> cursor_outline_color;
        int cursor_inlay_color = 0x000000;  // 0xRRGGBB -- the solid fill inside the outline. Default matches CursorArt.cpp's hardcoded black inlay; always explicit, there is no "follow accent" mode for this one.

        // Off (default): unchanged behaviour -- gamescope never touches the
        // game-side cursor, exactly as upstream, and this pointer is only
        // ever drawn by the settings overlay while it's open. On: this
        // pointer (same geometry, same scale/outline/colour fields above)
        // also becomes the game's fallback cursor (steamcompmgr.cpp's
        // SetDefaultCursorImage()) -- what's shown on the root window
        // whenever no client window has defined its own, in both nested and
        // embedded mode, grabbed or not. Nobody's setup changes until they
        // opt in. See superdoc/features/cursor-pipeline.md.
        bool cursor_everywhere = false;

        // Off (default): unchanged behaviour -- MouseCursor::getTexture()
        // (steamcompmgr.cpp), the LIVE compositing path, keeps reading
        // XFixesGetCursorImage() every repaint and composites whatever the
        // current X11 cursor actually is, exactly as upstream. On:
        // substitutes this pointer for that live image on every repaint
        // instead, but only once getTexture() has already proven the
        // client didn't hide its cursor -- a game that hid its cursor
        // (any first-person game during locked-pointer gameplay) still
        // gets no cursor; this can never resurrect one. A SEPARATE opt-in
        // from cursor_everywhere above, never folded into it: unlike that
        // root-only fallback, this also hides a cursor the game itself
        // meaningfully sets (an RTS's unit-select arrow), so nobody's
        // setup changes until they opt in to this specifically. Does
        // nothing while the pointer is locked -- there is no cursor layer
        // at all then, for any compositor. See
        // superdoc/features/cursor-pipeline.md.
        bool cursor_override_game = false;

        // ---- Keybinds -- src/Keybinds.{h,cpp}, area `setup.keybinds` -------
        // (2026-09-08.) This fork's own compositor hotkeys, as data: action id
        // ("shell", "shell_alt", "launcher") -> the chord string that action
        // is bound to ("RShift", "Ctrl+Shift+O", "LCtrl+RShift").
        //
        // ONLY THE ACTIONS THAT DIFFER from their compiled-in default appear
        // here, so a fresh config carries no keybind keys at all and behaves
        // exactly as every build before this one did -- and clearing a row
        // (which removes its key) is what "reset to the default" means. That
        // is deliberately the same nullable shape fade_ms and
        // cursor_outline_color use for "unset means follow the built-in",
        // expressed as absence-from-a-map rather than std::optional because
        // the set of actions is open: an action added later must not need a
        // schema change, and an entry for an action this build no longer has
        // is simply never looked up -- the same graceful path
        // panel_geometry's own comment describes.
        //
        // GLOBAL, LIKE EVERY OTHER FIELD IN THIS STRUCT, and for that same
        // reason (superdoc/features/profiles.md): which key opens your
        // settings is a fact about the player's keyboard, not about the game.
        // A per-profile keybind would also mean the chord that opens the
        // settings changed when you launched a different game -- i.e. the one
        // control you need in order to fix it would move on its own.
        std::map<std::string, std::string> keybinds;
    };

    // Toast notification system (this fork's own addition, see
    // Overlay/Notifications.h and DECISIONS.md #25). Unlike OverlaySettings
    // above, this is a normal per-layer field carried by every profile,
    // exactly like FpsDisplaySettings::enabled, so a game with its own
    // profile can mute toasts for itself without affecting any other.
    struct NotificationSettings
    {
        bool muted = false;

    };

    // The System tab (Overlay/PanelSystem.cpp, area `system.general`;
    // requests-2026-09-05 item 5). A normal per-layer section, like
    // NotificationSettings above.
    struct SystemSettings
    {
        // Mirrors the runtime flag gamescope::g_bClipboardSyncEnabled
        // (Clipboard/ClipboardSync.h), which is what the nested backends
        // actually read. PanelSystem.cpp seeds the flag from this on load
        // and writes both on every change, so the switch survives a
        // restart. Default true: sync is opt-out, matching the feature's
        // behaviour before the switch existed.
        bool clipboard_sync = true;

        // "Caps Lock behavior": "normal", "sync" (follow the host desktop's
        // Caps Lock) or "disabled" (the key reaches games, never locks).
        // See CapsLock.h and superdoc/features/caps-lock.md.
        std::string caps_lock = "normal";
    };

    // The per-layer settings shape: what a profile file carries
    // (profiles/<Name>.json). `overlay` is the one exception -- process-level,
    // stored in global.json only (see OverlaySettings above); it is carried
    // here so the resolved struct a panel holds is complete, but no profile
    // write ever serialises it and no profile read ever fills it.
    //
    // Profiles v2 (2026-09-06, superdoc/planning/profiles-concept.md): the
    // former session fields (last_applied_profile / active_profile /
    // auto_save_profile) and the per-game `audio` section are gone. A
    // profile IS the settings being edited, so there is nothing to "apply",
    // nothing to fan out to, and no provenance to remember; the one per-game
    // fact that is not a setting (which PipeWire stream is this game) moved
    // to GameAssignment::audio_node below.
    struct Settings
    {
        GamescopeSettings gamescope;
        FpsDisplaySettings fps_display;
        CrosshairSettings crosshair;
        ZoomSettings zoom;
        AutoclickerSettings autoclicker;
        NullBindsSettings null_binds;
        FrameGenSettings framegen;
        MotionBlurSettings motion_blur;
        LagBufferSettings lag_buffer;
        AudioSettings audio;
        ReshadeSettings reshade;
        OverlaySettings overlay;
        NotificationSettings notifications;
        SystemSettings system;

        // Set only by ResolvedSettings(): owns the snapshot of the sections this
        // copy was loaded from (opaque; ConfigManager.cpp knows the type), so
        // the routed write can tell its edits from its stale leaves and the
        // snapshot cannot be evicted while a panel still holds the copy. Not a
        // setting; never saved. See CallerEditMerge.
        std::shared_ptr<const void> loaded_from;
    };

    // ---- Profiles v2: the file-level metadata -------------------------------

    // Two kinds, no chains: a GENERAL profile stands alone; a GAME profile is
    // bound to one app id and may inherit from exactly one general profile.
    // `Why two levels:` the user's model is "a base setup, tweaked per game";
    // a game inheriting from another game's profile was never asked for and
    // would make "where does this value come from" a walk instead of a
    // glance.
    enum class ProfileKind
    {
        General,
        Game,
    };

    // The top-level keys of a profile file beside the settings sections.
    struct ProfileMeta
    {
        // The file name without ".json"; always exactly what
        // SanitizeProfileName() returns for itself.
        std::string name;
        ProfileKind kind = ProfileKind::General;
        // Game profiles only: the app id this profile belongs to, and a
        // display name for it ("[Game] Rust" in the list) captured from the
        // running game the first time one is seen, so the list can show it
        // while the game is not running.
        std::string app_id;
        std::string game_name;
        // Game profiles only: the general profile this one inherits from, or
        // empty for a standalone game profile. An inheriting profile's file
        // stores only the keys whose value differs from the parent's
        // (ConfigManager.cpp's SparseDiff); everything else follows the
        // parent live.
        std::string inherits;
    };

    // True Sens, the GLOBAL half (global.json top-level `true_sens`): the DPI of
    // the player's mouse and the two recorded "true sensitivities", each a hand
    // distance per 360 degrees in INCHES (counts / DPI), 0 = not recorded. Kept
    // as a distance so a DPI change needs no new recording.
    struct TrueSensGlobal
    {
        int dpi = 800;
        float low_inches = 0.0f;
        float high_inches = 0.0f;
    };

    // True Sens, the per-game half (`profiles.games.<key>.true_sens`).
    struct GameTrueSens
    {
        bool enabled = false;
        // Mouse counts per 360 degrees at the game's in-game setting, measured
        // with the multiplier off; 0 = not recorded.
        float counts_360 = 0.0f;
        // Which true sensitivity this game uses: "low" | "high".
        std::string profile = "low";
        // The in-game value the game is set to NOW (typed by the player); 0 = unset.
        float ingame_sens = 0.0f;
        // The in-game value the game was set to when counts_360 was recorded; 0 = unknown.
        float recorded_sens = 0.0f;

        // Every field at its default: the entry says nothing and is not written.
        bool IsDefault() const
        {
            return !enabled && counts_360 == 0.0f && profile == "low" && ingame_sens == 0.0f && recorded_sens == 0.0f;
        }
    };

    // One game's entry in global.json's `profiles.games` map.
    struct GameAssignment
    {
        // The profile this game last selected in the list; "" means "never
        // chose" and the game uses `Default` (`last_general` only serves sessions without an app id).
        std::string selected;
        // Was AudioSettings::manual_node_binary (M5, DECISIONS.md #22/#23):
        // the PipeWire stream's application.process.binary this game's
        // volume control targets when automatic detection picks wrong.
        // Empty means automatic. Lives here, not in a profile, because it
        // names one game's process -- in a profile shared by two games it
        // would point one game's volume control at the other's process.
        std::string audio_node;
        // The Mixer's "Game volume" on the capture sink (2026-10-10), in the
        // Mixer's DISPLAY curve (1.0 = unity, the value Capture::SetVolume()
        // takes, NOT a raw linear gain), clamped to 0..1.5 on load and write;
        // absent = 1.0. Per GAME, not per profile, for the same reason as
        // audio_node: two games can share one profile and still need their own
        // level. Keyed by ChooseGameVolumeKey() (AppId.h), so a non-Steam game
        // with no app id is keyed by its executable's basename -- an entry that
        // exists only for this value and has no `selected`, which every
        // profile-assignment lookup treats as "never chose". Saved only when the
        // user moves the slider; mute is deliberately not saved.
        float game_volume = 1.0f;
        // True Sens' per-game values (src/Overlay/TrueSens.h, superdoc/features/
        // true-sens.md), JSON `true_sens`. Per GAME, not per profile: a game's
        // counts-per-turn belongs to the game, and these never travel with a
        // profile file, a settings export or profile inheritance.
        GameTrueSens true_sens;
    };

    // global.json's `profiles` object: the pointers. Assignments are
    // pointers, never copies -- switching one changes nothing inside any
    // profile.
    struct ProfileAssignments
    {
        // The general profile most recently selected anywhere. A game seen
        // for the first time starts on it.
        std::string last_general;
        std::map<std::string, GameAssignment> games;
        // True Sens' global values; serialised as global.json's top-level
        // `true_sens`, not under `profiles`.
        TrueSensGlobal true_sens;
    };
}
