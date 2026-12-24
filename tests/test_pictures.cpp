// The arithmetic behind the menu's pictures (src/Overlay/PictureMath.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <array>
#include <vector>

#include "Audio/Dynamics.h"
#include "Overlay/PictureMath.h"

using namespace gamescope::pictures;
using Catch::Approx;

TEST_CASE( "stacked bar: shares, small ones visible, never too wide", "[pictures]" )
{
	const std::array<float, 3> v = { 6.0f, 3.0f, 1.0f };
	std::array<Span, 3> s;
	StackSpans( v, s, 100.0f, 4.0f, 0.0f );
	REQUIRE( s[ 0 ].Width() == Approx( 60.0f ) );
	REQUIRE( s[ 2 ].b == Approx( 100.0f ) );

	const std::array<float, 4> w = { 100.0f, 0.0f, 0.01f, 0.02f };
	std::array<Span, 4> t;
	StackSpans( w, t, 200.0f, 5.0f, 2.0f );
	REQUIRE( t[ 1 ].Width() == 0.0f );
	REQUIRE( t[ 2 ].Width() == Approx( 5.0f ) );
	REQUIRE( t[ 3 ].Width() == Approx( 5.0f ) );
	REQUIRE( t[ 3 ].b == Approx( 200.0f ) );
	REQUIRE( t[ 2 ].a - t[ 0 ].b == Approx( 2.0f ) );

	// Nothing at all, and less room than the minimums need.
	const std::array<float, 2> zero = { 0.0f, -1.0f };
	StackSpans( zero, s, 100.0f, 4.0f, 2.0f );
	REQUIRE( s[ 1 ].b == 0.0f );
	StackSpans( v, s, 6.0f, 4.0f, 0.0f );
	REQUIRE( s[ 2 ].b <= 6.01f );
	StackSpans( v, s, 0.0f, 4.0f, 2.0f );
	REQUIRE( s[ 2 ].b >= 0.0f );
}

TEST_CASE( "history: newest right, a column keeps its highest", "[pictures]" )
{
	std::array<float, 4> c;
	const std::vector<float> few = { 1.0f, 2.0f };
	REQUIRE( HistoryColumns( few, 8, c ) == 2.0f );
	REQUIRE( ( c[ 0 ] == 0.0f && c[ 2 ] == 0.0f && c[ 3 ] == 2.0f ) );
	const std::vector<float> many = { 99.0f, 1, 9, 1, 1, 1, 1, 5, 1 };   // the 99 is too old
	REQUIRE( HistoryColumns( many, 8, c ) == 9.0f );
	REQUIRE( ( c[ 0 ] == 9.0f && c[ 3 ] == 5.0f ) );
	REQUIRE( HistoryColumns( {}, 8, c ) == 0.0f );
	std::array<float, 5> m = { 5, 1, 9, 3, 2 };
	REQUIRE( Median( m ) == 3.0f );
	REQUIRE( Median( {} ) == 0.0f );
}

TEST_CASE( "game frames meet refreshes", "[pictures]" )
{
	std::array<Meeting, 6> m;
	REQUIRE( MeetRefreshes( 0.0f, 10.0f, 0.0f, Present::Refresh, m ) == 0 );
	// Slower than the screen: every frame waits for the next refresh, none is lost.
	REQUIRE( MeetRefreshes( 15.0f, 10.0f, 4.0f, Present::Refresh, m ) == 6 );
	REQUIRE( ( m[ 0 ].flShown == 10.0f && m[ 1 ].flShown == 20.0f && !m[ 0 ].bSkipped ) );
	// Twice as fast: every other one is replaced by a newer frame.
	MeetRefreshes( 5.0f, 10.0f, 2.0f, Present::Refresh, m );
	REQUIRE( ( m[ 0 ].bSkipped && !m[ 1 ].bSkipped && m[ 2 ].bSkipped && !m[ 3 ].bSkipped ) );
	// Exactly on a refresh: no wait.
	MeetRefreshes( 10.0f, 10.0f, 0.0f, Present::Refresh, m );
	REQUIRE( ( m[ 3 ].flShown == Approx( 30.0f ) && !m[ 3 ].bSkipped ) );
	// The screen follows, but not faster than it can.
	MeetRefreshes( 15.0f, 10.0f, 4.0f, Present::Vrr, m );
	for ( const Meeting &x : m )
		REQUIRE( ( x.flShown == x.flReady && !x.bSkipped ) );
	MeetRefreshes( 6.0f, 10.0f, 1.0f, Present::Vrr, m );
	REQUIRE( m[ 0 ].flShown == 1.0f );
	REQUIRE( ( m[ 1 ].flShown == 11.0f && !m[ 1 ].bSkipped == ( 13.0f > 11.0f ) ) );
	MeetRefreshes( 5.0f, 10.0f, 2.0f, Present::Tear, m );
	REQUIRE( ( m[ 2 ].flShown == m[ 2 ].flReady && !m[ 2 ].bSkipped ) );
}

TEST_CASE( "generated frames: every Nth one is real, the hold moves them all", "[pictures]" )
{
	std::array<Output, 32> o;
	const float flHold = SteadyHold( 16.0f, 4.0f, false );
	REQUIRE( flHold == 12.0f );
	REQUIRE( SteadyHold( 16.0f, 4.0f, true ) == 18.0f );
	REQUIRE( SteadyHold( 4.0f, 8.0f, false ) == 0.0f );
	const size_t n = GeneratedOutputs( 16.0f, 4.0f, flHold, 0.0f, 48.0f, o );
	REQUIRE( n == 13 );
	size_t nReal = 0;
	for ( size_t i = 0; i < n; i++ )
	{
		REQUIRE( ( o[ i ].flAt >= 0.0f && o[ i ].flAt <= 48.0f ) );
		nReal += o[ i ].bReal;
		if ( o[ i ].bReal )
			REQUIRE( std::fmod( o[ i ].flAt - flHold + 16.0f, 16.0f ) == Approx( 0.0f ).margin( 0.01f ) );
	}
	REQUIRE( nReal == 3 );   // 12, 28, 44
	REQUIRE( GeneratedOutputs( 16.0f, 0.0f, 0.0f, 0.0f, 48.0f, o ) == 0 );
	REQUIRE( GeneratedOutputs( 100.0f, 0.1f, 0.0f, 0.0f, 100.0f, o ) == o.size() );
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
