// Unit tests for the E2 overlay kit's pure half -- design tokens, lane
// arithmetic, the row grammar, the composite band rule, and the registry's
// four registration laws.
//
// WHY THESE PARTS AND NOT THE PAINTING. The kit is deliberately split so that
// everything with real arithmetic or a real rule in it (Tokens, Lane, Row,
// Band, Registry) needs neither an ImGui context nor a font atlas nor the
// overlay's live-theme globals. Only Controls.cpp and Colors.cpp do, and both
// are thin: they pick a colour and hand a rect to a stock ImGui primitive.
// That split is the reason this file exists at all.
//
// The laws in particular are the whole point of the design -- SPEC.md §5.2
// replaces a process defence with a structural one -- and a law without a test
// is a convention. Each law below gets a test that makes it FIRE, not just one
// that shows a well-formed registry passing.
//
// Source of truth for every number asserted here:
//   superdoc/planning/redesign/round-2/e2-inspector-plus/SPEC.md
//   superdoc/planning/redesign/round-2/e2-inspector-plus/API.md
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <iterator>

#include "Overlay/Fonts.h"
#include "Overlay/EffectPreviewMath.h"
#include "Overlay/LoadedEvent.h"
#include "Overlay/UI/AutoScale.h"
#include "Overlay/UI/Band.h"
#include "Overlay/UI/CommandPalette.h"
#include "Overlay/UI/Controls.h"
#include "Overlay/UI/Icons.h"
#include "Overlay/UI/Lane.h"
#include "Overlay/UI/Layout.h"
#include "Overlay/UI/Registry.h"
#include "Overlay/UI/Row.h"
#include "Overlay/UI/Tokens.h"
#include "LaunchOptions.h"
#include "UpscaleFilterGate.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace gamescope;
using Catch::Matchers::WithinAbs;

namespace
{
	// Every test that touches geometry sets the scale explicitly rather than
	// inheriting whatever ran before it -- ui::Scale() is process-global by
	// design (one reader of display_scale in the whole kit).
	struct ScopedScale
	{
		explicit ScopedScale( float fl ) { ui::SetScale( fl ); }
		~ScopedScale() { ui::SetScale( 1.0f ); }
	};
}

// =========================================================================
//  Design tokens
// =========================================================================
TEST_CASE( "tokens: the derived switch geometry is derived, not restated", "[overlay_ui]" )
{
	using namespace gamescope::ui::tok;

	// SPEC §3.0 states these as derivations ("swH - 4", "swW - swK - 4").
	// Tokens.h encodes the derivation rather than the result, so these are a
	// check on the derivation matching the spec's stated numbers -- and, more
	// usefully, a tripwire if someone later replaces a derivation with a
	// literal that drifts.
	STATIC_REQUIRE( kSwitchW == 40.0f );
	STATIC_REQUIRE( kSwitchH == 20.0f );
	STATIC_REQUIRE( kSwitchKnob == 16.0f );
	STATIC_REQUIRE( kSwitchTrvl == 20.0f );

	// The two identities the geometry has to satisfy for the knob to sit
	// inside its track at both ends of its travel.
	STATIC_REQUIRE( kSwitchKnob + 2.0f * kSwitchInset == kSwitchH );
	STATIC_REQUIRE( kSwitchTrvl + kSwitchKnob + 2.0f * kSwitchInset == kSwitchW );

	// SPEC §3.5: B's borderless stepper is 18 + 8 + 18.
	STATIC_REQUIRE( kStepperW == 44.0f );

	// SPEC §3.0's "there is exactly one" row height, and the one control
	// height every hit box honours.
	STATIC_REQUIRE( kRowH == 44.0f );
	STATIC_REQUIRE( kControlH == 28.0f );

	// SPEC §3.0's stated proportion: the switch graphic is 71% of the control
	// height, "the same proportion a slider's 8 track holds" in its own way.
	// Both graphics must fit inside the one hit box.
	STATIC_REQUIRE( kSwitchH <= kControlH );
	STATIC_REQUIRE( kHandleH <= kControlH );
	STATIC_REQUIRE( kTrack   <= kControlH );
}

TEST_CASE( "tokens: everything scales with display_scale", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	{
		ScopedScale s( 0.5f );
		REQUIRE_THAT( Px( tok::kRowH ),     WithinAbs( 22.0f, 1e-4f ) );
		REQUIRE_THAT( Px( tok::kControlH ), WithinAbs( 14.0f, 1e-4f ) );
		REQUIRE_THAT( Px( tok::kSwitchW ),  WithinAbs( 20.0f, 1e-4f ) );
		// SPEC §3.0: "at 0.5x the switch is still a 20 x 14 physical target".
		REQUIRE_THAT( Px( tok::kSwitchH ),  WithinAbs( 10.0f, 1e-4f ) );
	}
	{
		ScopedScale s( 2.0f );
		REQUIRE_THAT( Px( tok::kRowH ),    WithinAbs( 88.0f, 1e-4f ) );
		// SPEC §3.0: "at 2.0x it is 80 x 40 and does not look clumsy".
		REQUIRE_THAT( Px( tok::kSwitchW ), WithinAbs( 80.0f, 1e-4f ) );
		REQUIRE_THAT( Px( tok::kSwitchH ), WithinAbs( 40.0f, 1e-4f ) );
	}
}

TEST_CASE( "tokens: the hairline rule is a floor, not a multiply", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	// SPEC §8.3: "Every hairline is max(1, floor(1 x scale))" -- 1px from 0.5x
	// to 1.99x, 2px at 2.0x, "so a rule never disappears at 0.5x nor thickens
	// into a border at 2.0x". A plain Px(1) would give 0.5 at the bottom end,
	// which is the bug this rule exists to prevent.
	{ ScopedScale s( 0.5f );  REQUIRE_THAT( Hairline(), WithinAbs( 1.0f, 1e-4f ) ); }
	{ ScopedScale s( 1.0f );  REQUIRE_THAT( Hairline(), WithinAbs( 1.0f, 1e-4f ) ); }
	{ ScopedScale s( 1.99f ); REQUIRE_THAT( Hairline(), WithinAbs( 1.0f, 1e-4f ) ); }
	{ ScopedScale s( 2.0f );  REQUIRE_THAT( Hairline(), WithinAbs( 2.0f, 1e-4f ) ); }
}

TEST_CASE( "auto scale: base factor of real output sizes", "[overlay_ui]" )
{
	using gamescope::ui::AutoScaleFor;
	REQUIRE_THAT( AutoScaleFor( 1280, 720 ),  WithinAbs( 1.0f, 1e-4f ) );
	REQUIRE_THAT( AutoScaleFor( 1920, 1080 ), WithinAbs( 1.0f, 1e-4f ) );
	REQUIRE_THAT( AutoScaleFor( 2560, 1440 ), WithinAbs( 1.3333f, 1e-3f ) );
	REQUIRE_THAT( AutoScaleFor( 3440, 1440 ), WithinAbs( 1.3333f, 1e-3f ) );   // 21:9 follows its height
	REQUIRE_THAT( AutoScaleFor( 3840, 2160 ), WithinAbs( 2.0f, 1e-4f ) );
	REQUIRE_THAT( AutoScaleFor( 7680, 4320 ), WithinAbs( 2.0f, 1e-4f ) );
	REQUIRE_THAT( AutoScaleFor( 1440, 2560 ), WithinAbs( 1.0f, 1e-4f ) );      // portrait: its width holds it back
	REQUIRE_THAT( AutoScaleFor( 0, 0 ),       WithinAbs( 1.0f, 1e-4f ) );
}

TEST_CASE( "auto scale: a stored scale keeps the menu's size", "[overlay_ui]" )
{
	using gamescope::ui::ConvertStoredScale;
	REQUIRE( ConvertStoredScale( 1.0f, 2.0f ) == 1.0f );                          // never chosen: follows the output
	REQUIRE_THAT( ConvertStoredScale( 1.5f, 1.3333f ) * 1.3333f, WithinAbs( 1.5f, 1e-3f ) );
	REQUIRE( ConvertStoredScale( 0.8f, 2.0f ) == 0.5f );                          // the setting's own minimum
	REQUIRE( ConvertStoredScale( std::nanf( "" ), 2.0f ) == 1.0f );
}

TEST_CASE( "auto scale: a resize is acted on once, after it stops", "[overlay_ui]" )
{
	using gamescope::ui::ScaleSettler;
	constexpr uint64_t ms = 1'000'000ull;
	ScaleSettler s;
	REQUIRE_FALSE( s.Update( { 0, 0 }, 0 ) );
	REQUIRE( s.Update( { 1280, 720 }, 1 * ms ) == ScaleSettler::Size{ 1280, 720 } );   // the first: at once
	REQUIRE_FALSE( s.Settled() );
	uint64_t t = 1 * ms;
	int nActs = 0;
	for ( uint32_t w = 1281; w < 1400; w++ )
		nActs += s.Update( { w, 720 }, t += 16 * ms ).has_value();
	REQUIRE( nActs == 0 );
	REQUIRE( s.Update( { 1399, 720 }, t + 500 * ms ) == ScaleSettler::Size{ 1399, 720 } );
	REQUIRE( s.Settled() );
	REQUIRE_FALSE( s.Update( { 1399, 720 }, t + 900 * ms ) );
}

TEST_CASE( "motion: one helper answers for the Animations setting", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	struct Restore { ~Restore() { SetAnimations( Animations::Full ); } } restore;
	SetAnimations( Animations::Full );
	REQUIRE( MotionDuration( 0.24f, Motion::Move ) == 0.24f );
	SetAnimations( Animations::Reduced );
	REQUIRE( MotionDuration( 0.24f, Motion::Move ) == 0.0f );
	REQUIRE( MotionDuration( 0.24f, Motion::Fade ) == tok::kDurState );
	REQUIRE( MotionDuration( 0.05f, Motion::Fade ) == 0.05f );
	REQUIRE( Approach( 0.0f, 10.0f, 0.16f, 0.001f ) == 10.0f );
	SetAnimations( Animations::Off );
	REQUIRE( MotionDuration( 0.24f, Motion::Fade ) == 0.0f );
	REQUIRE( AnimationsFromId( AnimationsId( Animations::Reduced ) ) == Animations::Reduced );
	REQUIRE( AnimationsFromId( "nonsense" ) == Animations::Full );
}

TEST_CASE( "loaded event: in, hold, out, over", "[overlay_ui]" )
{
	using gamescope::LoadedEvent;
	using gamescope::LoadedEventAt;
	LoadedEvent ev;
	REQUIRE( LoadedEventAt( 0.1f, 0.2f, 1.0f, 0.5f, &ev ) );
	REQUIRE_THAT( ev.flIn, WithinAbs( 0.5f, 1e-4f ) );
	REQUIRE( ev.flHold == 0.0f );
	REQUIRE( LoadedEventAt( 1.45f, 0.2f, 1.0f, 0.5f, &ev ) );
	REQUIRE( ( ev.flIn == 1.0f && ev.flHold == 1.0f ) );
	REQUIRE_THAT( ev.flOut, WithinAbs( 0.5f, 1e-3f ) );
	REQUIRE_FALSE( LoadedEventAt( 1.7f, 0.2f, 1.0f, 0.5f, &ev ) );
	// Animations Off: no entrance and no exit, but the text stays readable.
	REQUIRE( LoadedEventAt( 0.0f, 0.0f, 1.0f, 0.0f, &ev ) );
	REQUIRE( ( ev.flIn == 1.0f && ev.flOut == 0.0f ) );
	REQUIRE_FALSE( LoadedEventAt( 1.0f, 0.0f, 1.0f, 0.0f, &ev ) );
}

TEST_CASE( "tokens: SetScale clamps to the config schema's range", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	// display_scale is 0.5..2.0 and the automatic factor 1..2. A corrupt config must not
	// become a zero-height row.
	ScopedScale s( 1.0f );
	SetScale( 0.0f );  REQUIRE_THAT( Scale(), WithinAbs( 0.5f, 1e-4f ) );
	SetScale( 9.0f );  REQUIRE_THAT( Scale(), WithinAbs( 4.0f, 1e-4f ) );
	SetScale( -3.0f ); REQUIRE_THAT( Scale(), WithinAbs( 0.5f, 1e-4f ) );
}

TEST_CASE( "tokens: the six type roles pick their own family and size", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	ScopedScale s( 1.0f );

	// SPEC §7.6: "Numbers are always Geist Mono, prose always Geist Sans, and
	// the helper picks the font per zone so a caller cannot put a number in
	// Sans." That guarantee is only real if the role table says so.
	REQUIRE( Type( TypeRole::Value ).eFamily == Family::Mono );
	REQUIRE( Type( TypeRole::Meta ).eFamily  == Family::Mono );
	REQUIRE( Type( TypeRole::Label ).eFamily == Family::Sans );
	REQUIRE( Type( TypeRole::Body ).eFamily  == Family::Sans );

	REQUIRE( Type( TypeRole::Title ).bUpper );
	REQUIRE( Type( TypeRole::Section ).bUpper );
	REQUIRE_FALSE( Type( TypeRole::Label ).bUpper );

	// Sizes are base units and scale like every other token.
	const float flValue1x = TypeSizePx( TypeRole::Value );
	{
		ScopedScale s2( 2.0f );
		REQUIRE_THAT( TypeSizePx( TypeRole::Value ), WithinAbs( flValue1x * 2.0f, 1e-3f ) );
	}
}

TEST_CASE( "tokens: the type ladder is strictly ordered at every scale", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	// D23 and D27 both raised the small end of §7.6's table by hand, and D27
	// raised Meta -- the role D23 deliberately froze -- by the most of any.
	// Two hand-edits to six related constants is exactly where a third one
	// silently inverts or collides two roles, so the ORDER and the minimum
	// STEP are pinned here rather than the literals.
	//
	// Pinning literals was considered and rejected: it would fail on every
	// future deliberate raise, training the next agent to edit the test
	// instead of reading it. The invariant that actually matters is that a
	// reader can tell the tiers apart.
	//
	// Ascending, quietest first. Body is omitted from the chain because it is
	// tied to Label, not stacked above it -- asserted separately below.
	const TypeRole kAscending[] = {
		TypeRole::Meta, TypeRole::Section, TypeRole::Title,
		TypeRole::Label, TypeRole::Value,
	};

	// Label and Body have shared one size since the original table: row
	// labels and Inspector prose are meant to read as the same register.
	REQUIRE_THAT( Type( TypeRole::Label ).flSizeBase,
	              WithinAbs( Type( TypeRole::Body ).flSizeBase, 1e-4f ) );

	// The minimum step D23 set and D27 kept. Below this two tiers stop being
	// separable by size at all.
	constexpr float kMinStepBase = 0.5f;

	for ( size_t i = 1; i < std::size( kAscending ); ++i )
	{
		const float flLower = Type( kAscending[ i - 1 ] ).flSizeBase;
		const float flUpper = Type( kAscending[ i ] ).flSizeBase;
		INFO( "ladder step " << i );
		REQUIRE( flUpper >= flLower + kMinStepBase );
	}

	// Meta is the floor and Value the ceiling -- the Log/Changelog body is
	// drawn in Meta, so if anything ever slips under it the densest surface
	// in the shell is the one that gets illegible first.
	for ( int i = 0; i < (int)TypeRole::Count; ++i )
	{
		INFO( "role " << i );
		REQUIRE( Type( (TypeRole)i ).flSizeBase >= Type( TypeRole::Meta ).flSizeBase );
		REQUIRE( Type( (TypeRole)i ).flSizeBase <= Type( TypeRole::Value ).flSizeBase );
	}

	// The order survives the scale ladder's ends, where the multiply and the
	// float rounding could in principle collapse a 0.5-unit step.
	for ( float flScale : { 0.5f, 1.0f, 2.0f } )
	{
		ScopedScale s( flScale );
		INFO( "scale " << flScale );
		for ( size_t i = 1; i < std::size( kAscending ); ++i )
			REQUIRE( TypeSizePx( kAscending[ i ] ) > TypeSizePx( kAscending[ i - 1 ] ) );
	}
}

TEST_CASE( "tokens: the one easing is monotone and lands on its endpoints", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	// SPEC §8.4: one easing, 1 - (1 - t)^3.
	REQUIRE_THAT( Ease( 0.0f ), WithinAbs( 0.0f, 1e-6f ) );
	REQUIRE_THAT( Ease( 1.0f ), WithinAbs( 1.0f, 1e-6f ) );
	REQUIRE_THAT( Ease( 0.5f ), WithinAbs( 0.875f, 1e-6f ) );
	REQUIRE( Ease( -1.0f ) == 0.0f );   // clamped, not extrapolated
	REQUIRE( Ease( 2.0f ) == 1.0f );

	// Approach() must land exactly on the target when a whole duration
	// elapses in one frame, so a paused overlay never leaves a half-animated
	// control on screen.
	REQUIRE_THAT( Approach( 0.0f, 1.0f, tok::kDurState, tok::kDurState ), WithinAbs( 1.0f, 1e-5f ) );
	REQUIRE_THAT( Approach( 0.0f, 1.0f, tok::kDurState, 0.0f ), WithinAbs( 1.0f, 1e-5f ) );
}

// =========================================================================
//  Lane arithmetic
// =========================================================================
TEST_CASE( "lane: SPEC 8.3's worked example at 804 base comes out exactly", "[overlay_ui]" )
{
	// SPEC §8.3: "At 804 base with one column: Lw = clamp(round(0.46 x 804),
	// ...) = 370. Label column 358, control column 394, affordance 28."
	//
	// This is the test that pins Lane.h's resolution of the doc's own
	// contradictory clamp bounds: the printed bounds (`W - 420` / `W - 200`)
	// cannot produce 370, and the literal bounds (200 / 420) reproduce all
	// three of §8.3's numbers.
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );

	REQUIRE_THAT( lane.flLw,          WithinAbs( 370.0f, 1e-4f ) );
	REQUIRE_THAT( lane.LabelWidth(),  WithinAbs( 358.0f, 1e-4f ) );
	REQUIRE_THAT( lane.CtlWidth(),    WithinAbs( 394.0f, 1e-4f ) );
	REQUIRE_THAT( lane.flWidth - lane.flAffMin, WithinAbs( 28.0f, 1e-4f ) );

	// And the columns close: 12 + 358 + 12 + 394 + 28 == 804.
	const float flSum = ui::tok::kRowPadLeft + lane.LabelWidth() + ui::tok::kM
	                  + lane.CtlWidth() + ui::tok::kAffordanceW;
	REQUIRE_THAT( flSum, WithinAbs( 804.0f, 1e-4f ) );
}

TEST_CASE( "lane: SPEC 2.2's 470-wide control zone at the 1.0x sheet width", "[overlay_ui]" )
{
	// §2.2 describes the control zone at the 1.0x one-column sheet width (928
	// base) as carrying "a 470-wide slider" and warns against "stretching a
	// 470-wide box". Under the resolved clamp the zone is 468 -- the number
	// the prose is describing. Under the doc's printed bounds it would be 380,
	// which is what makes those bounds the transcription slip.
	const ui::Lane lane = ui::Lane::ForColumn( 928.0f );
	REQUIRE_THAT( lane.flLw,       WithinAbs( 420.0f, 1e-4f ) );
	REQUIRE_THAT( lane.CtlWidth(), WithinAbs( 468.0f, 1e-4f ) );
}

TEST_CASE( "lane: the two hard vertical lines hold at every width", "[overlay_ui]" )
{
	// SPEC §2.1: "Two hard vertical lines run the whole sheet: the value right
	// edge at Lw and the control right edge at W - 28."
	for ( float flW : { 420.0f, 560.0f, 640.0f, 804.0f, 928.0f, 1268.0f, 1728.0f } )
	{
		const ui::Lane lane = ui::Lane::ForColumn( flW );
		INFO( "column width " << flW );

		REQUIRE_THAT( lane.flCtlMax, WithinAbs( flW - ui::tok::kAffordanceW, 1e-4f ) );
		REQUIRE_THAT( lane.flCtlMin, WithinAbs( lane.flLw + ui::tok::kM, 1e-4f ) );
		REQUIRE( lane.flLabelMin == ui::tok::kRowPadLeft );
		REQUIRE( lane.CtlWidth() > 0.0f );

		// The label+value zone stays inside its stated bounds whatever the
		// column does -- content never moves it, and neither does width.
		REQUIRE( lane.flLw >= ui::tok::kLaneMin );
		REQUIRE( lane.flLw <= ui::tok::kLaneMax );
	}
}

TEST_CASE( "lane: the clamp binds at both ends", "[overlay_ui]" )
{
	// Narrow: 0.46 x 400 = 184, below the 200 floor. The floor is what stops a
	// two- or three-column layout squeezing labels to nothing.
	REQUIRE_THAT( ui::Lane::ForColumn( 400.0f ).flLw, WithinAbs( 200.0f, 1e-4f ) );

	// Wide: 0.46 x 2000 = 920, above the 420 ceiling. The ceiling is what
	// stops a wide sheet handing 1200 units to a 40-wide switch.
	REQUIRE_THAT( ui::Lane::ForColumn( 2000.0f ).flLw, WithinAbs( 420.0f, 1e-4f ) );

	// In between, the fraction governs.
	REQUIRE_THAT( ui::Lane::ForColumn( 600.0f ).flLw, WithinAbs( 276.0f, 1e-4f ) );
}

TEST_CASE( "lane: a degenerate column produces no inverted rect", "[overlay_ui]" )
{
	// A column narrower than its own furniture is a shell bug, not a caller's.
	// It must degrade to a zero-width control zone rather than an inverted one
	// that would make every Place() below produce garbage.
	for ( float flW : { 0.0f, 10.0f, 40.0f, 120.0f, 220.0f } )
	{
		const ui::Lane lane = ui::Lane::ForColumn( flW );
		INFO( "column width " << flW );
		REQUIRE( lane.CtlWidth() >= 0.0f );
		REQUIRE( lane.LabelWidth() >= 0.0f );
		REQUIRE( lane.flCtlMin <= lane.flCtlMax );
	}
}

// =========================================================================
//  The baked glyph range (D18)
// =========================================================================
// The shell shipped "inspector ›" with a fallback box in it. U+203A is inside
// Geist but outside the atlas's baked Basic Latin + Latin-1, and the spine is
// only visible after the Inspector is hidden -- a corner nobody visits, which
// is where a box glyph survives longest.
//
// FirstUnbakedCodepoint() turns "is this string drawable" into a question, and
// `overlay_e2_glyphs` asks it of every registered string. These tests pin the
// decoder, because a checker that silently passes bad input is worse than no
// checker at all.
TEST_CASE( "glyphs: plain ASCII and Latin-1 are inside the baked range", "[overlay_ui]" )
{
	REQUIRE( fonts::FirstUnbakedCodepoint( "" ) == 0 );
	REQUIRE( fonts::FirstUnbakedCodepoint( nullptr ) == 0 );
	REQUIRE( fonts::FirstUnbakedCodepoint( "inspector" ) == 0 );
	REQUIRE( fonts::FirstUnbakedCodepoint( "^I  inspector      Tab  region" ) == 0 );

	// The two multi-byte characters the shell DOES use, both Latin-1 and both
	// genuinely baked: the middle dot in every separator, and the degree sign
	// on the colour-temperature row.
	REQUIRE( fonts::FirstUnbakedCodepoint( "rail 60 \xC2\xB7 sheet 804" ) == 0 );
	REQUIRE( fonts::FirstUnbakedCodepoint( "6500\xC2\xB0" ) == 0 );

	// The exact ends of the range.
	REQUIRE( fonts::FirstUnbakedCodepoint( " " ) == 0 );          // U+0020
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xC3\xBF" ) == 0 );   // U+00FF
}

TEST_CASE( "glyphs: the three marks the design wanted are all rejected", "[overlay_ui]" )
{
	// This is the test that would have caught the shipped defect.
	REQUIRE( fonts::FirstUnbakedCodepoint( "inspector \xE2\x80\xBA" ) == 0x203A );  // ›
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xE2\x96\xB8" ) == 0x25B8 );            // ▸
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xE2\x8C\x95" ) == 0x2315 );            // ⌕
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xE2\x86\x92" ) == 0x2192 );            // →
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xE2\x80\xA6" ) == 0x2026 );            // …

	// The FIRST offender is reported, not the last -- so a string with two
	// problems names the one a reader will hit first.
	REQUIRE( fonts::FirstUnbakedCodepoint( "a\xE2\x96\xB8\x62\xE2\x8C\x95" ) == 0x25B8 );

	// Reported from anywhere in the string, including the very end, which is
	// exactly where the spine's marker sat.
	REQUIRE( fonts::FirstUnbakedCodepoint( "trailing\xE2\x80\xBA" ) == 0x203A );

	// Four-byte sequences decode rather than being mistaken for malformed.
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xF0\x9F\x99\x82" ) == 0x1F642 );       // an emoji
}

TEST_CASE( "glyphs: malformed UTF-8 is reported, never skipped", "[overlay_ui]" )
{
	// A truncated or stray sequence is a bug in whatever produced the string.
	// Silently ignoring it is how a mojibake label survives review, so the
	// checker returns the replacement character rather than 0.
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xE2\x96" )     == 0xFFFD );   // truncated 3-byte
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xC2" )         == 0xFFFD );   // truncated 2-byte
	REQUIRE( fonts::FirstUnbakedCodepoint( "\x80" )         == 0xFFFD );   // stray continuation
	REQUIRE( fonts::FirstUnbakedCodepoint( "\xF8\x88\x80" ) == 0xFFFD );   // 5-byte lead
	REQUIRE( fonts::FirstUnbakedCodepoint( "ok\xE2\x96" )   == 0xFFFD );   // after valid text
}

TEST_CASE( "glyphs: tab and newline are not glyphs", "[overlay_ui]" )
{
	// Help text is authored with line breaks in it. Those never reach the
	// atlas, so treating them as unbaked would make every multi-line help
	// string a false positive and the sweep useless.
	REQUIRE( fonts::FirstUnbakedCodepoint( "line one\nline two" ) == 0 );
	REQUIRE( fonts::FirstUnbakedCodepoint( "a\tb\r\n" ) == 0 );

	// Other C0 controls are NOT excused -- they would draw a box like
	// anything else outside the range.
	REQUIRE( fonts::FirstUnbakedCodepoint( "bell\x07" ) == 0x07 );
}

// =========================================================================
//  The lane under an open drawer (D17)
// =========================================================================
// At 2.0x the ladder demotes the Inspector to a drawer, which OVERLAYS the
// sheet rather than taking width from it -- so the sheet stayed 804 base and
// the drawer painted over its entire control column. Every switch, segmented
// control and slider was behind it.
//
// The repair is one clamp at the top of ForColumn(), which is exactly the kind
// of arithmetic that rots silently: it is invisible at 1.0x, where no drawer
// exists, so nothing else in the suite would ever exercise it.
TEST_CASE( "lane: an open drawer pulls the lane's right edge in", "[overlay_ui]" )
{
	// The real 2.0x numbers. Slab 1728 px wide, rail 60 base, sheet 804 base;
	// the sheet's COLUMN is the sheet less two 24-base pads = 756. The drawer
	// is 400 base wide against the slab's right edge, so it covers the column
	// from base 380 onward -- 376 of the column's 756, once the column's own
	// right pad (which the drawer eats first) is taken off.
	constexpr float kCol      = 756.0f;
	constexpr float kOccluded = 376.0f;

	const ui::Lane open   = ui::Lane::ForColumn( kCol, kOccluded );
	const ui::Lane closed = ui::Lane::ForColumn( kCol );

	// Closed: the lane is the column, untouched. Passing no occlusion must be
	// bit-identical to the pre-D17 behaviour or every other test here is
	// asserting a different function than the shell calls.
	REQUIRE_THAT( closed.flWidth, WithinAbs( kCol, 1e-4f ) );

	// Open: the right edge is the drawer's left edge less one gutter.
	REQUIRE_THAT( open.flWidth, WithinAbs( kCol - kOccluded - ui::tok::kM, 1e-4f ) );
	REQUIRE_THAT( open.flWidth, WithinAbs( 368.0f, 1e-4f ) );

	// ...and THIS is the defect, stated as arithmetic: every rect the lane
	// hands out now ends left of where the drawer begins. Before D17 the
	// control zone ran to 728 with the drawer starting at 380.
	REQUIRE( open.flCtlMax <= kCol - kOccluded );
	REQUIRE( open.flAffMin <= kCol - kOccluded );
	REQUIRE( closed.flCtlMax > kCol - kOccluded );   // the bug, pinned as the old behaviour

	// The control zone survives at a usable width rather than collapsing.
	// 128 base still seats a switch (40), a stepper (44) and a slider.
	REQUIRE_THAT( open.CtlWidth(), WithinAbs( 128.0f, 1e-4f ) );
	REQUIRE( open.CtlWidth() > ui::tok::kSwitchW );
	REQUIRE( open.CtlWidth() > ui::tok::kStepperW );

	// The label column gives way too, and it has to: Lw at the full 756 is
	// 348, which alone exceeds the 368 the drawer leaves. Holding Lw and
	// pulling in only the control zone yields a control zone of zero.
	REQUIRE( open.flLw < closed.flLw );
	REQUIRE( open.LabelWidth() > 0.0f );

	// The columns still close on the REDUCED width -- the lane is internally
	// consistent under occlusion, not merely smaller.
	const float flSum = ui::tok::kRowPadLeft + open.LabelWidth() + ui::tok::kM
	                  + open.CtlWidth() + ui::tok::kAffordanceW;
	REQUIRE_THAT( flSum, WithinAbs( open.flWidth, 1e-4f ) );
}

