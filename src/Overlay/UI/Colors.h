// E2 colour roles -- SPEC.md §7.1's table, as an enum and one lookup.
//
// Split from Tokens.h because these are the only tokens that need imgui.h and
// Overlay/Palette.h (the accent family is hue-live and recomputed by
// palette::UpdateAccentFamily()). Tokens.h stays free of both so the geometry
// arithmetic is unit-testable on its own.
//
// SPEC §7.7's accent budget is why this is an enum and not a palette of free
// colours: "Accent is spent on state and nothing else". A role names the JOB,
// so a call site asks for `Role::TextLabel`, never for "white at 68%", and a
// contrast fix is one edit here rather than a hunt through every panel's own
// alpha literals -- which is exactly the failure mode issue #62 recorded.
//
// Every alpha below is SPEC §7.3's measured value. The three of direction B's
// own values that FAIL the contrast floor are recorded in SPEC §7.3 so nobody
// re-introduces them; they do not appear here at all.
#pragma once

#include "imgui.h"

namespace gamescope::ui
{
	enum class Role : unsigned char
	{
		// Grounds
		Surface,          // the window; its alpha is window_opacity
		SurfaceRail,      // nothing: the rail lies on the window
		SurfaceInspector, // = Card
		SurfaceRaised,    // = Field1
		Card,             // every card, the right column too
		Field1,           // option groups, search field, tiles, hovered rows
		Field2,           // buttons and dropdowns at rest
		Field3,           // ... hovered
		FieldPress,       // ... pressed
		Popup,            // SOLID: dropdowns, dialogs, the right column as a drawer
		Palette,          // SOLID: search
		Tip,              // SOLID: explanations on hover
		PaneGround,       // SOLID: ground of every drawing
		PanePlate,        // label on the live picture

		// Lines
		Rim,              // the 1 px outline of window, cards, floating things. The only outline there is
		Line,             // between two rows
		LineRegion,       // = Line
		LineControl,      // tick boxes, radio dots
		TrackOff,         // slider and meter track

		// Text
		TextPrimary,      // names, labels, values
		TextLabel,        // = TextPrimary
		TextBody,         // help, one-line explanations, read-only values
		TextSegInactive,  // = TextBody
		TextStepGlyph,    // = TextBody
		TextMeta,         // config keys, chevrons
		TextKnobOff,      // switch knob, off
		OnPane,           // text on drawings
		OnPane2,
		OnPane3,

		// Accent
		AccentBase,       // switch on, slider fill, dots, links, the heart of a lit icon
		AccentHi,         // hover and drag of what is AccentBase
		AccentValue,      // = AccentBase
		AccentText,       // = AccentBase
		AccentIcon,       // = AccentBase
		AccentGradHi,     // = AccentBase
		AccentSeg,        // GROUND of the chosen option; its text is TextPrimary
		Ink,              // text and marks on AccentBase and on the delay colours
		AccentKnob,       // = Ink
		AccentHandle,     // slider knob: white
		Selection,        // selected row, chosen line of a list, tile
		SelectionHover,
		SelectionRail,    // the open area in the rail
		IconBlock,        // the block in the program's icon

		// The delay: one colour per cause, the same everywhere
		DelayWait,
		DelayDraw,
		DelayEarly,       // the head start
		DelayHost,        // the desktop after us: neutral
		DelayFrameGen,
		DelayMotionBlur,
		DelaySaved,

		// Fixed
		Ok,
		Warn,
		WarnText,
		Danger,
		DangerText,

		Count,
	};

	// The role, packed. Accent roles track palette::UpdateAccentFamily(), so
	// one hue change repaints everything -- the same "no accent literal" rule
	// index.html enforces on itself.
	ImU32 Col( Role eRole );

	// Everything derives from the one accent hue. These three are the rules behind the table.
	float SurfaceHue( float flAccentHue );    // where the dark surfaces lean to
	float SurfaceTint( float flSurfaceHue );  // 1, down to .5 around yellow
	float AccentChroma( float flAccentHue );

	// The accent at an arbitrary alpha, for the fills SPEC.md states as a
	// percentage of the accent rather than as a named token (switch track 30%,
	// segment fill 24%, bank fill 22%, verb fill 16%, selected row 8%).
	ImU32 Accent( float flAlpha );

	// SPEC §3.13: a disabled row draws at 0.55, not E's 0.34 -- 3.27:1 rather
	// than an unreadable 2.6:1. Applied to a colour, not pushed as a style.
	ImU32 Dim( ImU32 col, float flFactor = 0.55f );

	// SPEC §3.13 again, and the reason it is HERE rather than at each call
	// site: "row x 0.55" means the WHOLE row -- its label, its value AND its
	// control. The control atoms paint straight onto the draw list with token
	// colours (Controls.cpp), so ImGui's own BeginDisabled() alpha never
	// reaches them; dimming them one atom at a time would mean every atom
	// growing a `bool bDisabled` parameter, and the first atom that forgot it
	// would be a control that greys everywhere except where it matters.
	//
	// Instead the factor lives under Col()/Accent() -- the two functions every
	// pixel in the kit already goes through -- so an atom cannot opt out and a
	// new atom is dimmed correctly before it is written. This is the same
	// "one edit here rather than a hunt through every panel's alpha literals"
	// property the header comment above claims for Role itself.
	//
	// Sets the FINAL alpha to flAlpha (0..1 of 255), replacing whatever alpha
	// `col` already carried rather than scaling it -- the opposite contract
	// from Dim() above. window_opacity needs this, not Dim(): Role::Surface's
	// own literal is baked at 88% alpha (its designed glass look), so
	// Dim( Col( Role::Surface ), 1.0f ) used to return 88%-alpha, not opaque
	// -- "transparency at 1.0" was still transparent (requests-2026-09-07
	// item 9). WithAlpha( Col( Role::Surface ), 1.0f ) returns the surface's
	// RGB at alpha 255, exactly the theme colour, no residual blend.
	ImU32 WithAlpha( ImU32 col, float flAlpha );

	// Scoped, so it cannot leak into the next row.
	class ScopedDim
	{
	public:
		explicit ScopedDim( bool bDim, float flFactor = 0.55f );
		~ScopedDim();
		ScopedDim( const ScopedDim & ) = delete;
		ScopedDim &operator=( const ScopedDim & ) = delete;

	private:
		float m_flPrev;
	};

	// The inverse of ScopedDim: forces the dim factor back to 1.0 for its
	// duration regardless of how many ScopedDims are already nested (a
	// disabled Param inside a disabled Entry, say), restoring whatever it
	// was on exit. For the launch-option lock tag (Shell.cpp's
	// DrawLaunchLockTag()): the warning has to stay legible on a 0.55-alpha
	// row -- it is explaining WHY the row is dim, so it must not itself
	// fade into the thing it is explaining.
	class ScopedUndim
	{
	public:
		ScopedUndim();
		~ScopedUndim();
		ScopedUndim( const ScopedUndim & ) = delete;
		ScopedUndim &operator=( const ScopedUndim & ) = delete;

	private:
		float m_flPrev;
	};
}
