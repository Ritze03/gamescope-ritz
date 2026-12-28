// The arithmetic behind the menu's pictures (src/Overlay/PictureMath.h).
#include <numeric>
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

TEST_CASE( "the ? of a picture stands in a free corner and stays there", "[pictures]" )
{
	const float w = 480.0f, h = 270.0f;
	const Box hudBR{ 400, 230, 70, 30 }, hudTL{ 10, 10, 70, 30 }, label{ 10, 12, 110, 22 }, ground{ 0, 0, w, h };
	REQUIRE( HelpCorner( 0, w, h, {} ) == 0 );
	REQUIRE( HelpCorner( 0, w, h, { ground, hudTL } ) == 0 );       // the ground counts for nothing
	REQUIRE( HelpCorner( 0, w, h, { ground, hudBR, label } ) == 1 );
	REQUIRE( HelpCorner( 1, w, h, { hudTL } ) == 1 );               // free where it is: it does not go back
	REQUIRE( HelpCorner( 0, w, h, { hudBR, label, { 380, 10, 90, 22 } } ) == 2 );
	REQUIRE( HelpCorner( 0, w, h, { hudBR, label, { 380, 10, 90, 22 }, { 10, 240, 60, 22 } } ) >= 0 );
	for ( int n = 0; n < 4; n++ )
	{
		const Box b = HelpAt( n, w, h );
		REQUIRE( HelpCorner( n, w, h, { b } ) != n );
		REQUIRE( b.x >= 0 ); REQUIRE( b.y >= 0 ); REQUIRE( b.x + b.w <= w ); REQUIRE( b.y + b.h <= h );
	}
}

TEST_CASE( "the row of pictures stands still while the rates only wobble", "[pictures]" )
{
	float fl = CalmRatio( 0.0f, 280.0f / 120.0f );
	const float flFirst = fl;
	for ( const float fps : { 121.0f, 118.0f, 122.0f, 119.0f, 120.0f } )
		REQUIRE( ( fl = CalmRatio( fl, 280.0f / fps ) ) == flFirst );
	REQUIRE( CalmRatio( fl, 280.0f / 100.0f ) == 280.0f / 100.0f );
	REQUIRE( CalmRatio( 0.0f, 280.0f / 138.0f ) == 2.0f );   // no sliver of a picture at the end of the row
}

TEST_CASE( "the cost of a Motion version follows Quality and the pictures made", "[pictures]" )
{
	// Learned: 1.4 at full, 1.1 ms at half precision, for one new frame.
	REQUIRE( MotionCostMs( 2, false ) == 1.40f );
	REQUIRE( MotionCostMs( 2, true ) == 1.10f );
	for ( int i = 0; i < (int)std::size( kMotionCost ); i++ )
	{
		REQUIRE( MotionCostMs( i, true ) < MotionCostMs( i, false ) );
		REQUIRE( MotionCostMs( i, false, 3.0f ) > MotionCostMs( i, false ) );
	}
	REQUIRE( std::fabs( MotionCostMs( 3, false, 3.0f ) - 1.66f ) < 0.001f );   // V3 at 4x, as measured
}

TEST_CASE( "the advanced edge detection costs something under V4 and V4 Hybrid alone", "[pictures]" )
{
	for ( int nVersion = 0; nVersion < (int)std::size( kMotionCost ); nVersion++ )
	{
		REQUIRE( EdgeCostMs( nVersion, 0, false ) == 0.0f );
		if ( nVersion != 7 && nVersion != 8 )
			REQUIRE( EdgeCostMs( nVersion, 2, false ) == 0.0f );
		else
			REQUIRE( ( EdgeCostMs( nVersion, 1, false ) > 0.0f && EdgeCostMs( nVersion, 2, false ) > EdgeCostMs( nVersion, 1, false ) ) );
	}
	REQUIRE( std::fabs( MotionCostMs( 7, false, 3.0f ) + EdgeCostMs( 7, 2, false, 3.0f ) - ( 1.00f + 2.0f * 0.305f + 0.65f + 2.0f * 0.125f ) ) < 0.001f );   // V4 Quality at 4x
	// Quality on Performance was not measured: said, not guessed.
	REQUIRE( ( EdgeCostUnmeasured( 7, 2, true ) && EdgeCostUnmeasured( 8, 2, true ) && EdgeCostMs( 7, 2, true ) == 0.0f ) );
	REQUIRE( !( EdgeCostUnmeasured( 7, 2, false ) || EdgeCostUnmeasured( 7, 1, true ) || EdgeCostUnmeasured( 6, 2, true ) ) );
}

// ---- a bar whose parts come and go (LayBar) -------------------------------------
TEST_CASE( "the parts of a bar are shares of one length at every moment", "[pictures]" )
{
	// The shares from one state (ms) to another, each at its own pace, as the glides are.
	std::vector<std::vector<float>> states = { { 0, 0, 0, 3.5f, 0.4f, 1.4f }, { 0, 9.5f, 0, 5.9f, 0.3f, 0 }, { 0, 9.5f, 1.8f, 5.9f, 0.3f, 0 },
		{ 0, 0, 0, 0, 0.1f, 0 }, { 14.0f, 0, 0, 3.0f, 0.1f, 1.5f } };
	for ( auto &s : states )
	{
		const float flAll = std::accumulate( s.begin(), s.end(), 0.0f );
		for ( float &fl : s )
			fl /= flAll;
	}
	for ( const auto &from : states )
		for ( const auto &to : states )
			for ( const auto &[ w, gap ] : { std::pair{ 44.0f, 1.5f }, { 800.0f, 3.0f } } )
			{
				std::vector<BarPart> last;
				for ( int i = 0; i <= 200; i++ )
				{
					std::vector<BarPart> v( from.size() );
					for ( size_t n = 0; n < v.size(); n++ )
						v[ n ].flSize = from[ n ] + ( to[ n ] - from[ n ] ) * std::min( 1.0f, (float)i / ( 120.0f + 15.0f * (float)n ) );
					LayBar( v, w, gap );
					float at = 0.0f, flSeen = 0.0f, flHoles = 0.0f;
					for ( const BarPart &p : v )
						if ( p.W > 0.0f )
						{
							REQUIRE( p.x >= at - 1e-3f );                    // in order, never one over the other
							flHoles += p.x - at;
							REQUIRE( p.x - at <= 3.0f * gap + 1e-3f );       // no hole but the gap (and up to two parts in it that are thinner than a gap)
							at = p.x + p.W;
							flSeen += p.W;
						}
					REQUIRE( at <= w + 1e-3f );                              // nothing leaves the frame ...
					REQUIRE( at >= w - gap );                                // ... and it is always filled to its end
					REQUIRE( flSeen + flHoles + ( w - at ) == Catch::Approx( w ).margin( 1e-2f ) );
					// No jump: a step of 1/200 of the way moves an edge by a few hundredths of the bar at most.
					for ( size_t n = 0; n < last.size(); n++ )
						if ( v[ n ].W > 0.0f && last[ n ].W > 0.0f )
							REQUIRE( std::abs( v[ n ].x - last[ n ].x ) < 0.06f * w );
					last = v;
				}
			}
	std::vector<BarPart> none( 3 );
	LayBar( none, 44.0f, 1.5f );
	for ( const BarPart &p : none )
		CHECK( p.W == 0.0f );
}