TEST_CASE( "lane: occlusion is one code path, not a special case", "[overlay_ui]" )
{
	// An occluded lane must be *the same function* of its reduced width as an
	// ordinary lane is of its full one. If these ever diverge, the drawer case
	// has grown a second set of rules that the 1.0x path cannot catch.
	for ( float flOcc : { 40.0f, 200.0f, 376.0f, 500.0f } )
	{
		const ui::Lane occluded = ui::Lane::ForColumn( 756.0f, flOcc );
		const ui::Lane plain    = ui::Lane::ForColumn( 756.0f - flOcc - ui::tok::kM );
		INFO( "occlusion " << flOcc );

		REQUIRE_THAT( occluded.flWidth,    WithinAbs( plain.flWidth,    1e-4f ) );
		REQUIRE_THAT( occluded.flLw,       WithinAbs( plain.flLw,       1e-4f ) );
		REQUIRE_THAT( occluded.flCtlMin,   WithinAbs( plain.flCtlMin,   1e-4f ) );
		REQUIRE_THAT( occluded.flCtlMax,   WithinAbs( plain.flCtlMax,   1e-4f ) );
		REQUIRE_THAT( occluded.flAffMin,   WithinAbs( plain.flAffMin,   1e-4f ) );
	}

	// Zero and negative occlusion are the untouched column, not a 12-unit
	// shave -- the gutter belongs to the drawer, so with no drawer there is
	// no gutter.
	REQUIRE_THAT( ui::Lane::ForColumn( 756.0f,  0.0f ).flWidth, WithinAbs( 756.0f, 1e-4f ) );
	REQUIRE_THAT( ui::Lane::ForColumn( 756.0f, -9.0f ).flWidth, WithinAbs( 756.0f, 1e-4f ) );
}

TEST_CASE( "lane: an absurd occlusion degrades like an absurd width", "[overlay_ui]" )
{
	// The degenerate guard already in ForColumn() must cover the occluded
	// path too: a drawer wider than the column it floats over is a shell bug,
	// and it must produce a zero-width control zone rather than an inverted
	// rect that makes every Place() below it garbage.
	for ( float flOcc : { 700.0f, 756.0f, 2000.0f } )
	{
		const ui::Lane lane = ui::Lane::ForColumn( 756.0f, flOcc );
		INFO( "occlusion " << flOcc );
		REQUIRE( lane.flWidth >= 0.0f );
		REQUIRE( lane.CtlWidth() >= 0.0f );
		REQUIRE( lane.LabelWidth() >= 0.0f );
		REQUIRE( lane.flCtlMin <= lane.flCtlMax );
	}
}

TEST_CASE( "lane: the pixel lane is the base lane, scaled once", "[overlay_ui]" )
{
	// The kit does its arithmetic in base units and converts at the edge. The
	// px lane must therefore be exactly the base lane times the scale, offset
	// by the column origin -- never a second, independent computation.
	const ui::Lane base = ui::Lane::ForColumn( 804.0f );

	for ( float flScale : { 0.5f, 1.0f, 1.25f, 2.0f } )
	{
		ScopedScale s( flScale );
		const float flOrigin = 137.0f;
		const ui::Lane px = base.ToPx( flOrigin );
		INFO( "scale " << flScale );

		REQUIRE_THAT( px.flWidth,    WithinAbs( base.flWidth * flScale, 1e-3f ) );
		REQUIRE_THAT( px.flLw,       WithinAbs( flOrigin + base.flLw * flScale, 1e-3f ) );
		REQUIRE_THAT( px.flCtlMax,   WithinAbs( flOrigin + base.flCtlMax * flScale, 1e-3f ) );
		REQUIRE_THAT( px.flCtlMin,   WithinAbs( flOrigin + base.flCtlMin * flScale, 1e-3f ) );
	}
}

// =========================================================================
//  The row grammar -- the one right-bound allocator
// =========================================================================
TEST_CASE( "row: every control's right edge is the lane's, always", "[overlay_ui]" )
{
	// SPEC §2.1: "Every control's right edge is on the second line -- a
	// 30-wide switch, a 96-wide stepper, a full-bleed slider and a 3x3 anchor
	// grid all end there." This is the property that makes left alignment
	// unrepresentable rather than merely discouraged.
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
	const ui::RowCtx row = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );

	const float flExpected = lane.flCtlMax;

	REQUIRE_THAT( row.Place( ui::tok::kSwitchW ).Max.x,  WithinAbs( flExpected, 1e-4f ) );
	REQUIRE_THAT( row.Place( ui::tok::kStepperW ).Max.x, WithinAbs( flExpected, 1e-4f ) );
	REQUIRE_THAT( row.Place( 1.0f ).Max.x,               WithinAbs( flExpected, 1e-4f ) );
	REQUIRE_THAT( row.PlaceFull().Max.x,                 WithinAbs( flExpected, 1e-4f ) );
	REQUIRE_THAT( row.PlacePx( 3.0f ).Max.x,             WithinAbs( flExpected, 1e-4f ) );
}

TEST_CASE( "row: an oversized control shrinks rather than escaping left", "[overlay_ui]" )
{
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 420.0f );
	const ui::RowCtx row = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );

	// Ask for far more than the lane holds. The rect must be clamped to the
	// lane, not allowed to start left of it and overrun the label column.
	const ImRect rc = row.Place( 5000.0f );
	REQUIRE_THAT( rc.Max.x, WithinAbs( lane.flCtlMax, 1e-4f ) );
	REQUIRE( rc.Min.x >= lane.flCtlMin - 1e-4f );
	REQUIRE_THAT( rc.GetWidth(), WithinAbs( lane.CtlWidth(), 1e-4f ) );

	// A negative width cannot invert the rect either.
	const ImRect rcNeg = row.PlacePx( -100.0f );
	REQUIRE( rcNeg.Min.x <= rcNeg.Max.x );
}

TEST_CASE( "row: every control sits in a kControlH hit box, centred", "[overlay_ui]" )
{
	// SPEC §3.0's mechanically checkable rule: "every control occupies an
	// --H-tall hit box. A control with a box border fills it; a control whose
	// graphic is deliberately shorter is centred in it."
	for ( float flScale : { 0.5f, 1.0f, 2.0f } )
	{
		ScopedScale s( flScale );
		const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
		const float flTop = 100.0f;
		const ui::RowCtx row = ui::RowCtx::ForRow( lane, 0.0f, flTop );
		INFO( "scale " << flScale );

		const ImRect rcRow = row.Bounds();
		REQUIRE_THAT( rcRow.GetHeight(), WithinAbs( ui::Px( ui::tok::kRowH ), 1e-3f ) );

		for ( ImRect rc : { row.Place( ui::tok::kSwitchW ), row.PlaceFull(), row.Place( ui::tok::kStepperW ) } )
		{
			REQUIRE_THAT( rc.GetHeight(), WithinAbs( ui::Px( ui::tok::kControlH ), 1e-3f ) );
			REQUIRE_THAT( rc.GetCenter().y, WithinAbs( rcRow.GetCenter().y, 1e-3f ) );
		}
	}
}

TEST_CASE( "row: the label and value split one zone and cannot overlap", "[overlay_ui]" )
{
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
	const ui::RowCtx row = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );

	ImRect rcLabel, rcValue;

	SECTION( "a value is right-bound at Lw and the label takes the remainder" )
	{
		row.SplitLabelZone( 60.0f, &rcLabel, &rcValue );
		REQUIRE_THAT( rcValue.Max.x, WithinAbs( lane.flLw, 1e-4f ) );
		REQUIRE_THAT( rcValue.GetWidth(), WithinAbs( 60.0f, 1e-4f ) );
		REQUIRE( rcLabel.Max.x <= rcValue.Min.x );
		REQUIRE_THAT( rcLabel.Min.x, WithinAbs( lane.flLabelMin, 1e-4f ) );
	}

	SECTION( "a value cannot squeeze the label to nothing" )
	{
		// SPEC §2.3: "The value column ellipsizes at 60% of the label+value
		// zone, so a 40-character option name cannot squeeze the label to
		// nothing."
		row.SplitLabelZone( 100000.0f, &rcLabel, &rcValue );
		REQUIRE_THAT( rcValue.GetWidth(),
			WithinAbs( lane.LabelWidth() * ui::tok::kValueMaxFrac, 1e-3f ) );
		REQUIRE( rcLabel.GetWidth() > 0.0f );
		REQUIRE( rcLabel.Max.x <= rcValue.Min.x );
	}

	SECTION( "a kind with no value column gives the label the whole zone" )
	{
		row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
		REQUIRE_THAT( rcLabel.Max.x, WithinAbs( lane.flLw, 1e-4f ) );
		REQUIRE_THAT( rcValue.GetWidth(), WithinAbs( 0.0f, 1e-4f ) );
	}
}

TEST_CASE( "row: the affordance column is 28 base and ends at the row edge", "[overlay_ui]" )
{
	// SPEC §2.4: 28 base units holding at most one glyph.
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
	const ui::RowCtx row = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );

	const ImRect rcAff = row.Affordance();
	REQUIRE_THAT( rcAff.GetWidth(), WithinAbs( ui::Px( ui::tok::kAffordanceW ), 1e-4f ) );
	REQUIRE_THAT( rcAff.Max.x, WithinAbs( row.Bounds().Max.x, 1e-4f ) );

	// It never overlaps the control zone -- the control's right edge is the
	// affordance column's left edge.
	REQUIRE_THAT( rcAff.Min.x, WithinAbs( row.PlaceFull().Max.x, 1e-4f ) );

	// SPEC §2.1: the state edge is 2px at x = 0.
	REQUIRE_THAT( row.StateEdge().GetWidth(), WithinAbs( 2.0f, 1e-4f ) );
	REQUIRE_THAT( row.StateEdge().Min.x, WithinAbs( row.Bounds().Min.x, 1e-4f ) );
}

// =========================================================================
//  Composite bands
// =========================================================================
TEST_CASE( "band: height is quantised to n x 44 with n in {2,3}", "[overlay_ui]" )
{
	// SPEC §4.2 clause 1. This is what keeps ImGuiListClipper's uniform step
	// exact without a prefix sum.
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );

	for ( ui::CompositeKind eKind : { ui::CompositeKind::Anchor, ui::CompositeKind::Hue,
	                                  ui::CompositeKind::Strip,  ui::CompositeKind::Graph,
	                                  ui::CompositeKind::Color } )
	{
		const ui::BandSpec spec = ui::Band( eKind );
		INFO( "composite kind " << (int)eKind );
		REQUIRE( spec.nLines >= ui::tok::kBandMinLines );
		REQUIRE( spec.nLines <= ui::tok::kBandMaxLines );

		const ui::BandLayout band = ui::LayOutBand( lane, 0.0f, 0.0f, eKind );
		REQUIRE_THAT( band.rcBand.GetHeight(),
			WithinAbs( (float)spec.nLines * ui::Px( ui::tok::kRowH ), 1e-3f ) );
	}
}

TEST_CASE( "band: line 1 reads as a row and the body is on the control line", "[overlay_ui]" )
{
	// SPEC §4.2 clauses 2 and 3. "Scanning the sheet, a composite is
	// indistinguishable from a row until your eye reaches the control column."
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
	const ui::RowCtx plainRow = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );
	const ui::BandLayout band = ui::LayOutBand( lane, 0.0f, 0.0f, ui::CompositeKind::Anchor );

	// Line 1's columns are identical to an ordinary row's.
	REQUIRE_THAT( band.line1.Bounds().GetHeight(), WithinAbs( plainRow.Bounds().GetHeight(), 1e-4f ) );
	REQUIRE_THAT( band.line1.PlaceFull().Max.x,    WithinAbs( plainRow.PlaceFull().Max.x, 1e-4f ) );
	REQUIRE_THAT( band.line1.Affordance().Min.x,   WithinAbs( plainRow.Affordance().Min.x, 1e-4f ) );

	// Clause 3: the body's right edge is the sheet's control line -- the same
	// vertical as every switch and slider.
	REQUIRE_THAT( band.rcBody.Max.x, WithinAbs( plainRow.PlaceFull().Max.x, 1e-4f ) );

	// SPEC §4.3: the anchor body is 96 x 96, and it spans, vertically, within
	// the band it belongs to.
	REQUIRE_THAT( band.rcBody.GetWidth(),  WithinAbs( 96.0f, 1e-3f ) );
	REQUIRE_THAT( band.rcBody.GetHeight(), WithinAbs( 96.0f, 1e-3f ) );
	REQUIRE( band.rcBody.Min.y >= band.rcBand.Min.y - 1e-3f );
	REQUIRE( band.rcBody.Max.y <= band.rcBand.Max.y + 1e-3f );
}

TEST_CASE( "band: the four clauses hold at every display scale", "[overlay_ui]" )
{
	// The anchor grid is the control under the most scrutiny in this design
	// (fix #3), and 2.0x is where a band would break first: the body is the
	// only part of a row whose size is a token rather than a measurement, so
	// a missing Px() would leave a 96x96 grid pinned at 96 physical pixels
	// inside a band that had doubled around it. Checked at every rung of the
	// responsive ladder rather than only at 1.0x, because at 1.0x a scale bug
	// is invisible by definition.
	for ( float flScale : { 0.5f, 1.0f, 1.25f, 2.0f } )
	{
		ScopedScale s( flScale );
		INFO( "display_scale " << flScale );

		const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
		const ui::RowCtx plainRow = ui::RowCtx::ForRow( lane, 0.0f, 0.0f );
		const ui::BandLayout band = ui::LayOutBand( lane, 0.0f, 0.0f, ui::CompositeKind::Anchor );

		// Clause 1: exactly n x 44, IN PIXELS, so the clipper's uniform step
		// stays exact at this scale too.
		REQUIRE_THAT( band.rcBand.GetHeight(),
			WithinAbs( 3.0f * ui::Px( ui::tok::kRowH ), 1e-3f ) );

		// Clause 2: line 1 is still an ordinary row -- same height, same
		// control edge, same affordance column as a switch above it.
		REQUIRE_THAT( band.line1.Bounds().GetHeight(),
			WithinAbs( plainRow.Bounds().GetHeight(), 1e-4f ) );
		REQUIRE_THAT( band.line1.PlaceFull().Max.x,
			WithinAbs( plainRow.PlaceFull().Max.x, 1e-4f ) );

		// Clause 3: right-bound to the same vertical as every other control,
		// and the body scales with everything else rather than staying at its
		// base size.
		REQUIRE_THAT( band.rcBody.Max.x, WithinAbs( plainRow.PlaceFull().Max.x, 1e-4f ) );
		REQUIRE_THAT( band.rcBody.GetWidth(),  WithinAbs( ui::Px( 96.0f ), 1e-3f ) );
		REQUIRE_THAT( band.rcBody.GetHeight(), WithinAbs( ui::Px( 96.0f ), 1e-3f ) );

		// The body stays inside its band at every scale -- the 96 base body
		// against a 3 x 44 band has 36 base units of headroom, which is only
		// headroom if both sides scale together.
		REQUIRE( band.rcBody.Min.y >= band.rcBand.Min.y - 1e-3f );
		REQUIRE( band.rcBody.Max.y <= band.rcBand.Max.y + 1e-3f );

		// Clause 4 is structural: the body's left edge never reaches back
		// into the label column, so lines 2..n stay air.
		REQUIRE( band.rcBody.Min.x > band.line1.Bounds().Min.x );
	}
}

TEST_CASE( "band: a full-bleed body still ends on the control line", "[overlay_ui]" )
{
	ScopedScale s( 1.0f );
	const ui::Lane lane = ui::Lane::ForColumn( 804.0f );
	const ui::BandLayout band = ui::LayOutBand( lane, 0.0f, 0.0f, ui::CompositeKind::Graph );

	REQUIRE_THAT( band.rcBody.Max.x, WithinAbs( lane.flCtlMax, 1e-4f ) );
	REQUIRE_THAT( band.rcBody.GetWidth(), WithinAbs( lane.CtlWidth(), 1e-3f ) );
}

// =========================================================================
//  The taxonomy's derived decisions
// =========================================================================
TEST_CASE( "kind: the value column is decided by the kind, never the caller", "[overlay_ui]" )
{
	// SPEC §2.3's table. A control that displays its own value must never
	// duplicate it in the value column.
	STATIC_REQUIRE( ui::UsesValueColumn( ui::Kind::Switch ) );
	STATIC_REQUIRE( ui::UsesValueColumn( ui::Kind::Slider ) );
	STATIC_REQUIRE( ui::UsesValueColumn( ui::Kind::Stepper ) );
	STATIC_REQUIRE( ui::UsesValueColumn( ui::Kind::Meter ) );
	STATIC_REQUIRE( ui::UsesValueColumn( ui::Kind::Composite ) );

	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Choice ) );
	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Text ) );
	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Bank ) );
	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Facts ) );
	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Action ) );
}

TEST_CASE( "kind: read-only is a property of the kind, not a flag", "[overlay_ui]" )
{
	// SPEC §5.1: selecting a Facts, Meter or Graph row opens Details, and its
	// CONFIGURE cell reads `ro`. "That state is Kind::IsReadOnly(), not a flag
	// anyone sets, so there is no way to have Configure content and an `ro`
	// cell."
	STATIC_REQUIRE( ui::IsReadOnly( ui::Kind::Facts ) );
	STATIC_REQUIRE( ui::IsReadOnly( ui::Kind::Meter ) );
	STATIC_REQUIRE_FALSE( ui::IsReadOnly( ui::Kind::Switch ) );

	ui::Registry reg;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );

	bool bDummy = false;
	int  nA = 0, nB = 0;
	REQUIRE_FALSE( area.Switch( "test.sw", "Switch", ui::Bind( &bDummy ) ).Help( "h" ).ReadOnly() );
	REQUIRE( area.Facts( "test.facts", "Facts", [] { return std::string( "x" ); } ).Help( "h" ).ReadOnly() );

	// The frametime Graph composite is read-only; the other composites are not.
	REQUIRE( area.Composite( "test.graph", "Graph", ui::CompositeKind::Graph, {} ).Help( "h" ).ReadOnly() );
	REQUIRE_FALSE( area.Composite( "test.anchor", "Anchor", ui::CompositeKind::Anchor,
		ui::Bind( &nA ), ui::Bind( &nB ) ).Help( "h" ).ReadOnly() );
}

// =========================================================================
//  The registration laws
// =========================================================================
TEST_CASE( "law: a Param's id is synthesised from its parent -- the Prefix Law", "[overlay_ui]" )
{
	// SPEC §5.2 clause 2 / API.md §4.2: ".Param() takes a leaf, not an id. The
	// full id is synthesised ... Because the id is synthesised from the
	// parent, a Param's config key is a child of its parent's key by
	// construction -- the law is not checked, it is unrepresentable to break."
	ui::Registry reg;
	ui::Area &area = reg.Add( "display.upscaling", "Upscaling", ui::Section::Display );

	float flSharp = 0.0f;
	bool  bDenoise = false;

	ui::Entry &e = area.Slider( "display.filter.sharpness", "Sharpness", ui::Bind( &flSharp ) )
		.Range( 0.0f, 20.0f ).Help( "Strength of the sharpening pass." );
	e.Param( "rcas_denoise", "RCAS denoise", ui::Bind( &bDenoise ) ).Help( "Suppresses grain." );

	REQUIRE( e.ParamCount() == 1 );
	REQUIRE( e.ParamAt( 0 ).Id() == "display.filter.sharpness.rcas_denoise" );

	// The registry can find it by that id -- which is what makes a param
	// searchable in the palette exactly like a sheet row (SPEC §5.2).
	REQUIRE( reg.FindParam( "display.filter.sharpness.rcas_denoise" ) != nullptr );
	REQUIRE( reg.FindParam( "display.hdr_mode" ) == nullptr );

	// A well-formed registry reports nothing.
	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "law: a Param leaf containing a dot is rejected -- the One-Level Rule", "[overlay_ui]" )
{
	// The type system already makes a Param-owning-a-Param unsayable. A dot in
	// the leaf is the other way someone could try to express one, by smuggling
	// the nesting into the id, so it is caught here.
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false;
	ui::Entry &e = area.Switch( "a.thing", "Thing", ui::Bind( &b ) ).Help( "h" );

	ui::LawRecorder rec;
	e.Param( "deep.leaf", "Deep", ui::Bind( &b ) );

	REQUIRE( rec.Caught( ui::Law::OneLevel ) );
	REQUIRE( e.ParamCount() == 0 );   // the param was NOT added

	// An empty leaf is a Prefix Law violation -- there is nothing to
	// synthesise an id from.
	e.Param( "", "Empty", ui::Bind( &b ) );
	REQUIRE( rec.Caught( ui::Law::Prefix ) );
	REQUIRE( e.ParamCount() == 0 );
}

TEST_CASE( "law: the eleventh Param aborts registration -- the Six Budget", "[overlay_ui]" )
{
	// SPEC §5.2 clause 3 originally put this ceiling at 6; Registry.cpp's
	// kParamBudget was raised 6 -> 7 on 2026-09-06 (requests-2026-09-07.md
	// item 7 / superdoc/features/shader-effects.md) when Adaptive
	// Brightness's mode moved from the row's own Choice into a genuine
	// seventh Param and no honest merge of the existing six avoided it, and
	// 7 -> 8 on 2026-09-07 when the same row gained "Local adaptation" (see
	// Registry.cpp's comment for why the promotion it owes is tracked
	// instead of done there), and 8 -> 10 on 2026-09-14 when Adaptive
	// Brightness V2 grew a ninth and tenth param (Max darken, Darken) for
	// its own darkening feature -- a DIFFERENT row than the one the 2026-
	// 09-07 comment warns against raising a third time for its own growth
	// (see Registry.cpp's kParamBudget comment). The law's name and enum
	// (Law::SixBudget) are unchanged; only the number is.
	ui::Registry reg;
	ui::Area &area = reg.Add( "system.monitor", "Monitor", ui::Section::System );
	bool b = false;
	ui::Entry &e = area.Switch( "monitor.modules", "Modules", ui::Bind( &b ) ).Help( "h" );

	// Ten is the budget, and exactly ten must be legal -- Adaptive
	// Brightness V2 registers at exactly ten on purpose.
	{
		ui::LawRecorder rec;
		for ( int i = 0; i < 10; ++i )
		{
			char szLeaf[ 16 ];
			snprintf( szLeaf, sizeof( szLeaf ), "p%d", i );
			e.Param( szLeaf, "P", ui::Bind( &b ) ).Help( "h" );
		}
		REQUIRE( rec.Count() == 0 );
		REQUIRE( e.ParamCount() == 10 );
	}

	// The eleventh fires, and is not added.
	{
		ui::LawRecorder rec;
		e.Param( "eleventh", "Eleventh", ui::Bind( &b ) ).Help( "h" );
		REQUIRE( rec.Caught( ui::Law::SixBudget ) );
		REQUIRE( e.ParamCount() == 10 );
		REQUIRE( rec.Violations().front().sMessage.find( "at most 10" ) != std::string::npos );
	}
}

TEST_CASE( "law: ids are unique registry-wide, params included", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false;

	area.Switch( "a.dup", "One", ui::Bind( &b ) ).Help( "h" );

	SECTION( "a second entry with the same id" )
	{
		ui::LawRecorder rec;
		area.Switch( "a.dup", "Two", ui::Bind( &b ) ).Help( "h" );
		REQUIRE( rec.Caught( ui::Law::UniqueId ) );
		REQUIRE( area.EntryCount() == 1 );   // the duplicate was not added
	}

	SECTION( "a param whose synthesised id collides with an entry" )
	{
		// This is the case that makes the law worth having registry-wide
		// rather than per-entry: a param's id and an entry's id live in the
		// same namespace, because the palette and ui_snapshot address both by
		// it.
		ui::Entry &e = area.Switch( "a.parent", "Parent", ui::Bind( &b ) ).Help( "h" );
		area.Switch( "a.parent.leaf", "Collides", ui::Bind( &b ) ).Help( "h" );

		ui::LawRecorder rec;
		e.Param( "leaf", "Leaf", ui::Bind( &b ) ).Help( "h" );
		REQUIRE( rec.Caught( ui::Law::UniqueId ) );
		REQUIRE( e.ParamCount() == 0 );
	}

	SECTION( "an area id collides with an entry id" )
	{
		ui::LawRecorder rec;
		reg.Add( "a", "A again", ui::Section::Setup );
		REQUIRE( rec.Caught( ui::Law::UniqueId ) );
	}
}

TEST_CASE( "law: Help() is required and cannot be empty", "[overlay_ui]" )
{
	// API.md §4.1: ".Help( sz ) -- required; aborts at registration if
	// missing". Two halves: the empty-text call fires immediately, and the
	// never-called case can only be decided once registration is over.
	SECTION( "empty text fires at the call" )
	{
		ui::Registry reg;
		ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
		bool b = false;

		ui::LawRecorder rec;
		area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "" );
		REQUIRE( rec.Caught( ui::Law::HelpRequired ) );
	}

	SECTION( "a null string fires at the call" )
	{
		ui::Registry reg;
		ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
		bool b = false;

		ui::LawRecorder rec;
		area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( nullptr );
		REQUIRE( rec.Caught( ui::Law::HelpRequired ) );
	}

	SECTION( "never calling it at all fires at SelfTest" )
	{
		ui::Registry reg;
		ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
		bool b = false;
		area.Switch( "a.x", "X", ui::Bind( &b ) );   // no Help()

		ui::LawRecorder rec;
		REQUIRE( reg.SelfTest() == 1 );
		REQUIRE( rec.Caught( ui::Law::HelpRequired ) );
	}

	SECTION( "a param without Help() fires too" )
	{
		ui::Registry reg;
		ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
		bool b = false;
		area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "h" )
			.Param( "leaf", "Leaf", ui::Bind( &b ) );   // no Help()

		ui::LawRecorder rec;
		REQUIRE( reg.SelfTest() == 1 );
		REQUIRE( rec.Caught( ui::Law::HelpRequired ) );
		REQUIRE( rec.Violations().front().sId == "a.x.leaf" );
	}
}

TEST_CASE( "law: DisabledUnless has no spelling without a reason", "[overlay_ui]" )
{
	// API.md §3.2: ".DisabledUnless() has no overload without a reason string
	// -- that is the entire enforcement mechanism for the most common
	// inconsistency in the current code, a control that greys out and does not
	// say why." The overload is gone at compile time; an empty string is the
	// residual runtime hole, and it is closed.
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false;

	ui::LawRecorder rec;
	area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "h" )
		.DisabledUnless( [] { return false; }, "" );
	REQUIRE( rec.Caught( ui::Law::ReasonRequired ) );

	// With a reason, the row reports it only while the predicate is false.
	bool bAllowed = false;
	ui::Entry &e = area.Switch( "a.y", "Y", ui::Bind( &b ) ).Help( "h" )
		.DisabledUnless( [ &bAllowed ] { return bAllowed; }, "the backend has no VRR path" );
	REQUIRE( e.DisabledReason() == "the backend has no VRR path" );
	bAllowed = true;
	REQUIRE( e.DisabledReason().empty() );
}

TEST_CASE( "registry: AlsoDisabledUnless gives the second reason once the first condition holds", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false, bFits = false, bOn = false;

	ui::Entry &e = area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "h" )
		.DisabledUnless( [ &bFits ] { return bFits; }, "wrong version" )
		.AlsoDisabledUnless( [ &bOn ] { return bOn; }, "switch is off" );
	REQUIRE( e.DisabledReason() == "wrong version" );
	bFits = true;
	REQUIRE( e.DisabledReason() == "switch is off" );
	bOn = true;
	REQUIRE( e.DisabledReason().empty() );
}

TEST_CASE( "law: LockedByLaunchOption has no spelling without a reason", "[overlay_ui]" )
{
	// Same law, same enforcement mechanism as DisabledUnless() just above --
	// see Registry.h's LockedByLaunchOption() comment for why this is a
	// second, independent call rather than a second overload of that one.
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false;

	ui::LawRecorder rec;
	area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "h" )
		.LockedByLaunchOption( [] { return true; }, "" );
	REQUIRE( rec.Caught( ui::Law::ReasonRequired ) );
}

