// The HUD's texture rotation (Overlay/OverlayRotation.h): which texture a draw goes into
// and which one the composite samples, from the completed values of the draw and
// composite-read timelines.
#include <catch2/catch_test_macros.hpp>

#include "Overlay/OverlayRotation.h"

using Rotation = gamescope::OverlayRotation<2>;

TEST_CASE( "first picture: any slot, and the composite takes it unfinished", "[overlay_rotation]" )
{
	Rotation r;
	REQUIRE( r.Empty() );
	REQUIRE( r.Shown( 0 ) == -1 );
	const int a = r.Target( 0, 0 );
	REQUIRE( a >= 0 );
	r.Drawn( a, 1 );
	REQUIRE( r.InFlight( 0 ) );
	REQUIRE( r.Shown( 0 ) == a );     // nothing complete: the composite waits for it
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
