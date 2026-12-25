// The live game picture's arithmetic (src/Overlay/LiveViewMath.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Overlay/LiveViewMath.h"

using Catch::Matchers::WithinAbs;
using namespace gamescope::overlay;
using live::Size;
using live::Rect;

TEST_CASE( "live view: a copy is as large as its drawing, never larger than the game", "[live_view]" )
{
	REQUIRE( live::CopySize( 1920, 1080, 508, 286 ) == Size{ 508, 286 } );        // the right column at 1080p
	REQUIRE( live::CopySize( 3840, 2160, 1016, 572 ) == Size{ 1016, 572 } );      // and at 4K
	REQUIRE( live::CopySize( 640, 480, 1016, 572 ) == Size{ 640, 480 } );
	REQUIRE( live::CopySize( 3440, 1440, 508, 286 ) == Size{ 508, 213 } );        // 21:9 keeps its shape
	REQUIRE( live::CopySize( 3840, 2160, 9999, 9999 ) == Size{ 1600, 900 } );     // the limit
	REQUIRE( live::CopySize( 1080, 1920, 9999, 9999 ) == Size{ 563, 1000 } );
	REQUIRE( live::CopySize( 1920, 1080, 0, 0 ).w == 1 );
	REQUIRE( live::CopySize( 0, 0, 100, 100 ) == Size{} );
}

TEST_CASE( "live view: a region is whole pixels inside the frame", "[live_view]" )
{
	REQUIRE( live::Region( 0.5f, 0.5f, 64, 36, 1920, 1080 ) == Rect{ 928, 522, 992, 558 } );
	REQUIRE( live::Region( 0.0f, 1.0f, 64, 36, 1920, 1080 ) == Rect{ 0, 1044, 64, 1080 } );
	REQUIRE( live::Region( 0.5f, 0.5f, 5000, 36, 1920, 1080 ) == Rect{ 0, 522, 1920, 558 } );
	for ( float c = 0.0f; c <= 1.0f; c += 0.013f )
	{
		const Rect r = live::Region( c, 1.0f - c, 63.5f, 35.7f, 1366, 768 );
		REQUIRE( ( r.x0 >= 0 && r.y0 >= 0 && r.x1 <= 1366 && r.y1 <= 768 ) );
		REQUIRE( ( r.x0 == std::floor( r.x0 ) && r.y0 == std::floor( r.y0 ) && r.W() == 64 && r.H() == 36 ) );
	}
}

TEST_CASE( "live view: images grow in steps and never shrink", "[live_view]" )
{
	Size have = live::Capacity( {}, { 508, 286 } );
	REQUIRE( have == Size{ 512, 320 } );
	REQUIRE( live::Capacity( have, { 100, 100 } ) == have );
	int nNew = 0;
	for ( uint32_t w = 500; w <= 1600; w += 4 )   // a picture that is being enlarged
	{
		const Size need{ w, w * 9 / 16 }, next = live::Capacity( have, need );
		REQUIRE( ( next.w >= need.w && next.h >= need.h && next.w <= 1600 && next.h <= 1024 ) );
		nNew += next != have;
		have = next;
	}
	REQUIRE( nNew <= 6 );
}

