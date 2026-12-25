// Colors.h -- the colour roles. A role names the job, so a call site never says "white at 76 %" and a
// contrast fix is one edit in Colors.cpp. Everything follows from the one accent hue, which can change
// while the menu is open; the accent itself is for state and nothing else.
#pragma once

#include "imgui.h"

namespace gamescope::ui
{
	enum class Role : unsigned char
	{
		// Grounds
		Surface,          // the window; its alpha is window_opacity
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
		LineControl,      // tick boxes, radio dots
		TrackOff,         // slider and meter track

		// Text
		TextPrimary,      // names, labels, values
		TextBody,         // help, one-line explanations, read-only values
		TextMeta,         // config keys, chevrons
		TextKnobOff,      // switch knob, off
		OnPane,           // text on drawings
		OnPane2,
		OnPane3,

		// Accent
		AccentBase,       // switch on, slider fill, dots, links, the heart of a lit icon
		AccentHi,         // hover and drag of what is AccentBase
		AccentText,       // = AccentBase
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
		Warn,
		WarnText,
		Danger,
		DangerText,

		Count,
	};

	ImU32 Col( Role eRole );

	// Everything derives from the one accent hue. These three are the rules behind the table.
	float SurfaceHue( float flAccentHue );    // where the dark surfaces lean to
	float SurfaceTint( float flSurfaceHue );  // 1, down to .5 around yellow
	float AccentChroma( float flAccentHue );

	// The accent at any opacity, for fills.
	ImU32 Accent( float flAlpha );

	// A row that cannot be used: x0.55 on all of it.
	ImU32 Dim( ImU32 col, float flFactor = 0.55f );

	// Sets the alpha (0..1), where Dim() scales it: the window's opacity needs this one, because the
	// role's colour already carries an alpha.
	ImU32 WithAlpha( ImU32 col, float flAlpha );

	// For what lies directly on the game (a shadow, a notification): the compositor blends the menu's
	// layer in linear light, where a half see-through black hides far less of a bright picture than it
	// was drawn for. These give the opacity that LOOKS like the given one there.
	float OverGame( float flBlackAlpha );
	ImU32 OverGame( ImU32 col );
}
