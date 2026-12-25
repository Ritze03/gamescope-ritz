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
#include "Overlay/UI/CommandPalette.h"
#include "Overlay/UI/Controls.h"
#include "Overlay/UI/Icons.h"
#include "Overlay/UI/Registry.h"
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
	REQUIRE_THAT( AutoScaleFor( 2560, 1440 ), WithinAbs( 1.25f, 1e-3f ) );
	REQUIRE_THAT( AutoScaleFor( 3440, 1440 ), WithinAbs( 1.25f, 1e-3f ) );   // 21:9 follows its height
	REQUIRE_THAT( AutoScaleFor( 3840, 2160 ), WithinAbs( 1.75f, 1e-4f ) );
	REQUIRE_THAT( AutoScaleFor( 7680, 4320 ), WithinAbs( 3.0f, 1e-4f ) );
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

TEST_CASE( "tokens: type roles, two sizes and no text below 12.5 px", "[overlay_ui]" )
{
	using namespace gamescope::ui;
	ScopedScale s( 1.0f );
	struct Regular { ~Regular() { SetCompact( false ); } } restore;

	REQUIRE( Type( TypeRole::Code ).eFamily == Family::Mono );      // colour codes and config keys
	REQUIRE( Type( TypeRole::Value ).bEvenDigits );
	REQUIRE_FALSE( Type( TypeRole::Label ).bEvenDigits );
	for ( int i = 0; i < (int)TypeRole::Count; ++i )
	{
		const TypeSpec &t = Type( (TypeRole)i );
		INFO( "role " << i );
		REQUIRE( t.flSize >= 12.5f );
		REQUIRE( t.flCompact >= 12.5f );
		REQUIRE( t.flCompact <= t.flSize );
	}

	SetCompact( false );
	REQUIRE_THAT( TypeSizePx( TypeRole::Label ), WithinAbs( 15.5f * kEmToFont, 1e-3f ) );
	SetCompact( true );
	REQUIRE_THAT( TypeSizePx( TypeRole::Label ), WithinAbs( 14.0f * kEmToFont, 1e-3f ) );
	ScopedScale s2( 2.0f );
	REQUIRE_THAT( TypeSizePx( TypeRole::Label ), WithinAbs( 28.0f * kEmToFont, 1e-3f ) );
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
				case ui::IconOp::Disc:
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
				const float r = ( sh.eOp == ui::IconOp::Circle || sh.eOp == ui::IconOp::Disc ||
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
			const float r = ( sh.eOp == ui::IconOp::Circle || sh.eOp == ui::IconOp::Disc || sh.eOp == ui::IconOp::HalfDisc ||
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
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Display ) )  == "Display" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Motion ) )   == "Motion" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Overlay ) )  == "Overlay" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Input ) )    == "Input" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Audio ) )    == "Audio" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Misc ) )     == "Misc" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Settings ) ) == "Settings" );
	REQUIRE( std::string( ui::RailGroupName( ui::RailGroup::Other ) )    == "Other" );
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
