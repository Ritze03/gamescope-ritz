// The HUD's Strip and Panel: placement, layout and sensor arithmetic
// (src/Overlay/HudLayout.h, HudSensors.h). The rule under test is written out in
// superdoc/features/hud-styles.md.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <map>

#include "Overlay/HudLayout.h"
#include "Overlay/HudPixelFont.h"
#include "Overlay/HudSensors.h"

using namespace gamescope;
using namespace gamescope::hudlayout;
using Catch::Matchers::WithinAbs;

namespace
{
	// A stand-in font: monospaced, with side bearings and unused room above and below
	// like the real one, or a pixel font (ink = cells).
	struct FakeMetrics
	{
		float flSize; int nPixelFace;   // -1 = vector
		float SizeOf( Role e ) const { return e == Role::Number ? flSize : e == Role::Value ? std::round( flSize * 0.72f ) : std::round( flSize * 0.56f ); }
		hudpixel::Step StepOf( Role e ) const { return hudpixel::MakeStep( nPixelFace, e == Role::Number ? 4 : 2 ); }
		static int Cells( const std::string &s ) { return hudpixel::CountCells( s.c_str() ); }
		float Advance( Role e, const std::string &s ) const
		{
			return nPixelFace >= 0 ? (float)( Cells( s ) * hudpixel::Advance( StepOf( e ) ) ) : 0.6f * SizeOf( e ) * (float)Cells( s );
		}
		Ink InkOf( Role e, const std::string &s ) const
		{
			if ( nPixelFace >= 0 )
				return { 0, 0, (float)hudpixel::LineWidth( Cells( s ), StepOf( e ) ), (float)StepOf( e ).height };
			const float fl = SizeOf( e );
			return { std::round( fl * 0.05f ), std::round( fl * 0.2f ), std::round( Advance( e, s ) - fl * 0.05f ), std::round( fl * 0.9f ) };
		}
	};

	Content Sample( int nFps, int nCpu, bool bFull )
	{
		Content c;
		c.fps = { std::to_string( nFps ), "000", "FPS", true };
		c.low = { "98", "000", "", false };
		c.lowLabel = "LOW";
		c.bGraph = true;
		c.subjects.push_back( { .label = "FRAME", .amount = { "6.9", "00.0", "ms", true }, .bNoLabelInStrip = true } );
		c.subjects.push_back( { .label = "CPU", .load = { std::to_string( nCpu ), "000", "%" }, .amount = { "61", "00", "\xC2\xB0" "C" } } );
		if ( bFull )
			c.subjects.push_back( { .label = "VRAM", .amount = { "4.2", "00.0", " / 24 GB" } } );
		return c;
	}

	// The box around what is really drawn (texts as shown, not as pinned).
	Rect Drawn( const FakeMetrics &m, const Layout &l )
	{
		Rect r{ 1e9f, 1e9f, -1e9f, -1e9f };
		auto Add = [&r]( float x0, float y0, float x1, float y1 )
		{
			r = { std::min( r.x0, x0 ), std::min( r.y0, y0 ), std::max( r.x1, x1 ), std::max( r.y1, y1 ) };
		};
		for ( const Run &run : l.runs )
		{
			const Ink i = m.InkOf( run.eRole, run.text );
			Add( run.x + i.l, run.y + i.t, run.x + i.r, run.y + i.b );
		}
		if ( l.graph.W() > 0 )
			Add( l.graph.x0, l.graph.y0, l.graph.x1, l.graph.y1 );
		return r;
	}
}

