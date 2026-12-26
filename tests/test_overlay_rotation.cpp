// The overlays' texture rotation (Overlay/OverlayRotation.h): which texture a draw goes into
// and which one the composite samples, from the completed values of the draw and
// composite-read timelines; that a paint never waits while the game runs; and the menu's pace.
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "Overlay/OverlayRotation.h"


using Rotation = gamescope::OverlayRotation<2>;

TEST_CASE( "first picture: any slot, and nothing is shown until it is finished", "[overlay_rotation]" )
{
	Rotation r;
	REQUIRE( r.Empty() );
	REQUIRE( r.Shown( 0 ) == -1 );
	const int a = r.Target( 0, 0 );
	REQUIRE( a >= 0 );
	r.Drawn( a, 1 );
	REQUIRE( r.InFlight( 0 ) );
	REQUIRE( r.Shown( 0 ) == -1 );
	REQUIRE( r.Shown( 1 ) == a );
	REQUIRE( r.Target( 0, 0 ) == -1 );
}

TEST_CASE( "a draw in flight leaves the last complete picture shown", "[overlay_rotation]" )
{
	Rotation r;
	const int a = r.Target( 0, 0 );
	r.Drawn( a, 1 );
	const int b = r.Target( 1, 0 );
	REQUIRE( b != a );
	r.Drawn( b, 2 );
	REQUIRE( r.Shown( 1 ) == a );     // b is drawing
	REQUIRE( r.Target( 1, 0 ) == -1 ); // one draw at a time
	REQUIRE( r.Shown( 2 ) == b );     // completed: shown from now on
	REQUIRE( r.Target( 2, 0 ) == a );
}

TEST_CASE( "a picture an unfinished composite samples is not drawn into", "[overlay_rotation]" )
{
	Rotation r;
	r.Drawn( 0, 1 );
	r.Read( 0, 1 );                    // composite 1 samples slot 0
	r.Drawn( 1, 2 );
	REQUIRE( r.Shown( 2 ) == 1 );
	REQUIRE( r.Target( 2, 0 ) == -1 ); // slot 1 is shown, slot 0 still read
	REQUIRE( r.Target( 2, 1 ) == 0 );
	r.Read( 1, 2 );
	r.Read( 1, 3 );
	REQUIRE( r.ReadPoint( 1 ) == 3 );  // the latest reader counts
}

TEST_CASE( "three slots: the oldest free one, never the shown one", "[overlay_rotation]" )
{
	gamescope::OverlayRotation<3> r;
	r.Drawn( 0, 1 );
	r.Drawn( 1, 2 );
	r.Read( 1, 5 );
	r.Drawn( 2, 3 );
	REQUIRE( r.Target( 3, 4 ) == 0 );  // 1 still read, 2 shown
	REQUIRE( r.Target( 3, 5 ) == 0 );
	r.Drawn( 0, 4 );
	REQUIRE( r.Target( 4, 5 ) == 1 );
}

TEST_CASE( "invalidate: no picture, but reads and draws in flight still count", "[overlay_rotation]" )
{
	Rotation r;
	r.Drawn( 0, 1 );
	r.Read( 0, 7 );
	r.Drawn( 1, 2 );
	r.Invalidate();
	REQUIRE( r.Empty() );
	REQUIRE( r.Shown( 2 ) == -1 );
	REQUIRE( r.InFlight( 1 ) );
	REQUIRE( r.Target( 1, 7 ) == -1 ); // the old draw still runs
	REQUIRE( r.Target( 2, 0 ) == 1 );  // slot 0 is still read
	REQUIRE( r.ReadPoint( 0 ) == 7 );
}

TEST_CASE( "with no picture and both slots read, one is taken (the draw waits on the GPU)", "[overlay_rotation]" )
{
	Rotation r;
	r.Read( 0, 8 );
	r.Read( 1, 9 );
	REQUIRE( r.Target( 0, 0 ) == 0 );
}

namespace
{
	// A graphics card whose general queue is full of the game's work: a draw takes nLag paints.
	struct SlowCard
	{
		uint64_t ulPaint = 0, ulLag = 0, ulDraw = 0, ulDone = 0, ulDoneAt = 0;
		int nDraws = 0, nWaits = 0, nLast = -1;
		bool bLimited = false;   // the wait ends before the draw does
		gamescope::OverlayRotation<> *pRotation = nullptr;

		void Next() { ulPaint++; if ( ulDone < ulDraw && ulPaint >= ulDoneAt ) ulDone = ulDraw; }
		void Drain() { if ( bLimited ) nWaits++; else if ( ulDone < ulDraw ) { nWaits++; ulDone = ulDraw; } }
		uint64_t DrawDone() const { return ulDone; }
		uint64_t ReadDone() const { return ulPaint; }   // the composite before this one is over
		void Draw( int nSlot )
		{
			REQUIRE( ulDone == ulDraw );   // one at a time
			pRotation->Drawn( nSlot, ++ulDraw );
			ulDoneAt = ulPaint + ulLag;
			nDraws++;
			nLast = nSlot;
		}
	};
}

