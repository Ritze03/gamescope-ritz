// Shared color tokens for the settings overlay's chrome (Chrome.cpp) and
// widget drawing (Widgets.cpp), plus anything else that needs "the accent"
// or one of its derived tones (FpsDisplay.cpp).
//
// Source: superdoc/planning/ui-mockup-precise-spec.md §1 ("Color tokens
// (canonical)") -- every hex value below is that file's own oklch-derived,
// pixel-sampling-verified sRGB conversion, copied here once so every caller
// references the same numbers instead of re-deriving/re-typing them (the
// prior state of this codebase had the accent hex baked separately into
// Widgets.cpp and Chrome.cpp, which is exactly how it drifted to the wrong
// value -- see the spec's gap list item 1).
//
// Internal-only header (not part of the widgets::/chrome:: public API
// surface) -- included only by .cpp files that already pull in imgui.h.
#pragma once

#include "imgui.h"

namespace gamescope::palette
{
	// ---- Accent family (oklch(L C 218) per-token, hue is live -- issue #37)
	// §1's table gives each token's own OKLCH L/C at the spec's hue (218);
	// only the hue is ever user-tunable (LiveTheme::flAccentHue below), L/C
	// stay exactly as spec'd so a hue change can't wash a token out or blow
	// it out. These used to be `constexpr` (baked for hue 218 only); they are
	// now regular globals, recomputed by UpdateAccentFamily() every time the
	// hue changes (once at process start from Chrome.cpp's
	// EnsureLiveThemeLoaded(), and again on every General-tab hue-slider
	// edit) -- every existing call site (Widgets.cpp, Chrome.cpp,
	// FpsDisplay.cpp, Notifications.cpp) keeps reading these as plain values,
	// completely unchanged. Defined in Palette.cpp, alongside the OKLCH->sRGB
	// conversion and the per-token L/C table.
	extern ImU32 kAccent;        // oklch(.74 .12 h) -- status dot, slider fill lo-end, active borders, dock top-edge base
	extern ImU32 kAccentEdge;    // oklch(.8  .12 h) -- dock active 2px top edge
	extern ImU32 kAccentGradHi;  // oklch(.78 .12 h) -- slider fill gradient end (right/handle end)
	extern ImU32 kAccentValue;   // oklch(.84 .10 h) -- numeric value readouts
	extern ImU32 kAccentText;    // oklch(.82 .10 h) -- chip text, link-style labels
	extern ImU32 kAccentSegText; // oklch(.9  .07 h) -- active segmented-control label
	extern ImU32 kAccentKnob;    // oklch(.86 .08 h) -- toggle knob, checkbox inner mark
	extern ImU32 kAccentIcon;    // oklch(.88 .07 h) -- active dock icon strokes
	extern ImU32 kAccentHandle;  // oklch(.9  .05 h) -- slider handle fill
	extern ImU32 kAccentLinkDim; // oklch(.8  .10 h) -- footer action text ("live", title-bar meta)

	// One OKLCH color (Oklab-based, D65), converted to a packed sRGB ImU32 at
	// the given alpha -- the same conversion the spec's own hex values were
	// derived from (superdoc/planning/ui-mockup-precise-spec.md §1). Exposed
	// (not Palette.cpp-local) so PanelConfig.cpp's hue slider can render a
	// live hue-ring/gradient preview using the exact same math the accent
	// family itself uses, rather than an approximate HSV gradient that would
	// visibly disagree with the real accent at some hues.
	ImU32 OklchToImU32( float flL, float flC, float flHueDegrees, float flAlpha = 1.0f );

	// The exact inverse of the above, ignoring alpha. Added for E2's Colour
	// override composite (SPEC §4.4): that control edits L, C and H, but the
	// config format it is bound to is, and stays, a packed sRGB integer --
	// so the round trip has to happen somewhere, and it belongs next to the
	// forward conversion rather than in a panel.
	//
	// NOT round-trip-exact in general, and deliberately not pretending to
	// be: OklchToImU32() CLAMPS out-of-gamut channels (see its own comment),
	// so any OKLCH triple outside sRGB maps to a colour whose inverse is a
	// different triple. Inside the gamut it round-trips to within the 8-bit
	// quantisation the packed format imposes anyway, which is what the
	// control needs -- the stored integer, not the triple, is the value of
	// record.
	void ImU32ToOklch( ImU32 col, float *pflL, float *pflC, float *pflHueDegrees );

	// Recomputes every kAccent* token above from LiveTheme::flAccentHue --
	// call after changing that field. Idempotent; cheap enough (10 OKLCH
	// conversions) to call on every hue-slider edit, same as every other
	// General-tab control's "write straight into g_LiveTheme on every edit"
	// pattern.
	void UpdateAccentFamily();