TEST_CASE( "hud layout: one placement rule at all nine positions, every style, font and size", "[hud_layout]" )
{
	const struct { float w, h; } kScreens[] = { { 1280, 720 }, { 1920, 1080 }, { 3840, 2160 } };
	const float kMarginX = 24, kMarginY = 12;
	for ( const auto &screen : kScreens )
		for ( int nFace : { -1, 0, 1 } )
			for ( float flSize : { 10.0f, 18.0f, 31.0f, 48.0f } )
				for ( bool bStrip : { true, false } )
					for ( float flPad : { 0.0f, 3.0f, 11.0f } )   // nothing, an outline, a plate
						for ( int nVert = 0; nVert < 3; nVert++ )
							for ( int nHoriz = 0; nHoriz < 3; nHoriz++ )
							{
								const FakeMetrics m{ nFace >= 0 ? 28.0f : flSize, nFace };
								const Content c = Sample( 144, 34, true );
								const Layout l = bStrip ? LayOutStrip( m, c, m.flSize, nHoriz, flPad, flPad ) : LayOutPanel( m, c, m.flSize, nHoriz, flPad, flPad );
								REQUIRE( l.w == std::round( l.w ) );
								REQUIRE( l.h == std::round( l.h ) );
								const float x = PlaceAxis( nHoriz, screen.w, l.w, kMarginX );
								const float y = PlaceAxis( nVert, screen.h, l.h, kMarginY );
								REQUIRE( x == std::round( x ) );
								REQUIRE( x >= 0 );
								REQUIRE( y >= 0 );
								if ( l.w + kMarginX <= screen.w )
								{
									if ( nHoriz == 0 ) REQUIRE( x == kMarginX );
									if ( nHoriz == 2 ) REQUIRE( screen.w - x - l.w == kMarginX );
									// an odd pixel left over goes to the right
									if ( nHoriz == 1 ) { const float d = ( screen.w - x - l.w ) - x; REQUIRE( ( d == 0 || d == 1 ) ); }
								}
								if ( nVert == 0 ) REQUIRE( y == kMarginY );
								if ( nVert == 2 ) REQUIRE( screen.h - y - l.h == kMarginY );
								if ( nVert == 1 ) { const float d = ( screen.h - y - l.h ) - y; REQUIRE( ( d == 0 || d == 1 ) ); }

								// Nothing leaves the padded box; without padding the anchored side touches it.
								const Rect r = Drawn( m, l );
								REQUIRE( r.x0 >= flPad - 0.01f );
								REQUIRE( r.y0 >= flPad - 0.01f );
								REQUIRE( r.x1 <= l.w - flPad + 0.01f );
								REQUIRE( r.y1 <= l.h - flPad + 0.01f );
								REQUIRE_THAT( r.y0, WithinAbs( flPad, 0.01 ) );
								REQUIRE_THAT( r.y1, WithinAbs( l.h - flPad, 0.01 ) );
								if ( nHoriz == 0 ) REQUIRE_THAT( r.x0, WithinAbs( flPad, 0.01 ) );
								if ( nHoriz == 2 ) REQUIRE_THAT( r.x1, WithinAbs( l.w - flPad, 1.01 ) );
							}
}

TEST_CASE( "hud layout: a changing number moves neither the box nor anything else", "[hud_layout]" )
{
	const FakeMetrics m{ 24.0f, -1 };
	for ( bool bStrip : { true, false } )
		for ( int nHoriz = 0; nHoriz < 3; nHoriz++ )
		{
			auto Lay = [&]( const Content &c ) { return bStrip ? LayOutStrip( m, c, 24.0f, nHoriz, 5, 5 ) : LayOutPanel( m, c, 24.0f, nHoriz, 5, 5 ); };
			const Layout a = Lay( Sample( 144, 100, true ) ), b = Lay( Sample( 60, 7, true ) );
			REQUIRE( a.w == b.w );
			REQUIRE( a.h == b.h );
			REQUIRE( a.runs.size() == b.runs.size() );
			for ( size_t i = 0; i < a.runs.size(); i++ )
				if ( a.runs[i].eRole == Role::Label || a.runs[i].text == b.runs[i].text )
				{
					REQUIRE( a.runs[i].y == b.runs[i].y );
					if ( a.runs[i].eRole != Role::Unit )   // a unit follows its number in the strip
						REQUIRE( a.runs[i].x == b.runs[i].x );
				}
		}
}

TEST_CASE( "hud layout: nothing switched on is an empty box; one module alone is just that", "[hud_layout]" )
{
	const FakeMetrics m{ 24.0f, -1 };
	REQUIRE( LayOutPanel( m, Content{}, 24, 0, 5, 5 ).w == 0 );
	REQUIRE( LayOutStrip( m, Content{}, 24, 0, 5, 5 ).w == 0 );
	Content c;
	c.low = { "98", "000", "" };
	c.lowLabel = "LOW";
	REQUIRE( LayOutPanel( m, c, 24, 0, 5, 5 ).runs.size() == 2 );   // without the FPS number, a row of its own
	Content g;
	g.bGraph = true;
	REQUIRE( LayOutPanel( m, g, 24, 0, 5, 5 ).graph.W() > 0 );
}

TEST_CASE( "hud layout: dragging picks the side by thirds and the margin in steps of 4", "[hud_layout]" )
{
	int nSide = 0, nMargin = 24;
	DragAxis( 0, 100, 1000, nSide, nMargin );
	CHECK( nSide == 0 ); CHECK( nMargin == 0 );
	DragAxis( 33, 100, 1000, nSide, nMargin );
	CHECK( nSide == 0 ); CHECK( nMargin == 32 );
	DragAxis( 250, 100, 1000, nSide, nMargin );
	CHECK( nMargin == kMarginMax );
	DragAxis( 450, 100, 1000, nSide, nMargin );
	CHECK( nSide == 1 ); CHECK( nMargin == kMarginMax );   // centred: the margin is left alone
	DragAxis( 892, 100, 1000, nSide, nMargin );
	CHECK( nSide == 2 ); CHECK( nMargin == 8 );
	DragAxis( 0, 1000, 1000, nSide, nMargin );   // as wide as the screen: no travel
	CHECK( nSide == 1 );
}

