// src/DelayProfile.h: smoothing, splitting and the freeze while the menu is open.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "DelayProfile.h"

using Catch::Approx;
using namespace delayprofile;

namespace
{
	constexpr uint64_t kMs = 1'000'000ull, kS = 1000 * kMs;

	// A new frame ready at ulAt, painted flWait later, drawn in flDraw.
	Paint At( uint64_t ulAt, uint64_t ulWait, uint64_t ulDraw, uint32_t uWhy = 0 )
	{
		Paint p;
		p.ulReady = ulAt;
		p.ulStart = ulAt + ulWait;
		p.ulEnd = p.ulStart + ulDraw;
		p.bComposited = uWhy != 0;
		p.uWhy = uWhy;
		return p;
	}
}

TEST_CASE( "delay profile: parts add up to the total, the desktop only when measured", "[delay_profile]" )
{
	Profiler P;
	CHECK_FALSE( P.Read().bPlayed );
	P.Note( At( 10 * kS, 2 * kMs, 1 * kMs ) );
	Snapshot s = P.Read();
	CHECK( s.flWait == Approx( 2.0 ) );
	CHECK( s.flDraw == Approx( 1.0 ) );
	CHECK( s.flHost < 0 );
	CHECK( s.flTotal == Approx( 3.0 ) );
	P.Host( 10 * kS, 10 * kS + 4 * kMs );
	s = P.Read();
	CHECK( s.flHost == Approx( 4.0 ) );
	CHECK( s.flTotal == Approx( 7.0 ) );
}

TEST_CASE( "delay profile: the shown value is the mean of the last whole second", "[delay_profile]" )
{
	Profiler P;
	P.Note( At( 10 * kS, 9 * kMs, kMs ) );
	// 2 and 4 ms alternating, for a little over a second.
	for ( int i = 1; i <= 12; i++ )
		P.Note( At( 10 * kS + i * 100 * kMs, ( i & 1 ? 2 : 4 ) * kMs, kMs ) );
	CHECK( P.Read().flWait == Approx( 3.0 ).margin( 0.2 ) );
}

TEST_CASE( "delay profile: values freeze while the menu is open", "[delay_profile]" )
{
	Profiler P;
	P.Note( At( 10 * kS, 2 * kMs, kMs, kHud ) );
	P.Gpu( 10 * kS, 10 * kS, 0.5, -1 );
	P.Overlay( 11 * kS );
	P.Note( At( 11 * kS + kMs, 20 * kMs, 5 * kMs ) );
	P.Host( 11 * kS + kMs, 11 * kS + 30 * kMs );
	P.Gpu( 11 * kS + kMs, 11 * kS + 2 * kMs, 9.0, -1 );
	CHECK_FALSE( P.GpuDue( 11 * kS + kMs ) );
	const Snapshot s = P.Read();
	CHECK( s.flWait == Approx( 2.0 ) );
	CHECK( s.flGpu == Approx( 0.5 ) );
	CHECK( s.flHost < 0 );
	CHECK( s.uWhy == kHud );
}

TEST_CASE( "delay profile: what a feature no longer does is not shown", "[delay_profile]" )
{
	Profiler P;
	Paint p = At( 10 * kS, kMs, kMs, kEffects | kFrameGen );
	p.flEffectsGpuMs = 0.2f;
	p.flHoldMs = 5.0f;
	P.Note( p );
	CHECK( P.Read().flEffects == Approx( 0.2 ) );
	CHECK( P.Read().flHold == Approx( 5.0 ) );
	P.Note( At( 12 * kS, kMs, kMs ) );   // passed straight through now
	const Snapshot s = P.Read();
	CHECK( s.flEffects < 0 );
	CHECK( s.flHold < 0 );
	CHECK( s.flGpu < 0 );
	// Desktop feedback that stopped coming ages out.
	P.Host( 12 * kS, 12 * kS + kMs );
	P.Note( At( 30 * kS, kMs, kMs ) );
	CHECK( P.Read().flHost < 0 );
}

TEST_CASE( "delay profile: a short stretch of play after a long pause still shows", "[delay_profile]" )
{
	Profiler P;
	P.Note( At( 10 * kS, 2 * kMs, kMs ) );
	P.Overlay( 11 * kS );
	P.Note( At( 60 * kS, 3 * kMs, kMs ) );
	CHECK( P.Read().flWait == Approx( 3.0 ) );
}

TEST_CASE( "delay profile: GPU timing is sampled", "[delay_profile]" )
{
	Profiler P;
	CHECK( P.GpuDue( 10 * kS ) );
	CHECK_FALSE( P.GpuDue( 10 * kS + 50 * kMs ) );
	CHECK( P.GpuDue( 10 * kS + 100 * kMs ) );
}

TEST_CASE( "delay profile: the graph's frames are oldest first and wrap", "[delay_profile]" )
{
	Profiler P;
	float afl[ kFrames ];
	CHECK( P.Frames( afl ) == 0 );
	// Frame i waits i us and draws 1 ms.
	const auto Note = [ & ]( size_t i ) { P.Note( At( 10 * kS + i * 10 * kMs, i * 1000, kMs ) ); };
	for ( size_t i = 0; i < 3; i++ )
		Note( i );
	REQUIRE( P.Frames( afl ) == 3 );
	CHECK( afl[ 0 ] == Approx( 1.0 ) );
	CHECK( afl[ 2 ] == Approx( 1.002 ) );
	for ( size_t i = 3; i < kFrames + 5; i++ )
		Note( i );
	REQUIRE( P.Frames( afl ) == kFrames );
	CHECK( afl[ 0 ] == Approx( 1.005 ) );
	CHECK( afl[ kFrames - 1 ] == Approx( 1.0 + ( kFrames + 4 ) * 0.001 ) );
}

TEST_CASE( "delay profile: the graph adds the desktop's time, freezes, and restarts after the menu", "[delay_profile]" )
{
	Profiler P;
	float afl[ kFrames ];
	P.Host( 10 * kS, 10 * kS + 4 * kMs );
	P.Note( At( 10 * kS + 10 * kMs, 2 * kMs, kMs ) );
	REQUIRE( P.Frames( afl ) == 1 );
	CHECK( afl[ 0 ] == Approx( 7.0 ) );
	P.Overlay( 11 * kS );
	P.Note( At( 11 * kS + kMs, 20 * kMs, 5 * kMs ) );
	REQUIRE( P.Frames( afl ) == 1 );
	CHECK( afl[ 0 ] == Approx( 7.0 ) );
	// Play again, long after the last desktop report: only this stretch, without it.
	P.Note( At( 60 * kS, 3 * kMs, kMs ) );
	REQUIRE( P.Frames( afl ) == 1 );
	CHECK( afl[ 0 ] == Approx( 4.0 ) );
}
