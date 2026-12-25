// The arithmetic behind the menu's pictures (src/Overlay/PictureMath.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <array>
#include <vector>

#include "Audio/Dynamics.h"
#include "Overlay/PictureMath.h"
#include "Overlay/RateTrace.h"

using namespace gamescope::pictures;
using Catch::Approx;

TEST_CASE( "the middle value", "[pictures]" )
{
	std::array<float, 5> m = { 5, 1, 9, 3, 2 };
	REQUIRE( Median( m ) == 3.0f );
	REQUIRE( Median( {} ) == 0.0f );
}

TEST_CASE( "the hold of a steady game", "[pictures]" )
{
	REQUIRE( SteadyHold( 16.0f, 4.0f, false ) == 12.0f );
	REQUIRE( SteadyHold( 16.0f, 4.0f, true ) == 18.0f );
	REQUIRE( SteadyHold( 4.0f, 8.0f, false ) == 0.0f );
}

TEST_CASE( "blur weights", "[pictures]" )
{
	REQUIRE( BlurWeight( 0, 5, false ) == 1.0f );
	REQUIRE( BlurWeight( 2, 5, true ) == 1.0f );
	REQUIRE( BlurWeight( 0, 5, true ) == Approx( 0.1353f ).margin( 0.001f ) );
	REQUIRE( BlurWeight( 0, 1, true ) == 1.0f );
}

TEST_CASE( "the drawn loudness curve is the one the processor has", "[pictures]" )
{
	namespace dyn = gamescope::Audio::Dynamics;
	for ( dyn::Preset e : { dyn::Preset::EvenOut, dyn::Preset::Night, dyn::Preset::LimiterOnly } )
	{
		const dyn::Params p = dyn::PresetParams( e );
		for ( float flIn : { -50.0f, -30.0f, -25.0f, -20.0f, -10.0f, -1.0f, 0.0f } )
		{
			dyn::Processor proc;
			REQUIRE( proc.Prepare( 48000, 1 ) );
			proc.SetParams( p );
			std::vector<float> a( 48000 * 2 );
			for ( size_t i = 0; i < a.size(); i++ )
				a[ i ] = std::pow( 10.0f, flIn / 20.0f ) * std::sin( (float)i * 0.13f );
			float *ap[ 1 ] = { a.data() };
			proc.Process( ap, (uint32_t)a.size() );
			float flPeak = 0.0f;
			for ( size_t i = a.size() - 4800; i < a.size(); i++ )
				flPeak = std::max( flPeak, std::fabs( a[ i ] ) );
			REQUIRE( 20.0f * std::log10( flPeak ) == Approx( DynamicsOutDb( flIn, p.flThresholdDb, p.flRatio, p.flMakeupDb, p.flCeilingDb ) ).margin( 0.3f ) );
		}
	}
}

TEST_CASE( "boxes and whole zooms", "[pictures]" )
{
	const Box b = Fit( { 0, 0, 160, 90 }, 4, 3 );
	REQUIRE( ( b.h == 90.0f && b.w == 120.0f && b.x == 20.0f ) );
	REQUIRE( Fit( { 0, 0, 160, 90 }, 0, 3 ).w == 0.0f );
	REQUIRE( WholeZoom( 100, 50, 11, 11, 32 ) == 4 );
	REQUIRE( WholeZoom( 100, 50, 200, 200, 32 ) == 1 );
	REQUIRE( WholeZoom( 100, 50, 0, 0, 32 ) == 1 );
}

TEST_CASE( "the HUD's number against the rate: a steady game is a flat line at any rate", "[pictures]" )
{
	for ( float fps : { 24.0f, 60.0f, 72.0f, 240.0f } )
	{
		RateTrace t;
		for ( int i = 0; i < (int)( fps * 6.0f ); i++ )
			t.Frame( 1000.0f / fps );
		REQUIRE( t.aBins.size() == 5 * kPerSecond );
		for ( float f : t.aBins )
			CHECK( f == Approx( fps ).epsilon( 0.01 ) );
		const int64_t nLast = (int64_t)( t.ulFirst + t.aBins.size() ) - 1;
		CHECK( t.Hud( nLast, false ) == Approx( fps ).epsilon( 0.01 ) );
		CHECK( t.Hud( nLast, true ) == Approx( fps ).epsilon( 0.01 ) );
	}
}