TEST_CASE( "registry: LockedByLaunchOption is a second slot -- it never clobbers an existing DisabledUnless", "[overlay_ui]" )
{
	// superdoc/features/launch-option-lock.md. Several real rows
	// (display.filter.sharpness, the Custom-resolution steppers, ...)
	// already carry their own DisabledUnless() before this fork ever adds
	// LockedByLaunchOption() to them -- registering the second must not
	// silently drop the first's predicate or reason (the exact bug a
	// single shared m_Enabled/m_sReason slot would have).
	ui::Registry reg;
	ui::Area &area = reg.Add( "a", "A", ui::Section::Display );
	bool b = false;

	bool bGateOpen = true;     // the row's OWN, unrelated gate (e.g. "only FSR/NIS sharpen")
	bool bFlagGiven = false;   // the launch-option lock

	ui::Entry &e = area.Switch( "a.x", "X", ui::Bind( &b ) ).Help( "h" )
		.DisabledUnless( [ &bGateOpen ] { return bGateOpen; }, "gate is closed" )
		.LockedByLaunchOption( [ &bFlagGiven ] { return bFlagGiven; },
			"Set by the launch option --example -- remove it from the launch "
			"options to change this here." );

	// Neither applies: enabled.
	REQUIRE( e.DisabledReason().empty() );
	REQUIRE_FALSE( e.IsLaunchLocked() );

	// Only the row's own gate applies: its OWN reason still shows, proving
	// DisabledUnless()'s predicate/reason survived the LockedByLaunchOption()
	// call that came after it.
	bGateOpen = false;
	REQUIRE( e.DisabledReason() == "gate is closed" );
	REQUIRE_FALSE( e.IsLaunchLocked() );
	bGateOpen = true;

	// Only the launch lock applies: the launch reason shows and contains
	// the flag's own spelling, and IsLaunchLocked() -- the Shell's hook for
	// the "LAUNCH OPTION" tag -- is true.
	bFlagGiven = true;
	REQUIRE( e.DisabledReason().find( "--example" ) != std::string::npos );
	REQUIRE( e.IsLaunchLocked() );

	// Both apply: the launch reason wins (it names an actual fix; the
	// generic one usually does not -- see DisabledReason()'s own comment).
	bGateOpen = false;
	REQUIRE( e.DisabledReason().find( "--example" ) != std::string::npos );
	REQUIRE( e.IsLaunchLocked() );
}

TEST_CASE( "LaunchOptions: MarkGiven flips Given() and records the spelling, per option", "[overlay_ui]" )
{
	// superdoc/features/launch-option-lock.md. Pure bookkeeping -- no
	// getopt, no compositor -- exactly the "write once at startup, read
	// forever after" contract LaunchOptions.h documents. Opt::Sharpness is
	// dedicated to this test case; nothing else in this test binary touches
	// LaunchOptions, so there is no cross-test ordering to worry about.
	using namespace gamescope::LaunchOptions;

	REQUIRE_FALSE( Given( Opt::Sharpness ) );
	REQUIRE( std::string( Spelling( Opt::Sharpness ) ).empty() );

	MarkGiven( Opt::Sharpness, "--fsr-sharpness" );

	REQUIRE( Given( Opt::Sharpness ) );
	REQUIRE( std::string( Spelling( Opt::Sharpness ) ) == "--fsr-sharpness" );

	// A different option is untouched by that call -- one bit per Opt, not
	// one shared flag.
	REQUIRE_FALSE( Given( Opt::NestedHeight ) );
}

TEST_CASE( "registry: the Anchor declaration from API.md 7 registers as documented", "[overlay_ui]" )
{
	// API.md §7 chains two .Param() calls off one Entry: the second is made on
	// the *Parameter* the first returned, and must produce another child of
	// the same Entry. That is what keeps the documented spelling compiling
	// while leaving "a Param owning a Param" unsayable -- and it is the fix
	// for SPEC §4.1's orphaned offset steppers, which become Params here.
	ui::Registry reg;
	ui::Area &area = reg.Add( "system.monitor", "Monitor", ui::Section::System );
	area.Group( "Placement" );

	int nV = 0, nH = 0, nMarginV = 0, nMarginH = 0;

	area.Composite( "monitor.anchor", "Placement", ui::CompositeKind::Anchor,
			ui::Bind( &nV ), ui::Bind( &nH ) )
		.Default( 0, 2 )
		.Help( "Which screen corner the monitor is anchored to. The offsets nudge it away." )
		.Keywords( "anchor placement position corner where margin offset" )
		.Param( "margin_v", "Vertical margin", ui::Bind( &nMarginV ) )
			.Default( 32 ).Unit( "px" ).Range( 0.0f, 400.0f )
			.Help( "Distance from the anchored horizontal edge." )
		.Param( "margin_h", "Horizontal margin", ui::Bind( &nMarginH ) )
			.Default( 32 ).Unit( "px" ).Range( 0.0f, 400.0f )
			.Help( "Distance from the anchored vertical edge." );

	REQUIRE( area.EntryCount() == 1 );

	const ui::Entry &e = area.EntryAt( 0 );
	REQUIRE( e.ParamCount() == 2 );
	REQUIRE( e.ParamAt( 0 ).Id() == "monitor.anchor.margin_v" );
	REQUIRE( e.ParamAt( 1 ).Id() == "monitor.anchor.margin_h" );

	// Both are children of the same Entry -- siblings, not a chain of nesting.
	REQUIRE( e.ParamAt( 0 ).Owner() == &e );
	REQUIRE( e.ParamAt( 1 ).Owner() == &e );

	// Both are reachable by the id the Prefix Law synthesised, which is the
	// searchability guarantee SPEC §5.2 leans on.
	REQUIRE( reg.FindParam( "monitor.anchor.margin_h" ) != nullptr );

	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
}

TEST_CASE( "registry: a binding round-trips its value", "[overlay_ui]" )
{
	int nValue = 3;
	const ui::AnyBind bind = ui::Bind( &nValue );

	REQUIRE( bind.IsBound() );
	REQUIRE( std::get<int>( bind.Get() ) == 3 );
	bind.Set( ui::Value( 11 ) );
	REQUIRE( nValue == 11 );

	// An unbound AnyBind degrades honestly rather than crashing -- API.md §9's
	// "Bind degrades honestly: no schema means no default".
	const ui::AnyBind empty;
	REQUIRE_FALSE( empty.IsBound() );
	REQUIRE( std::holds_alternative<std::monostate>( empty.Get() ) );
	empty.Set( ui::Value( 1 ) );   // must not crash

	// A switch reads "on"/"off" in the value column (SPEC §2.3's amendment).
	REQUIRE( ui::ValueToString( ui::Value( true ) ) == "on" );
	REQUIRE( ui::ValueToString( ui::Value( false ) ) == "off" );
}

// Issue #85's gap: AnyBind::SnapDragsTo() only normalises -0.0f produced by
// a pointer drag. A -0.0f arriving any other way -- a config file persisted
// before that fix shipped, a hand-edited config, `overlay_e2_set` -- never
// passes back through Set(), so ValueToString() itself must refuse to print
// "-0" no matter how the value got there.
TEST_CASE( "value: ValueToString never prints -0, regardless of how the value arrived", "[overlay_ui]" )
{
	REQUIRE( ui::ValueToString( ui::Value( -0.0f ) ) == "0" );
	REQUIRE( ui::ValueToString( ui::Value( 0.0f ) )  == "0" );
	// A genuinely negative value is untouched -- this is not a "hide all
	// minus signs" hack.
	REQUIRE( ui::ValueToString( ui::Value( -0.5f ) ) == "-0.5" );
}

// Issue #101: quantisation residue arriving here as a magnitude like
// 1.565e-07 -- rather than exactly 0.0 -- must never render as scientific
// notation. This is defence in depth for whatever path did NOT go through
// AdjustValue()'s SnapFloatToStep() fix: a pre-fix config, a hand-edited
// one, `overlay_e2_set`. Values well clear of the floor are untouched, so
// this is not a blanket "small numbers become zero" rule.
TEST_CASE( "value: ValueToString never renders scientific notation", "[overlay_ui]" )
{
	REQUIRE( ui::ValueToString( ui::Value( 1.565e-7f ) )  == "0" );
	REQUIRE( ui::ValueToString( ui::Value( -1.565e-7f ) ) == "0" );
	REQUIRE( ui::ValueToString( ui::Value( 5e-5f ) )      == "0" );

	// A value clear of the floor keeps its previous, exact formatting --
	// this fix must not touch any value a real registration can produce.
	REQUIRE( ui::ValueToString( ui::Value( 0.05f ) )  == "0.05" );
	REQUIRE( ui::ValueToString( ui::Value( 203.0f ) ) == "203" );
}

// D27, item 3. The user: "Add sensible step sizes for all sliders, so they have
// up to 100 individual positions. It should allow, to set even values more
// easily."
//
// A declared Step() quantises the value a POINTER DRAG produces, so a drag
// lands on round numbers and a round number is what reaches the config file.
// Everything else writes verbatim -- and that is the part most worth pinning,
// because it is what keeps an off-grid default reachable (the reset chip),
// keeps SPEC §3.4's Shift = fine adjust alive, and keeps `overlay_e2_set` able
// to set the number it was given.
TEST_CASE( "registry: a Step quantises the drag and nothing else", "[overlay_ui]" )
{
	struct ScopedDrag
	{
		explicit ScopedDrag( bool b ) { ui::SetPointerDragActive( b ); }
		~ScopedDrag() { ui::SetPointerDragActive( false ); }
	};

	ui::Registry reg;
	ui::Area &a = reg.Add( "test.step", "Step", ui::Section::Setup );

	float flNits = 203.0f;
	a.Slider( "test.step.nits", "Brightness", ui::Bind( &flNits ) )
		.Help( "x" )
		.Range( 50.0f, 1000.0f )
		.Step( 10.0f )
		.Default( 203.0f );

	int nPercent = 0;
	a.Slider( "test.step.pct", "Percent", ui::Bind( &nPercent ) )
		.Help( "x" )
		.Range( 0.0f, 100.0f )
		.Step( 5.0f );

	const ui::Entry *pNits = reg.FindEntry( "test.step.nits" );
	const ui::Entry *pPct  = reg.FindEntry( "test.step.pct" );
	REQUIRE( pNits != nullptr );
	REQUIRE( pPct != nullptr );

	// Off the drag path the value is written exactly as given -- including a
	// default that is deliberately not on the grid.
	pNits->Binding().Set( ui::Value( 203.0f ) );
	REQUIRE_THAT( flNits, WithinAbs( 203.0f, 1e-4f ) );
	pNits->Binding().Set( ui::Value( 517.0f ) );
	REQUIRE_THAT( flNits, WithinAbs( 517.0f, 1e-4f ) );
	pPct->Binding().Set( ui::Value( 61 ) );
	REQUIRE( nPercent == 61 );

	// During a drag, every write lands on the grid.
	{
		ScopedDrag drag( true );
		pNits->Binding().Set( ui::Value( 517.0f ) );
		REQUIRE_THAT( flNits, WithinAbs( 520.0f, 1e-4f ) );
		pNits->Binding().Set( ui::Value( 203.0f ) );
		REQUIRE_THAT( flNits, WithinAbs( 200.0f, 1e-4f ) );

		// Both ends of the declared range are themselves on the grid, so no
		// clamp is needed and neither end can be pushed outside it.
		pNits->Binding().Set( ui::Value( 50.0f ) );
		REQUIRE_THAT( flNits, WithinAbs( 50.0f, 1e-4f ) );
		pNits->Binding().Set( ui::Value( 1000.0f ) );
		REQUIRE_THAT( flNits, WithinAbs( 1000.0f, 1e-4f ) );

		pPct->Binding().Set( ui::Value( 61 ) );
		REQUIRE( nPercent == 60 );
		pPct->Binding().Set( ui::Value( 63 ) );
		REQUIRE( nPercent == 65 );
	}

	// And the flag really is what decided it, not some latch.
	pPct->Binding().Set( ui::Value( 61 ) );
	REQUIRE( nPercent == 61 );
}

// The other half: a Stepper's Step() is its arithmetic, not a grid to snap to.
// D13.3 records that an fps_limit of 144 loaded from an old config must keep
// working; snapping a Stepper would move a value nobody dragged.
TEST_CASE( "registry: a Stepper's Step does not quantise its binding", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::Area &a = reg.Add( "test.stepper", "Stepper", ui::Section::Setup );

	int nFps = 144;
	a.Stepper( "test.stepper.fps", "FPS limit", ui::Bind( &nFps ) )
		.Help( "x" )
		.Range( 0.0f, 480.0f )
		.Step( 10.0f )
		.ZeroMeans( "Unlimited" );

	const ui::Entry *pE = reg.FindEntry( "test.stepper.fps" );
	REQUIRE( pE != nullptr );

	ui::SetPointerDragActive( true );
	pE->Binding().Set( ui::Value( 144 ) );
	ui::SetPointerDragActive( false );
	REQUIRE( nFps == 144 );
}

// ===========================================================================
//  P3 part A -- the read side a POPULATED registry needs
// ===========================================================================
// P2 had one real area, three rows, and none of the kinds below. P3 part A is
// the first phase that declares sliders, steppers, units, zero-words and group
// bands, so these pin the pieces the renderer now reads off a registration.

TEST_CASE( "param: the kind follows from the declaration, never from a name", "[overlay_ui]" )
{
	// Registry.cpp's AddParam(): "a param never names its own control".
	// Options present means Choice, a range means Slider, neither means
	// Switch. The point is that a caller states a FACT about the value and the
	// control follows -- so a param cannot be declared as one kind and bound
	// as another.
	ui::Registry reg;
	ui::Area &area = reg.Add( "image.shaders", "Shaders", ui::Section::Display );

	bool  bOn = false;
	float flStrength = 0.5f;
	int   nVariant = 0;

	ui::Entry &e = area.Switch( "image.shaders.vibrancy", "Vibrancy", ui::Bind( &bOn ) ).Help( "h" );

	const ui::Parameter &pSwitch = e.Param( "protect_skin", "Protect skin", ui::Bind( &bOn ) ).Help( "h" );
	const ui::Parameter &pSlider = e.Param( "strength", "Strength", ui::Bind( &flStrength ) )
		.Help( "h" ).Range( -1.0f, 1.0f ).Unit( "x" );

	static const ui::Option kOpts[] = { { 0, "a" }, { 1, "b" } };
	const ui::Parameter &pChoice = e.Param( "variant", "Variant", ui::Bind( &nVariant ), kOpts, 2 ).Help( "h" );

	REQUIRE( pSwitch.GetKind() == ui::Kind::Switch );
	REQUIRE( pSlider.GetKind() == ui::Kind::Slider );
	REQUIRE( pChoice.GetKind() == ui::Kind::Choice );

	// A Choice that is also given a range stays a Choice -- "a bounded set of
	// options" is still a Choice, not a slider over option indices.
	const ui::Parameter &pBoth = e.Param( "both", "Both", ui::Bind( &nVariant ), kOpts, 2 )
		.Help( "h" ).Range( 0.0f, 1.0f );
	REQUIRE( pBoth.GetKind() == ui::Kind::Choice );

	// The renderer reads the bounds and the unit off the declaration.
	REQUIRE( pSlider.HasRange() );
	REQUIRE( pSlider.Lo() == -1.0f );
	REQUIRE( pSlider.Hi() ==  1.0f );
	REQUIRE( pSlider.Unit() == "x" );

	// And a Slider uses the value column while a Choice does not -- the same
	// the-kind-decides-it rule an Entry obeys (SPEC §2.3).
	REQUIRE( pSlider.UsesValue() );
	REQUIRE_FALSE( pChoice.UsesValue() );

	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
}

TEST_CASE( "param: a param's disabled reason is its own, never its parent's", "[overlay_ui]" )
{
	// SPEC §3.13: "A parameter inherits its parent's reason, EXCEPT when it is
	// the cause of it -- otherwise turning Mute on would disable the Mute
	// switch, which was a real bug in the first version."
	//
	// That exception is why Parameter::DisabledReason() reads only the param's
	// OWN predicate and never walks to Owner(). The inherit half is the
	// renderer's job (it dims the whole block); the exception is structural,
	// and this is what pins it.
	ui::Registry reg;
	ui::Area &area = reg.Add( "audio.mixer", "Mixer", ui::Section::System );

	bool  bMuted  = true;
	float flVolume = -6.0f;

	ui::Entry &e = area.Slider( "audio.stream.volume", "Volume", ui::Bind( &flVolume ) )
		.Help( "h" ).Range( -60.0f, 0.0f )
		.DisabledUnless( [ & ]{ return !bMuted; }, "the stream is muted" );

	const ui::Parameter &pMute = e.Param( "mute", "Mute", ui::Bind( &bMuted ) ).Help( "h" );

	// The parent is disabled BECAUSE the param is on...
	REQUIRE( e.DisabledReason() == "the stream is muted" );
	// ...and the param that caused it is still live, so it can be turned off.
	REQUIRE( pMute.DisabledReason().empty() );

	bMuted = false;
	REQUIRE( e.DisabledReason().empty() );

	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
}

TEST_CASE( "area: an entry remembers the group band open when it was declared", "[overlay_ui]" )
{
	// The sheet emits a band when the group index CHANGES, so the index has to
	// come from the entry rather than from a first-entry range comparison --
	// otherwise a band declared with no entries under it would still claim the
	// next one, and the sheet would draw a heading over rows that belong to a
	// different group.
	ui::Registry reg;
	ui::Area &area = reg.Add( "display.upscaling", "Upscaling", ui::Section::Display );

	bool b = false;
	area.Group( "Scaling filter" );
	area.Switch( "display.a", "A", ui::Bind( &b ) ).Help( "h" );
	area.Switch( "display.b", "B", ui::Bind( &b ) ).Help( "h" );
	area.Group( "Empty" );              // declared, never populated
	area.Group( "Presentation" );
	area.Switch( "display.c", "C", ui::Bind( &b ) ).Help( "h" );

	REQUIRE( area.Groups().size() == 3 );
	REQUIRE( area.EntryCount() == 3 );
	REQUIRE( area.GroupOf( 0 ) == 0 );
	REQUIRE( area.GroupOf( 1 ) == 0 );
	// The empty band (index 1) owns nothing, so nothing points at it and the
	// sheet never emits a heading with no rows under it.
	REQUIRE( area.GroupOf( 2 ) == 2 );
	REQUIRE( area.Groups()[ 2 ].sName == "Presentation" );

	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
}

TEST_CASE( "entry: zero-means and unit are declared, never baked into a value", "[overlay_ui]" )
{
	// index.html's stated rule: "units are declared with `u`, never baked into
	// the value string." The frame limiter is the row that needs both -- 0 is
	// the word "Unlimited", every other value is "<n> fps".
	ui::Registry reg;
	ui::Area &area = reg.Add( "display.frame_limiter", "Frame limiter", ui::Section::Display );

	int nFps = 0;
	ui::Entry &e = area.Stepper( "display.fps_limit", "FPS limit", ui::Bind( &nFps ) )
		.Help( "h" ).Range( 0.0f, 480.0f ).Step( 10.0f ).Unit( "fps" ).ZeroMeans( "Unlimited" );

	REQUIRE( e.GetKind() == ui::Kind::Stepper );
	REQUIRE( e.Unit() == "fps" );
	REQUIRE( e.ZeroWord() == "Unlimited" );

	// ISSUE #67's gap, expressed as arithmetic rather than as a special case.
	// The valid set is 0 OR [10, 480] -- 1-9 fps is a trap, because at that
	// rate the overlay itself repaints a few times a second and can no longer
	// practically be driven, including to undo the setting. With a step of 10
	// anchored at 0 the reachable set IS {0, 10, 20, ...}: the step is what
	// creates the hole, so there is no special case for anyone to maintain.
	REQUIRE( e.StepSize() == 10.0f );
	REQUIRE( e.Lo() == 0.0f );
	const int nStep = (int)e.StepSize();
	REQUIRE( 0 + nStep == 10 );          // up from unlimited lands on the floor
	REQUIRE( 10 - nStep == 0 );          // down from the floor lands on unlimited

	ui::LawRecorder rec;
	REQUIRE( reg.SelfTest() == 0 );
}

// =========================================================================
//  Dynamic areas (P3b) -- the registry's answer to a row set that changes
// =========================================================================
// Audio is the first area whose rows are not known when RegisterAll() runs:
// a row exists because an application is making a sound right now. These
// tests exist because that widens WHEN a law violation can fire -- from
// boot only, to any frame -- and the mitigation is that a dynamic row is
// GENERATED, so one test against a fabricated stream list covers every row
// the generator will ever emit. See Registry.h's Rebuilds().
namespace
{
	// Stands in for Audio::StreamCandidate. The point of the tests below is
	// the registry's contract, not PipeWire's -- a fake keeps them runnable
	// with no audio server, which is the only way they run in CI at all.
	struct FakeStream
	{
		int         nNodeId;
		std::string sName;
	};

	std::vector<FakeStream> g_vecFakeStreams;

	uint64_t FakeGeneration()
	{
		uint64_t ulHash = 1469598103934665603ull;
		for ( const FakeStream &s : g_vecFakeStreams )
		{
			for ( unsigned char c : ( std::to_string( s.nNodeId ) + s.sName ) )
			{
				ulHash ^= c;
				ulHash *= 1099511628211ull;
			}
		}
		return ulHash;
	}

	// The shape of Audio's real builder: one Slider per stream, id derived
	// from the NODE, one mute Param each.
	void BuildFakeArea( ui::Area &a )
	{
		a.Group( "Streams" );
		for ( const FakeStream &s : g_vecFakeStreams )
		{
			const std::string sId = "audio.node." + std::to_string( s.nNodeId );
			a.Slider( sId.c_str(), s.sName.c_str(), ui::AnyBind() )
				.Help( "Volume of this application's audio stream." )
				.Range( 0.0f, 150.0f )
				.Unit( "%" )
				.Param( "mute", "Mute", ui::AnyBind() )
					.Help( "Silences this stream without changing its volume." );
		}
	}
}

TEST_CASE( "dynamic: a rebuild tracks the row set as streams come and go", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;

	g_vecFakeStreams = { { 244, "eldenring.exe" }, { 334, "Floorp" } };
	ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
	a.Rebuilds( FakeGeneration, BuildFakeArea );

	REQUIRE( a.IsDynamic() );
	REQUIRE( a.EntryCount() == 0 );          // nothing is built until the first sync

	REQUIRE( reg.SyncDynamicAreas() == 1 );
	REQUIRE( a.EntryCount() == 2 );
	REQUIRE( reg.FindEntry( "audio.node.244" ) != nullptr );
	REQUIRE( reg.FindEntry( "audio.node.334" ) != nullptr );

	// An unchanged generation must NOT rebuild -- a rebuild under the
	// pointer would drop the row being dragged.
	REQUIRE( reg.SyncDynamicAreas() == 0 );
	REQUIRE( a.EntryCount() == 2 );

	// A stream ends.
	g_vecFakeStreams = { { 334, "Floorp" } };
	REQUIRE( reg.SyncDynamicAreas() == 1 );
	REQUIRE( a.EntryCount() == 1 );
	REQUIRE( reg.FindEntry( "audio.node.244" ) == nullptr );
	REQUIRE( reg.FindEntry( "audio.node.334" ) != nullptr );

	// A new one starts, and the SURVIVING row keeps its id -- this is the
	// property a positional slot pool would not have. 334 is still Floorp
	// after 512 appears, so a slider mid-drag still means Floorp.
	g_vecFakeStreams = { { 334, "Floorp" }, { 512, "mpv" } };
	REQUIRE( reg.SyncDynamicAreas() == 1 );
	REQUIRE( reg.FindEntry( "audio.node.334" ) != nullptr );
	REQUIRE( reg.FindEntry( "audio.node.512" ) != nullptr );

	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "dynamic: rebuilding the same ids does not trip id uniqueness", "[overlay_ui]" )
{
	// The law that a dynamic area is most likely to break, and the reason
	// SyncIfStale() releases its ids before the builder runs. Without that
	// release the SECOND build of the same stream would abort the process.
	ui::Registry reg;
	ui::LawRecorder rec;

	g_vecFakeStreams = { { 244, "eldenring.exe" } };
	ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
	a.Rebuilds( FakeGeneration, BuildFakeArea );
	reg.SyncDynamicAreas();

	// Same ids, different titles -- a rename, which is a real rebuild
	// (media.name changes when a browser tab does).
	g_vecFakeStreams = { { 244, "Elden Ring" } };
	REQUIRE( reg.SyncDynamicAreas() == 1 );
	REQUIRE( a.EntryCount() == 1 );
	REQUIRE( a.EntryAt( 0 ).Title() == "Elden Ring" );
	REQUIRE( a.EntryAt( 0 ).Id() == "audio.node.244" );

	// Params are released with their parent, or the second build's `mute`
	// would collide with the first's.
	REQUIRE( reg.FindParam( "audio.node.244.mute" ) != nullptr );
	REQUIRE( rec.Caught( ui::Law::UniqueId ) == false );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "dynamic: a row built after SelfTest is still held to the laws", "[overlay_ui]" )
{
	// The hole a dynamic area opens: Registry::SelfTest() runs once after
	// RegisterAll(), so a row built later has never been through it. If a
	// rebuild did not re-check, a generated row could ship with no Help()
	// at all -- and Help is the Inspector's only description.
	ui::Registry reg;
	ui::LawRecorder rec;

	g_vecFakeStreams = { { 244, "eldenring.exe" } };
	ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
	a.Rebuilds( FakeGeneration, []( ui::Area &area )
	{
		// Deliberately malformed: no Help().
		area.Slider( "audio.node.244", "eldenring.exe", ui::AnyBind() ).Range( 0.0f, 150.0f );
	} );

	REQUIRE( reg.SelfTest() == 0 );   // nothing built yet -- nothing to catch
	reg.SyncDynamicAreas();

	// The rebuild's own self-test caught it, mid-session, exactly as boot
	// would have.
	REQUIRE( rec.Caught( ui::Law::HelpRequired ) );
}

TEST_CASE( "dynamic: a rebuild needs both a generation and a builder", "[overlay_ui]" )
{
	// The escaped-or-dynamic half of this case went with Area::Escape() in
	// P5. What remains is the guard that is still reachable: a dynamic area
	// declared with only half of what a rebuild needs must not come out
	// dynamic, because SyncIfStale() would then have a generation to
	// compare and nothing to run.
	{
		ui::Registry reg;
		ui::LawRecorder rec;
		ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
		a.Rebuilds( FakeGeneration, nullptr );
		REQUIRE( rec.Caught( ui::Law::Dynamic ) );
		REQUIRE( !a.IsDynamic() );
	}
	{
		ui::Registry reg;
		ui::LawRecorder rec;
		ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
		a.Rebuilds( nullptr, BuildFakeArea );
		REQUIRE( rec.Caught( ui::Law::Dynamic ) );
		REQUIRE( !a.IsDynamic() );
	}
}

TEST_CASE( "dynamic: an empty stream set is a valid build, not a violation", "[overlay_ui]" )
{
	// Silence is the common case at startup, and it must not look like a
	// failure -- this is also why the help law needs its own test above:
	// with no streams the row-building code never runs at all.
	ui::Registry reg;
	ui::LawRecorder rec;

	g_vecFakeStreams.clear();
	ui::Area &a = reg.Add( "audio.mixer", "Mixer", ui::Section::System );
	a.Rebuilds( FakeGeneration, BuildFakeArea );
	reg.SyncDynamicAreas();

	REQUIRE( a.EntryCount() == 0 );
	REQUIRE( rec.Count() == 0 );
}

// =========================================================================
//  Destructive actions (P3b)
// =========================================================================
// The user's rule, after an agent wiped one of their configs: "There can be
// a button for it, but never delete configs automatically." Confirm() is
// that rule expressed in the declaration, so an action that destroys
// something is armed by construction rather than by a call site remembering
// to open a modal.
TEST_CASE( "confirm: a destructive action declares its own second press", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.pergame", "Per-game", ui::Section::Setup );

	int nInvocations = 0;
	a.Action( "config.delete", "Delete saved config", "delete...",
		[ &nInvocations ]{ ++nInvocations; } )
		.Confirm( "delete permanently?" )
		.Help( "Permanently deletes this game's saved config." );

	const ui::Entry *pEntry = reg.FindEntry( "config.delete" );
	REQUIRE( pEntry != nullptr );
	REQUIRE( pEntry->NeedsConfirm() );
	REQUIRE( pEntry->ConfirmPrompt() == "delete permanently?" );

	// The declaration alone invokes nothing -- registering a destructive
	// action must never perform it.
	REQUIRE( nInvocations == 0 );

	// And the binding is still reachable exactly once when it IS invoked,
	// so arming cannot double-fire.
	pEntry->Invoke();
	REQUIRE( nInvocations == 1 );

	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "confirm: an ordinary action does not ask", "[overlay_ui]" )
{
	// The complement, and the thing that keeps the prompt meaningful: if
	// every action asked, the second press would become reflex.
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.profiles", "Profiles", ui::Section::Setup );

	a.Action( "profiles.apply", "Apply profile", "apply", []{} )
		.Help( "Copies the selected profile's values in." );

	const ui::Entry *pEntry = reg.FindEntry( "profiles.apply" );
	REQUIRE( pEntry != nullptr );
	REQUIRE( !pEntry->NeedsConfirm() );
	REQUIRE( pEntry->ConfirmPrompt().empty() );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "badge: an area declares which config layer it writes to", "[overlay_ui]" )
{
	// Issue #43's question -- "where does what I change here get written?"
	// The awkward case is the one that made a per-area badge necessary:
	// Appearance writes global.json even when a per-game override is
	// active, which no amount of session state can express.
	ui::Registry reg;
	ui::LawRecorder rec;

	bool bOverrideActive = false;
	ui::Area &pergame = reg.Add( "setup.pergame", "Per-game", ui::Section::Setup );
	pergame.Badge( [ &bOverrideActive ]{
		return bOverrideActive ? std::string( "app 1174180" ) : std::string( "global" );
	} );

	ui::Area &appearance = reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );
	appearance.Badge( []{ return std::string( "global only" ); } );

	REQUIRE( pergame.BadgeText() == "global" );
	bOverrideActive = true;
	REQUIRE( pergame.BadgeText() == "app 1174180" );

	// Unchanged by the override -- the whole point.
	REQUIRE( appearance.BadgeText() == "global only" );

	// An area that never declared one has none, rather than an empty box.
	ui::Area &noBadge = reg.Add( "setup.example", "Example", ui::Section::Setup );
	REQUIRE( noBadge.BadgeText().empty() );

	REQUIRE( rec.Count() == 0 );
}

