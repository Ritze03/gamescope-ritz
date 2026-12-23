#include <catch2/catch_test_macros.hpp>

#include "ConfineClamp.h"

using gamescope::MoveIntoRegion;

namespace
{
	struct Region
	{
		pixman_region32_t r;
		Region() { pixman_region32_init( &r ); }
		~Region() { pixman_region32_fini( &r ); }
		void Add( int x, int y, int w, int h ) { pixman_region32_union_rect( &r, &r, x, y, w, h ); }
		bool Contains( double x, double y ) { return pixman_region32_contains_point( &r, (int)std::floor( x ), (int)std::floor( y ), nullptr ); }
	};
}

TEST_CASE( "A point outside the confine region is brought inside", "[confine_clamp]" )
{
	Region region;
	region.Add( 1, 1, 1438, 1078 ); // box [1,1,1439,1079]

	double x = 0.0, y = 0.0;
	REQUIRE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 1.0 );
	REQUIRE( y == 1.0 );

	// x2/y2 are not part of the box.
	x = 5000.0, y = 1079.0;
	REQUIRE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 1438.0 );
	REQUIRE( y == 1078.0 );
	REQUIRE( region.Contains( x, y ) );
}

TEST_CASE( "The nearer of two boxes is picked", "[confine_clamp]" )
{
	Region region;
	region.Add( 0, 0, 100, 100 );
	region.Add( 500, 0, 100, 100 );

	double x = 450.0, y = 50.0;
	REQUIRE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 500.0 );
	REQUIRE( y == 50.0 );
}

TEST_CASE( "A point inside, or an empty region, changes nothing", "[confine_clamp]" )
{
	Region region;
	double x = 12.5, y = 7.0;
	REQUIRE_FALSE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 12.5 );

	region.Add( 0, 0, 100, 100 );
	x = 99.5, y = 0.0;
	REQUIRE_FALSE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 99.5 );
	REQUIRE( y == 0.0 );
}

TEST_CASE( "A pointer stuck outside the region moves again", "[confine_clamp]" )
{
	Region region;
	region.Add( 1, 1, 1438, 1078 );

	// What wlserver_apply_constraint() does: bring the start in, then add the movement.
	double x = 0.0, y = 0.0;
	MoveIntoRegion( &region.r, &x, &y );
	x += 5.0, y += 5.0;
	REQUIRE( x == 6.0 );
	REQUIRE( y == 6.0 );
	REQUIRE( region.Contains( x, y ) );
}

TEST_CASE( "A zero-size box is no limit", "[confine_clamp]" )
{
	// The input region of a surface without a buffer: one 0x0 box, not pixman's empty region.
	Region region;
	region.r.extents = { 0, 0, 0, 0 };
	region.r.data = nullptr;
	REQUIRE_FALSE( pixman_region32_empty( &region.r ) );
	REQUIRE_FALSE( gamescope::RegionHasArea( &region.r ) );

	double x = 465.0, y = 704.0;
	REQUIRE_FALSE( MoveIntoRegion( &region.r, &x, &y ) );
	REQUIRE( x == 465.0 );
	REQUIRE( y == 704.0 );

	Region real;
	REQUIRE_FALSE( gamescope::RegionHasArea( &real.r ) );
	real.Add( 0, 0, 1, 1 );
	REQUIRE( gamescope::RegionHasArea( &real.r ) );
}