TEST_CASE( "while the game runs no paint waits for an overlay picture", "[overlay_rotation]" )
{
	for ( uint64_t ulLag : { 1, 2, 7, 40 } )
	{
		gamescope::OverlayRotation<> r;
		SlowCard card;
		card.ulLag = ulLag;
		card.pRotation = &r;
		int nEmpty = 0;
		for ( int i = 0; i < 400; i++ )
		{
			card.Next();
			const int nShown = OverlayStep( r, card, /* bGameRuns = */ true, /* bDraw = */ true );
			if ( nShown < 0 )
				nEmpty++;
			else
			{
				REQUIRE( r.DrawPoint( nShown ) <= card.ulDone );   // a finished one, always
				r.Read( nShown, card.ulPaint + 1 );
			}
		}
		REQUIRE( card.nWaits == 0 );
		REQUIRE( nEmpty == int( ulLag ) );   // only before the very first picture
		REQUIRE( card.nDraws >= int( 400 / ( ulLag + 1 ) ) );
	}
}

TEST_CASE( "while the game stands still a paint shows what it has just drawn", "[overlay_rotation]" )
{
	gamescope::OverlayRotation<> r;
	SlowCard card;
	card.ulLag = 40;
	card.pRotation = &r;
	for ( int i = 0; i < 20; i++ )
	{
		card.Next();
		const int nShown = OverlayStep( r, card, false, true );
		REQUIRE( nShown == card.nLast );
		REQUIRE( r.DrawPoint( nShown ) == card.ulDraw );
		r.Read( nShown, card.ulPaint );
	}
}

TEST_CASE( "a hitch of the game that looks like a still one: the wait ends, the finished picture stays", "[overlay_rotation]" )
{
	gamescope::OverlayRotation<> r;
	SlowCard card;
	card.pRotation = &r;
	card.Next();
	const int nFirst = OverlayStep( r, card, false, true );   // the card is idle
	REQUIRE( nFirst >= 0 );
	r.Read( nFirst, card.ulPaint );
	card.bLimited = true;
	card.ulLag = 5;
	for ( int i = 0; i < 5; i++ )
	{
		card.Next();
		REQUIRE( OverlayStep( r, card, false, true ) == nFirst );
		REQUIRE( card.nDraws == 2 );   // one at a time
	}
	card.Next();
	card.bLimited = false;             // and the paint that was asked for shows what is new
	const int nShown = OverlayStep( r, card, false, true );
	REQUIRE( nShown == card.nLast );
	REQUIRE( card.nDraws == 3 );
}

namespace
{
	// The asker's thread, on a clock: asked for at ulMade for ulWhen; paints begin at the given times and
	// (bAgain) each of them asks again, 4 ms on. Returns when it asks for a paint itself, 0 = never.
	uint64_t AsksAt( uint64_t ulMade, uint64_t ulWhen, const std::vector<uint64_t> &paints, bool bFlow, bool bAgain )
	{
		uint64_t ulAt = ulWhen, ulPaint = 0;
		size_t n = 0;
		for ( uint64_t t = ulMade; t < ulMade + 1'000'000'000ull && ulAt; t += 100'000 )
		{
			for ( ; n < paints.size() && paints[ n ] <= t; n++ )
			{
				ulPaint = paints[ n ];
				if ( bAgain && ulPaint >= ulMade )
				{
					ulMade = ulPaint + 1000;
					ulAt = std::min<uint64_t>( ulAt, ulPaint + 4'000'000 );
				}
			}
			if ( t < ulAt )
				continue;
			ulAt = gamescope::PaintAskedFor( t, ulMade, ulPaint, bFlow );
			if ( !ulAt )
				return t;
			if ( ulAt == gamescope::kPaintServed )
				return 0;
		}
		return 0;
	}
}

// 2026-12-26: a request was dropped while Frame generation showed 100 pictures a second. When the game
// stopped then, a message froze half-way and a click waited for up to a second.
TEST_CASE( "a paint that was asked for comes, also when the generated pictures have just ended", "[overlay_rotation]" )
{
	constexpr uint64_t ms = 1'000'000ull, T = 1000 * ms;
	std::vector<uint64_t> flow;                       // 200 a second, the last one at T
	for ( uint64_t t = T - 500 * ms; t <= T; t += 5 * ms )
		flow.push_back( t );

	// Asked for in or after the last paint: it comes within the gap.
	for ( uint64_t ulMade : { T + 1000, T + 2 * ms, T + 60 * ms } )
	{
		const uint64_t t = AsksAt( ulMade, ulMade + 4 * ms, flow, true, true );
		REQUIRE( t >= ulMade );
		REQUIRE( t <= ulMade + gamescope::kFlowGapNs + 1 * ms );
	}
	// Something that moves all the time: nothing between the pictures, and it goes on after the last.
	const uint64_t t = AsksAt( T - 400 * ms, T - 396 * ms, flow, true, true );
	REQUIRE( t > T );
	REQUIRE( t <= T + gamescope::kFlowGapNs + 1 * ms );
	// Served by the next picture and not wanted again: no paint of its own.
	REQUIRE( AsksAt( T - 400 * ms, T - 396 * ms, flow, true, false ) == 0 );
	// Without the flow: at its time.
	REQUIRE( AsksAt( T, T + 4 * ms, {}, false, false ) == T + 4 * ms );
}