// =========================================================================
//  Reset (P3b)
// =========================================================================
// D6 decided reset moves into the Inspector, but no phase had implemented
// it -- so the E2 shell could not reset anything, and migrating the Config
// panel would have silently dropped its four per-group reset links (#43).
// Reset covers the row AND its parameters, which is what makes it the
// successor to a GROUP link: the old "UI Scale" group is exactly the
// `UI scale` row plus its dock and notification params.
TEST_CASE( "reset: a row restores itself and its parameters together", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );

	float flScale = 1.0f, flDock = 1.0f, flNotif = 1.0f;
	a.Slider( "overlay.display_scale", "UI scale", ui::Bind( &flScale ) )
		.Help( "Multiplies every base unit in the overlay." )
		.Range( 0.5f, 2.0f )
		.Default( 1.0f )
		.Param( "dock", "Dock scale", ui::Bind( &flDock ) )
			.Help( "Size of the dock." ).Range( 0.85f, 2.0f ).Default( 1.0f )
		.Param( "notifications", "Notification scale", ui::Bind( &flNotif ) )
			.Help( "Size of toasts." ).Range( 0.6f, 1.6f ).Default( 1.0f );

	const ui::Entry *pEntry = reg.FindEntry( "overlay.display_scale" );
	REQUIRE( pEntry != nullptr );
	REQUIRE( pEntry->HasDefault() );
	REQUIRE( pEntry->IsAtDefault() );

	// A PARAMETER differing is enough to arm the row's reset -- otherwise a
	// group link would not restore what the old one did.
	flDock = 1.4f;
	REQUIRE( !pEntry->IsAtDefault() );

	pEntry->ResetToDefault();
	REQUIRE( flDock == 1.0f );
	REQUIRE( pEntry->IsAtDefault() );

	// And the row's own value, together with its params, in one action.
	flScale = 1.75f;
	flDock  = 1.4f;
	flNotif = 1.1f;
	REQUIRE( !pEntry->IsAtDefault() );
	pEntry->ResetToDefault();
	REQUIRE( flScale == 1.0f );
	REQUIRE( flDock  == 1.0f );
	REQUIRE( flNotif == 1.0f );

	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "reset: a composite's SECOND axis counts as part of the row", "[overlay_ui]" )
{
	// An anchor is one setting whose value is a PAIR. If "differs from
	// default" and "reset" read only the first binding, an anchor sitting at
	// the right column but the wrong row reports itself as unchanged -- and
	// the half that did move can never be reset. That is the state edge (D6)
	// lying about the sheet, so it is checked here rather than left to the
	// renderer.
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "system.monitor", "Monitor", ui::Section::System );

	int nV = 0, nH = 2;
	a.Composite( "monitor.anchor", "Placement", ui::CompositeKind::Anchor,
			ui::Bind( &nV ), ui::Bind( &nH ) )
		.Default( 0, 2 )
		.Help( "Which screen corner the monitor is anchored to." );

	const ui::Entry *pEntry = reg.FindEntry( "monitor.anchor" );
	REQUIRE( pEntry != nullptr );
	REQUIRE( pEntry->HasDefault() );
	REQUIRE( pEntry->IsAtDefault() );

	// Axis A alone moving is enough.
	nV = 2;
	REQUIRE( !pEntry->IsAtDefault() );
	pEntry->ResetToDefault();
	REQUIRE( nV == 0 );
	REQUIRE( nH == 2 );

	// Axis B alone moving is equally enough -- this is the half that a
	// single-binding implementation silently drops.
	nH = 0;
	REQUIRE( !pEntry->IsAtDefault() );
	pEntry->ResetToDefault();
	REQUIRE( nV == 0 );
	REQUIRE( nH == 2 );

	// And both at once, in one action.
	nV = 1; nH = 1;
	REQUIRE( !pEntry->IsAtDefault() );
	pEntry->ResetToDefault();
	REQUIRE( nV == 0 );
	REQUIRE( nH == 2 );

	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "reset: a row with no declared default offers nothing to reset to", "[overlay_ui]" )
{
	// The alternative -- treating "no default" as zero -- would let a reset
	// link destroy a value it was never told how to restore.
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.profiles", "Profiles", ui::Section::Setup );

	std::string sName = "Handheld 40 fps";
	a.Text( "profiles.name", "Name", ui::Bind( &sName ) )
		.Help( "Name for a new profile." );

	const ui::Entry *pEntry = reg.FindEntry( "profiles.name" );
	REQUIRE( pEntry != nullptr );
	REQUIRE( !pEntry->HasDefault() );

	// Resetting is a no-op rather than a clear.
	pEntry->ResetToDefault();
	REQUIRE( sName == "Handheld 40 fps" );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "reset: a float default survives a round-trip comparison", "[overlay_ui]" )
{
	// A value that has been through JSON and back is the same SETTING to a
	// user. Exact float equality here would leave the reset link lit
	// forever on a config that was merely saved and reloaded.
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );

	float flBlur = 1.0f;
	a.Slider( "overlay.background_blur", "Backdrop blur", ui::Bind( &flBlur ) )
		.Help( "How much the game behind the overlay is blurred." )
		.Range( 0.0f, 1.0f )
		.Default( 0.9f );

	const ui::Entry *pEntry = reg.FindEntry( "overlay.background_blur" );
	flBlur = 0.89999998f;                 // what 0.9 comes back as
	REQUIRE( pEntry->IsAtDefault() );

	flBlur = 0.8f;                        // a real difference still registers
	REQUIRE( !pEntry->IsAtDefault() );

	REQUIRE( rec.Count() == 0 );
}

// =========================================================================
//  SPEC §8.0 -- the rail icon set
// =========================================================================
// These pin the PROPERTY the icons exist for, not their appearance.
//
// The rail drew the area title's initial until D20, and the pre-P5 shell test
// found that unusable in the collapsed rail: three pairs shared a letter
// (Mixer/Monitor, Profiles/Per-game, Shaders/Shell), so three of eleven areas
// were unidentifiable at 1.5x and above -- the exact state in which the mark
// carries the item's whole meaning.
//
// "No two are confusable" is finally a question about pixels, and it is
// answered by the screenshots the change was verified with. What a unit test
// CAN hold is the layer underneath that: every area has a glyph, no two
// glyphs are the same drawing, and every glyph stays inside the 24-unit box
// it is specified on. A set that fails any of those cannot be legible no
// matter how it is drawn.
TEST_CASE( "icons: every registered area has one, and no two are the same drawing", "[overlay_ui]" )
{
	// setup.keybinds is the newest (2026-09-08) -- the editable-hotkey area;
	// see PanelKeybinds.cpp and Icons.cpp's own keyboard glyph for it.
	// The sixteen this build registers (setup.pergame left with Profiles v2,
	// 2026-09-06 -- a game's settings are a profile now, so the area and its
	// glyph went together). Written out rather than walked off
	// the live registry because the areas are declared in the panel files,
	// which this test binary deliberately does not link -- so the list is
	// the test's own statement of what the rail must be able to draw.
	// display.general is the twelfth, added by the user's direct correction
	// to D13.1 (2026-08-24) -- see PanelDisplay.cpp's RegisterGeneral().
	// system.changelog was added by D28 -- see PanelChangelog.cpp.
	// setup.cursor is the newest, and the thirteenth by plain count
	// (2026-08-29) -- see PanelCursor.cpp and Icons.cpp's own entry for it
	// (the rail icon reuses CursorArt.h's triangle constants rather than a
	// hand-transcribed glyph). system.monitor was renamed to system.hud by
	// HUD layouts Phase 1 (2026-09-02) -- see FpsDisplay.cpp's
	// FpsDisplay_RegisterArea() and Icons.cpp's own entry for it.
	// system.general is the fourteenth by plain count (2026-09-05) -- the
	// System tab's own area, leading SYSTEM. See PanelSystem.cpp and
	// Icons.cpp's own entry for it. display.resolution and system.crosshair
	// are the fifteenth and sixteenth (2026-09-05, requests item 12): both
	// had shipped on the rail's letter fallback, which is the exact failure
	// this test exists to catch -- see PanelDisplay.cpp's
	// RegisterResolution(), Crosshair.cpp's Crosshair_RegisterArea() and
	// Icons.cpp's entries for both.
	const char *pszAreas[] = {
		"display.general", "display.upscaling", "display.resolution",
		"display.frame_limiter", "display.hdr", "image.shaders", "system.general",
		"audio.mixer", "system.hud", "system.crosshair", "system.log",
		"system.changelog", "setup.profiles", "setup.appearance",
		"setup.cursor", "setup.keybinds",
		// The eighteenth (2026-09-14): the zoom. See Zoom.cpp and Icons.cpp.
		"system.zoom",
		// The nineteenth (2026-09-18): the autoclicker. See Autoclicker.cpp
		// and Icons.cpp.
		"system.autoclicker",
		// The twentieth (2026-09-27): null binds / WASD SOCD cleaning. See
		// NullBinds.cpp and Icons.cpp.
		"system.null_binds",
		// 2026-11-25: True Sens, INPUT after Null binds. See TrueSensArea.cpp.
		"system.true_sens",
		// The twenty-first (2026-09-27): input.general -- force grab cursor
		// (moved out of display.general) and force grab keyboard, INPUT's
		// own General area. See PanelInput.cpp and Icons.cpp.
		"input.general",
		// The twenty-second (2026-10-04): frame generation (MOTION group since
		// the same day; first listed below Shaders in DISPLAY). See
		// PanelFrameGen.cpp and Icons.cpp.
		"image.framegen",
		// The twenty-third (2026-10-04): motion blur, directly below Frame
		// generation in MOTION. See PanelMotionBlur.cpp and Icons.cpp.
		"image.motionblur",
		// The twenty-fourth (2026-10-04): the lag spike buffer, directly below
		// Motion blur in MOTION. See PanelLagBuffer.cpp and Icons.cpp.
		"image.lagbuffer",
		// The twenty-fifth (2026-10-22): Effects (the compressor), directly
		// below Mixer in the new AUDIO group. See PanelAudio.cpp and Icons.cpp.
		"audio.effects",
		// The twenty-sixth (2026-11-05): Diagnostics, last in OTHER. See
		// PanelDiagnostics.cpp and Icons.cpp.
		"system.diagnostics",
		// The twenty-seventh (2026-11-27): Steam Overlay, last in SETTINGS.
		"setup.steam_overlay",
	};
	const size_t nAreas = sizeof( pszAreas ) / sizeof( pszAreas[ 0 ] );

	REQUIRE( ui::IconCount() == nAreas );

	for ( size_t i = 0; i < nAreas; ++i )
	{
		INFO( "area " << pszAreas[ i ] );
		REQUIRE( ui::IconFor( pszAreas[ i ] ) != nullptr );
	}

	// An id with no glyph answers nullptr rather than a wrong glyph -- the
	// rail's fallback depends on being able to tell the difference.
	REQUIRE( ui::IconFor( "setup.nonexistent" ) == nullptr );
	REQUIRE( ui::IconFor( nullptr ) == nullptr );

	// THE ANTI-COLLISION ASSERTION. Two areas sharing a drawing is the
	// letters bug again in another alphabet, so it is the one property
	// worth failing the build over.
	for ( size_t i = 0; i < ui::IconCount(); ++i )
	{
		for ( size_t j = i + 1; j < ui::IconCount(); ++j )
		{
			const ui::Icon &a = ui::IconSet()[ i ];
			const ui::Icon &b = ui::IconSet()[ j ];
			INFO( a.pszKey << " vs " << b.pszKey );

			bool bIdentical = ( a.nShapes == b.nShapes );
			for ( size_t s = 0; bIdentical && s < a.nShapes; ++s )
			{
				const ui::IconShape &x = a.shapes[ s ];
				const ui::IconShape &y = b.shapes[ s ];
				if ( x.eOp != y.eOp || x.nPoints != y.nPoints || x.flRadius != y.flRadius )
					bIdentical = false;
				for ( size_t p = 0; bIdentical && p < x.nPoints; ++p )
					if ( x.pts[ p ].x != y.pts[ p ].x || x.pts[ p ].y != y.pts[ p ].y )
						bIdentical = false;
			}
			REQUIRE( !bIdentical );
		}
	}
}

TEST_CASE( "icons: every glyph stays inside SPEC 8.0's 24-unit grid", "[overlay_ui]" )
{
	// A coordinate outside the box is not a style problem: the rail centres
	// the 24-unit box on the item, so an outlier is drawn over the item's
	// neighbour or clipped away by the rail's edge. Circles and teardrops
	// are checked at their extents, not just their centres, because that is
	// where they would escape.
	for ( size_t i = 0; i < ui::IconCount(); ++i )
	{
		const ui::Icon &icon = ui::IconSet()[ i ];
		INFO( "icon " << icon.pszKey );

		REQUIRE( icon.nShapes >= 1 );
		REQUIRE( icon.nShapes <= ui::kIconMaxShapes );

		for ( size_t s = 0; s < icon.nShapes; ++s )
		{
			const ui::IconShape &sh = icon.shapes[ s ];
			INFO( "shape " << s );

			// An op that needs a radius must have one; an op that needs
			// points must have enough of them to be a path.
			switch ( sh.eOp )
			{
				case ui::IconOp::Circle:
				case ui::IconOp::HalfDisc:
					REQUIRE( sh.flRadius > 0.0f );
					REQUIRE( sh.nPoints == 1 );
					break;
				case ui::IconOp::Teardrop:
					REQUIRE( sh.flRadius > 0.0f );
					REQUIRE( sh.nPoints == 2 );
					break;
				case ui::IconOp::FillRect:
					REQUIRE( sh.nPoints == 2 );
					break;
				case ui::IconOp::RoundRect:
					// Corners, not a centre: the radius is INSIDE the box,
					// so the plain corner check below is the right bound.
					REQUIRE( sh.flRadius > 0.0f );
					REQUIRE( sh.nPoints == 2 );
					break;
				default:
					REQUIRE( sh.nPoints >= 2 );
					break;
			}
			REQUIRE( sh.nPoints <= ui::kIconMaxPts );

			for ( size_t p = 0; p < sh.nPoints; ++p )
			{
				// The radius is added on both axes for the round ops, so
				// a circle tangent to the box passes and one hanging out
				// of it does not. A teardrop's apex (point 0) is a plain
				// point -- only its centre carries the radius.
				const float r = ( sh.eOp == ui::IconOp::Circle ||
				                  sh.eOp == ui::IconOp::HalfDisc ||
				                  sh.eOp == ui::IconOp::Teardrop ) ? sh.flRadius : 0.0f;
				const float rr = ( sh.eOp == ui::IconOp::Teardrop && p == 0 ) ? 0.0f : r;

				REQUIRE( sh.pts[ p ].x - rr >= 0.0f );
				REQUIRE( sh.pts[ p ].y - rr >= 0.0f );
				REQUIRE( sh.pts[ p ].x + rr <= ui::kIconGrid );
				REQUIRE( sh.pts[ p ].y + rr <= ui::kIconGrid );
			}
		}
	}
}

// I2 (2026-09-27): the icon-collapsed rail's accordion group buttons (four
// then, six since I7's 2026-09-27 regroup, seven since MOTION 2026-10-04). A SEPARATE table from kIcons[]
// (IconForRailGroup(), not IconFor()) -- see Icons.h's own comment -- so
// this is a separate small census rather than folding into the "every
// registered area has one" test above, which must stay a strict
// area<->icon bijection.
TEST_CASE( "icons: every rail group has its own icon, and no two share a drawing", "[overlay_ui]" )
{
	using ui::RailGroup;
	const RailGroup eGroups[] = { RailGroup::Display, RailGroup::Motion, RailGroup::Overlay, RailGroup::Input,
	                              RailGroup::Audio, RailGroup::Misc, RailGroup::Settings, RailGroup::Other };
	const size_t nGroups = sizeof( eGroups ) / sizeof( eGroups[ 0 ] );

	const ui::Icon *pIcons[ 8 ];
	for ( size_t i = 0; i < nGroups; ++i )
	{
		INFO( "group " << ui::RailGroupName( eGroups[ i ] ) );
		pIcons[ i ] = ui::IconForRailGroup( eGroups[ i ] );
		REQUIRE( pIcons[ i ] != nullptr );
		REQUIRE( pIcons[ i ]->nShapes >= 1 );
		REQUIRE( pIcons[ i ]->nShapes <= ui::kIconMaxShapes );

		// Same in-grid bound the area glyphs are held to (SPEC §8.0's
		// 24-unit grid) -- a coordinate outside it draws over the rail
		// item above/below or clips at the rail's own edge.
		for ( size_t s = 0; s < pIcons[ i ]->nShapes; ++s )
		{
			const ui::IconShape &sh = pIcons[ i ]->shapes[ s ];
			const float r = ( sh.eOp == ui::IconOp::Circle || sh.eOp == ui::IconOp::HalfDisc ||
			                  sh.eOp == ui::IconOp::Teardrop ) ? sh.flRadius : 0.0f;
			for ( size_t p = 0; p < sh.nPoints; ++p )
			{
				REQUIRE( sh.pts[ p ].x - r >= 0.0f );
				REQUIRE( sh.pts[ p ].y - r >= 0.0f );
				REQUIRE( sh.pts[ p ].x + r <= ui::kIconGrid );
				REQUIRE( sh.pts[ p ].y + r <= ui::kIconGrid );
			}
		}
	}

	// RailGroup::Nothing -- the accordion's "nothing open" value -- names no
	// real group and has no glyph.
	REQUIRE( ui::IconForRailGroup( RailGroup::Nothing ) == nullptr );

	// THE ANTI-COLLISION ASSERTION, the icon census's own shape, applied to
	// this much smaller table: no two group buttons may draw the same
	// silhouette (that would be the letters bug again, one level up).
	for ( size_t i = 0; i < nGroups; ++i )
	{
		for ( size_t j = i + 1; j < nGroups; ++j )
		{
			INFO( ui::RailGroupName( eGroups[ i ] ) << " vs " << ui::RailGroupName( eGroups[ j ] ) );
			bool bIdentical = ( pIcons[ i ]->nShapes == pIcons[ j ]->nShapes );
			for ( size_t s = 0; bIdentical && s < pIcons[ i ]->nShapes; ++s )
			{
				const ui::IconShape &x = pIcons[ i ]->shapes[ s ];
				const ui::IconShape &y = pIcons[ j ]->shapes[ s ];
				if ( x.eOp != y.eOp || x.nPoints != y.nPoints || x.flRadius != y.flRadius )
					bIdentical = false;
				for ( size_t p = 0; bIdentical && p < x.nPoints; ++p )
					if ( x.pts[ p ].x != y.pts[ p ].x || x.pts[ p ].y != y.pts[ p ].y )
						bIdentical = false;
			}
			REQUIRE( !bIdentical );
		}
	}
}

// =========================================================================
//  Rail order & groups -- requests-2026-09-06.md item 1, REGROUPED to six
//  groups 2026-09-27 (I7, rail regroup task)
// =========================================================================
// The ORIGINAL request: "Reorder the left sidebar: DISPLAY (General,
// Resolution, Upscaling, Frame limiter, HDR, Shaders); MISC (HUD, Mixer,
// Crosshair); SETTINGS (Profiles, System, Appearance); OTHER (Log,
// Changelog)." The user's I7 table, verbatim: "Display: General,
// Resolution, Upscaling [+ the pre-existing three, kept in order --
// 'reorder SOME of the categories']. Overlay: HUD, Crosshair, Zoom, Cursor.
// Input: General [new], Autoclicker, Null binds. Misc: Friends, Mixer.
// Settings: Profiles, System, Appearance, Keybinds [Cursor left]." A pinned
// list, the same shape as the icon census above: written out rather than
// walked off RegisterAll() (which this test binary does not link -- see
// that test's own comment), so this is the test's own statement of what
// the rail must draw, and the one place a future edit to Registry.cpp's
// kRailOrder has to agree with.
//
// input.general is now a registered Area too (PanelInput.cpp, landed
// 2026-09-27, the sibling task this comment used to be waiting on) -- its
// SLOT was already named here before that landed, since this test pins the
// TABLE (ui::RailOrder(), Registry.cpp's raw kRailOrder), not which of its
// ids FindArea() can currently resolve. See Registry.h's own comment on the
// RailGroup enum and Registry::RailAreas() for the "a slot with no
// registered area is skipped, not a crash" contract that makes landing the
// table and the area in separate commits safe.
TEST_CASE( "rail: the eight groups are in the order the request named", "[overlay_ui]" )
{
	struct Expected { const char *pszId; ui::RailGroup eGroup; };
	const Expected expected[] = {
		{ "display.general",       ui::RailGroup::Display },
		{ "display.resolution",    ui::RailGroup::Display },
		{ "display.upscaling",     ui::RailGroup::Display },
		{ "display.frame_limiter", ui::RailGroup::Display },
		{ "display.hdr",           ui::RailGroup::Display },
		{ "image.shaders",         ui::RailGroup::Display },
		// MOTION (2026-10-04): Frame generation moved out of DISPLAY, Motion blur
		// and the Lag spike buffer are new; between DISPLAY and OVERLAY.
		{ "image.framegen",        ui::RailGroup::Motion },
		{ "image.motionblur",      ui::RailGroup::Motion },
		{ "image.lagbuffer",       ui::RailGroup::Motion },
		{ "system.hud",            ui::RailGroup::Overlay },
		{ "system.crosshair",      ui::RailGroup::Overlay },
		{ "system.zoom",           ui::RailGroup::Overlay },
		{ "setup.cursor",          ui::RailGroup::Overlay },
		{ "input.general",         ui::RailGroup::Input },
		{ "system.autoclicker",    ui::RailGroup::Input },
		{ "system.null_binds",     ui::RailGroup::Input },
		{ "system.true_sens",      ui::RailGroup::Input },
		// AUDIO (2026-10-22): Mixer (volume only) and Effects (the compressor),
		// between INPUT and MISC. MISC holds the Steam Overlay area (removed
		// with the Friends list 2026-11-27, restored the same day for it).
		{ "audio.mixer",           ui::RailGroup::Audio },
		{ "audio.effects",         ui::RailGroup::Audio },
		{ "setup.steam_overlay",   ui::RailGroup::Misc },
		{ "setup.profiles",        ui::RailGroup::Settings },
		{ "system.general",        ui::RailGroup::Settings },
		{ "setup.appearance",      ui::RailGroup::Settings },
		{ "setup.keybinds",        ui::RailGroup::Settings },
		{ "system.diagnostics",    ui::RailGroup::Other },
		{ "system.log",            ui::RailGroup::Other },
		{ "system.changelog",      ui::RailGroup::Other },
	};
	const size_t nExpected = sizeof( expected ) / sizeof( expected[ 0 ] );

	REQUIRE( ui::RailOrderCount() == nExpected );
	for ( size_t i = 0; i < nExpected; ++i )
	{
		INFO( "slot " << i << ": " << expected[ i ].pszId );
		REQUIRE( std::string( ui::RailOrder()[ i ].pszAreaId ) == expected[ i ].pszId );
		REQUIRE( ui::RailOrder()[ i ].eGroup == expected[ i ].eGroup );
		REQUIRE( ui::RailGroupForId( expected[ i ].pszId ) == expected[ i ].eGroup );
	}

	// Every entry is claimed exactly once -- the icon census's own
	// anti-collision shape, applied to placement instead of drawing: a
	// duplicated id would silently draw the rail item twice (DrawRail()
	// walks this table once per area id) and a missing one would drop an
	// area off the rail's fixed order (Registry::RailAreas() only ever
	// looks up ids this table names).
	for ( size_t i = 0; i < nExpected; ++i )
		for ( size_t j = i + 1; j < nExpected; ++j )
			REQUIRE( std::string( expected[ i ].pszId ) != expected[ j ].pszId );
}

TEST_CASE( "rail: the group labels are the request's own words", "[overlay_ui]" )
{
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Display ) )  == "DISPLAY" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Motion ) )   == "MOTION" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Overlay ) )  == "OVERLAY" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Input ) )    == "INPUT" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Audio ) )    == "AUDIO" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Misc ) )     == "MISC" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Settings ) ) == "SETTINGS" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Other ) )    == "OTHER" );
}

TEST_CASE( "rail: an id RailOrder() does not name falls back to Other", "[overlay_ui]" )
{
	// The same "never silently drop an area" contract Icons.h's own header
	// comment states for a forgotten icon -- an area added and not yet
	// placed in the table still lands somewhere or the whole set collapses.
	REQUIRE( ui::RailGroupForId( "setup.nonexistent" ) == ui::RailGroup::Other );
}

TEST_CASE( "rail: Registry::RailAreas() follows the fixed order, not registration order", "[overlay_ui]" )
{
	// Registered in the OPPOSITE of the fixed table's order, and with one
	// (audio.mixer) skipped entirely -- if RailAreas() were still walking
	// AreaCount()/AreaAt() in registration order (the bug this exists to
	// prevent), this would come back reversed and full-length instead.
	ui::Registry reg;
	reg.Add( "system.changelog", "Changelog",  ui::Section::System );
	reg.Add( "system.log",       "Log",        ui::Section::System );
	reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );
	reg.Add( "setup.profiles",   "Profiles",   ui::Section::Setup );
	reg.Add( "display.general",  "General",    ui::Section::Display );

	const std::vector<const ui::Area *> areas = reg.RailAreas();
	REQUIRE( areas.size() == 5 );   // audio.mixer never registered -- skipped, not a crash
	REQUIRE( areas[ 0 ]->Id() == "display.general" );
	REQUIRE( areas[ 1 ]->Id() == "setup.profiles" );
	REQUIRE( areas[ 2 ]->Id() == "setup.appearance" );
	REQUIRE( areas[ 3 ]->Id() == "system.log" );
	REQUIRE( areas[ 4 ]->Id() == "system.changelog" );
}

// =========================================================================
//  The rail accordion -- I2 (2026-09-27), D2/D6
// =========================================================================
// The user's own request: "make the categories that we have now look like
// tabs and when one of them is pressed, it extends the options for the
// category like tabs below it." Only one group open at a time; opening one
// closes the others; all-closed is legal. Pure state, no ImGui, exactly the
// same reason RailOrder() above is pinned this way -- see Registry.h's own
// comment on the accordion section.
TEST_CASE( "rail accordion: a header click opens a closed group, closes an open one", "[overlay_ui]" )
{
	using ui::RailGroup;

	// A closed group, clicked: opens (nothing else is tracked to "close" --
	// RailGroup can only ever hold one value, so opening IS closing whatever
	// else was open).
	REQUIRE( ui::AccordionOnHeaderClicked( RailGroup::Nothing, RailGroup::Audio ) == RailGroup::Audio );
	REQUIRE( ui::AccordionOnHeaderClicked( RailGroup::Display, RailGroup::Audio ) == RailGroup::Audio );

	// The OPEN group's own header, clicked again: collapses to Nothing. All
	// four groups closed is an explicitly legal state (D2/D6).
	REQUIRE( ui::AccordionOnHeaderClicked( RailGroup::Audio, RailGroup::Audio ) == RailGroup::Nothing );
	REQUIRE( ui::AccordionOnHeaderClicked( RailGroup::Other, RailGroup::Other ) == RailGroup::Nothing );
}

