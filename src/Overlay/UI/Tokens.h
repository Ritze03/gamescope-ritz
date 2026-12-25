// Tokens.h -- the scale, the type roles and the durations of the menu. No ImGui and no Palette.h, so
// what is built on it can be tested without a window. Colours: Colors.h, where things stand: Frame.h.
#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gamescope::ui
{
	// Screen px per base unit; the menu sets it once per frame (Shell.cpp), tests set their own.
	void  SetScale( float flScale );
	float Scale();

	// Base units (1 = 1 px at 1080p and UI scale 1) to screen px.
	inline float Px( float flBase ) { return flBase * Scale(); }

	// A rule: 1 px up to 1.99x, then 2. Never Px( 1 ), which vanishes at 0.5x.
	inline float Hairline() { return std::max( 1.0f, std::floor( Scale() ) ); }

	namespace tok
	{
		// Layout sizes stand where they are used, in base units, as in the design's own sheet. Here
		// are only the ones that bodies outside the menu share (the profile dialogs, the pictures).
		inline constexpr float kControlH = 30.0f;
		inline constexpr float kRowH = 44.0f;

		inline constexpr float kXS  = 4.0f;
		inline constexpr float kS   = 8.0f;
		inline constexpr float kXL  = 24.0f;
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

	// A small window (Frame.h decides) takes the second size column.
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

	// ---- Motion ----------------------------------------------
	// One easing, 1 - (1 - t)^3.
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