// OverlayStep() is told whether the game runs and nothing else. This holds the three overlays to
// it: a wait of their own, or one that hangs on the Low-latency output switch, is the lag spike of
// 2026-12-26 again.
TEST_CASE( "the overlays wait through OverlaySurface only, whatever Low-latency output is", "[overlay_rotation]" )
{
	for ( const char *pszFile : { "src/Overlay/FpsDisplay.cpp", "src/Overlay/Notifications.cpp", "src/SettingsOverlay.cpp" } )
	{
		std::ifstream in( std::string( GAMESCOPE_SOURCE_ROOT ) + "/" + pszFile );
		std::stringstream ss;
		ss << in.rdbuf();
		const std::string s = ss.str();
		CAPTURE( pszFile );
		REQUIRE( s.size() > 1000 );
		CHECK( s.find( "WaitSemaphores" ) == std::string::npos );
		CHECK( s.find( ".QueueWaitIdle(" ) == std::string::npos );
		CHECK( s.find( "submitInternal" ) == std::string::npos );   // would give the draw a number composites wait behind
		CHECK( s.find( "cv_ritz_low_latency_output" ) == std::string::npos );
		CHECK( s.find( "OverlayGameRuns(" ) != std::string::npos );
	}

	std::ifstream in( GAMESCOPE_SOURCE_ROOT "/src/Overlay/OverlaySurface.cpp" );
	std::stringstream ss;
	ss << in.rdbuf();
	const std::string s = ss.str();
	REQUIRE( s.size() > 1000 );
	for ( const char *psz : { "generalQueue", "generalCommand", "submitInternal", ".submit(", "QueueWaitIdle(", "DeviceWaitIdle(", "g_device.wait(", "cv_ritz_low_latency_output" } )
	{
		CAPTURE( psz );
		CHECK( s.find( psz ) == std::string::npos );
	}
	CHECK( s.find( "submitBeside(" ) != std::string::npos );
	// The composite's tie to a draw: one place, and only for a picture it has not seen.
	const size_t nDep = s.find( "AddDependency( m_pDrawn" );
	REQUIRE( nDep != std::string::npos );
	CHECK( s.find( "AddDependency( m_pDrawn", nDep + 1 ) == std::string::npos );
	const size_t nIf = s.rfind( "if (", nDep );
	REQUIRE( nIf != std::string::npos );
	CHECK( nDep - nIf < 90 );
	CHECK( s.substr( nIf, nDep - nIf ).find( "!m_bSeen[ m_nShown ]" ) != std::string::npos );
}

TEST_CASE( "the menu's pace: every refresh on slow screens, 120 to 240 a second on fast ones", "[overlay_rotation]" )
{
	using P = gamescope::MenuPace;
	const auto Rate = []( int nHz )
	{
		P pace;
		int n = 0;
		for ( int i = 1; i <= nHz; i++ )   // one paint per refresh, for a second
			if ( const uint64_t ulNow = 1'000'000'000ull + i * ( 1'000'000'000ull / nHz ); pace.At( ulNow, nHz * 1000 ) != P::When::NotYet )
			{
				pace.ulLast = ulNow;
				n++;
			}
		return n;
	};
	CHECK( Rate( 60 ) == 60 );
	CHECK( Rate( 144 ) == 144 );
	CHECK( Rate( 240 ) == 120 );
	CHECK( Rate( 280 ) == 140 );
	CHECK( Rate( 500 ) == 125 );
}

TEST_CASE( "the menu's pace: a card that is not quick is not waited for again for a second", "[overlay_rotation]" )
{
	using P = gamescope::MenuPace;
	P pace;
	uint64_t t = 10'000'000'000ull;
	CHECK( pace.At( t, 60'000 ) == P::When::Before );
	REQUIRE( pace.Tries( t ) );
	pace.Waited( false, t );
	CHECK( pace.At( t, 60'000 ) == P::When::After );
	CHECK_FALSE( pace.Tries( t + 900'000'000ull ) );
	REQUIRE( pace.Tries( t + P::kRetry ) );
	pace.Waited( true, t + P::kRetry );
	CHECK( pace.At( t + P::kRetry, 60'000 ) == P::When::Before );
}