TEST_CASE( "rail accordion: VisibleRailAreas lists only the open group's rows", "[overlay_ui]" )
{
	using ui::RailGroup;

	ui::Registry reg;
	reg.Add( "display.general",    "General",    ui::Section::Display );
	reg.Add( "display.upscaling",  "Upscaling",  ui::Section::Display );
	reg.Add( "audio.mixer",        "Mixer",      ui::Section::System );
	reg.Add( "audio.effects",      "Effects",    ui::Section::System );
	reg.Add( "setup.profiles",     "Profiles",   ui::Section::Setup );
	reg.Add( "system.log",         "Log",        ui::Section::System );

	const std::vector<const ui::Area *> railAreas = reg.RailAreas();
	REQUIRE( railAreas.size() == 6 );

	// Display open: only its two rows, in RailOrder()'s order -- nothing
	// from Settings or Other leaks in.
	const std::vector<const ui::Area *> display = ui::VisibleRailAreas( railAreas, RailGroup::Display );
	REQUIRE( display.size() == 2 );
	REQUIRE( display[ 0 ]->Id() == "display.general" );
	REQUIRE( display[ 1 ]->Id() == "display.upscaling" );

	// Audio open: Mixer then Effects (2026-10-22) -- likewise nothing else leaks in.
	const std::vector<const ui::Area *> audio = ui::VisibleRailAreas( railAreas, RailGroup::Audio );
	REQUIRE( audio.size() == 2 );
	REQUIRE( audio[ 0 ]->Id() == "audio.mixer" );
	REQUIRE( audio[ 1 ]->Id() == "audio.effects" );

	// RailGroup::Nothing -- every group collapsed -- lists nothing at all.
	REQUIRE( ui::VisibleRailAreas( railAreas, RailGroup::Nothing ).empty() );
}

TEST_CASE( "rail accordion: the busiest group still fits the full-width rail at 1080p", "[overlay_ui]" )
{
	// This is the whole reason the accordion exists: 19 areas in 4 fixed
	// groups already overflow the rail at 1080p/scale 1 as a flat list
	// (content ~= 896px against ~= 878px available -- see this task's own
	// brief). I7 (2026-09-27) split those into six groups, so DISPLAY (6
	// areas) is now the busiest (MOTION, 2026-10-04, took Frame generation
	// out of it and added Motion blur and the Lag spike buffer: seven groups) instead of the old MISC. Every
	// real area, including input.general (PanelInput.cpp, landed
	// 2026-09-27) -- this synthetic registry still builds its own Area for
	// each id rather than linking the real panel files, so
	// railAreas.size() matches RailOrderCount() below the same way it
	// always has, registered under its own real id
	// (RailContentHeightPx() keys off RailGroupFor(), which reads the id),
	// the same ids test_overlay_ui.cpp's icon census and rail-order tests
	// above pin.
	ui::Registry reg;
	const char *pszAllAreas[] = {
		"display.general", "display.resolution", "display.upscaling",
		"display.frame_limiter", "display.hdr", "image.shaders",
		"image.framegen", "image.motionblur", "image.lagbuffer",
		"system.hud", "system.crosshair", "system.zoom", "setup.cursor",
		"input.general", "system.autoclicker", "system.null_binds", "system.true_sens",
		"audio.mixer", "audio.effects",
		"setup.profiles", "system.general", "setup.appearance",
		"setup.keybinds", "setup.steam_overlay",
		"system.diagnostics", "system.log", "system.changelog",
	};
	for ( const char *pszId : pszAllAreas )
		reg.Add( pszId, pszId, ui::Section::Display );

	const std::vector<const ui::Area *> railAreas = reg.RailAreas();
	REQUIRE( railAreas.size() == ui::RailOrderCount() );

	// SPEC's own numbers, restated here rather than imported, so this test
	// fails loudly if either the slab fraction or the slab bar height ever
	// changes without someone re-checking this fits: rail height = (by default) 0.85 x
	// surface height, minus the 40px slab bar (Layout.h's shelltok::kSurfFrac
	// and Shell.cpp's own slab bar height).
	const float flSurfaceH        = 1080.0f;
	const float flSlabBarH        = 40.0f;
	const float flAvailableHeight = flSurfaceH * 0.85f - flSlabBarH;

	using ui::RailGroup;
	const RailGroup eGroups[] = { RailGroup::Display, RailGroup::Motion, RailGroup::Overlay, RailGroup::Input,
	                              RailGroup::Audio, RailGroup::Misc, RailGroup::Settings, RailGroup::Other };
	for ( RailGroup eGroup : eGroups )
	{
		INFO( "group " << ui::RailGroupName( eGroup ) );
		const float flHeight = ui::RailContentHeightPx( railAreas, eGroup );
		REQUIRE( flHeight <= flAvailableHeight );
	}

	// Every group closed is the shortest state of all -- just the seven
	// headers -- so it fits too, trivially, but is worth pinning since a
	// future edit could add a seventh header advance somewhere and this
	// would catch it before the "any one group open" case above got
	// anywhere near the limit.
	REQUIRE( ui::RailContentHeightPx( railAreas, RailGroup::Nothing ) <= flAvailableHeight );
}

// =========================================================================
//  The rail accordion's row-reveal animation -- I5 (2026-09-27)
// =========================================================================
// The user, on I3's own result: "the spacing towards the last shown module
// and the next category is zero, but it should get half of the spacing
// thats on the top (top decreases, bottom increases)."
TEST_CASE( "rail accordion: RowVisibleHeightPx clips and gates a growing/shrinking row block", "[overlay_ui]" )
{
	const float flItemH = ui::railmetrics::kItemH;   // 40

	// A block shorter than one row: nothing of row 0 is visible yet, and a
	// later row (fully past the block) is not visible at all.
	REQUIRE( ui::RowVisibleHeightPx( 0.0f, 0, flItemH ) == 0.0f );
	REQUIRE( ui::RowVisibleHeightPx( 15.0f, 0, flItemH ) == 15.0f );      // row 0, mid-reveal
	REQUIRE( ui::RowVisibleHeightPx( 15.0f, 1, flItemH ) == 0.0f );       // row 1, not reached yet

	// A block exactly two rows tall: both fully visible, a third is not.
	REQUIRE( ui::RowVisibleHeightPx( flItemH * 2.0f, 0, flItemH ) == flItemH );
	REQUIRE( ui::RowVisibleHeightPx( flItemH * 2.0f, 1, flItemH ) == flItemH );
	REQUIRE( ui::RowVisibleHeightPx( flItemH * 2.0f, 2, flItemH ) == 0.0f );

	// A block two-and-a-half rows tall: row 2 is the PARTIAL one, clipped
	// to exactly the remainder -- this is the "hit-testing only for fully
	// visible rows" line DrawRail() draws: bFullyVisible is this value
	// compared against flItemH, and only a whole row passes.
	REQUIRE_THAT( ui::RowVisibleHeightPx( flItemH * 2.5f, 2, flItemH ),
	              Catch::Matchers::WithinAbs( flItemH * 0.5f, 1e-4f ) );

	// Clamped, not extrapolated: a block "taller" than a row's own share
	// still reports at most flItemH for that row (RailContentHeightPx()'s
	// own rest-state call always passes an EXACT `count * kItemH`, so this
	// only matters for a caller that passes something looser).
	REQUIRE( ui::RowVisibleHeightPx( flItemH * 99.0f, 0, flItemH ) == flItemH );

	// A negative row index (should never happen -- Walk()'s own nRowIndex
	// starts at 0 and only increments) reports not-visible rather than
	// underflowing the subtraction.
	REQUIRE( ui::RowVisibleHeightPx( flItemH, -1, flItemH ) == 0.0f );
}

TEST_CASE( "rail accordion: I5 spacing splits the open group's gap top/bottom, total unchanged", "[overlay_ui]" )
{
	using namespace ui::railmetrics;
	using ui::RailGroup;

	// A small synthetic rail: two areas in Display, one in Misc, one in
	// Settings -- real ids (RailGroupForId() keys off them), a shape small
	// enough to hand-derive the expected height from railmetrics'
	// constants directly, alongside RailContentHeightPx()'s own answer.
	ui::Registry reg;
	reg.Add( "display.general",    "General",   ui::Section::Display );
	reg.Add( "display.resolution", "Res",       ui::Section::Display );
	reg.Add( "audio.mixer",        "Mixer",     ui::Section::System );
	reg.Add( "setup.profiles",     "Profiles",  ui::Section::Setup );
	const std::vector<const ui::Area *> railAreas = reg.RailAreas();
	REQUIRE( railAreas.size() == 4 );

	// Misc (1 area) open, with a group BEFORE it (Display, closed) and a
	// group AFTER it (Settings, closed) -- the ordinary case, where the
	// trailing half-gap I5 adds has a next header to be measured against.
	// kPad + Display-header(kHeaderH+kHeaderGap, closed) +
	// Misc-header(kHeaderH+kHeaderGapOpen) + Misc-rows(1*kItemH) +
	// trailing-half-gap(kHeaderGapOpen) + Settings-header(kHeaderH+
	// kHeaderGap, closed) + kPad.
	const float flExpectedMiscOpen =
		kPad
		+ ( kHeaderH + kHeaderGap )
		+ ( kHeaderH + kHeaderGapOpen )
		+ 1.0f * kItemH
		+ kHeaderGapOpen
		+ ( kHeaderH + kHeaderGap )
		+ kPad;
	// audio.mixer is this table's one "middle group" area (its group was Misc
	// before 2026-10-22, Audio since); the arithmetic does not care which.
	REQUIRE_THAT( ui::RailContentHeightPx( railAreas, RailGroup::Audio ),
	              Catch::Matchers::WithinAbs( flExpectedMiscOpen, 1e-4f ) );

	// Total stays the same as the OLD (pre-I5) formula would have given for
	// this shape -- kHeaderGap above the first row, nothing below the
	// last, uniformly -- "top decreases, bottom increases", not "shorter
	// overall": (kHeaderH+kHeaderGap) x2 [Display, Settings, both closed,
	// unaffected by I5] + (kHeaderH+kHeaderGap) [Misc's header, the OLD
	// full gap] + 1*kItemH [Misc's rows] + kPad*2.
	const float flOldFormulaMiscOpen =
		kPad + ( kHeaderH + kHeaderGap ) + ( kHeaderH + kHeaderGap ) + 1.0f * kItemH
		+ ( kHeaderH + kHeaderGap ) + kPad;
	REQUIRE_THAT( flExpectedMiscOpen, Catch::Matchers::WithinAbs( flOldFormulaMiscOpen, 1e-4f ) );

	// Settings (the LAST group in this synthetic table) open instead: there
	// is no following header to spend the trailing half-gap against, so
	// I5's own total is exactly kHeaderGapOpen SHORTER than the old
	// formula -- "top decreases" with nothing on the far side left to
	// "increase" against.
	const float flExpectedSettingsOpen =
		kPad
		+ ( kHeaderH + kHeaderGap )        // Display, closed
		+ ( kHeaderH + kHeaderGap )        // Misc, closed
		+ ( kHeaderH + kHeaderGapOpen )    // Settings, open -- halved gap above its row
		+ 1.0f * kItemH                    // Settings' one row -- no trailing gap, nothing follows
		+ kPad;
	REQUIRE_THAT( ui::RailContentHeightPx( railAreas, RailGroup::Settings ),
	              Catch::Matchers::WithinAbs( flExpectedSettingsOpen, 1e-4f ) );
	REQUIRE_THAT( flExpectedSettingsOpen,
	              Catch::Matchers::WithinAbs( flOldFormulaMiscOpen - kHeaderGapOpen, 1e-4f ) );

	// And kHeaderGapOpen really is half of kHeaderGap -- the "half of the
	// spacing thats on the top" the user asked for, pinned so a future
	// edit to either constant cannot silently drift the two apart.
	REQUIRE_THAT( kHeaderGapOpen, Catch::Matchers::WithinAbs( kHeaderGap * 0.5f, 1e-6f ) );

	// I6 (2026-09-27, post-QC round 3): the ratio above was already true at
	// I5's kHeaderGap = 8, and QC still measured the result as "barely
	// visible" -- half of 8 is 4, and a 4px gap does not read as a gap at
	// scale 1. So the RATIO alone is not the property worth pinning; the
	// resulting gap being big enough to SEE is. 5px is the floor this pass
	// judged perceptible (the shipped value is 6); a future edit shrinking
	// kHeaderGap back toward 8 re-opens the user's own complaint, and now
	// fails here rather than in another round of vision QC.
	REQUIRE( kHeaderGapOpen >= 5.0f );

	// ... and an open group's header-to-row gap stays TIGHTER than the gap
	// between two CLOSED headers, which is what makes its rows read as
	// belonging to the header above them rather than as a separate band
	// (QC's "a slightly tighter gap under the open header").
	REQUIRE( kHeaderGapOpen < kHeaderGap );
}

// =========================================================================
//  The rail accordion's TWO independent heights -- I7 (2026-09-27)
// =========================================================================
// The user: "When i open a category above the currently open one, it
// animates nicely, but when i open one below, it doesnt." Root cause and
// fix are both in Registry.h's own RailAccordionAnim comment. These pin the
// pure STATE MACHINE -- that a switch starts the old group shrinking from
// wherever it was and the new group growing from zero, CONCURRENTLY, and
// that both eventually reach their targets -- which is symmetric by
// construction (the struct carries no notion of table position at all, so
// it cannot itself distinguish "opening above" from "opening below"; that
// distinction lived entirely in the OLD single-slot bug). The on-screen
// consequence (a header's y no longer jumping) needs Shell.cpp's own
// Walk() and an ImGui context, which this test binary does not link -- see
// this task's own verification captures for that half.
TEST_CASE( "rail accordion: opening a group starts it growing from 0 and the old one shrinking from its own height", "[overlay_ui]" )
{
	using ui::RailGroup;
	using ui::RailAccordionAnim;

	RailAccordionAnim s;
	REQUIRE( s.eOpenGroup == RailGroup::Nothing );
	REQUIRE( s.eClosingGroup == RailGroup::Nothing );

	// Nothing -> Display, target 240: one small step starts it growing but
	// does not finish it; nothing is closing (there was nothing open).
	ui::StepRailAccordionAnim( s, RailGroup::Display, 240.0f, 0.16f, 0.02f );
	REQUIRE( s.eOpenGroup == RailGroup::Display );
	REQUIRE( s.flOpenH > 0.0f );
	REQUIRE( s.flOpenH < 240.0f );
	REQUIRE( s.eClosingGroup == RailGroup::Nothing );

	// A big enough step (dt >= duration) lands exactly on the target --
	// Approach()'s own contract (t clamps to 1, Ease(1) == 1).
	ui::StepRailAccordionAnim( s, RailGroup::Display, 240.0f, 0.16f, 1.0f );
	REQUIRE( s.flOpenH == 240.0f );
	REQUIRE( s.eClosingGroup == RailGroup::Nothing );

	// Display (settled open, 240) -> Misc (target 80): the SAME call that
	// commands the new group ALSO starts the old one closing, in the same
	// frame -- no frame where only one of the two is in motion.
	ui::StepRailAccordionAnim( s, RailGroup::Audio, 80.0f, 0.16f, 0.02f );
	REQUIRE( s.eOpenGroup == RailGroup::Audio );
	REQUIRE( s.flOpenH > 0.0f );          // growing from 0 ...
	REQUIRE( s.flOpenH < 80.0f );         // ... toward its own target
	REQUIRE( s.eClosingGroup == RailGroup::Display );
	REQUIRE( s.flClosingH > 0.0f );       // shrinking from 240 ...
	REQUIRE( s.flClosingH < 240.0f );     // ... toward 0, CONCURRENTLY with the open above

	// Enough time for both to finish: the opening group lands on its
	// target and the closing one clears itself back to Nothing/0.
	ui::StepRailAccordionAnim( s, RailGroup::Audio, 80.0f, 0.16f, 1.0f );
	REQUIRE( s.eOpenGroup == RailGroup::Audio );
	REQUIRE( s.flOpenH == 80.0f );
	REQUIRE( s.eClosingGroup == RailGroup::Nothing );
	REQUIRE( s.flClosingH == 0.0f );

	// The SAME transition run with the group labels swapped (Misc settled
	// open -> Display) behaves identically in shape -- growing-from-0 and
	// shrinking-from-its-own-height, concurrently -- proving the struct
	// itself treats "which logical group is being superseded" symmetrically
	// regardless of which one a caller later happens to draw above or below
	// the other (that positional question is Shell.cpp's alone).
	RailAccordionAnim t;
	ui::StepRailAccordionAnim( t, RailGroup::Audio, 80.0f, 0.16f, 1.0f );      // settle Audio open
	ui::StepRailAccordionAnim( t, RailGroup::Display, 240.0f, 0.16f, 0.02f ); // switch to Display
	REQUIRE( t.eOpenGroup == RailGroup::Display );
	REQUIRE( t.flOpenH > 0.0f );
	REQUIRE( t.flOpenH < 240.0f );
	REQUIRE( t.eClosingGroup == RailGroup::Audio );
	REQUIRE( t.flClosingH > 0.0f );
	REQUIRE( t.flClosingH < 80.0f );
}

TEST_CASE( "rail accordion: clicking a group shut before it finishes opening reverses from its current height", "[overlay_ui]" )
{
	using ui::RailGroup;
	using ui::RailAccordionAnim;

	RailAccordionAnim s;
	ui::StepRailAccordionAnim( s, RailGroup::Settings, 200.0f, 0.16f, 0.02f );
	const float flPartial = s.flOpenH;
	REQUIRE( flPartial > 0.0f );
	REQUIRE( flPartial < 200.0f );

	// Clicked shut (AccordionOnHeaderClicked would return Nothing here) --
	// the closing slot starts from the PARTIAL height just reached, not
	// from 200 (which it never reached) and not from 0 (which would jump).
	// A tiny positive dt (not exactly 0 -- Approach()'s own dt<=0 contract
	// is "jump straight to target", which would defeat this assertion) so
	// the closing height has barely eased yet, staying close to flPartial
	// rather than landing on it exactly.
	ui::StepRailAccordionAnim( s, RailGroup::Nothing, 0.0f, 0.16f, 0.001f );
	REQUIRE( s.eOpenGroup == RailGroup::Nothing );
	REQUIRE( s.flOpenH == 0.0f );
	REQUIRE( s.eClosingGroup == RailGroup::Settings );
	REQUIRE( s.flClosingH > 0.0f );
	REQUIRE( s.flClosingH < flPartial );
	REQUIRE_THAT( s.flClosingH, Catch::Matchers::WithinAbs( flPartial, flPartial * 0.05f ) );
}

// =========================================================================
//  Slider value -> x -- the handle sits where the fill ends
// =========================================================================
// "The motion blur slider, the dragger is wrong compared to where the line
// actually fills to." The fill was mapped over the full track while the
// handle followed ImGui's int grab, whose travel is inset by half of a grab
// widened to track / (range + 1) -- for Samples 2..8, 1/14 of the track at
// each end. Controls.cpp now places the fill end, the handle centre and the
// default tick with ui::controls::SliderValueX(), and drives SliderBehavior
// with a float so its click/drag travel is that same map. Pinned here.
namespace
{
	// The fraction PaintSlider() feeds SliderValueX() for an int slider.
	float SliderFrac( int n, int nMin, int nMax )
	{
		return (float)( n - nMin ) / (float)( nMax - nMin );
	}
}

TEST_CASE( "slider: handle centre and fill end are one value -> x map", "[overlay_ui]" )
{
	const float flMinX = 100.0f, flW = 492.0f, flHandleW = 8.0f;
	const float flTravel = flW - flHandleW;   // the centre's travel

	struct Case { int nMin, nMax, n; float flExpectedX; };
	const Case cases[] = {
		// Motion blur Samples 2..8 -- the reported slider.
		{ 2, 8, 2, flMinX + 4.0f },
		{ 2, 8, 5, flMinX + 4.0f + flTravel * 0.5f },
		{ 2, 8, 8, flMinX + flW - 4.0f },
		// A 0..100 slider (Blur amount, Sharpness).
		{ 0, 100,   0, flMinX + 4.0f },
		{ 0, 100,  50, flMinX + 4.0f + flTravel * 0.5f },
		{ 0, 100, 100, flMinX + flW - 4.0f },
	};
	for ( const Case &c : cases )
	{
		INFO( c.nMin << ".." << c.nMax << " at " << c.n );
		const float flX = ui::controls::SliderValueX( SliderFrac( c.n, c.nMin, c.nMax ), flMinX, flW, flHandleW );
		REQUIRE_THAT( flX, WithinAbs( c.flExpectedX, 1e-3f ) );
	}

	// At the ends the handle's edges sit flush with the track's caps
	// (issue #86): left edge on trackMin at 0, right edge on trackMax at 1.
	REQUIRE_THAT( ui::controls::SliderValueX( 0.0f, flMinX, flW, flHandleW ) - flHandleW * 0.5f,
	              WithinAbs( flMinX, 1e-3f ) );
	REQUIRE_THAT( ui::controls::SliderValueX( 1.0f, flMinX, flW, flHandleW ) + flHandleW * 0.5f,
	              WithinAbs( flMinX + flW, 1e-3f ) );
}

TEST_CASE( "slider: equal value steps are equal x steps, whatever the minimum", "[overlay_ui]" )
{
	// The int-grab bug made a non-zero-minimum, small-range slider's steps
	// uneven against the fill. On one linear map every step is the same.
	const float flMinX = 0.0f, flW = 600.0f, flHandleW = 8.0f;
	const float flStep = ( flW - flHandleW ) / 6.0f;
	for ( int n = 2; n < 8; n++ )
	{
		INFO( "step " << n << " -> " << n + 1 );
		const float flA = ui::controls::SliderValueX( SliderFrac( n, 2, 8 ), flMinX, flW, flHandleW );
		const float flB = ui::controls::SliderValueX( SliderFrac( n + 1, 2, 8 ), flMinX, flW, flHandleW );
		REQUIRE_THAT( flB - flA, WithinAbs( flStep, 1e-3f ) );
	}
}

TEST_CASE( "slider: the value -> x map clamps its fraction and a narrow track", "[overlay_ui]" )
{
	// Out-of-range fractions land on the ends, never past them.
	REQUIRE_THAT( ui::controls::SliderValueX( -0.5f, 10.0f, 200.0f, 8.0f ), WithinAbs( 14.0f, 1e-4f ) );
	REQUIRE_THAT( ui::controls::SliderValueX(  1.5f, 10.0f, 200.0f, 8.0f ), WithinAbs( 206.0f, 1e-4f ) );
	// A track narrower than the handle: the handle is clamped to the track,
	// so its centre is the track's centre at every value.
	REQUIRE_THAT( ui::controls::SliderValueX( 0.0f, 10.0f, 4.0f, 8.0f ), WithinAbs( 12.0f, 1e-4f ) );
	REQUIRE_THAT( ui::controls::SliderValueX( 1.0f, 10.0f, 4.0f, 8.0f ), WithinAbs( 12.0f, 1e-4f ) );
	// Scale-agnostic: the caller scales the handle (Px(kHandleW)).
	for ( float flScale : { 0.5f, 1.0f, 1.5f, 2.0f } )
	{
		INFO( "scale " << flScale );
		const float flHandleW = 8.0f * flScale;
		REQUIRE_THAT( ui::controls::SliderValueX( 0.0f, 0.0f, 400.0f, flHandleW ),
		              WithinAbs( flHandleW * 0.5f, 1e-4f ) );
	}
}

// =========================================================================
//  HueBody's nine swatches -- requests-2026-09-07.md item 11
// =========================================================================
// "Add one more preset button for the right most color ... This will make
// the slider align with the presets properly." The old math tiled N
// equal-width blocks edge to edge, which put every block's own CENTRE half
// a cell width IN from the true edge -- the actual misalignment. The fix
// spaces N swatch CENTRES evenly across the full width instead, so the
// first and last land exactly on the rail's own endpoints (the same two
// points PlaceFull()'s rail already spans). HueSwatchRect() is the pure
// half of that fix, pinned here the same way SliderValueX() above is.
TEST_CASE( "hue swatches: nine centres evenly span the full width", "[overlay_ui]" )
{
	constexpr int kSwatches = 9;
	const float flMinX = 100.0f;
	const float flMaxX = 460.0f;   // 360px wide -> 45px between centres
	const float flGap  = 4.0f;

	// The first and last swatch centres land exactly on the body's own
	// edges -- the property the user actually asked for ("align with the
	// presets properly"), and the one a screenshot measurement pins to
	// within 1-2px.
	const ImRect rcFirst = ui::controls::HueSwatchRect( flMinX, flMaxX, 0, kSwatches, flGap );
	const ImRect rcLast  = ui::controls::HueSwatchRect( flMinX, flMaxX, kSwatches - 1, kSwatches, flGap );
	REQUIRE_THAT( rcFirst.GetCenter().x, WithinAbs( flMinX, 1e-3f ) );
	REQUIRE_THAT( rcLast.GetCenter().x,  WithinAbs( flMaxX, 1e-3f ) );

	// Every swatch, including the outer two, is the same width -- drawn
	// symmetrically around its own centre, not clipped to half a block.
	for ( int i = 0; i < kSwatches; ++i )
	{
		const ImRect rc = ui::controls::HueSwatchRect( flMinX, flMaxX, i, kSwatches, flGap );
		REQUIRE_THAT( rc.GetWidth(), WithinAbs( rcFirst.GetWidth(), 1e-3f ) );
	}

	// Interior centres are evenly spaced at (width / (kSwatches-1)).
	const float flSpacing = ( flMaxX - flMinX ) / (float)( kSwatches - 1 );
	for ( int i = 1; i < kSwatches - 1; ++i )
	{
		const ImRect rc = ui::controls::HueSwatchRect( flMinX, flMaxX, i, kSwatches, flGap );
		REQUIRE_THAT( rc.GetCenter().x, WithinAbs( flMinX + (float)i * flSpacing, 1e-3f ) );
	}
}

TEST_CASE( "hue swatches: a pathologically small gap never inverts a cell", "[overlay_ui]" )
{
	// A gap wider than the spacing between centres would otherwise make
	// flCellW negative -- clamped to a 1px floor instead of a Min > Max
	// rect no caller could draw.
	const ImRect rc = ui::controls::HueSwatchRect( 0.0f, 8.0f, 4, 9, /* flGapPx */ 100.0f );
	REQUIRE( rc.GetWidth() >= 1.0f );
	REQUIRE( rc.Min.x <= rc.Max.x );
}

// =========================================================================
//  Inspector "PARAMETERS n of N" header -- requests-2026-09-07.md item 12
// =========================================================================
// Shell.cpp hardcoded the Six Budget's ceiling as a literal "6" in this
// string, so it kept reading "of 6" after Registry.cpp's kParamBudget was
// raised to 7 (2026-09-06): a row at the new ceiling read "PARAMETERS 7 of
// 6". ParametersHeaderText() is the pure formatting half of the fix; this
// pins it against ui::ParamBudget() directly so the two can never disagree
// again without a test noticing.
TEST_CASE( "parameters header: reads the live budget, not a hardcoded 6",
           "[overlay_ui]" )
{
	// Raised 8 -> 10, 2026-09-14 (Adaptive Brightness V2's darkening --
	// Registry.cpp's kParamBudget comment). Still a live read, not a
	// second hand-copied literal: this test's own job is to notice if the
	// two ever disagree again, so it is updated to the NEW number rather
	// than made to tolerate either.
	REQUIRE( ui::ParamBudget() == 10 );
	REQUIRE( ui::controls::ParametersHeaderText( 10, ui::ParamBudget() ) ==
	         "PARAMETERS   10 of 10" );
	REQUIRE( ui::controls::ParametersHeaderText( 3, ui::ParamBudget() ) ==
	         "PARAMETERS   3 of 10" );
}

// =========================================================================
//  Selection follows edit -- requests-2026-09-07.md item 8/A
// =========================================================================
// The user: "editing any element should automatically select it, so it also
// pops up in the inspector rail." Shell.cpp's DrawEntryRow used to select a
// row only off its own row-spanning InvisibleButton's click -- but D22's own
// AllowOverlap rule means a press that lands ON an atom (a slider handle, a
// switch, a stepper's -/+, a segmented cell, a dropdown pick) resolves the
// hit test to THAT ATOM, never to the row button beneath it. So dragging a
// slider or flipping a switch on a row that was not already selected
// changed the value but left the wrong row highlighted.
//
// DrawEntryRow itself is file-private (Shell.h's own header comment: this is
// deliberate, "there is no header a category file could include to reach
// into it") and cannot be driven from a test directly. The one line of
// logic the fix adds -- "select on a click OR on a value change" -- is
// extracted as ui::controls::ShouldSelectRow() for the same reason
// SliderValueX() above is, and pinned here as a truth table.
TEST_CASE( "selection: a value change selects the row exactly like a click does",
           "[overlay_ui]" )
{
	// Neither happened: nothing to select.
	REQUIRE_FALSE( ui::controls::ShouldSelectRow( false, false, false ) );

	// The existing behaviour: a raw click on the row (or its label) still
	// selects it, with no value change at all -- e.g. an Action or Facts row.
	REQUIRE( ui::controls::ShouldSelectRow( true, false, false ) );

	// A SIMULATED value change with no click -- exactly what a slider drag, a
	// stepper's -/+ or typed edit, a switch flip, a segmented Choice pick, or
	// a committed Dropdown pick produces when the pointer lands on the atom
	// rather than on the row's own button -- selects the row on its own.
	REQUIRE( ui::controls::ShouldSelectRow( false, true, false ) );

	// 2026-09-08: the third route, and the one the other two missed. A press
	// that lands on a control which changes NO value still selects: opening a
	// dropdown, pressing a slider handle without moving it, and every press
	// inside a composite band (whose own atoms report no change up to the row
	// painter at all).
	REQUIRE( ui::controls::ShouldSelectRow( false, false, true ) );

	// All at once (unusual, but not a special case): still selects.
	REQUIRE( ui::controls::ShouldSelectRow( true, true, true ) );
}

