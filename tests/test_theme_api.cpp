// The pure parts of what the overlay's themes build on (superdoc/ui/THEME-API.md).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Config/ThemeDefaults.h"
#include "Overlay/CursorShapes.h"
#include "Overlay/UI/AutoScale.h"

#include <set>
#include <string>

using Catch::Matchers::WithinAbs;
using namespace gamescope;

// ---- theme defaults ------------------------------------------------------
TEST_CASE( "theme defaults: an untouched value is the theme's, a changed one is kept", "[theme_api]" )
{
	config::OverlaySettings o;
	for ( const config::ThemeFloat &t : config::kThemeFloats )
	{
		REQUIRE( config::ThemeValue( o, t.pField ) == t.flTheme );
		o.*t.pField = 0.5f;
		REQUIRE( config::ThemeValue( o, t.pField ) == 0.5f );
	}
	REQUIRE( config::ThemeCursorShape( o ) == config::kThemeCursorShape );
	const config::OverlaySettings fresh;
	REQUIRE( config::ThemeValue( fresh, &config::OverlaySettings::outside_margin ) == 5.0f );
	REQUIRE( config::ThemeValue( fresh, &config::OverlaySettings::window_opacity ) == 0.94f );
}

TEST_CASE( "theme defaults: chosen is remembered, reset forgets", "[theme_api]" )
{
	using O = config::OverlaySettings;
	O o;
	const float flOld = o.window_opacity;
	REQUIRE_FALSE( config::IsChosen( o, "window_opacity" ) );
	config::SetThemeValue( o, &O::window_opacity, flOld );      // set by hand, equal to the old default
	REQUIRE( config::IsChosen( o, "window_opacity" ) );
	config::SetThemeValue( o, &O::window_opacity, 0.5f );
	REQUIRE( o.chosen.size() == 1 );
	REQUIRE( config::ThemeValue( o, &O::window_opacity ) == 0.5f );
	config::ResetThemeValue( o, &O::window_opacity );
	REQUIRE( o.window_opacity == flOld );
	REQUIRE( o.chosen.empty() );
}

TEST_CASE( "theme defaults: a new pointer shape leaves the old key readable", "[theme_api]" )
{
	config::OverlaySettings o;
	config::SetCursorShape( o, "pointy" );
	REQUIRE( ( o.cursor_style == "pointy" && o.cursor_shape.empty() ) );
	config::SetCursorShape( o, "some_theme_arrow" );
	REQUIRE( o.cursor_style == "pointy" );                      // what an older build shows
	REQUIRE( config::ThemeCursorShape( o ) == "some_theme_arrow" );
	config::SetCursorShape( o, "default" );
	REQUIRE( config::ThemeCursorShape( o ) == "default" );
	REQUIRE( config::IsChosen( o, "cursor_style" ) );
}

TEST_CASE( "ui scale: the new key wins, a missing one is derived", "[theme_api]" )
{
	REQUIRE_THAT( ui::UserScale( std::nullopt, 1.5f, 1.25f ), WithinAbs( 1.2f, 1e-4f ) );
	REQUIRE( ui::UserScale( std::nullopt, 1.0f, 2.0f ) == 1.0f );
	REQUIRE( ui::UserScale( 1.1f, 1.5f, 2.0f ) == 1.1f );
	// Derived twice (an older build dropped the key in between) = the same size.
	REQUIRE( ui::UserScale( std::nullopt, 1.5f, 1.25f ) == ui::UserScale( std::nullopt, 1.5f, 1.25f ) );
}

// ---- cursor shapes -------------------------------------------------------
TEST_CASE( "cursor shapes: the table is usable", "[theme_api]" )
{
	std::set<std::string> ids;
	const auto shapes = overlay::PointerShapes();
	REQUIRE( std::string( shapes[ 0 ].pszId ) == "default" );
	for ( const overlay::PointerShape &s : shapes )
	{
		INFO( s.pszId );
		REQUIRE( ids.insert( s.pszId ).second );
		REQUIRE( ( s.outline.size() >= 3 && s.outline.size() <= 64 ) );
		REQUIRE( s.nTipVertex < (int)s.outline.size() );
		for ( float flScale : { 0.5f, 0.8f, 3.0f } )
		{
			const overlay::CursorBitmap b = overlay::RasteriseCursor( s, { .flScale = flScale, .flStroke = 2.0f, .uOutlineRgb = 0x36BDDD } );
			REQUIRE( b.argb.size() == (size_t)b.nWidth * b.nHeight );
			REQUIRE( ( b.nHotX >= 0 && b.nHotX < b.nWidth && b.nHotY >= 0 && b.nHotY < b.nHeight ) );
		}
	}
	REQUIRE( overlay::PointerShapeIndex( "sparkly" ) == 0 );
	REQUIRE_FALSE( overlay::CursorIsConvex( overlay::PointerShapeById( "pointy" ).outline ) );
	REQUIRE( overlay::CursorIsConvex( overlay::PointerShapeById( "soft" ).outline ) );
}

