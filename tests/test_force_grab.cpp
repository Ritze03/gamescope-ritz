#include <catch2/catch_test_macros.hpp>

#include "../src/ForceGrab.h"

using namespace gamescope;

TEST_CASE( "EffectiveForceGrab gates the grab on fullscreen only when asked", "[force_grab]" )
{
	// Switch off: exactly the configured grab, fullscreen or not.
	CHECK( EffectiveForceGrab( true, false, false ) );
	CHECK( EffectiveForceGrab( true, false, true ) );
	CHECK_FALSE( EffectiveForceGrab( false, false, true ) );
	// Switch on: grab only while fullscreen.
	CHECK( EffectiveForceGrab( true, true, true ) );
	CHECK_FALSE( EffectiveForceGrab( true, true, false ) );
	// A grab that is off stays off.
	CHECK_FALSE( EffectiveForceGrab( false, true, true ) );
	CHECK_FALSE( EffectiveForceGrab( false, true, false ) );
}