// =========================================================================
//  2026-09-08 -- what counts as "a press landed on this row's control"
// =========================================================================
// The row painters snapshot ImGui's ActiveId either side of submitting their
// control. This is the whole rule that turns the two snapshots into an
// answer, pinned here because getting either half of it wrong is silent:
// dropping the `!= nBefore` test would make EVERY row drawn during a drag
// claim the press (the sheet's selection would follow the mouse down the
// column), and dropping the `!= 0` test would make the frame a drag ENDS
// re-select whichever row happened to be drawn first.
TEST_CASE( "selection: engagement is 'a NEW, non-zero ActiveId, taken right here'",
           "[overlay_ui]" )
{
	// Nothing was active before, something is now: this row's control took
	// the press. The one case that must select.
	REQUIRE( ui::controls::ControlEngaged( 0u, 4242u ) );

	// Nothing active either side -- an ordinary row being painted while the
	// pointer is elsewhere, or merely hovering.
	REQUIRE_FALSE( ui::controls::ControlEngaged( 0u, 0u ) );

	// Something was ALREADY active before this row drew, and still is: a
	// slider on another row is mid-drag. Every other row in the sheet sees
	// exactly this, every frame of that drag, and none of them may steal the
	// selection.
	REQUIRE_FALSE( ui::controls::ControlEngaged( 4242u, 4242u ) );

	// ...including the dragged row itself on frames 2..n: it took ActiveId on
	// frame 1 (which is where the selection moved) and holds it after.
	REQUIRE_FALSE( ui::controls::ControlEngaged( 99u, 99u ) );

	// The release frame: ActiveId falls back to zero while this row draws.
	// The selection already moved on the press; nothing to do here.
	REQUIRE_FALSE( ui::controls::ControlEngaged( 99u, 0u ) );

	// A handover -- one control released and another took it inside this same
	// row's draw. Rare, but it is still this row that was pressed.
	REQUIRE( ui::controls::ControlEngaged( 99u, 100u ) );
}

// =========================================================================
//  D31 -- the palette / launcher panel is centred ONCE, at its row cap
// =========================================================================
// The user's report: *"make sure, that it is vertically centered, in its
// initial state (do not dynamically move it according to the current height,
// just the starting position, with the max amount of elements being displayed
// should be centered ONCE. So it doesnt start moving the search bar, all of
// the sudden"*.
//
// The property under test is a NEGATIVE one -- the query line does not move --
// so the tests below vary the thing that used to move it and assert equality,
// rather than checking one position against a computed constant. A test that
// only checked "y == 325 at 1.0x" would pass just as happily on a version that
// recentres on every keystroke.
namespace
{
	// The launcher's own metrics, taken from the same constants DrawPalette()
	// uses -- not retyped. Scale must be set by the caller first.
	ui::PalettePanel SolveLauncher( float flSurfaceH, int nRowCap = ui::shelltok::kPaletteRowCap )
	{
		return ui::SolvePalettePanel(
			/* flFrameY0  */ 0.0f,
			/* flFrameH   */ flSurfaceH,
			/* flQueryH   */ ui::Px( ui::shelltok::kPaletteQueryH ),
			/* flRowH     */ ui::Px( ui::shelltok::kPaletteRowH ),
			/* flFootH    */ ui::Px( ui::shelltok::kPaletteFootH ),
			/* flMarginPx */ ui::Px( ui::tok::kM ),
			nRowCap );
	}
}

TEST_CASE( "palette panel: the query line does not move with the result count", "[overlay_ui]" )
{
	// THE DEFECT ITSELF. SolvePalettePanel() has no parameter for the match
	// count, so this is really a test that the signature stays that way --
	// which is exactly the guarantee, and the reason it is a pure function
	// rather than a cached y0 with an invalidation rule.
	for ( float flScale : { 0.5f, 1.0f, 2.0f } )
	{
		ScopedScale s( flScale );
		INFO( "display_scale " << flScale );

		const float flSurfaceH = 1080.0f;
		const ui::PalettePanel panel = SolveLauncher( flSurfaceH );

		// Whatever the list holds, the panel is the SAME panel. The only way
		// a caller could move it is by lying about the cap.
		for ( int nMatches : { 0, 1, 3, 9, 60 } )
		{
			INFO( "matches " << nMatches );
			const ui::PalettePanel again = SolveLauncher( flSurfaceH );
			REQUIRE_THAT( again.flTop, WithinAbs( panel.flTop, 1e-4f ) );
			REQUIRE( again.nMaxRows == panel.nMaxRows );
		}
	}
}

TEST_CASE( "palette panel: centred on the CAP's height, not on one row", "[overlay_ui]" )
{
	// The positive half: the fixed position really is the centred position of
	// a FULL panel. Centring a one-row panel would put flTop far lower, which
	// is what "centre it on the current height" would have produced on an
	// empty query -- and the search bar would then have jumped upward as
	// results arrived.
	ScopedScale s( 1.0f );

	const float flSurfaceH = 1080.0f;
	const ui::PalettePanel full = SolveLauncher( flSurfaceH );

	const float flChrome = ui::Px( ui::shelltok::kPaletteQueryH ) + ui::Px( ui::shelltok::kPaletteFootH );
	const float flRowH   = ui::Px( ui::shelltok::kPaletteRowH );

	REQUIRE( full.bFits );
	REQUIRE( full.nMaxRows == ui::shelltok::kPaletteRowCap );
	REQUIRE_THAT( full.flMaxH,
		WithinAbs( flChrome + flRowH * (float)ui::shelltok::kPaletteRowCap, 1e-3f ) );
	REQUIRE_THAT( full.flTop, WithinAbs( ( flSurfaceH - full.flMaxH ) * 0.5f, 1e-3f ) );

	// ...and that is strictly ABOVE where a one-row panel would have been
	// centred, which is the visible symptom the user described.
	const ui::PalettePanel oneRow = SolveLauncher( flSurfaceH, /* nRowCap = */ 1 );
	REQUIRE( full.flTop < oneRow.flTop );
}

TEST_CASE( "palette panel: the list grows downward inside the fixed frame", "[overlay_ui]" )
{
	// The frame's TOP is fixed; its bottom is where the growth shows. This is
	// the arithmetic DrawPalette() then performs, restated as the invariant
	// it has to preserve: for any visible row count, the panel's top is the
	// same and only its bottom moves.
	ScopedScale s( 1.0f );

	const ui::PalettePanel panel = SolveLauncher( 1080.0f );
	const float flChrome = ui::Px( ui::shelltok::kPaletteQueryH ) + ui::Px( ui::shelltok::kPaletteFootH );
	const float flRowH   = ui::Px( ui::shelltok::kPaletteRowH );

	float flPrevBottom = -1.0f;
	for ( int nVisible = 1; nVisible <= panel.nMaxRows; ++nVisible )
	{
		const float flH      = flChrome + flRowH * (float)nVisible;
		const float flBottom = panel.flTop + flH;

		INFO( "visible rows " << nVisible );
		REQUIRE( flBottom > flPrevBottom );   // grows DOWNWARD
		flPrevBottom = flBottom;
	}

	// The full list still ends inside the surface it was solved against.
	REQUIRE( flPrevBottom <= 1080.0f );
}

TEST_CASE( "palette panel: at 2.0x the maximum is the FITTING maximum", "[overlay_ui]" )
{
	// The 2.0x rule. On a surface too short for the cap's worth of rows the
	// panel does not overflow and is not clamped afterwards -- it is solved
	// SHORTER, and centred once at that shorter height. Still fixed, just
	// fewer rows.
	ScopedScale s( 2.0f );

	const float flSurfaceH = 600.0f;
	const ui::PalettePanel panel = SolveLauncher( flSurfaceH );

	REQUIRE( panel.bFits );
	REQUIRE( panel.nMaxRows >= 1 );
	REQUIRE( panel.nMaxRows < ui::shelltok::kPaletteRowCap );  // the cap did NOT fit

	// Centred at the height it actually took, and wholly on screen.
	REQUIRE_THAT( panel.flTop, WithinAbs( ( flSurfaceH - panel.flMaxH ) * 0.5f, 1e-3f ) );
	REQUIRE( panel.flTop >= ui::Px( ui::tok::kM ) );
	REQUIRE( panel.flTop + panel.flMaxH <= flSurfaceH - ui::Px( ui::tok::kM ) + 1e-3f );
}

TEST_CASE( "palette panel: too short for even one row anchors at the top margin", "[overlay_ui]" )
{
	// The other half of the 2.0x rule. Centring a panel taller than its frame
	// pushes the QUERY LINE off the top edge -- losing the thing you type
	// into. Top-anchored, the query line and the first row survive and the
	// footer legend is what falls off the bottom, which is the cheaper loss.
	ScopedScale s( 2.0f );

	const float flSurfaceH = 250.0f;
	const ui::PalettePanel panel = SolveLauncher( flSurfaceH );

	REQUIRE_FALSE( panel.bFits );
	REQUIRE( panel.nMaxRows == 1 );                  // never zero rows
	REQUIRE( panel.flMaxH > flSurfaceH );            // genuinely does not fit
	REQUIRE_THAT( panel.flTop, WithinAbs( ui::Px( ui::tok::kM ), 1e-3f ) );

	// The query line is on screen, which is the whole point of anchoring.
	REQUIRE( panel.flTop + ui::Px( ui::shelltok::kPaletteQueryH ) < flSurfaceH );
}

TEST_CASE( "palette panel: only scale and surface size move it", "[overlay_ui]" )
{
	// The invalidation rule, asserted rather than merely documented. Changing
	// either real input moves the panel; nothing else can, because nothing
	// else is an input.
	float flAtScale[ 3 ] = {};
	int   i = 0;
	for ( float flScale : { 0.5f, 1.0f, 2.0f } )
	{
		ScopedScale s( flScale );
		flAtScale[ i++ ] = SolveLauncher( 1080.0f ).flTop;
	}
	REQUIRE( flAtScale[ 0 ] != flAtScale[ 1 ] );
	REQUIRE( flAtScale[ 1 ] != flAtScale[ 2 ] );

	// A taller surface centres it lower; the same surface always agrees with
	// itself.
	ScopedScale s( 1.0f );
	REQUIRE( SolveLauncher( 1080.0f ).flTop > SolveLauncher( 720.0f ).flTop );
}

// =========================================================================
//  Profiles v2 (2026-09-06): the registry's session seam
// =========================================================================
// The Profiles area installs three registry-wide things: a default badge
// every area inherits, an inheritance seam every row's marker asks, and a
// List composite whose value is an index into its items. Each is pinned
// here on a bare registry, no config layer.
TEST_CASE( "badge: an area without its own falls back to the registry default", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;

	ui::Area &crosshair = reg.Add( "system.crosshair", "Crosshair", ui::Section::System );
	ui::Area &appearance = reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );
	appearance.Badge( []{ return std::string( "global only" ); } );

	// Before the Profiles area registers: no badge, exactly as before.
	REQUIRE( crosshair.BadgeText().empty() );

	std::string sSession = "[Game] Rust";
	reg.DefaultBadge( [ &sSession ]{ return sSession; } );
	REQUIRE( crosshair.BadgeText() == "[Game] Rust" );
	sSession = "Casual (launch)";
	REQUIRE( crosshair.BadgeText() == "Casual (launch)" );

	// An area's own badge still wins -- Appearance keeps "global only"
	// whatever the session edits, which is the whole point of it.
	REQUIRE( appearance.BadgeText() == "global only" );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "inheritance: a row resolves to its Key() or its id, and answers None without the seam", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "system.hud", "HUD", ui::Section::System );

	bool bEnabled = true;
	int  nLength  = 12;
	float flStrength = 1.0f;
	ui::Entry &hud = a.Switch( "hud.enabled", "Show HUD", ui::Bind( &bEnabled ) )
		.Help( "h" ).Key( "fps_display.enabled" );
	ui::Entry &len = a.Slider( "crosshair.line_length", "Length", ui::Bind( &nLength ) )
		.Help( "h" );
	ui::Entry &vib = a.Switch( "image.shaders.vibrancy", "Vibrancy", ui::Bind( &bEnabled ) )
		.Help( "h" ).Key( "reshade.vibrancy.enabled" );
	vib.Param( "strength", "Saturation", ui::Bind( &flStrength ) )
		.Help( "h" ).Key( "reshade.vibrancy.strength" );

	// The key a declaration resolves to: the declared one, else the id.
	REQUIRE( ui::Registry::KeyOf( hud ) == "fps_display.enabled" );
	REQUIRE( ui::Registry::KeyOf( len ) == "crosshair.line_length" );
	REQUIRE( ui::Registry::KeyOf( vib.ParamAt( 0 ) ) == "reshade.vibrancy.strength" );

	// No seam registered: every row is None, so no marker can appear and
	// the Inspector prints nothing -- the state of every build before
	// Profiles v2, and of a test binary that never links the config layer.
	REQUIRE( reg.KeyStateFor( hud ) == ui::InheritState::Plain );
	REQUIRE( reg.InheritedParent().empty() );
	REQUIRE_FALSE( reg.ResetKeyToInherited( "fps_display.enabled" ) );

	// With the seam: the shell asks by resolved key and gets the answer the
	// config layer would give. A key the layer does not know is None even
	// though the row has a binding -- the "audio.stream" case.
	std::vector<std::string> vReset;
	reg.Inheritance(
		[]{ return std::string( "Comp" ); },
		[]( const std::string &sKey )
		{
			if ( sKey == "fps_display.enabled" ) return ui::InheritState::Overridden;
			if ( sKey == "crosshair.line_length" || sKey == "reshade.vibrancy.strength" )
				return ui::InheritState::Inherited;
			return ui::InheritState::Plain;
		},
		[ &vReset ]( const std::string &sKey ) { vReset.push_back( sKey ); return true; } );

	REQUIRE( reg.InheritedParent() == "Comp" );
	REQUIRE( reg.KeyStateFor( hud ) == ui::InheritState::Overridden );
	REQUIRE( reg.KeyStateFor( len ) == ui::InheritState::Inherited );
	REQUIRE( reg.KeyStateFor( vib ) == ui::InheritState::Plain );
	REQUIRE( reg.KeyStateFor( vib.ParamAt( 0 ) ) == ui::InheritState::Inherited );
	REQUIRE( reg.ResetKeyToInherited( ui::Registry::KeyOf( hud ) ) );
	REQUIRE( vReset == std::vector<std::string>{ "fps_display.enabled" } );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "list composite: its value steps across its items and its verbs are declared", "[overlay_ui]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &a = reg.Add( "setup.profiles", "Profiles", ui::Section::Setup );

	int nSelected = 1;
	int nCreate = 0, nDelete = 0;
	bool bLast = true;
	ui::Entry &list = a.Composite( "profiles.list", "Profiles", ui::CompositeKind::List, ui::Bind( &nSelected ) )
		.Items( []{
			return std::vector<ui::ListItem>{ { "Rust", "[Game]", "inherits Comp" }, { "Comp", "", "" }, { "Casual", "", "" } };
		} )
		.ListAction( "Create", [ & ]{ ++nCreate; } )
		.ListAction( "Delete", [ & ]{ ++nDelete; }, true,
			[ & ]{ return bLast ? std::string( "last profile" ) : std::string(); } )
		.Help( "h" );

	REQUIRE( list.ListItems().size() == 3 );
	REQUIRE( list.ListActionCount() == 2 );
	REQUIRE( list.ListActionAt( 1 ).bDanger );
	REQUIRE( list.ListActionAt( 1 ).fnDisabledReason() == "last profile" );
	bLast = false;
	REQUIRE( list.ListActionAt( 1 ).fnDisabledReason().empty() );
	list.ListActionAt( 0 ).fn();
	REQUIRE( nCreate == 1 );
	REQUIRE( nDelete == 0 );

	// bOnDoubleClick defaults to false for a verb that never asked for it --
	// Profiles' own Create/Delete, exactly as declared just above, are not
	// wired to a double-click, and are not meant to be (2026-09-14: added for
	// a list's Join verb, opt-in per verb, off everywhere else).
	REQUIRE_FALSE( list.ListActionAt( 0 ).bOnDoubleClick );
	REQUIRE_FALSE( list.ListActionAt( 1 ).bOnDoubleClick );

	// Left/Right on the band step the index like a Choice steps its
	// options: one item, stopping at the ends, -1 landing on the first.
	const ui::Adjustable adj = ui::Adjustable::Of( list );
	REQUIRE( ui::CanAdjust( adj ) );
	REQUIRE( ui::AdjustValue( adj, +1, false ) );
	REQUIRE( nSelected == 2 );
	REQUIRE_FALSE( ui::AdjustValue( adj, +1, false ) );
	REQUIRE( nSelected == 2 );
	nSelected = -1;
	REQUIRE( ui::AdjustValue( adj, -1, false ) );
	REQUIRE( nSelected == 0 );

	// The list is not read-only (it has a real setter) and, unlike a
	// Graph, is offered by the palette.
	REQUIRE_FALSE( list.ReadOnly() );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "list composite: a verb can opt into firing on a double-click too", "[overlay_ui]" )
{
	// A list with Join and Refresh verbs (2026-09-14): Join is the one verb marked
	// bOnDoubleClick, Refresh is not -- see Shell.cpp's CompositeKind::List case, which is what actually reads
	// this flag at draw time. This is the declaration half only: that a verb
	// asking for it gets it, one that does not stays false, and nothing about
	// an ordinary verb's own fn()/bDanger/fnDisabledReason changes underneath.
	ui::Registry reg;
	ui::Area &a = reg.Add( "system.test_list", "Test list", ui::Section::System );

	int nJoin = 0, nRefresh = 0;
	ui::Entry &list = a.Composite( "test.list", "Test list", ui::CompositeKind::List, ui::Bind( &nJoin ) )
		.Items( []{ return std::vector<ui::ListItem>{ { "atze", "[Join]", "" } }; } )
		.ListAction( "Join", [ & ]{ ++nJoin; }, /* bDanger */ false, {}, /* bOnDoubleClick */ true )
		.ListAction( "Refresh", [ & ]{ ++nRefresh; } )
		.Help( "h" );

	REQUIRE( list.ListActionCount() == 2 );
	REQUIRE( list.ListActionAt( 0 ).sLabel == "Join" );
	REQUIRE( list.ListActionAt( 0 ).bOnDoubleClick );
	REQUIRE_FALSE( list.ListActionAt( 1 ).bOnDoubleClick );

	list.ListActionAt( 0 ).fn();
	REQUIRE( nJoin == 1 );
	REQUIRE( nRefresh == 0 );
}

// =========================================================================
//  ListBox -- the Profiles rebuild's widget, tested per this file's own
//  rule: the pure arithmetic (nav stepping, scroll-follow, item layout)
//  needs no ImGui context and lives here. Click/hover/keyboard-through-
//  ImGui's-own-event-queue belongs to test_overlay_atoms.cpp's headless
//  harness instead -- see that file's TEST_CASEs tagged "listbox".
// =========================================================================
TEST_CASE( "listbox: Up/Down clamp at the ends rather than wrapping", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;

	// D16.6's no-wrap rule, applied to this list the same way it already
	// applies to a Choice and to the palette's own highlight.
	REQUIRE( ListBoxStep( 0, 5, ListBoxNav::Up ) == 0 );
	REQUIRE( ListBoxStep( 4, 5, ListBoxNav::Down ) == 4 );

	REQUIRE( ListBoxStep( 2, 5, ListBoxNav::Up ) == 1 );
	REQUIRE( ListBoxStep( 2, 5, ListBoxNav::Down ) == 3 );

	// Home/End jump regardless of where the selection currently sits.
	REQUIRE( ListBoxStep( 2, 5, ListBoxNav::Home ) == 0 );
	REQUIRE( ListBoxStep( 2, 5, ListBoxNav::End ) == 4 );
}

TEST_CASE( "listbox: with nothing selected, the first arrow lands inside the list", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;

	// Same "first arrow lands on something real" rule the sheet's own
	// dropdown nav uses (Shell.cpp's RunKeyboard()) rather than stepping off
	// an imaginary -1th row.
	REQUIRE( ListBoxStep( -1, 5, ListBoxNav::Down ) == 0 );
	REQUIRE( ListBoxStep( -1, 5, ListBoxNav::Up ) == 0 );
}

TEST_CASE( "listbox: an empty list has nothing to select, ever", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;

	for ( ListBoxNav eNav : { ListBoxNav::Up, ListBoxNav::Down, ListBoxNav::Home, ListBoxNav::End } )
		REQUIRE( ListBoxStep( -1, 0, eNav ) == -1 );
}

TEST_CASE( "listbox: scroll follows the selection into view and no further", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;

	// 10 items, a 4-row window. Selecting row 7 (below the current page)
	// pulls the window down just far enough to show it, not further.
	REQUIRE( ListBoxScrollForSelection( 0, 7, 4, 10 ) == 4 );

	// Selecting row 1 (above the current page) pulls it back up to exactly
	// that row, not to the top.
	REQUIRE( ListBoxScrollForSelection( 6, 1, 4, 10 ) == 1 );

	// Already-visible selections do not move the window at all.
	REQUIRE( ListBoxScrollForSelection( 2, 3, 4, 10 ) == 2 );

	// The window never scrolls past its own last page, even if it was asked
	// to (a stale scroll offset from a longer list that just got shorter).
	REQUIRE( ListBoxScrollForSelection( 100, -1, 4, 10 ) == 6 );

	// Nothing selected: the offset is only ever clamped, never moved to
	// chase a selection that does not exist.
	REQUIRE( ListBoxScrollForSelection( 3, -1, 4, 10 ) == 3 );
}

TEST_CASE( "listbox: an item's tag, label and secondary text never overlap", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;
	using namespace gamescope::ui;

	// The narrowest a sheet row's own control gets: Lane.h's kLaneMin (200
	// base) is the label+value zone alone, and DrawModal() clamps a whole
	// dialog no narrower than 240 base -- the floor this widget is actually
	// asked to draw inside, in the one host (a Profiles modal) the sketch
	// describes it living in.
	ScopedScale scale( 1.0f );
	const float flPad = Px( tok::kGapLabel );

	for ( float flItemW : { 60.0f, 100.0f, Px( 240.0f ), Px( 420.0f ) } )
	{
		const ImRect rcItem( 0.0f, 0.0f, flItemW, Px( tok::kControlH ) );

		for ( float flTagW : { 0.0f, Px( 40.0f ) } )
		{
			for ( float flSecW : { 0.0f, Px( 30.0f ), Px( 120.0f ) } )
			{
				INFO( "itemW=" << flItemW << " tagW=" << flTagW << " secW=" << flSecW );
				const ListBoxItemLayout lay = LayoutListBoxItem( rcItem, flTagW, flSecW, flPad );

				// By construction (Controls.h's own claim): tag ends at or
				// before the label starts, and the label ends at or before
				// the secondary starts. This is the property that makes
				// "overlap" impossible rather than merely unlikely.
				REQUIRE( lay.rcTag.Max.x <= lay.rcLabel.Min.x + 1e-3f );
				REQUIRE( lay.rcLabel.Max.x <= lay.rcSecondary.Min.x + 1e-3f );

				// The label is never negative-width, however narrow the row.
				REQUIRE( lay.rcLabel.Max.x >= lay.rcLabel.Min.x );

				// A secondary too wide for the narrowest row is DROPPED
				// (bSecondaryShown false) rather than drawn overlapping --
				// the label keeps the space instead.
				if ( flSecW > 0.0f && !lay.bSecondaryShown )
					REQUIRE( lay.rcLabel.Max.x > lay.rcSecondary.Min.x - 1.0f );
			}
		}
	}
}

TEST_CASE( "listbox: the secondary column is only sacrificed when it must be", "[overlay_ui]" )
{
	// A row with room to spare keeps the secondary text; the sketch's own
	// "inherits Comp" is exactly this case and must not silently vanish on
	// an ordinary-width list.
	using namespace gamescope::ui::controls;
	using namespace gamescope::ui;
	ScopedScale scale( 1.0f );

	const ImRect rcItem( 0.0f, 0.0f, Px( 420.0f ), Px( tok::kControlH ) );
	const ListBoxItemLayout lay = LayoutListBoxItem( rcItem, 0.0f, Px( 60.0f ), Px( tok::kGapLabel ) );
	REQUIRE( lay.bSecondaryShown );
	REQUIRE( lay.rcSecondary.GetWidth() > 0.0f );
}

// =========================================================================
//  Modal -- the state-machine half only (no ImGui context; see this file's
//  header comment). OpenModal()/CloseModal()/IsModalOpen() touch no ImGui
//  API at all, so the open/closed bookkeeping is testable here exactly like
//  the registry's own state. DrawModal()'s Esc/Enter/click handling, and
//  the "primary fires exactly once" guarantee, are exercised for real
//  against a live frame in test_overlay_atoms.cpp instead.
// =========================================================================
TEST_CASE( "modal: closed by default, and OpenModal opens it", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	REQUIRE_FALSE( IsModalOpen() );

	ModalSpec spec;
	spec.sTitle = "Create profile";
	spec.sPrimaryLabel = "Create";
	OpenModal( spec );

	REQUIRE( IsModalOpen() );
	CloseModal();   // leave the suite's global modal state as we found it
	REQUIRE_FALSE( IsModalOpen() );
}

TEST_CASE( "modal: CloseModal() invokes neither callback", "[overlay_ui]" )
{
	// CloseModal() is documented as a plain withdrawal -- a caller that
	// wants Cancel's side effect calls fnCancel itself. Only DrawModal()'s
	// own Esc/button handling is allowed to invoke it, which is exercised
	// in test_overlay_atoms.cpp where a live frame can press Esc for real.
	using namespace gamescope::ui;

	int nPrimaryCalls = 0, nCancelCalls = 0;
	ModalSpec spec;
	spec.sTitle = "Delete profile?";
	spec.sPrimaryLabel = "Delete";
	spec.bPrimaryDanger = true;
	spec.fnPrimary = [ & ] { ++nPrimaryCalls; };
	spec.fnCancel  = [ & ] { ++nCancelCalls; };

	OpenModal( spec );
	REQUIRE( IsModalOpen() );
	CloseModal();

	REQUIRE_FALSE( IsModalOpen() );
	REQUIRE( nPrimaryCalls == 0 );
	REQUIRE( nCancelCalls == 0 );
}

TEST_CASE( "modal: closing and reopening in sequence works cleanly", "[overlay_ui]" )
{
	// The sequential case every real usage actually is -- Delete's
	// confirmation closes, and the Profiles area may open a different modal
	// (Edit on another row) right afterward. Only a SECOND modal on top of
	// an already-open one is the documented programming error, and this
	// project's test binary links assertions in (no -DNDEBUG on this
	// target -- see build-release/build.ninja), so deliberately triggering
	// that IM_ASSERT() here would abort the whole suite rather than fail
	// one test. That specific guard is therefore exercised by inspection
	// and by the header/.cpp comments recording the intended debug/release
	// split, not by a test that calls OpenModal() twice back to back.
	using namespace gamescope::ui;

	for ( int i = 0; i < 3; ++i )
	{
		ModalSpec spec;
		spec.sTitle = "modal " + std::to_string( i );
		OpenModal( spec );
		REQUIRE( IsModalOpen() );
		CloseModal();
		REQUIRE_FALSE( IsModalOpen() );
	}
}

// =========================================================================
//  Dropdown -- ui-design-guide.md's Dropdown entry (Profiles v2, 2026-09-06).
//  DropdownPopupRect() is pure geometry, no ImGui context, tested here
//  exactly like ModalPrimaryButtonRect()'s replicated geometry is used in
//  test_overlay_atoms.cpp -- except this one IS the production function,
//  not a replica, since Controls.h exposes it precisely so the popup and
//  the tests can never disagree about where it draws (this file's own
//  header comment's rule, same as LayoutListBoxItem()'s). The click-driven
//  open/commit/cancel behaviour needs a live frame and lives in
//  test_overlay_atoms.cpp instead; IsDropdownPopupOpen()/
//  CloseDropdownPopup() are the one slice of that state machine touching
//  no ImGui API, tested here the same way Modal's OpenModal()/CloseModal()/
//  IsModalOpen() bookkeeping is above.
// =========================================================================
TEST_CASE( "dropdown: closed by default, and CloseDropdownPopup is safe when nothing is open", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	REQUIRE_FALSE( IsDropdownPopupOpen() );
	CloseDropdownPopup();   // a no-op withdrawal, not an error, same as CloseModal()
	REQUIRE_FALSE( IsDropdownPopupOpen() );
}