TEST_CASE( "cursor shapes: concave outline, detail and fixed hotspot rasterise", "[theme_api]" )
{
	using namespace overlay;
	// A 20 px "C" open to the right, with an accent dot in its mouth.
	static constexpr CursorPoint kC[]   = { {0,0},{20,0},{20,6},{6,6},{6,14},{20,14},{20,20},{0,20} };
	static constexpr CursorPoint kDot[] = { {12,8},{16,8},{16,12},{12,12} };
	static constexpr CursorDetail kDetails[] = { { kDot, CursorColour::Accent } };
	const PointerShape c{ .pszId = "c", .pszLabel = "C", .outline = kC, .nTipVertex = -1, .hot = { 10, 10 }, .details = kDetails };
	const CursorBitmap b = RasteriseCursor( c, { .flScale = 1.0f, .flStroke = 2.0f, .uOutlineRgb = 0xFFFFFF, .uInlayRgb = 0x000000, .uAccentRgb = 0xFF0000 } );
	auto At = [&]( float x, float y ) { return b.argb[ (size_t)( (int)y + 2 ) * b.nWidth + (int)x + 2 ]; };   // pad = 2
	REQUIRE( At( 3, 10 )  == 0xFF000000 );   // the back: inlay
	REQUIRE( At( 14, 10 ) == 0xFFFF0000 );   // the dot
	REQUIRE( ( At( 9, 10 ) >> 24 ) == 0 );   // the mouth is open
	REQUIRE( ( b.nHotX == 12 && b.nHotY == 12 ) );
}

// ---- delay data ----------------------------------------------------------
#include "DelayProfile.h"
TEST_CASE( "delay entries: only the measured spans add up to the total", "[theme_api]" )
{
	namespace dp = delayprofile;
	dp::Snapshot s;
	REQUIRE( dp::Explain( s )[ dp::Id::Wait ].eKind == dp::Kind::NoData );
	s.bPlayed = s.bComposited = true;
	s.uWhy = dp::kFsr | dp::kEffects | dp::kFrameGen;
	s.flWait = 4; s.flDraw = 1; s.flTotal = 5; s.flGpu = 0.5; s.flEffects = 0.2; s.flHold = 8;
	const dp::Breakdown b = dp::Explain( s );
	double flSum = 0;
	for ( const dp::Entry &e : b.aEntries )
	{
		REQUIRE( e.eId == dp::Id( &e - b.aEntries ) );
		if ( e.eKind == dp::Kind::Measured )
			flSum += e.flMs;
	}
	REQUIRE( flSum == b.flTotal );
	REQUIRE( b.bHostMissing );
	REQUIRE( b[ dp::Id::Host ].eKind == dp::Kind::NotMeasured );
	REQUIRE( ( b[ dp::Id::Gpu ].eKind == dp::Kind::PartOf && b[ dp::Id::Gpu ].eParent == dp::Id::Draw ) );
	REQUIRE( b[ dp::Id::Effects ].eParent == dp::Id::Gpu );
	REQUIRE( b[ dp::Id::Upscale ].eKind == dp::Kind::SharedPass );
	REQUIRE( b[ dp::Id::Zoom ].eKind == dp::Kind::Off );
	REQUIRE( b[ dp::Id::MotionSearch ].eKind == dp::Kind::NotMeasured );
	REQUIRE( ( b[ dp::Id::FrameGen ].eKind == dp::Kind::Estimate && b.flEstimates == 8 ) );
}

#include "FrameTimes.h"
TEST_CASE( "frame times: the newest 240, oldest first", "[theme_api]" )
{
	frametimes::Ring r;
	float afl[ frametimes::kFrames ];
	REQUIRE( r.Read( afl ) == 0 );
	r.Push( 5'000'000 );
	REQUIRE( ( r.Read( afl ) == 1 && afl[ 0 ] == 5.0f ) );
	for ( int i = 1; i <= 1000; i++ )
		r.Push( i * 1'000'000ull );
	REQUIRE( r.Read( afl ) == frametimes::kFrames );
	REQUIRE( ( afl[ 0 ] == 761.0f && afl[ frametimes::kFrames - 1 ] == 1000.0f ) );
}