	// ---- Neutrals (alpha layers -- alpha is load-bearing) -----------------
	constexpr ImU32 kSurfaceRgb    = IM_COL32( 0x09, 0x0A, 0x0C, 255 ); // window/panel/dock base color, .88/.86 alpha applied by callers
	constexpr ImU32 kTextRgb       = IM_COL32( 0xEF, 0xF5, 0xFB, 255 ); // near-white text base

	// Accent at an arbitrary alpha (0-1), as ImU32 -- covers the many
	// alpha steps §1 lists (.13 dock fill, .16 chip fill, .2 checkbox
	// fill, .24 active segment fill, .3 toggle track, .42 focused border,
	// .5 dock active border, .6 active segment border, .65 toggle border,
	// .8 active-group left edge / handle glow) without a named constant
	// per step. No longer `constexpr` (issue #37): the base RGB is now
	// hue-live, tracking kAccent's own bytes (kept in sync by
	// UpdateAccentFamily() below, not recomputed per call).
	ImU32 Accent( float flAlpha );

	constexpr ImU32 White( float flAlpha )
	{
		return IM_COL32( 255, 255, 255, (int)( flAlpha * 255.0f + 0.5f ) );
	}

	// kTextRgb at an arbitrary alpha -- the near-white text base (§1: "text
	// tints ... implement as one base #EFF5FB").
	constexpr ImU32 Text( float flAlpha )
	{
		return IM_COL32( 0xEF, 0xF5, 0xFB, (int)( flAlpha * 255.0f + 0.5f ) );
	}

	constexpr ImU32 Black( float flAlpha )
	{
		return IM_COL32( 0, 0, 0, (int)( flAlpha * 255.0f + 0.5f ) );
	}

	// ---- Low-alpha "dark grey" text/rail tier (issue #62) -------------------
	// Three complaints in a row have landed on the same shape: some near-
	// white element sits at the original spec's own meta/rail alpha (§1's
	// 9-36% band) and reads as too dark to comfortably see against the
	// panel's dark surface -- #44's dock hint, an earlier bottom-bar hint,
	// and now the slider's own scale-marks/rail. Each prior fix bumped one
	// call site's own alpha literal by hand (see #44's own commit), which
	// fixes that one site and leaves the next occurrence exactly where it
	// was -- the third instance of the same report. Named centrally here
	// instead, so a call site reads "the readable dark-grey tier" once and
	// any future brightness tweak is one edit, not a hunt through every
	// panel's own literals.
	//
	// Deliberately NOT a change to White()/Text() themselves: those still
	// mean exactly what their alpha argument says, and plenty of *other*
	// low-alpha uses (group-block fills at 2-3%, hairline borders at 6-10%,
	// disabled-state dimming at 30-45%) are low on purpose, not a
	// readability bug -- blanket-brightening the whole White()/Text() range
	// would wash those out along with fixing the actual complaint. Only the
	// specific tiers named below move.
	constexpr float kRailAlpha     = 0.16f; // was 0.09 (old spec §7 "track #FFFFFF @ 9%") -- slider track/rail, White()
	constexpr float kMarkAlpha     = 0.38f; // was 0.26 (old spec §7 "meta-faint 26%") -- slider min/max scale marks, White()
	constexpr float kMetaTextAlpha = 0.44f; // was 0.34 (old spec §1 "meta 30-36%") -- read-only system-measured text (ReadoutStrip), White()

	// surface (§1: rgba(9,10,12,.88)) as an ImVec4, for ImGuiStyle.Colors[]
	// slots that want a float color rather than a packed ImU32.
	inline ImVec4 SurfaceVec4( float flAlpha = 0.88f )
	{
		return ImVec4( 0x09 / 255.0f, 0x0A / 255.0f, 0x0C / 255.0f, flAlpha );
	}

	// Any packed ImU32 as an ImVec4, optionally overriding its alpha -- for
	// ImGuiStyle.Colors[]/PushStyleColor() slots that want a float color.
	inline ImVec4 ToVec4( ImU32 col, float flAlphaOverride = -1.0f )
	{
		ImVec4 v = ImGui::ColorConvertU32ToFloat4( col );
		if ( flAlphaOverride >= 0.0f )
			v.w = flAlphaOverride;
		return v;
	}