TEST_CASE( "dropdown popup rect: anchored under the box, right-aligned, clamped inside the slab", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	using namespace gamescope::ui::controls;
	ScopedScale scale( 1.0f );

	const ImRect rcSlab( 0.0f, 0.0f, 1920.0f, 1080.0f );
	const ImRect rcAnchor( 700.0f, 300.0f, 800.0f, 300.0f + Px( tok::kControlH ) );

	const ImRect rc = DropdownPopupRect( rcAnchor, rcSlab, Px( 180.0f ), 4, 8 );

	// Drops from directly under the box, right edge lined up with it --
	// the same "value column is right-aligned in its lane" rule Choice's
	// own dropdown value follows.
	REQUIRE_THAT( rc.Min.y, WithinAbs( rcAnchor.Max.y, 1e-3f ) );
	REQUIRE_THAT( rc.Max.x, WithinAbs( rcAnchor.Max.x, 1e-3f ) );

	// Never narrower than the box itself.
	REQUIRE( rc.GetWidth() >= rcAnchor.GetWidth() - 1e-3f );

	// Exactly 4 rows of ListBox()'s own row height -- nItemCount (4) is
	// under nMaxVisibleRows (8), so nothing is capped.
	REQUIRE_THAT( rc.GetHeight(), WithinAbs( Px( tok::kControlH ) * 4.0f, 1e-3f ) );

	// Entirely inside the slab.
	REQUIRE( rc.Min.x >= rcSlab.Min.x );
	REQUIRE( rc.Max.x <= rcSlab.Max.x );
	REQUIRE( rc.Min.y >= rcSlab.Min.y );
	REQUIRE( rc.Max.y <= rcSlab.Max.y );
}

TEST_CASE( "dropdown popup rect: capped to nMaxVisibleRows before it would have to scroll", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	using namespace gamescope::ui::controls;
	ScopedScale scale( 1.0f );

	const ImRect rcSlab( 0.0f, 0.0f, 1920.0f, 1080.0f );
	const ImRect rcAnchor( 700.0f, 300.0f, 800.0f, 300.0f + Px( tok::kControlH ) );

	// 20 saved profiles -- exactly the "unbounded, user-created" case this
	// control exists for. The box stays 8 rows tall; ListBox() itself is
	// what scrolls the rest into view.
	const ImRect rc = DropdownPopupRect( rcAnchor, rcSlab, Px( 180.0f ), 20, 8 );
	REQUIRE_THAT( rc.GetHeight(), WithinAbs( Px( tok::kControlH ) * 8.0f, 1e-3f ) );
}

TEST_CASE( "dropdown popup rect: flips above the anchor when there is no room below", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	using namespace gamescope::ui::controls;
	ScopedScale scale( 1.0f );

	const ImRect rcSlab( 0.0f, 0.0f, 1920.0f, 1080.0f );

	// A box hard against the bottom of the slab -- 8 rows will not fit
	// below it.
	const ImRect rcAnchor( 700.0f, 1060.0f, 800.0f, 1060.0f + Px( tok::kControlH ) );
	const ImRect rc = DropdownPopupRect( rcAnchor, rcSlab, Px( 180.0f ), 8, 8 );

	// It ends at or above the anchor's own top instead of dropping below.
	REQUIRE( rc.Max.y <= rcAnchor.Min.y + 1e-3f );
	REQUIRE( rc.Min.y >= rcSlab.Min.y - 1e-3f );

	// A box near the TOP of the slab, by contrast, keeps the normal
	// below-anchor placement -- the flip is conditional, not unconditional.
	const ImRect rcAnchorTop( 700.0f, 20.0f, 800.0f, 20.0f + Px( tok::kControlH ) );
	const ImRect rcTop = DropdownPopupRect( rcAnchorTop, rcSlab, Px( 180.0f ), 8, 8 );
	REQUIRE_THAT( rcTop.Min.y, WithinAbs( rcAnchorTop.Max.y, 1e-3f ) );
}

TEST_CASE( "dropdown popup rect: grows for a long label, but never past the slab", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	using namespace gamescope::ui::controls;
	ScopedScale scale( 1.0f );

	// A narrow box, a slab too small to hold "content width" -- the width
	// still clamps to the slab rather than overflowing it.
	const ImRect rcSlabNarrow( 0.0f, 0.0f, 260.0f, 1080.0f );
	const ImRect rcAnchorNarrow( 10.0f, 300.0f, 90.0f, 300.0f + Px( tok::kControlH ) );
	const ImRect rcClamped = DropdownPopupRect( rcAnchorNarrow, rcSlabNarrow, 5000.0f, 4, 8 );
	REQUIRE( rcClamped.GetWidth() <= rcSlabNarrow.GetWidth() + 1e-3f );
	REQUIRE( rcClamped.Min.x >= rcSlabNarrow.Min.x - 1e-3f );
	REQUIRE( rcClamped.Max.x <= rcSlabNarrow.Max.x + 1e-3f );

	// A wide slab: the requested content width wins outright over the
	// anchor's own (narrower) width, exactly "at least as wide as the box".
	const ImRect rcSlabWide( 0.0f, 0.0f, 1920.0f, 1080.0f );
	const ImRect rcAnchorWide( 700.0f, 300.0f, 780.0f, 300.0f + Px( tok::kControlH ) );
	const ImRect rcWide = DropdownPopupRect( rcAnchorWide, rcSlabWide, 260.0f, 4, 8 );
	REQUIRE_THAT( rcWide.GetWidth(), WithinAbs( 260.0f, 1e-3f ) );
}

// =========================================================================
//  Appearance's column count -- requests-2026-09-07.md item 10
// =========================================================================
// The Appearance area regressed from two columns to one during the
// 2026-09-06 transparency work (`6d62695`): three dead opacity sliders
// (Window focused/unfocused, Dock) were replaced with one working
// `overlay.window_opacity` slider, dropping the area's row count from 13
// to 11 -- crossing UNDER Layout.cpp's own `kRowsPerColumn == 12` content
// cap (`ceil(11/12) == 1` where `ceil(13/12) == 2`). PanelConfig.cpp is not
// linked here (see the icon census test's own comment on why), so this
// pins the ladder's actual mechanism at the two row counts that matter for
// THIS regression, rather than re-deriving Layout.cpp's own general table
// (already covered by test_overlay_shell.cpp's "the responsive ladder
// reproduces SPEC 8.3's worked table"). PanelConfig.cpp's Diagnostics
// group was split from one Facts row into three (Routing / Font atlas /
// Config location) to restore the count to 13.
TEST_CASE( "layout: 11 rows is one column, 13 is two -- the Appearance boundary", "[overlay_ui]" )
{
	using namespace gamescope::ui;

	// A slab wide enough that width alone would allow two (or three)
	// columns, so the row-count content cap is the only thing under test.
	const Slab slab = Slab::For( 1920.0f, 1080.0f, 1.0f );

	const LadderResult before = Solve( slab, InspectorHost::Column, 11 );
	REQUIRE( before.nColumns == 1 );

	const LadderResult after = Solve( slab, InspectorHost::Column, 13 );
	REQUIRE( after.nColumns == 2 );
}

// =========================================================================
//  The Inspector's before/after comparison strip -- requests-2026-09-08.md
// =========================================================================
// The strip itself needs a captured game frame and a GPU. Everything that
// DECIDES what it looks like does not: the block's geometry, where the two
// labels go, which of the four states it is in, and the pixel maths that
// makes the right half. All four are pinned here, on the same
// "everything with real arithmetic in it is testable headless" split this
// file exists for.
//
// Source of truth: src/Overlay/UI/Controls.h (the layout and the state
// machine), src/Overlay/EffectPreviewMath.h (the pixels),
// superdoc/features/shader-effects.md ("The Inspector's before/after
// preview").
TEST_CASE( "ab preview: the block is a label line plus a 16:9 picture", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	ScopedScale scale( 1.0f );

	// 14 label + 4 gap + 320 * 9/16 = 198.
	REQUIRE_THAT( controls::ComparePreviewHeight( 320.0f ), WithinAbs( 14.0f + 4.0f + 180.0f, 0.01f ) );

	// The height scales with the block, not just the picture: at 2.0x both
	// the label line and the gap double along with everything else.
	ScopedScale twice( 2.0f );
	REQUIRE_THAT( controls::ComparePreviewHeight( 320.0f ), WithinAbs( 28.0f + 8.0f + 180.0f, 0.01f ) );
}

TEST_CASE( "ab preview: the picture is 16:9 and the divider is its midpoint", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	ScopedScale scale( 1.0f );

	const ImRect rcBlock( 100.0f, 200.0f, 420.0f, 200.0f + controls::ComparePreviewHeight( 320.0f ) );
	const controls::ComparePreviewLayout lay = controls::LayoutComparePreview( rcBlock );

	// The picture starts under the label line and is exactly 16:9.
	REQUIRE_THAT( lay.rcImage.Min.y, WithinAbs( 200.0f + 14.0f + 4.0f, 0.01f ) );
	REQUIRE_THAT( lay.rcImage.GetWidth(), WithinAbs( 320.0f, 0.01f ) );
	REQUIRE_THAT( lay.rcImage.GetHeight(), WithinAbs( 180.0f, 0.01f ) );

	// The block's own bottom edge is where the picture ends -- the caller
	// reserves ComparePreviewHeight() and nothing spills past it, which is
	// what keeps the params below at a fixed place.
	REQUIRE_THAT( lay.rcImage.Max.y, WithinAbs( rcBlock.Max.y, 0.01f ) );

	// THE INVARIANT THAT MATTERS: the drawn divider and the column the
	// texture is actually split at are the same line. SplitColumn() splits
	// the 256-wide capture at 128, i.e. exactly half, and the divider is
	// drawn at exactly half the picture's width.
	REQUIRE_THAT( lay.flDividerX, WithinAbs( lay.rcImage.Min.x + lay.rcImage.GetWidth() * 0.5f, 0.01f ) );
	REQUIRE( gamescope::overlay::abpreview::SplitColumn( 256 ) == 128 );
	REQUIRE_THAT( (float)gamescope::overlay::abpreview::SplitColumn( 256 ) / 256.0f,
	              WithinAbs( ( lay.flDividerX - lay.rcImage.Min.x ) / lay.rcImage.GetWidth(), 0.001f ) );
}

TEST_CASE( "ab preview: each label sits over the half it names, outside the picture", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	ScopedScale scale( 1.0f );

	const ImRect rcBlock( 100.0f, 200.0f, 420.0f, 200.0f + controls::ComparePreviewHeight( 320.0f ) );
	const controls::ComparePreviewLayout lay = controls::LayoutComparePreview( rcBlock );

	// Above the picture, never on it: a muted label drawn over arbitrary
	// game content is not a quiet label, it is an unreadable one.
	REQUIRE( lay.rcLeftLabel.Max.y <= lay.rcImage.Min.y );
	REQUIRE( lay.rcRightLabel.Max.y <= lay.rcImage.Min.y );

	// BEFORE owns the left half, AFTER the right, and they meet exactly on
	// the divider -- so each word points at the half it describes.
	REQUIRE_THAT( lay.rcLeftLabel.Min.x, WithinAbs( lay.rcImage.Min.x, 0.01f ) );
	REQUIRE_THAT( lay.rcLeftLabel.Max.x, WithinAbs( lay.flDividerX, 0.01f ) );
	REQUIRE_THAT( lay.rcRightLabel.Min.x, WithinAbs( lay.flDividerX, 0.01f ) );
	REQUIRE_THAT( lay.rcRightLabel.Max.x, WithinAbs( lay.rcImage.Max.x, 0.01f ) );
}

TEST_CASE( "ab preview: every not-ready state names itself", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;

	// Ready is the ONLY state with no message -- there is no way to reach a
	// blank picture box.
	const ComparePreviewStatus ready = ComparePreviewStatusFor( true, true, true );
	REQUIRE( ready.eState == ComparePreviewState::Ready );
	REQUIRE( std::string( ready.pszMessage ).empty() );

	const ComparePreviewStatus noFrame = ComparePreviewStatusFor( true, true, false );
	REQUIRE( noFrame.eState == ComparePreviewState::Placeholder );
	REQUIRE( std::string( noFrame.pszMessage ).find( "over a game" ) != std::string::npos );

	const ComparePreviewStatus off = ComparePreviewStatusFor( false, true, true );
	REQUIRE( off.eState == ComparePreviewState::Placeholder );
	REQUIRE( std::string( off.pszMessage ).find( "Turn Adaptive Brightness on" ) != std::string::npos );

	// Not-SDR wins over "switched off": the switch is greyed out in that
	// case, so "turn it on" would be advice the user cannot take.
	const ComparePreviewStatus hdr = ComparePreviewStatusFor( false, false, false );
	REQUIRE( hdr.eState == ComparePreviewState::Placeholder );
	REQUIRE( std::string( hdr.pszMessage ).find( "SDR" ) != std::string::npos );
}

TEST_CASE( "ab preview: the local map is sampled exactly as the shader samples it", "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	// A 4x4 map with a horizontal ramp; the port must reproduce
	// effects_common.h's ab_local_sample(), clamp-to-edge included.
	float map[16];
	for ( int y = 0; y < 4; y++ )
		for ( int x = 0; x < 4; x++ )
			map[ y * 4 + x ] = (float)x * 0.25f;

	// Dead on a cell centre (cell 1 of 4 spans 0.25..0.50, centre 0.375).
	REQUIRE_THAT( LocalSample( map, 4, 0.375f, 0.5f ), WithinAbs( 0.25f, 1e-5f ) );
	// Halfway between two cell centres is their mean.
	REQUIRE_THAT( LocalSample( map, 4, 0.500f, 0.5f ), WithinAbs( 0.375f, 1e-5f ) );
	// Outside the outermost cell centres it clamps to that cell rather than
	// extrapolating -- the frame edge must not push the gain the wrong way.
	REQUIRE_THAT( LocalSample( map, 4, 0.0f, 0.5f ), WithinAbs( 0.0f, 1e-5f ) );
	REQUIRE_THAT( LocalSample( map, 4, 1.0f, 0.5f ), WithinAbs( 0.75f, 1e-5f ) );
	// No map at all is a zero, never a dereference.
	REQUIRE_THAT( LocalSample( nullptr, 4, 0.5f, 0.5f ), WithinAbs( 0.0f, 1e-5f ) );
}

TEST_CASE( "ab preview: strength 0 is the identity, in both modes", "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	Stats st;
	st.flMean = 0.08f; st.flP2 = 0.02f; st.flP50 = 0.06f; st.flP98 = 0.20f;

	for ( bool bDynamic : { false, true } )
	{
		Params p;
		p.bDynamic = bDynamic;
		p.flStrength = 0.0f;
		float rgb[3] = { 0.10f, 0.40f, 0.90f };
		ApplyPixel( 0.5f, 0.5f, st, p, rgb );
		REQUIRE_THAT( rgb[0], WithinAbs( 0.10f, 1e-6f ) );
		REQUIRE_THAT( rgb[1], WithinAbs( 0.40f, 1e-6f ) );
		REQUIRE_THAT( rgb[2], WithinAbs( 0.90f, 1e-6f ) );
	}
}

TEST_CASE( "ab preview: Compose leaves the left half untouched and lifts the right", "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	// A tiny flat dark frame: 8x2 at code 20, the sort of value Dynamic
	// exists to lift.
	constexpr int kW = 8, kH = 2;
	uint8_t src[ kW * kH * 3 ];
	for ( int i = 0; i < kW * kH * 3; i++ )
		src[i] = 20;

	Stats st;
	st.flMean = 20.0f / 255.0f; st.flP2 = st.flMean; st.flP50 = st.flMean; st.flP98 = st.flMean;

	Params p;
	p.bDynamic = true;
	p.flStrength = 1.0f;
	p.flMinGain = 0.3f; p.flMaxGain = 4.0f; p.flTarget = 0.5f;

	uint8_t dst[ kW * kH * 4 ];
	Compose( src, kW, kH, st, p, dst );

	const int nSplit = SplitColumn( kW );
	for ( int y = 0; y < kH; y++ )
	{
		for ( int x = 0; x < nSplit; x++ )
		{
			// BYTE-IDENTICAL, not "close": the left half is the capture, so
			// nothing may touch it -- that is what makes the two halves a
			// comparison rather than two gradings.
			const uint8_t *pD = dst + ( y * kW + x ) * 4;
			REQUIRE( (int)pD[0] == 20 );
			REQUIRE( (int)pD[1] == 20 );
			REQUIRE( (int)pD[2] == 20 );
			REQUIRE( (int)pD[3] == 255 );
		}
		for ( int x = nSplit; x < kW; x++ )
		{
			const uint8_t *pD = dst + ( y * kW + x ) * 4;
			REQUIRE( (int)pD[0] > 20 );      // a dark frame gets lifted
			REQUIRE( (int)pD[3] == 255 );
		}
	}

	// And the right half is EXACTLY effects_curve.h's answer -- the same
	// text the GPU compiles, not an approximation of it.
	namespace ec = gamescope::effects_curve;
	const float flGain  = ec::ab_dyn_gain( st.flP98, st.flP50, p.flTarget, p.flMinGain, p.flMaxGain );
	const float flGamma = ec::ab_dyn_gamma( st.flP2, st.flP50, flGain, p.flTarget, p.flMinGain, p.flMaxGain );
	const int nExpect = (int)std::lround( ec::ab_dyn_curve( 20.0f / 255.0f, flGain, flGamma ) * 255.0f );
	REQUIRE( (int)dst[ ( 0 * kW + nSplit ) * 4 ] == nExpect );
}

TEST_CASE( "ab preview: Local adaptation at 0 is bit-for-bit the global curve", "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	// The same property effects_curve.h promises for the shader, asserted
	// on the preview's own path: a map that is wildly off the frame's mean
	// must change nothing at all while the strength is 0.
	float map[ 16 * 16 ];
	for ( int i = 0; i < 16 * 16; i++ )
		map[i] = ( i % 2 ) ? 0.9f : 0.01f;

	Stats st;
	st.flMean = 0.30f; st.flP2 = 0.05f; st.flP50 = 0.28f; st.flP98 = 0.70f;
	st.pflLocal = map; st.nGrid = 16;

	Params p;
	p.bDynamic = true; p.flStrength = 1.0f;

	for ( float u : { 0.05f, 0.33f, 0.5f, 0.97f } )
	{
		float a[3] = { 0.2f, 0.5f, 0.8f };
		float b[3] = { 0.2f, 0.5f, 0.8f };
		p.flLocal = 0.0f;
		ApplyPixel( u, 0.5f, st, p, a );

		Stats stNoMap = st;
		stNoMap.pflLocal = nullptr;
		ApplyPixel( u, 0.5f, stNoMap, p, b );

		for ( int i = 0; i < 3; i++ )
			REQUIRE( a[i] == b[i] );
	}
}

TEST_CASE( "ab preview: the 256-entry fast path is equal to the per-pixel one", "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	// Compose() takes a table when the gain and gamma are frame constants
	// (IsUniform()). That is a 46x speed-up, and it is only legitimate if it
	// is EQUAL to the general path, not close to it -- so assert exactly
	// that, over every byte value and both modes, by running the general
	// path's own ApplyPixel() beside it.
	Stats st;
	st.flMean = 0.12f; st.flP2 = 0.03f; st.flP50 = 0.10f; st.flP98 = 0.35f;

	constexpr int kW = 512, kH = 1;   // 256 graded columns == every byte
	std::vector<uint8_t> src( kW * kH * 3 ), dst( kW * kH * 4 );
	for ( int x = 0; x < kW; x++ )
	{
		const uint8_t v = (uint8_t)( x % 256 );
		src[ x * 3 + 0 ] = src[ x * 3 + 1 ] = src[ x * 3 + 2 ] = v;
	}

	for ( bool bDynamic : { false, true } )
	{
		Params p;
		p.bDynamic = bDynamic;
		p.flStrength = 0.8f;   // not 1.0, so the dry/wet blend is exercised too
		REQUIRE( IsUniform( st, p ) );

		Compose( src.data(), kW, kH, st, p, dst.data() );

		for ( int x = SplitColumn( kW ); x < kW; x++ )
		{
			float ref[3];
			ref[0] = ref[1] = ref[2] = src[ x * 3 ] / 255.0f;
			ApplyPixel( ( (float)x + 0.5f ) / (float)kW, 0.5f, st, p, ref );
			const uint8_t nRef = (uint8_t)std::lround( ref[0] * 255.0f );
			REQUIRE( (int)dst[ x * 4 ] == (int)nRef );
		}
	}

	// And Local adaptation switches the table off, because then every pixel
	// has its own gain -- the property the fast path depends on is gone.
	float map[ 16 * 16 ] = {};
	Stats stLocal = st;
	stLocal.pflLocal = map;
	Params pLocal;
	pLocal.bDynamic = true;
	pLocal.flLocal = 0.5f;
	REQUIRE_FALSE( IsUniform( stLocal, pLocal ) );
}

TEST_CASE( "ag preview: Adaptive Gamma takes the same fast path, and the same identities",
           "[overlay_ui]" )
{
	using namespace gamescope::overlay::abpreview;

	// The strip serves BOTH adaptive effects since 2026-09-08 (they are
	// mutually exclusive, so one struct and one branch covers it). Everything
	// the Adaptive Brightness path is held to is asserted here for the gamma
	// path: the 256-entry table is EQUAL to the per-pixel evaluation rather
	// than close to it, Local adaptation at 0 changes nothing at all, and
	// Local adaptation above 0 correctly disqualifies the table.
	Stats st;
	st.flMean = 0.12f; st.flP2 = 0.03f; st.flP50 = 0.10f; st.flP98 = 0.35f;

	constexpr int kW = 512, kH = 1;   // 256 graded columns == every byte
	std::vector<uint8_t> src( kW * kH * 3 ), dst( kW * kH * 4 );
	for ( int x = 0; x < kW; x++ )
	{
		const uint8_t v = (uint8_t)( x % 256 );
		src[ x * 3 + 0 ] = src[ x * 3 + 1 ] = src[ x * 3 + 2 ] = v;
	}

	Params p;
	p.bGamma = true;
	p.flTarget = 0.5f;
	p.flMaxLift = 4.0f;
	p.flMaxDarken = 1.5f;
	p.flStrength = 0.8f;   // not 1.0, so the dry/wet blend is exercised too
	REQUIRE( IsUniform( st, p ) );

	Compose( src.data(), kW, kH, st, p, dst.data() );

	for ( int x = 0; x < SplitColumn( kW ); x++ )
		REQUIRE( (int)dst[ x * 4 ] == (int)src[ x * 3 ] );   // the BEFORE half is untouched
	for ( int x = SplitColumn( kW ); x < kW; x++ )
	{
		float ref[3];
		ref[0] = ref[1] = ref[2] = src[ x * 3 ] / 255.0f;
		ApplyPixel( ( (float)x + 0.5f ) / (float)kW, 0.5f, st, p, ref );
		const uint8_t nRef = (uint8_t)std::lround( ref[0] * 255.0f );
		REQUIRE( (int)dst[ x * 4 ] == (int)nRef );
	}

	// Strength 0 makes the AFTER half byte-identical to the BEFORE half --
	// the same slider-change proof the Adaptive Brightness strip carries.
	Params pOff = p;
	pOff.flStrength = 0.0f;
	Compose( src.data(), kW, kH, st, pOff, dst.data() );
	for ( int x = 0; x < kW; x++ )
		REQUIRE( (int)dst[ x * 4 ] == (int)src[ x * 3 ] );

	// Local adaptation at 0 is bit-for-bit the global exponent, whatever the
	// map says; above 0 the table cannot apply.
	float map[ 16 * 16 ];
	for ( int i = 0; i < 16 * 16; i++ )
		map[i] = ( i % 2 ) ? 0.9f : 0.01f;
	Stats stMap = st;
	stMap.pflLocal = map;
	stMap.nGrid = 16;
	for ( float u : { 0.05f, 0.33f, 0.5f, 0.97f } )
	{
		float a[3] = { 0.2f, 0.5f, 0.8f };
		float b[3] = { 0.2f, 0.5f, 0.8f };
		Params pZero = p;
		pZero.flLocal = 0.0f;
		ApplyPixel( u, 0.5f, stMap, pZero, a );
		ApplyPixel( u, 0.5f, st, pZero, b );
		for ( int i = 0; i < 3; i++ )
			REQUIRE( a[i] == b[i] );
	}
	Params pLocal = p;
	pLocal.flLocal = 0.5f;
	REQUIRE_FALSE( IsUniform( stMap, pLocal ) );
}

TEST_CASE( "abv2 preview: the lift half's aim agrees with the GPU once darkening is active",
           "[overlay_ui][abv2][darken]" )
{
	// V2 darken QC (2026-09-15 S-curve redesign): ApplyPixel()'s bV2 branch
	// used to feed abv2_curve2() the plain abv2_g() aim on the lift half
	// even with Max darken active, while the GPU (cs_effects_layer0.comp)
	// already called abv2_g_lift_scurve() there -- see EffectPreviewMath.h's
	// own comment next to the fix. This asserts the preview now reproduces
	// the GPU's own aim exactly, and that this actually moves a pixel
	// relative to the old (wrong) aim, so a regression back to abv2_g() on
	// this half would be caught here rather than passing silently.
	using namespace gamescope::overlay::abpreview;
	namespace ec = gamescope::effects_curve;

	Stats st;
	st.flV2Anchor = 0.05f;   // a dark content anchor, well below Target -- the
	                          // lift half's own domain, where the rescaled
	                          // aim (z = anchor/target) and the old raw-anchor
	                          // aim disagree most.

	Params p;
	p.bV2 = true;
	p.bV2Scene = true;
	p.flV2Lift = 0.5f;
	p.flV2Target = 0.35f;
	p.flV2MaxLift = 4.0f;
	p.flV2MaxDarken = 2.0f;   // darkening genuinely active
	p.flV2Darken = 0.5f;

	// Below Target -- the LIFT half's own domain, the one abv2_g_lift_scurve()
	// actually feeds into abv2_curve2() (a pixel above Target never reads
	// gLift at all, only gDark, so the divergence this test is guarding
	// against would not show up there).
	const float Y = 0.15f;
	float rgb[3] = { Y, Y, Y };
	ApplyPixel( 0.5f, 0.5f, st, p, rgb );

	const float gRight = ec::abv2_g_lift_scurve( p.flV2Lift, p.flV2Target, st.flV2Anchor,
	                                               p.bV2Scene, p.flV2MaxDarken );
	const float gDark  = ec::abv2_g_dark( p.flV2Darken, p.flV2Target, st.flV2Anchor, p.bV2Scene );
	const float YpRef  = ec::abv2_curve2( Y, gRight, p.flV2MaxLift, p.bV2Knee,
	                                        gDark, p.flV2MaxDarken, p.flV2Target );
	REQUIRE_THAT( rgb[0], WithinAbs( YpRef, 1e-6f ) );

	// The OLD (wrong) aim -- plain abv2_g(), ignoring Max darken -- gives a
	// DIFFERENT number here, since the two functions only agree at Max
	// darken's own floor (D <= 1). If this ever equals YpRef the fix above
	// has regressed back to the old call.
	const float gWrong = ec::abv2_g( p.flV2Lift, p.flV2Target, st.flV2Anchor, p.bV2Scene );
	const float YpWrong = ec::abv2_curve2( Y, gWrong, p.flV2MaxLift, p.bV2Knee,
	                                         gDark, p.flV2MaxDarken, p.flV2Target );
	REQUIRE( std::abs( YpRef - YpWrong ) > 1e-4f );

	// Off switch: at Max darken's own floor (D <= 1) abv2_g_lift_scurve()
	// delegates to abv2_g() byte-for-byte, so the preview's old and new
	// call sites agree there -- no behaviour change at the shipped default.
	Params pOff = p;
	pOff.flV2MaxDarken = 1.0f;
	float rgbOff[3] = { Y, Y, Y };
	ApplyPixel( 0.5f, 0.5f, st, pOff, rgbOff );
	const float gOff = ec::abv2_g( p.flV2Lift, p.flV2Target, st.flV2Anchor, p.bV2Scene );
	const float gDarkOff = ec::abv2_g_dark( pOff.flV2Darken, pOff.flV2Target, st.flV2Anchor, pOff.bV2Scene );
	const float YpOff = ec::abv2_curve2( Y, gOff, pOff.flV2MaxLift, pOff.bV2Knee,
	                                       gDarkOff, pOff.flV2MaxDarken, pOff.flV2Target );
	REQUIRE_THAT( rgbOff[0], WithinAbs( YpOff, 1e-6f ) );
}