// ---- area on/off, visible-in-game, pictures ------------------------------
#include "Overlay/UI/Registry.h"
TEST_CASE( "area: main switch, on state, seen in game", "[theme_api]" )
{
	ui::Registry reg;
	static bool s_bOn, s_bAllowed;
	s_bOn = false; s_bAllowed = true;
	ui::Area &a = reg.Add( "t.a", "A", ui::Section::System );
	REQUIRE( a.State() == ui::Area::OnOff::NoState );
	REQUIRE_FALSE( a.ToggleMain() );
	a.MainSwitch( "a.on" ).SeenInGame();
	ui::Entry &e = a.Switch( "a.on", "On", ui::AnyBind::Of<bool>( []{ return s_bOn; }, []( bool b ) { s_bOn = b; } ) )
		.Help( "h" ).DisabledUnless( []{ return s_bAllowed; }, "no" );
	REQUIRE( a.State() == ui::Area::OnOff::Off );
	REQUIRE( a.ToggleMain() );
	REQUIRE( ( s_bOn && a.State() == ui::Area::OnOff::On ) );
	s_bAllowed = false;
	REQUIRE_FALSE( a.ToggleMain() );
	REQUIRE( s_bOn );
	REQUIRE( e.IsSeenInGame() );
	e.SeenInGame( false );
	REQUIRE_FALSE( e.IsSeenInGame() );
	ui::Area &b = reg.Add( "t.b", "B", ui::Section::System );
	b.OnState( []{ return true; } );
	REQUIRE( b.State() == ui::Area::OnOff::On );
	REQUIRE_FALSE( b.ToggleMain() );
	REQUIRE( b.PictureOf() == ui::PictureKind::Nothing );
}

// ---- peek ----------------------------------------------------------------
#include "Overlay/UI/PeekState.h"
TEST_CASE( "peek: a click does not, a drag and a hold do, and the row stays while fading back", "[theme_api]" )
{
	ui::peek::State s;
	double t = 0;
	const auto Step = [ & ]( double dt ) { t += dt; s.Step( t, (float)dt, 0.12f, 0.18f ); };
	s.Press( "a", t );
	Step( 0.05 );
	REQUIRE_FALSE( s.Active() );
	REQUIRE( s.Animating() );            // a still pointer must not stall the hold
	Step( 0.05 );                        // released
	REQUIRE_FALSE( s.Active() );
	REQUIRE( s.Amount() == 0.0f );
	s.Press( "a", t );
	s.Dragging( true );
	Step( 0.2 );
	REQUIRE( ( s.Active() && s.Amount() == 1.0f && s.Row() == "a" ) );
	Step( 0.09 );                        // released: half way back
	REQUIRE_FALSE( s.Active() );
	REQUIRE( ( s.Amount() > 0.0f && s.Amount() < 1.0f && s.Row() == "a" ) );
	Step( 0.2 );
	REQUIRE( ( s.Amount() == 0.0f && s.Row().empty() && !s.Animating() ) );
	s.Press( "b", t );
	s.Dragging( false ); Step( 0.1 );
	s.Dragging( false ); Step( 0.1 );    // held still long enough
	REQUIRE( s.Active() );
}

TEST_CASE( "peek: keys from the second repeat on, and the look key", "[theme_api]" )
{
	ui::peek::State s;
	double t = 100;
	const auto Step = [ & ]( double dt ) { t += dt; s.Step( t, (float)dt, 0.0f, 0.0f ); };   // animations off
	s.KeyStep( "a", t ); Step( 0.25 );
	s.KeyStep( "a", t ); Step( 0.05 );
	REQUIRE_FALSE( s.Active() );
	s.KeyStep( "a", t ); Step( 0.05 );
	REQUIRE( ( s.Active() && s.Amount() == 1.0f ) );
	Step( 0.3 );
	REQUIRE( ( s.Active() && s.Animating() ) );
	Step( 0.4 );
	REQUIRE( ( !s.Active() && s.Amount() == 0.0f ) );
	s.KeyStep( "a", t ); Step( 0.1 );
	s.KeyStep( "b", t ); Step( 0.1 );    // another row starts over
	s.KeyStep( "b", t ); Step( 0.1 );
	REQUIRE_FALSE( s.Active() );
	s.KeyStep( "b", t, false ); Step( 0.1 );   // held at the end of the range: still one run
	REQUIRE( s.Active() );
	Step( 0.8 );
	s.KeyStep( "b", t, false ); s.KeyStep( "b", t, false ); s.KeyStep( "b", t, false ); Step( 0.1 );
	REQUIRE_FALSE( s.Active() );               // nothing ever moved: no run
	s.Look( "c" ); Step( 0.01 );
	REQUIRE( ( s.Active() && s.Row() == "c" ) );
	Step( 0.01 );
	REQUIRE_FALSE( s.Active() );
}