TEST_CASE( "hud graph: the scale holds still around a steady frame time", "[hud_layout]" )
{
	const float a = GraphCeiling( 6.9f, 0 );
	CHECK( a == 12.0f );
	CHECK( GraphCeiling( 8.0f, a ) == a );
	CHECK( GraphCeiling( 6.0f, a ) == a );
	CHECK( GraphCeiling( 16.7f, a ) == 33.0f );
	CHECK( GraphCeiling( 1000.0f, 0 ) == 400.0f );
	CHECK( GraphCeiling( 0, 0 ) > 0 );
}

TEST_CASE( "hud sensors: /proc parsing and the CPU load between two readings", "[hud_layout]" )
{
	using namespace hudsensors;
	CpuTimes a, b;
	REQUIRE( ParseProcStat( "cpu  100 0 50 800 50 0 0 0 0 0\ncpu0 1 2 3 4\n", a ) );
	CHECK( a.ulTotal == 1000 );
	CHECK( a.ulBusy == 150 );
	REQUIRE( ParseProcStat( "cpu  140 0 60 840 60 0 0 0 0 0\n", b ) );
	CHECK_THAT( *CpuLoadPercent( a, b ), WithinAbs( 50.0, 0.01 ) );
	CHECK_FALSE( CpuLoadPercent( b, a ).has_value() );
	CHECK_FALSE( CpuLoadPercent( a, a ).has_value() );
	CHECK_FALSE( ParseProcStat( "intr 1 2 3", a ) );

	const char *psz = "MemTotal:       33554432 kB\nMemFree: 1 kB\nMemAvailable:   8388608 kB\n";
	CHECK_THAT( *MeminfoGiB( psz, "MemTotal:" ), WithinAbs( 32.0, 0.001 ) );
	CHECK_THAT( *MeminfoGiB( psz, "MemAvailable:" ), WithinAbs( 8.0, 0.001 ) );
	CHECK_FALSE( MeminfoGiB( psz, "SwapTotal:" ).has_value() );
}

TEST_CASE( "hud sensors: 1% low is the mean of the slowest hundredth", "[hud_layout]" )
{
	using namespace hudsensors;
	std::vector<float> ms( 200, 10.0f );
	ms[50] = 40.0f;
	ms[150] = 60.0f;
	CHECK_THAT( *OnePercentLow( ms ), WithinAbs( 20.0, 0.01 ) );   // 1000 / 50 ms
	CHECK_FALSE( OnePercentLow( std::vector<float>( 99, 10.0f ) ).has_value() );
}

TEST_CASE( "hud sensors: the frame ring keeps the newest frames in order", "[hud_layout]" )
{
	using namespace hudsensors;
	auto pRing = std::make_unique<FrameRing>();
	CHECK( pRing->Since( 0 ).empty() );
	for ( uint64_t i = 1; i <= 20000; i++ )
		pRing->Push( i * 1000, (float)i );
	CHECK( pRing->Since( 0 ).size() == 16384 );
	const auto v = pRing->Since( 19'997'000 );
	REQUIRE( v.size() == 3 );
	CHECK( v[0].flMs == 19998.0f );
	CHECK( v[2].flMs == 20000.0f );
}

TEST_CASE( "hud graph: bars scroll without changing, and a long frame fills its own time", "[hud_layout]" )
{
	using namespace hudsensors;
	std::vector<Frame> frames;
	for ( uint64_t i = 1; i <= 1000; i++ )
		frames.push_back( { i * 7'000'000, 7.0f + (float)( i % 5 ) } );
	const uint64_t ulSlice = 20'000'000;
	const auto a = GraphColumns( frames, 6'000'000'000, ulSlice, 100 ), b = GraphColumns( frames, 6'000'000'000 + 5 * ulSlice, ulSlice, 100 );
	for ( size_t i = 6; i < 99; i++ )   // the two ends may still be filling
		REQUIRE( a[i] == b[i - 5] );

	const auto c = GraphColumns( { { 1'000'000'000, 5.0f }, { 1'200'000'000, 200.0f } }, 1'200'000'000, ulSlice, 20 );
	CHECK( c[19] == 200.0f );
	CHECK( c[12] == 200.0f );
	CHECK( c[9] == 5.0f );
	CHECK( c[8] == 0.0f );
}

TEST_CASE( "hud layout: the large picture lets go of the HUD without its Placement row", "[hud_layout]" )
{
	REQUIRE( Draggable( true, "hud.anchor" ) );
	REQUIRE_FALSE( Draggable( false, "hud.anchor" ) );
	for ( const char *psz : { "", "hud.margin", "hud.style", "hud.enabled", "notifications.placement" } )
		REQUIRE_FALSE( Draggable( true, psz ) );
}