	// ---- Live-tunable overlay theme (window-chrome overhaul's General tab,
	// Config/ConfigSchema.h's OverlaySettings) -------------------------------
	// Everything else in this header is a compile-time constant matching the
	// spec exactly; these are the exception -- General-tab settings that
	// must take effect the instant the user moves a slider, with no restart
	// (the task's own requirement). Chrome.cpp is the sole owner: its
	// EnsureLiveThemeLoaded() seeds this once from global.json at first use,
	// and the Appearance area writes straight into it on every edit --
	// every other reader only ever reads. Defined in Palette.cpp.
	struct LiveTheme
	{
		// flDockScale was removed 2026-08-24 with OverlaySettings::dock_scale
		// itself -- P5 deleted the dock, so nothing read it any more.
		float flDisplayScale       = 1.0f;  // OverlaySettings::display_scale, the user's own factor -- see ConfigSchema.h's ceiling note
		float flAutoScale          = 1.0f;  // ui::AutoScaleFor( output ), see UpdateOutputSize()
		// flWindowAlphaFocused/Unfocused and flDockAlpha were removed
		// 2026-09-06 (requests-2026-09-06.md item 2) along with
		// OverlaySettings::opacity_windows_focused/unfocused/opacity_dock --
		// all three were written on every Appearance edit and never read by
		// anything, the same dead-field shape as flDockScale above.
		// flWindowOpacity replaces them: the E2 shell (Shell.cpp) is the
		// one real reader now, via WindowOpacity() below.
		float flWindowOpacity      = 0.94f; // OverlaySettings::window_opacity
		float flOutsideMargin      = 5.0f;  // OverlaySettings::outside_margin, percent per side; Shell.cpp turns it into the slab fraction
		float flDarkening          = 0.8f;  // what the backdrop does now (g_BackgroundLiveTheme); Shell.cpp keeps it here for Colors.cpp
		// OverlaySettings::accent_hue, degrees, OKLCH hue -- issue #37.
		// Default 218 reproduces today's #36BDDD family exactly (see
		// Palette.cpp's per-token L/C table). Setting this alone does
		// nothing to the drawn colors on its own -- always follow with
		// UpdateAccentFamily() (PanelConfig.cpp's DrawGeneralTab() and
		// EnsureThemeLoaded() below does) so kAccent* actually
		// picks up the new hue.
		float flAccentHue         = 218.0f;
	};
	extern LiveTheme g_LiveTheme;

	// Issue #23 half two: the effective control-geometry scale factor --
	// OverlaySettings::display_scale (0.5..2.0, ConfigSchema.h), read fresh
	// every call rather than cached, same live-tunable contract as every
	// other g_LiveTheme field. Widgets.cpp multiplies its own baseline pixel
	// constants by this -- display_scale used to
	// drive ImGuiIO::FontGlobalScale (and the font atlas rebuild, #38) only;
	// this closes the gap #24 found, where every hand-drawn widget/chrome
	// pixel constant ignored it outright while text scaled around them.
	//
	// Since 2026-12-24 it is the PRODUCT of that setting and the automatic
	// factor from the output size.
	inline float DisplayScale() { return g_LiveTheme.flDisplayScale * g_LiveTheme.flAutoScale; }

	// The automatic factor alone: for what follows the output but not the UI
	// scale setting (the launch announcement, the toasts).
	inline float AutoScale() { return g_LiveTheme.flAutoScale; }

	// Once per composited frame, before anything reads the scale; two integer
	// compares when the size did not change. Returns true while a new size is
	// still being waited out (the caller then keeps frames coming).
	bool UpdateOutputSize( unsigned int uWidth, unsigned int uHeight, unsigned long long ulNowNanos );

	// The output size is known and has stood still (ui::ScaleSettler).
	bool OutputSizeSettled();

	// OverlaySettings::window_opacity (0.3..1), read fresh every call like
	// DisplayScale() above. Shell.cpp sets this as the FINAL drawn alpha of
	// the slab's own background fill and the Inspector's fill, via Colors.h's
	// WithAlpha() (replaces the alpha channel outright, never touches RGB or
	// text drawn on top). Not Dim() any more -- Dim() would scale Role::
	// Surface/Role::SurfaceInspector's own baked-in ~88% alpha, leaving 1.0
	// still translucent (requests-2026-09-07 item 9). Named for what it
	// does, not the field it mirrors 1:1, since nothing else in this header
	// follows the "fl + FieldName" pattern DisplayScale() itself breaks
	// from too.
	inline float WindowOpacity() { return g_LiveTheme.flWindowOpacity; }
	inline float BackgroundDarkening() { return g_LiveTheme.flDarkening; }

	// Loads the overlay's process-level theme (display_scale, accent hue,
	// opacities) out of global.json into g_LiveTheme, exactly once per
	// process. Idempotent and free after the first call. The shell calls it
	// once per frame; see Palette.cpp for why it is a lazy one-shot and not
	// startup code.
	void EnsureThemeLoaded();
}
