// E2 design tokens -- the geometry, spacing and type half.
//
// Source of truth: superdoc/planning/redesign/round-2/e2-inspector-plus/SPEC.md
// (§2.5 spacing, §3.0 the one control height, §7.6 type roles) and its
// companion mockup index.html, whose `:root` block is the same table in CSS
// custom properties. Where the two disagree the mockup wins, per the design
// brief; every such call is recorded in a comment at the value.
//
// Two rules this header exists to enforce:
//
//   1. NO MAGIC NUMBERS AT CALL SITES. A number that means the same thing in
//      two places is one token here. Nothing in UI/ may spell a pixel value
//      inline; Lane.cpp, Row.cpp and Controls.cpp read everything from below.
//
//   2. A DERIVED VALUE IS DERIVED, NOT RESTATED. Where SPEC.md prints both a
//      quantity and its derivation (the switch knob is `swH - 4`, its travel
//      is `swW - swK - 4`), only the derivation appears here. That is the
//      same discipline the slider handle uses at the other end of the kit
//      (Controls.cpp's SliderTrack()): one variable, never two kept in step.
//
// Deliberately free of imgui.h and of Overlay/Palette.h, so the pure
// arithmetic built on it (Lane.cpp) is unit-testable without an ImGui context
// or the overlay's live-theme globals. Colour roles -- which do need both --
// live next door in UI/Colors.h.
#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gamescope::ui
{
	// ---- display_scale ----------------------------------------------------
	// The kit reads the user's OverlaySettings::display_scale through this one
	// accessor rather than calling gamescope::palette::DisplayScale() from
	// every file.
	//
	// Why the indirection: palette::DisplayScale() reads palette::g_LiveTheme,
	// which is *defined in Chrome.cpp*. Binding the kit to it directly would
	// drag the whole legacy chrome translation unit into anything that wants a
	// row height -- including the unit tests. The shell (P2) pushes the live
	// value in once per frame with SetScale(); everything downstream reads
	// Scale(). One reader of display_scale in the whole kit, and a scale a test
	// can set.
	void  SetScale( float flScale );
	float Scale();

	// Base units -> physical pixels. "Base" means px at display_scale 1.0,
	// which is the unit SPEC.md and index.html are both authored in.
	inline float Px( float flBase ) { return flBase * Scale(); }

	// SPEC §8.3: "Every hairline is max(1, floor(1 x scale))" -- 1px from 0.5x
	// to 1.99x, 2px at 2.0x, so a rule never vanishes at 0.5x nor thickens into
	// a border at 2.0x. Never Px(1).
	inline float Hairline() { return std::max( 1.0f, std::floor( Scale() ) ); }

	namespace tok
	{
		// Layout sizes stand where they are used, in base units, as in the design's own sheet. Here
		// are only the ones that bodies outside the menu share (the profile dialogs, the pictures).
		inline constexpr float kControlH = 30.0f;
		inline constexpr float kRowH = 44.0f;

		inline constexpr float kXS  = 4.0f;
		inline constexpr float kS   = 8.0f;
		inline constexpr float kM   = 12.0f;
		inline constexpr float kL   = 16.0f;
		inline constexpr float kXL  = 24.0f;
		inline constexpr float kXXL = 32.0f;
	}

	// ---- Type roles --------------------------------------------------------
	// Sizes are the design's own CSS pixels; TypeSizePx() turns them into the
	// size ImGui wants. Two sizes per role: the window picks the second one
	// (compact) when it is small, see SetCompact(). Tokens.cpp holds the table.
	enum class Family : unsigned char { Sans, Mono };

	enum class TypeRole : unsigned char
	{
		Label,      // row labels
		Value,      // values in a row, even digits
		SideLabel,  // the same two under the picture, half a step smaller
		SideValue,
		Fact,       // a read-only value in a row
		Tag,        // "72 fps" in the rail, "2 on" beside a caption
		Brief,      // the one line under a label
		Body,       // help
		Meta,       // last line, labels on pictures, slider ends
		Code,       // Mono: colour codes, config keys, log lines
		Key,        // Mono: keycaps
		Control,    // options, dropdowns
		ControlStrong, // buttons
		Chip,
		Group,      // caption of a card, rail groups
		RailGroup,
		Area,       // rail areas
		AreaOpen,
		Sentence,   // the line under the area's name
		Bar,        // top bar
		BarStrong,
		Name,       // "Gamescope-Ritz" beside the icon
		Display,    // the area's name
		Setting,    // the name under the picture
		Hero,       // the value beside it
		HeroWord,   // the same when it is a word
		Dialog,     // dialog titles
		Query,      // search input
		Number,     // the delay on Compatibility
		NumberSmall,// the delay on General
		Title,      // short heads (dialog panes, small captions): Group's look, smaller
		Section,
		Count,
	};

	struct TypeSpec
	{
		Family eFamily;
		int    nWeight;      // 400 / 500 / 600 (600: the program's name only)
		float  flSize;       // CSS px in a regular window
		float  flCompact;    // ... and in a compact one
		float  flTracking;   // letter-spacing, em
		bool   bEvenDigits = false;   // 0-9 on one pitch, so a changing number does not tremble
	};

	// The whole table, one row per role. Tokens.cpp.
	const TypeSpec &Type( TypeRole eRole );

	// A small window (Layout.h's Frame decides) takes the second size column.
	// Set once per frame next to SetScale().
	void SetCompact( bool bCompact );
	bool Compact();
	inline float Pick( float flRegular, float flCompact ) { return Compact() ? flCompact : flRegular; }

	// ImGui's font size is ascent plus descent, which is 1.3 em in Geist.
	inline constexpr float kEmToFont = 1.3f;
	inline float TypeSizePx( TypeRole eRole )
	{
		const TypeSpec &t = Type( eRole );
		return Px( ( Compact() ? t.flCompact : t.flSize ) * kEmToFont );
	}

	// ---- Motion (SPEC §8.4) ----------------------------------------------
	// Three durations, one easing, lerped against io.DeltaTime.
	namespace tok
	{
		inline constexpr float kDurState   = 0.090f; // hover
		inline constexpr float kDurKnob    = 0.150f; // a switch
		inline constexpr float kDurGlide   = 0.180f; // the rail's highlight, the field behind an option, what folds
		inline constexpr float kDurPopIn   = 0.180f; // dropdowns, dialogs, search
		inline constexpr float kDurPopOut  = 0.130f;
		inline constexpr float kDurRegion  = 0.160f; // closing the menu, a picture appearing
		inline constexpr float kDurSurface = 0.240f; // opening the menu, a value gliding
	}

	// SPEC §8.4's single easing: 1 - (1 - t)^3.
	inline float Ease( float t )
	{
		t = std::clamp( t, 0.0f, 1.0f );
		const float u = 1.0f - t;
		return 1.0f - u * u * u;
	}

	// Frame-rate independent approach used by every animated token in the kit:
	// pass io.DeltaTime and one of the kDur* constants above.
	// Honours the Animations setting through MotionDuration().
	enum class Motion : unsigned char { Move, Fade };
	float Approach( float flCurrent, float flTarget, float flDurationSeconds, float flDeltaTime,
	                Motion eMotion = Motion::Move );

	// ---- the Animations setting (overlay.animations, 2026-12-24) ----------
	// EVERY animation takes its duration from MotionDuration(), whatever draws
	// it: that one call is what makes the setting complete. `Move` is anything
	// that travels or grows, `Fade` only changes opacity.
	//   Full     the duration as given
	//   Reduced  no travel (0), and fades of at most tok::kDurState
	//   Off      0: the end state at once
	// Everything that divides by a duration must accept 0.
	enum class Animations : unsigned char { Full, Reduced, Off };
	void       SetAnimations( Animations e );
	Animations GetAnimations();
	const char *AnimationsId( Animations e );                  // "full" / "reduced" / "off"
	Animations  AnimationsFromId( std::string_view s );        // anything else: Full
	float MotionDuration( float flSeconds, Motion eMotion );
}