TEST_CASE( "live view: the rate follows the game and stays even", "[live_view]" )
{
	// Paints per second, pictures per second. Every n-th paint, so the steps are all the same.
	for ( const auto &[ nHz, nWant ] : { std::pair{ 30, 30 }, { 60, 60 }, { 75, 75 }, { 90, 45 }, { 120, 60 }, { 144, 72 }, { 165, 55 }, { 240, 60 } } )
	{
		const uint64_t ulStep = 1'000'000'000ull / nHz;
		uint64_t ulLast = 0;
		int n = 0;
		for ( int i = 1; i <= nHz; i++ )
			if ( live::Due( 1'000'000'000ull + i * ulStep, ulLast ) )
			{
				ulLast = 1'000'000'000ull + i * ulStep;
				n++;
			}
		INFO( nHz );
		REQUIRE( std::abs( n - nWant ) <= 1 );
	}
}

TEST_CASE( "live view: live, starting, still, nothing", "[live_view]" )
{
	constexpr uint64_t s = 1'000'000'000ull, ms = 1'000'000ull;
	const uint64_t now = 100 * s;
	// Just opened: nothing yet, then the first picture.
	REQUIRE( live::StatusOf( false, false, now, 0, now, now ) == LiveStatus::Starting );
	REQUIRE( live::StatusOf( true, false, now + 16 * ms, now + 16 * ms, now + 20 * ms, now ) == LiveStatus::Live );
	// A still game that nothing repaints: no composite since, so the picture is what is on the screen.
	REQUIRE( live::StatusOf( true, false, now, now, now + 60 * s, now - s ) == LiveStatus::Live );
	// Composites go on without a game frame in them.
	REQUIRE( live::StatusOf( true, false, now, now - s, now, now - 5 * s ) == LiveStatus::Still );
	// Opened again: the picture of last time is not live, and not at once a still.
	REQUIRE( live::StatusOf( true, false, now, now - 8 * s, now, now - 100 * ms ) == LiveStatus::Starting );
	REQUIRE( live::StatusOf( true, false, now, now - 8 * s, now, now - 500 * ms ) == LiveStatus::Still );
	// No memory for one.
	REQUIRE( live::StatusOf( false, true, now, 0, now, now ) == LiveStatus::Nothing );
}

TEST_CASE( "live view: a request does not lapse while nothing is painted", "[live_view]" )
{
	constexpr uint64_t s = 1'000'000'000ull, ms = 1'000'000ull;
	live::PaintClock clock;
	uint64_t now = 100 * s;
	const uint64_t asked = clock.At( now );
	REQUIRE( asked != 0 );
	// A still game: the next paint is a minute later.
	REQUIRE( clock.At( now += 60 * s ) - asked < live::kLapseNs );
	// The menu is closed and the game goes on at 60 Hz: 0.25 s, and ten seconds for the memory.
	const uint64_t last = clock.At( now );
	for ( int i = 0; i < 20; i++ )
		clock.At( now += 16 * ms );
	REQUIRE( clock.At( now ) - last > live::kLapseNs );
	REQUIRE( clock.At( now ) - last < live::kReleaseNs );
	for ( int i = 0; i < 625; i++ )
		clock.At( now += 16 * ms );
	REQUIRE( clock.At( now ) - last > live::kReleaseNs );
}

TEST_CASE( "live view: placing a picture, filled and whole", "[live_view]" )
{
	const Rect rc{ 100, 50, 608, 336 };   // 508 x 286
	// The same shape but for rounding: neither bars nor a cut.
	const live::Placement same = live::Place( rc, { 0, 0, 1920, 1080 }, true );
	REQUIRE( ( same.box == rc && same.game == Rect{ 0, 0, 1920, 1080 } ) );
	// 21:9 filled: the sides are cut evenly, the height is all there.
	const live::Placement cut = live::Place( rc, { 0, 0, 3440, 1440 }, true );
	REQUIRE( cut.box == rc );
	REQUIRE_THAT( cut.game.H(), WithinAbs( 1440.0, 0.01 ) );
	REQUIRE_THAT( cut.game.W() / cut.game.H(), WithinAbs( 508.0 / 286.0, 1e-3 ) );
	REQUIRE_THAT( cut.game.x0, WithinAbs( 3440.0 - cut.game.x1, 2.0 * 1440.0 / 286.0 ) );   // to one output pixel each
	// ... and it starts on a whole pixel of the copy.
	const double flFirst = cut.game.x0 * 286.0 / 1440.0;
	REQUIRE_THAT( flFirst, WithinAbs( std::round( flFirst ), 1e-3 ) );
	// 4:3 whole: bars left and right, whole pixels.
	const live::Placement bars = live::Place( rc, { 0, 0, 640, 480 }, false );
	REQUIRE( bars.game == Rect{ 0, 0, 640, 480 } );
	REQUIRE( ( bars.box.H() == 286 && bars.box.W() == 381 && bars.box.x0 == std::floor( bars.box.x0 ) ) );
}