// =========================================================================
//  FSR/NIS native-resolution gate (2026-09-22)
// =========================================================================
TEST_CASE( "FilterPassApplies: FSR/NIS run upscaling, at native and on an SDR downscale", "[upscale_filter_gate]" )
{
	const auto sdr = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

	REQUIRE( FilterPassApplies( 0.5f, 0.5f, sdr, false ) );
	REQUIRE( FilterPassApplies( 1.0f, 1.0f, sdr, false ) );
	REQUIRE( FilterPassApplies( 1.5f, 1.5f, sdr, false ) );
	REQUIRE( FilterPassApplies( 0.5f, 1.5f, GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR, false ) );

	// The shrink pass is SDR RGB only; anything else is filtered unless it downscales.
	for ( auto cs : { GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB, GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ,
	                  GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU } )
	{
		REQUIRE( FilterPassApplies( 0.5f, 0.5f, cs, false ) );
		REQUIRE( FilterPassApplies( 1.0005f, 1.0005f, cs, false ) );
		REQUIRE_FALSE( FilterPassApplies( 1.5f, 1.5f, cs, false ) );
		REQUIRE_FALSE( FilterPassApplies( 0.5f, 1.5f, cs, false ) );
	}
	REQUIRE( FilterPassApplies( 1.0f, 1.0f, sdr, true ) );
	REQUIRE_FALSE( FilterPassApplies( 1.5f, 1.0f, sdr, true ) );
}

TEST_CASE( "FilterShrunkSize / FilterNeedsEasu", "[upscale_filter_gate]" )
{
	// Native (within rounding) and upscaled axes keep the texture's size.
	REQUIRE( FilterShrunkSize( 1920, 1.0f ) == 1920 );
	REQUIRE( FilterShrunkSize( 1920, 1.0005f ) == 1920 );
	REQUIRE( FilterShrunkSize( 1280, 1280.0f / 1920.0f ) == 1280 );
	// Downscaled: the on-screen size, not one short of it through float division.
	for ( uint32_t uSrc = 721; uSrc <= 7680; uSrc++ )
	{
		for ( uint32_t uDst : { 720u, 1080u, 1200u, 1920u, 2560u, 3440u } )
		{
			if ( uSrc < uDst + 8 )
				continue;
			const float flScale = float( 1.0 / float( double( uDst ) / uSrc ) );
			REQUIRE( FilterShrunkSize( uSrc, flScale ) == uDst );
		}
	}
	// A vanishing destination never gives a zero-sized image.
	REQUIRE( FilterShrunkSize( 1920, 1.0e9f ) == 1 );

	REQUIRE( FilterNeedsEasu( 0.5f, 0.5f ) );
	REQUIRE( FilterNeedsEasu( 1.0f, 1.0f ) );
	REQUIRE( FilterNeedsEasu( 0.5f, 1.5f ) );
	REQUIRE_FALSE( FilterNeedsEasu( 1.5f, 1.5f ) );
	REQUIRE_FALSE( FilterNeedsEasu( 1.5f, 1.0f ) );
}

namespace downscale
{
#include "shaders/downscale_footprint.h"
}

TEST_CASE( "downscale footprint: weights cover every source texel equally", "[upscale_filter_gate]" )
{
	const std::pair<int, int> sizes[] = { { 2, 1 }, { 2560, 1920 }, { 1920, 1280 }, { 1921, 1280 },
	                                      { 1440, 1439 }, { 3840, 1080 }, { 7680, 1097 }, { 1080, 1080 } };
	for ( auto [ src, dst ] : sizes )
	{
		std::vector<int> used( src, 0 );
		for ( int i = 0; i < dst; i++ )
		{
			int nSum = 0;
			for ( int k = 0; k < downscale::downscale_taps( i, src, dst ); k++ )
			{
				const int t = downscale::downscale_texel( i, k, src, dst );
				REQUIRE( t >= 0 );
				REQUIRE( t < src );
				const int w = downscale::downscale_weight( i, k, src, dst );
				REQUIRE( w > 0 );
				nSum += w;
				used[t] += w;
			}
			// Weights add up to the footprint, so a flat image stays flat.
			REQUIRE( nSum == src );
		}
		// Every source texel counts for exactly dst units in total.
		for ( int w : used )
			REQUIRE( w == dst );
	}

	// 2:1 is the plain mean of the two texels.
	REQUIRE( downscale::downscale_taps( 5, 3840, 1920 ) == 2 );
	REQUIRE( downscale::downscale_texel( 5, 0, 3840, 1920 ) == 10 );
	REQUIRE( downscale::downscale_weight( 5, 0, 3840, 1920 ) == downscale::downscale_weight( 5, 1, 3840, 1920 ) );

	// Past 7:1 the tap count is capped and stays in bounds.
	for ( int i = 0; i < 100; i++ )
	{
		REQUIRE( downscale::downscale_taps( i, 8192, 100 ) == DOWNSCALE_MAX_TAPS );
		for ( int k = 0; k < DOWNSCALE_MAX_TAPS; k++ )
		{
			REQUIRE( downscale::downscale_texel( i, k, 8192, 100 ) >= 0 );
			REQUIRE( downscale::downscale_texel( i, k, 8192, 100 ) < 8192 );
		}
	}
}

TEST_CASE( "an Entry's ValueText() hook and Picture() are plain declarations", "[overlay_ui]" )
{
	// 2026-10-05: the Crosshair box size row shows "2.5% . 24 px", a value text the
	// generic "value + unit" cannot say. The hook is data on the Entry, read back by
	// the Shell's FormatDeclValue(); a Param has none.
	ui::Registry reg;
	ui::Area &area = reg.Add( "image.framegen", "Frame generation", ui::Section::Display );

	float flPct = 2.5f;
	ui::Entry &plain = area.Slider( "framegen.plain", "Plain", ui::Bind( &flPct ) )
		.Range( 0.5f, 10.0f ).Help( "A slider without the hook." );
	REQUIRE_FALSE( (bool)plain.ValueTextOf() );
	REQUIRE( plain.PictureOf() == ui::PictureKind::Nothing );

	ui::Entry &boxed = area.Slider( "framegen.ui_box_height", "Crosshair box size", ui::Bind( &flPct ) )
		.Range( 0.5f, 20.0f ).Step( 0.1f ).Help( "The box." )
		.ValueText( []( const ui::Value &v )
		{
			return std::to_string( (int)std::get<float>( v ) ) + " px";
		} )
		.Picture( ui::PictureKind::UiBox );
	REQUIRE( (bool)boxed.ValueTextOf() );
	REQUIRE( boxed.ValueTextOf()( ui::Value{ 3.0f } ) == "3 px" );
	REQUIRE( boxed.PictureOf() == ui::PictureKind::UiBox );
}

TEST_CASE( "an Entry's StatusWhen() is evaluated live and empty means nothing drawn", "[overlay_ui]" )
{
	// 2026-11-08: Compress output images shows "Restart to apply" while it differs from
	// the launch value. The text is read every call, not captured at declaration.
	ui::Registry reg;
	ui::Area &area = reg.Add( "system.diagnostics", "Compatibility", ui::Section::System );
	bool b = true;
	bool bLaunch = true;
	ui::Entry &plain = area.Switch( "x.plain", "Plain", ui::Bind( &b ) ).Help( "No status." );
	REQUIRE( plain.StatusText().empty() );
	ui::Entry &e = area.Switch( "x.compress", "Compress", ui::Bind( &b ) ).Help( "Status." )
		.StatusWhen( [&]{ return b != bLaunch ? std::string( "Restart to apply" ) : std::string(); } );
	REQUIRE( e.StatusText().empty() );
	b = false;
	REQUIRE( e.StatusText() == "Restart to apply" );
	b = true;
	REQUIRE( e.StatusText().empty() );
}

TEST_CASE( "listbox: multi-select click rules (plain, Ctrl, exclusive row, never empty)", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;
	std::vector<bool> sel{ true, false, false, false };

	// Plain click: only that row.
	ListBoxMultiClick( sel, 2, false, 0 );
	REQUIRE( sel == std::vector<bool>{ false, false, true, false } );

	// Ctrl+click adds, then removes.
	ListBoxMultiClick( sel, 3, true, 0 );
	REQUIRE( sel == std::vector<bool>{ false, false, true, true } );
	ListBoxMultiClick( sel, 2, true, 0 );
	REQUIRE( sel == std::vector<bool>{ false, false, false, true } );

	// Ctrl on the last selected row leaves it selected.
	ListBoxMultiClick( sel, 3, true, 0 );
	REQUIRE( sel == std::vector<bool>{ false, false, false, true } );

	// The exclusive row, with or without Ctrl, is alone.
	ListBoxMultiClick( sel, 1, true, 0 );
	ListBoxMultiClick( sel, 0, true, 0 );
	REQUIRE( sel == std::vector<bool>{ true, false, false, false } );

	// Ctrl on an ordinary row while the exclusive row is selected replaces it.
	ListBoxMultiClick( sel, 2, true, 0 );
	REQUIRE( sel == std::vector<bool>{ false, false, true, false } );

	// No exclusive row: Ctrl toggles any row; out-of-range clicks are ignored.
	std::vector<bool> any{ true, false };
	ListBoxMultiClick( any, 1, true, -1 );
	REQUIRE( any == std::vector<bool>{ true, true } );
	ListBoxMultiClick( any, 5, false, -1 );
	REQUIRE( any == std::vector<bool>{ true, true } );
}

TEST_CASE( "listbox: the wheel scrolls away from the selection; only a moved selection pulls the view", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;
	// Selection at row 0, wheel scrolled the top to 3: it stays there.
	REQUIRE( ListBoxScrollTop( 3, 0, false, 4, 10 ) == 3 );
	// The selection moved this frame (click / key): it is brought into view.
	REQUIRE( ListBoxScrollTop( 3, 0, true, 4, 10 ) == 0 );
	// Still clamped to the last page.
	REQUIRE( ListBoxScrollTop( 99, 0, false, 4, 10 ) == 6 );
}

TEST_CASE( "listbox: Shift range select (anchor, replace, Ctrl+Shift add, exclusive row)", "[overlay_ui]" )
{
	using namespace gamescope::ui::controls;
	using V = std::vector<bool>;
	V   sel{ true, false, false, false, false, false };
	int anchor = -1;

	// Plain and Ctrl clicks set the anchor.
	ListBoxMultiClick( sel, 2, false, 0, false, &anchor );
	REQUIRE( anchor == 2 );
	ListBoxMultiClick( sel, 4, true, 0, false, &anchor );
	REQUIRE( anchor == 4 );
	REQUIRE( sel == V{ false, false, true, false, true, false } );

	// Shift down: exactly anchor..clicked, replacing; the anchor stays.
	ListBoxMultiClick( sel, 5, false, 0, true, &anchor );
	REQUIRE( sel == V{ false, false, false, false, true, true } );
	REQUIRE( anchor == 4 );

	// Shift up from the same anchor flips the range.
	ListBoxMultiClick( sel, 1, false, 0, true, &anchor );
	REQUIRE( sel == V{ false, true, true, true, true, false } );
	REQUIRE( anchor == 4 );

	// Ctrl+Shift adds the range to what is already selected.
	ListBoxMultiClick( sel, 2, false, 0, false, &anchor );
	ListBoxMultiClick( sel, 5, true, 0, true, &anchor );
	REQUIRE( sel == V{ false, false, true, true, true, true } );
	ListBoxMultiClick( sel, 4, true, 0, false, &anchor );   // toggle off, anchor 4
	ListBoxMultiClick( sel, 5, true, 0, true, &anchor );
	REQUIRE( sel == V{ false, false, true, true, true, true } );

	// The exclusive row is dropped from a multi-row range...
	ListBoxMultiClick( sel, 3, false, 0, false, &anchor );
	ListBoxMultiClick( sel, 0, false, 0, true, &anchor );
	REQUIRE( sel == V{ false, true, true, true, false, false } );
	// ...also when it is the anchor...
	ListBoxMultiClick( sel, 0, false, 0, false, &anchor );
	REQUIRE( sel == V{ true, false, false, false, false, false } );
	ListBoxMultiClick( sel, 3, false, 0, true, &anchor );
	REQUIRE( sel == V{ false, true, true, true, false, false } );
	// ...unless the range is only that row.
	ListBoxMultiClick( sel, 0, false, 0, false, &anchor );
	ListBoxMultiClick( sel, 0, false, 0, true, &anchor );
	REQUIRE( sel == V{ true, false, false, false, false, false } );
	// Ctrl+Shift with the exclusive row selected replaces it.
	ListBoxMultiClick( sel, 2, false, 0, false, &anchor );
	sel = V{ true, false, false, false, false, false };
	ListBoxMultiClick( sel, 4, true, 0, true, &anchor );
	REQUIRE( sel == V{ false, false, true, true, true, false } );

	// No anchor yet, or none passed: Shift acts as a plain click.
	V s2{ false, true, false };
	int none = -1;
	ListBoxMultiClick( s2, 2, false, -1, true, &none );
	REQUIRE( s2 == V{ false, false, true } );
	REQUIRE( none == 2 );
	ListBoxMultiClick( s2, 0, false, -1, true, nullptr );
	REQUIRE( s2 == V{ true, false, false } );

	// Without an exclusive row the range includes every row.
	V s3( 4, false );
	int a3 = 0;
	s3[ 0 ] = true;
	ListBoxMultiClick( s3, 3, false, -1, true, &a3 );
	REQUIRE( s3 == V{ true, true, true, true } );
}

// =========================================================================
//  Note -- read-only running text over a fixed number of lines (2026-11-25)
// =========================================================================
namespace
{
	// One unit per byte: the tests' measure, so a width is a character count.
	const std::function<float( const std::string & )> kCharMeasure =
		[]( const std::string &s ) { return (float)s.size(); };
}

TEST_CASE( "note: registered like a row, read-only, text re-read on every ask", "[overlay_ui][note]" )
{
	STATIC_REQUIRE( ui::IsReadOnly( ui::Kind::Note ) );
	STATIC_REQUIRE_FALSE( ui::UsesValueColumn( ui::Kind::Note ) );

	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );

	std::string sText = "first";
	ui::NoteTone eTone = ui::NoteTone::Normal;
	ui::Entry &n = area.Note( "test.note", "A note", [ & ] { return sText; } )
		.Tone( [ & ] { return eTone; } )
		.Help( "h" );

	REQUIRE( n.GetKind() == ui::Kind::Note );
	REQUIRE( n.IsNote() );
	REQUIRE( n.ReadOnly() );
	REQUIRE_FALSE( n.UsesValue() );
	REQUIRE( std::string( ui::KindName( n.GetKind() ) ) == "note" );
	REQUIRE_FALSE( n.Binding().IsBound() );

	REQUIRE( n.SummaryText() == "first" );
	sText = "second";
	eTone = ui::NoteTone::Warn;
	REQUIRE( n.SummaryText() == "second" );
	REQUIRE( n.NoteToneNow() == ui::NoteTone::Warn );

	// No Tone provider: Normal.
	ui::Entry &plain = area.Note( "test.plain", "Plain", [] { return std::string( "x" ); } ).Help( "h" );
	REQUIRE( plain.NoteToneNow() == ui::NoteTone::Normal );

	REQUIRE( reg.SelfTest() == 0 );
	REQUIRE( rec.Count() == 0 );
}

TEST_CASE( "note: Lines and FullWidth are stored, Lines is clamped", "[overlay_ui][note]" )
{
	ui::Registry reg;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );
	const auto Text = [] { return std::string( "t" ); };

	REQUIRE( area.Note( "n.default", "D", Text ).Help( "h" ).NoteLines() == 1 );
	REQUIRE_FALSE( area.Note( "n.col", "C", Text ).Help( "h" ).IsFullWidthNote() );
	REQUIRE( area.Note( "n.three", "T", Text ).Lines( 3 ).Help( "h" ).NoteLines() == 3 );
	REQUIRE( area.Note( "n.zero", "Z", Text ).Lines( 0 ).Help( "h" ).NoteLines() == 1 );
	REQUIRE( area.Note( "n.huge", "H", Text ).Lines( 99 ).Help( "h" ).NoteLines() == ui::kNoteMaxLines );
	REQUIRE( area.Note( "n.wide", "W", Text ).FullWidth().Help( "h" ).IsFullWidthNote() );

	// FullWidth is a Note's property only.
	bool b = false;
	REQUIRE_FALSE( area.Switch( "n.sw", "S", ui::Bind( &b ) ).Help( "h" ).IsFullWidthNote() );
}

TEST_CASE( "note: help is required like for every row", "[overlay_ui][note]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );
	area.Note( "test.nohelp", "No help", [] { return std::string( "x" ); } );
	REQUIRE( reg.SelfTest() > 0 );
	REQUIRE( rec.Count() > 0 );
}

TEST_CASE( "note: a full-width Note does not count as a column's group", "[overlay_ui][note]" )
{
	ui::Registry reg;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );
	area.Columns( 2 );
	bool b = false;
	area.Note( "t.tip", "Tip", [] { return std::string( "x" ); } ).FullWidth().Lines( 2 ).Help( "h" );
	area.Group( "Only" );
	area.GroupColumn( 0 );
	area.Switch( "t.sw", "S", ui::Bind( &b ) ).Help( "h" );
	// The tip alone must not open a second column.
	REQUIRE( area.WantedColumns() == 1 );
}

TEST_CASE( "note: the palette never lists it", "[overlay_ui][note]" )
{
	ui::Registry reg;
	ui::Area &area = reg.Add( "test.area", "Test", ui::Section::Display );
	area.Note( "test.tipnote", "Zebra tip", [] { return std::string( "zebra" ); } )
		.Help( "zebra help" ).Keywords( "zebra" );
	bool b = false;
	area.Switch( "test.zebra_switch", "Zebra switch", ui::Bind( &b ) ).Help( "h" );

	const std::vector<ui::PaletteItem> hits = ui::Build( reg, "zebra" );
	REQUIRE_FALSE( hits.empty() );
	for ( const ui::PaletteItem &it : hits )
		REQUIRE( it.sId != "test.tipnote" );
}

TEST_CASE( "note wrap: greedy word wrap to the width", "[overlay_ui][note]" )
{
	const ui::NoteWrap w = ui::WrapNote( "aaa bbb ccc ddd", 7.0f, kCharMeasure, 4 );
	REQUIRE_FALSE( w.truncated );
	REQUIRE( w.lines == std::vector<std::string>{ "aaa bbb", "ccc ddd" } );

	REQUIRE( ui::WrapNote( "short", 40.0f, kCharMeasure, 2 ).lines == std::vector<std::string>{ "short" } );
}

TEST_CASE( "note wrap: empty text has no lines, a hard break splits", "[overlay_ui][note]" )
{
	const ui::NoteWrap e = ui::WrapNote( "", 10.0f, kCharMeasure, 3 );
	REQUIRE( e.lines.empty() );
	REQUIRE_FALSE( e.truncated );

	const ui::NoteWrap h = ui::WrapNote( "one\ntwo", 20.0f, kCharMeasure, 3 );
	REQUIRE( h.lines == std::vector<std::string>{ "one", "two" } );
}

TEST_CASE( "note wrap: more than the reserved lines ends in an ellipsis", "[overlay_ui][note]" )
{
	const ui::NoteWrap w = ui::WrapNote( "aaa bbb ccc ddd eee fff", 7.0f, kCharMeasure, 2 );
	REQUIRE( w.truncated );
	REQUIRE( w.lines.size() == 2 );
	REQUIRE( w.lines[ 0 ] == "aaa bbb" );
	REQUIRE( w.lines[ 1 ] == "ccc..." );   // "ccc ddd..." would be 10 wide: cut at a word
	for ( const std::string &l : w.lines )
		REQUIRE( l.size() <= 7 );

	// Exactly the reserved number of lines is not a truncation.
	REQUIRE_FALSE( ui::WrapNote( "aaa bbb ccc ddd", 7.0f, kCharMeasure, 2 ).truncated );
	// One reserved line: the single line ends in the ellipsis.
	const ui::NoteWrap one = ui::WrapNote( "aaa bbb ccc", 8.0f, kCharMeasure, 1 );
	REQUIRE( one.truncated );
	REQUIRE( one.lines == std::vector<std::string>{ "aaa..." } );
}

TEST_CASE( "note wrap: a word wider than the line is cut by characters; width zero is truncated",
           "[overlay_ui][note]" )
{
	const ui::NoteWrap w = ui::WrapNote( "abcdefghij", 4.0f, kCharMeasure, 5 );
	REQUIRE_FALSE( w.truncated );
	REQUIRE( w.lines == std::vector<std::string>{ "abcd", "efgh", "ij" } );

	const ui::NoteWrap z = ui::WrapNote( "text", 0.0f, kCharMeasure, 2 );
	REQUIRE( z.lines.empty() );
	REQUIRE( z.truncated );
}

TEST_CASE( "note wrap: multi-byte characters are never cut in the middle", "[overlay_ui][note]" )
{
	// Four 2-byte code points; a measure counting code points, width 2.
	const std::function<float( const std::string & )> fnCp = []( const std::string &s )
	{
		float n = 0;
		for ( unsigned char c : s )
			n += ( c & 0xC0 ) != 0x80 ? 1.0f : 0.0f;
		return n;
	};
	const ui::NoteWrap w = ui::WrapNote( "\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4", 2.0f, fnCp, 5 );
	REQUIRE( w.lines == std::vector<std::string>{ "\xC3\xA4\xC3\xA4", "\xC3\xA4\xC3\xA4" } );
}

// The Steam Overlay area's pattern (PanelSteamOverlay.cpp, not linked into this binary): a
// switch shown only while the control switch is On, and a "Restart to apply" status while
// the stored value differs from the launch value. SteamOverlay.cpp is not linked either,
// so the launch value is a local here.
TEST_CASE( "steam overlay tab pattern: gated row and restart status", "[overlay_ui][steam_overlay]" )
{
	bool bControl = false, bAtLaunch = false, bEnabled = true;
	ui::Registry reg;
	ui::Area &a = reg.Add( "setup.steam_overlay", "Steam Overlay", ui::Section::Setup );
	a.Switch( "overlay.steam_overlay_control", "Steam overlay control", ui::Bind( &bControl ) )
		.StatusWhen( [ & ] { return bControl != bAtLaunch ? std::string( "Restart to apply" ) : std::string(); } );
	a.Switch( "overlay.steam_overlay_enabled", "Enable Steam Overlay", ui::Bind( &bEnabled ) )
		.ShownWhen( [ & ] { return bControl; } );

	reg.SnapshotShown();
	REQUIRE( a.EntryCount() == 1 );
	REQUIRE( a.EntryAt( 0 ).Title() == "Steam overlay control" );
	REQUIRE( a.EntryAt( 0 ).StatusText().empty() );

	bControl = true;
	reg.SnapshotShown();
	REQUIRE( a.EntryCount() == 2 );
	REQUIRE( a.EntryAt( 1 ).Title() == "Enable Steam Overlay" );
	REQUIRE( a.EntryAt( 0 ).StatusText() == "Restart to apply" );

	bAtLaunch = true;   // a restart with control On
	REQUIRE( a.EntryAt( 0 ).StatusText().empty() );
}

TEST_CASE( "registry: Left / Right walk an Anchor's nine positions and stop at both ends", "[overlay_ui]" )
{
	int nV = 0, nH = 0;
	ui::Registry reg;
	ui::Area &area = reg.Add( "test", "Test", ui::Section::System );
	ui::Entry &e = area.Composite( "test.anchor", "Placement", ui::CompositeKind::Anchor,
		ui::AnyBind::Of<int>( [&]{ return nV; }, [&]( int n ){ nV = n; } ),
		ui::AnyBind::Of<int>( [&]{ return nH; }, [&]( int n ){ nH = n; } ) );
	const ui::Adjustable adj = ui::Adjustable::Of( e );
	REQUIRE_FALSE( ui::AdjustValue( adj, -1, false ) );
	for ( int i = 1; i < 9; i++ )
	{
		REQUIRE( ui::AdjustValue( adj, +1, false ) );
		REQUIRE( nV * 3 + nH == i );
	}
	REQUIRE_FALSE( ui::AdjustValue( adj, +1, false ) );
	REQUIRE( ui::AdjustValue( adj, -1, false ) );
	REQUIRE( nV * 3 + nH == 7 );
}

// ---- the page of 2026-12-25: cards, parts, rows the search leads to -------------
TEST_CASE( "cards: declared ones first, everything else by its group, nothing twice or lost", "[overlay_ui][cards]" )
{
	using namespace gamescope::ui;
	Registry reg;
	static bool s_bOn = true, s_bSub = true;
	const auto On = AnyBind::Of<bool>( []{ return s_bOn; }, []( bool b ){ s_bOn = b; } );
	const auto Sub = AnyBind::Of<bool>( []{ return s_bSub; }, []( bool b ){ s_bSub = b; } );
	Area &a = reg.Add( "t.page", "Page", Section::Display );
	a.MainSwitch( "t.main" ).MainGreysRows();
	a.Switch( "t.main", "Show page", On ).Help( "Main." );
	a.Switch( "t.one", "One", Sub ).Help( "First sentence. Second." ).Brief( "Few words" );
	a.Switch( "t.part", "Part", Sub ).Help( "A part." ).PartOf( "t.one" ).OnRow( " box" );
	a.Switch( "t.alpha", "Alpha", Sub ).Help( "Opacity." );
	a.Switch( "t.two", "Two", Sub ).Help( "First sentence. Second." );
	a.Group( "Late" );
	a.Switch( "t.three", "Three", Sub ).Help( "Three." );
	a.Card( "Page", { "t.two", "t.gone" } );
	a.Card( "Second", { "t.one" }, 1 ).Caption( "cap" ).Head( "t.alpha" ).Folds();
	a.Card( "Never", {} );

	auto cards = a.Cards();
	REQUIRE( cards.size() == 3 );
	REQUIRE( cards[ 0 ].sName.empty() );                    // it only repeated the page's name
	REQUIRE( cards[ 0 ].Only()->Id() == "t.two" );
	REQUIRE( ( cards[ 1 ].pHead && cards[ 1 ].pHead->Id() == "t.alpha" ) );
	REQUIRE( ( cards[ 1 ].rows.size() == 1 && cards[ 1 ].Only() == nullptr ) );
	REQUIRE( ( cards[ 1 ].pDecl->CanFold() && !cards[ 1 ].pDecl->StartsOpen() ) );
	REQUIRE( ( cards[ 2 ].sName == "Late" && cards[ 2 ].rows.size() == 1 ) );
	REQUIRE( a.UnknownCardId() == "t.gone" );

	const Entry *pOne = reg.FindEntry( "t.one" );
	REQUIRE( pOne->BriefText() == "Few words" );
	REQUIRE( reg.FindEntry( "t.two" )->BriefText() == "First sentence" );
	REQUIRE( ( pOne->Parts().size() == 1 && pOne->RowPart()->Id() == "t.part" ) );
	REQUIRE( reg.RowOf( *reg.FindEntry( "t.part" ) ) == pOne );
	s_bSub = false;                                          // a switch that is off shows no amount
	REQUIRE( pOne->RowPart() == nullptr );
	s_bSub = true;

	REQUIRE_FALSE( pOne->DisabledReason().size() );
	s_bOn = false;
	REQUIRE( pOne->DisabledReason() == "Works once Show page is on" );
	a.OnState( []{ return false; } );                        // the lamp is not the switch
	REQUIRE( a.ToggleMain() );
	REQUIRE( ( s_bOn && a.MainOn() && a.State() == Area::OnOff::Off ) );
	REQUIRE( pOne->DisabledReason().empty() );
	REQUIRE_FALSE( reg.FindEntry( "t.main" )->DisabledReason().size() );
	s_bOn = true;
}

TEST_CASE( "a colour keeps its opacity to itself", "[overlay_ui][cards]" )
{
	using namespace gamescope::ui;
	Registry reg;
	static bool s_b = true;
	const auto B = AnyBind::Of<bool>( []{ return s_b; }, []( bool b ){ s_b = b; } );
	Area &a = reg.Add( "t.c", "C", Section::Display );
	a.Switch( "t.colour", "Colour", B ).Help( "H." ).Alpha( "t.op" );
	a.Switch( "t.op", "Opacity", B ).Help( "H." ).PartOf( "t.colour" );
	REQUIRE( reg.FindEntry( "t.colour" )->Parts().empty() );
	REQUIRE( reg.FindEntry( "t.colour" )->AlphaRow()->Id() == "t.op" );
}

TEST_CASE( "the search finds a hidden row and opens the one that decides about it", "[overlay_ui][palette]" )
{
	using namespace gamescope::ui;
	Registry reg;
	static bool s_b = false;
	const auto B = AnyBind::Of<bool>( []{ return s_b; }, []( bool b ){ s_b = b; } );
	Area &a = reg.Add( "t.s", "S", Section::Display );
	a.Switch( "t.gate", "Gate", B ).Help( "H." );
	a.Switch( "t.zebra", "Zebra", B ).Help( "H." ).ShownWhen( []{ return s_b; } ).LeadsTo( "t.gate" );
	a.Switch( "t.zebra_lost", "Zebra lost", B ).Help( "H." ).ShownWhen( []{ return false; } );
	auto items = Build( reg, "zebra" );
	REQUIRE( items.size() == 1 );
	REQUIRE( ( items[ 0 ].sId == "t.gate" && items[ 0 ].sHiddenId == "t.zebra" ) );
	s_b = true;
	a.SnapshotShown();
	items = Build( reg, "zebra" );
	REQUIRE( ( items.size() == 1 && items[ 0 ].sId == "t.zebra" && items[ 0 ].sHiddenId.empty() ) );
	s_b = false;
}
