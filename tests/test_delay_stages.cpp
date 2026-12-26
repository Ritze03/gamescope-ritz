// src/DelayStages.h: what drawing one picture is made of, and Steps(), Summary() and UltraSaves()
// of DelayProfile.h, which show it.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "DelayProfile.h"

#include <random>

using Catch::Approx;
using namespace delayprofile;

namespace
{
	constexpr uint64_t kMs = 1'000'000ull, kS = 1000 * kMs;
	uint64_t Us( double us ) { return uint64_t( us * 1000.0 ); }

	// A paint of 3 ms: 0.4 until it is handed over, 2.4 on the graphics card of which 1.5 are ours.
	GpuTimes Times()
	{
		GpuTimes g;
		const uint64_t t = 10 * kS;
		g.ulRecord = t + Us( 100 );
		g.ulSubmit = t + Us( 400 );
		g.ulDone = t + Us( 2800 );
		g.aMs[ (size_t)Stage::Bloom ] = 0.2;
		g.aMs[ (size_t)Stage::Effects ] = 0.3;
		g.aMs[ (size_t)Stage::Upscale ] = 0.6;
		g.aMs[ (size_t)Stage::Output ] = 0.4;
		g.flExec = 1.5;
		return g;
	}
	Snapshot Shown( uint32_t uWhy, uint32_t uEffects, const StageTimes &t )
	{
		Snapshot s;
		s.bPlayed = s.bComposited = s.bStages = true;
		s.uWhy = uWhy;
		s.uEffects = uEffects;
		s.stages = t;
		s.flLine = s.flMissed = 0;
		s.flWait = 3;
		s.flDraw = t.Sum();
		s.flHead = 1;
		s.flTotal = 4 + s.flDraw;
		return s;
	}
}

TEST_CASE( "delay stages: the stages of a paint add up to it", "[delay_stages]" )
{
	const uint64_t t = 10 * kS, tEnd = t + 3 * kMs;
	const StageTimes s = StagesOf( t, tEnd, Times() );
	CHECK( s.Sum() == Approx( 3.0 ) );
	CHECK( s[ Stage::Prepare ] == Approx( 0.4 ) );
	CHECK( s[ Stage::Behind ] == Approx( 0.9 ) );
	CHECK( s[ Stage::Upscale ] == Approx( 0.6 ) );
	CHECK( s[ Stage::HandOver ] == Approx( 0.2 ) );
	CHECK( s.flMenu == 0 );

	// Frame generation's buffer runs first, in the same wait.
	GpuTimes g = Times();
	g.flFrameGen = 0.7;
	CHECK( StagesOf( t, tEnd, g ).Sum() == Approx( 3.0 ) );
	CHECK( StagesOf( t, tEnd, g )[ Stage::Behind ] == Approx( 0.2 ) );
	// The own ReShade file is waited for before the rest is handed over, with Frame generation in it.
	g = Times();
	g.ulSubmit = t + Us( 1200 );
	g.flReShade = 0.8;
	g.flFrameGen = 0.3;
	CHECK( StagesOf( t, tEnd, g ).Sum() == Approx( 3.0 ) );
	CHECK( StagesOf( t, tEnd, g )[ Stage::ReShade ] == Approx( 0.5 ) );
	// The graphics card was done before the rest was prepared: no time counts twice.
	g = Times();
	g.ulDone = g.ulSubmit + Us( 1300 );
	CHECK( StagesOf( t, tEnd, g ).Sum() == Approx( 3.0 ) );
	CHECK( StagesOf( t, tEnd, g )[ Stage::Behind ] == 0 );
}

TEST_CASE( "delay stages: the menu is taken out and what is left is what play has", "[delay_stages]" )
{
	const uint64_t t = 10 * kS;
	// In play: Times(). With the menu: 0.5 ms more on the CPU before, 0.3 while recording, the
	// menu's passes 2 ms, the play passes beside them 1.1 + 0.9, and 0.4 ms waiting for its drawing.
	GpuTimes g = Times();
	g.ulRecord += Us( 500 );
	g.ulSubmit += Us( 800 );
	g.flMenuCpu = 0.3;
	g.flMenuLate = 0.4;
	g.aMs[ (size_t)Stage::Upscale ] = g.aMs[ (size_t)Stage::Output ] = 0;
	g.aMs[ (size_t)Mark::Menu ] = 2.0;
	g.aMs[ (size_t)Mark::PlayUpscale ] = 0.6;
	g.aMs[ (size_t)Mark::PlayFull ] = 0.5;
	g.aMs[ (size_t)Mark::PlayBare ] = 0.4;
	g.bPlay = g.bHudApart = true;
	g.flExec = 0.5 + 2.0 + 1.5;
	g.ulDone = g.ulSubmit + Us( 1000.0 * ( g.flExec + 0.9 + 0.4 ) );
	const uint64_t tEnd = g.ulDone + Us( 200 );
	PlayPass pass;
	pass.Take( g );
	const StageTimes s = StagesOf( t, tEnd, g, 0.5, &pass );
	const StageTimes play = StagesOf( t, t + 3 * kMs, Times() );
	CHECK( s[ Stage::Hud ] == Approx( 0.1 ) );
	CHECK( s[ Stage::Output ] == Approx( 0.4 ) );
	CHECK( s.Sum() == Approx( play.Sum() + 0.1 ) );   // the HUD, which Times() has none of
	for ( Stage e : { Stage::Prepare, Stage::Behind, Stage::Bloom, Stage::Effects, Stage::Upscale, Stage::HandOver } )
		CHECK( s[ e ] == Approx( play[ e ] ).margin( 1e-6 ) );
	CHECK( s.Sum() + s.flMenu == Approx( double( tEnd - t ) / 1e6 ) );

	// Without the menu nothing would be drawn: no graphics work is left, all of it is the menu's.
	const StageTimes none = StagesOf( t, tEnd, g, 0.5, &pass, false );
	CHECK( none.Sum() == Approx( 0.1 + 0.2 ) );
	CHECK( none.Sum() + none.flMenu == Approx( double( tEnd - t ) / 1e6 ) );
}

TEST_CASE( "delay stages: sampled stages are fitted to the mean of every picture", "[delay_stages]" )
{
	StageTimes t = StagesOf( 10 * kS, 10 * kS + 3 * kMs, Times() );
	for ( double fl : { 3.4, 2.5, 1.2, 0.0 } )
	{
		StageTimes x = t;
		FitTo( x, fl );
		CHECK( x.Sum() == Approx( fl ).margin( 1e-9 ) );
		for ( double ms : x.aMs )
			CHECK( ms >= 0 );
	}
	FitTo( t, 2.5 );
	CHECK( t[ Stage::Upscale ] == Approx( 0.6 ) );   // what was timed stays, the wait gives
}

TEST_CASE( "delay stages: rounded parts add up to the rounded total", "[delay_stages]" )
{
	std::mt19937 rng( 1 );
	for ( int i = 0; i < 5000; i++ )
	{
		double afl[ 12 ];
		int an[ 12 ];
		const size_t n = 1 + rng() % 12;
		double flSum = 0;
		int nSum = 0;
		for ( size_t k = 0; k < n; k++ )
			flSum += afl[ k ] = double( rng() % 4000 ) / 1000.0;
		RoundTo( (int)std::lround( flSum * 10 ), n, [ & ]( size_t k ) { return afl[ k ]; }, [ & ]( size_t k, int v ) { an[ k ] = v; } );
		for ( size_t k = 0; k < n; k++ )
		{
			nSum += an[ k ];
			REQUIRE( std::abs( an[ k ] - afl[ k ] * 10 ) <= 1.0 + 1e-9 );
		}
		REQUIRE( nSum == (int)std::lround( flSum * 10 ) );
	}
}

TEST_CASE( "delay stages: every cause's steps add up to it, in words too", "[delay_stages]" )
{
	StageTimes t;
	t[ Stage::Prepare ] = 0.12; t[ Stage::Behind ] = 0.05; t[ Stage::FrameGen ] = 0.8;
	t[ Stage::Bloom ] = 0.1; t[ Stage::Sharpener ] = 0.06; t[ Stage::Effects ] = 0.14;
	t[ Stage::Upscale ] = 0.6; t[ Stage::Hud ] = 0.1; t[ Stage::Output ] = 0.2; t[ Stage::HandOver ] = 0.03;
	for ( uint32_t u = 0; u < 64; u++ )
	{
		const auto Bit = [ u ]( int i ) { return ( u >> i & 1 ) != 0; };
		uint32_t uWhy = 0, uFx = 0;
		if ( Bit( 0 ) ) uWhy |= kFrameGen;
		if ( Bit( 1 ) ) uWhy |= kMotionBlur;
		if ( Bit( 2 ) ) { uWhy |= kEffects; uFx = Bit( 3 ) ? kFxSharpener | kFxBloom | 1u : kFxBloom; }
		if ( Bit( 4 ) ) uWhy |= kHud | kReadout;
		if ( Bit( 5 ) ) uWhy |= kFsr;
		StageTimes x = t;
		if ( !( u & 3 ) ) x[ Stage::FrameGen ] = 0;
		if ( !Bit( 2 ) ) x[ Stage::Bloom ] = x[ Stage::Sharpener ] = x[ Stage::Effects ] = 0;
		if ( Bit( 2 ) && !Bit( 3 ) ) x[ Stage::Sharpener ] = 0;
		if ( !Bit( 4 ) ) x[ Stage::Hud ] = 0;
		if ( !Bit( 5 ) ) x[ Stage::Upscale ] = 0;
		Snapshot s = Shown( uWhy, uFx, x );
		s.bHudApart = true;
		if ( Bit( 0 ) ) { s.flHold = 5.3; s.flTotal += 5.3; }
		if ( Bit( 1 ) ) { s.flBlur = 2.2; s.flTotal += 2.2; }
		s.flMissed = 0.4; s.flLateShare = 0.06;
		const Breakdown b = Explain( s );
		INFO( "bits " << u );
		double flAll = 0;
		int nAll = 0;
		for ( Id e : kCauses )
		{
			flAll += std::max( 0.0, b[ e ].flMs );
			nAll += b[ e ].nTenths;
			Step a[ kSteps ];
			const size_t n = Steps( b, s, e, a );
			if ( !n )
				continue;
			double fl = 0;
			int nT = 0;
			for ( size_t i = 0; i < n; i++ )
			{
				REQUIRE( a[ i ].flAt == Approx( fl ).margin( 1e-9 ) );
				fl += a[ i ].flMs;
				nT += a[ i ].nTenths;
			}
			REQUIRE( fl == Approx( b[ e ].flMs ).margin( 1e-6 ) );
			REQUIRE( nT == b[ e ].nTenths );
		}
		REQUIRE( flAll == Approx( b.flTotal ) );
		REQUIRE( nAll == b.nTotal );
	}

	Snapshot s = Shown( kEffects | kHud | kReadout | kFsr, kFxSharpener | kFxBloom, t );
	s.stages[ Stage::FrameGen ] = 0;
	s.flDraw = s.stages.Sum();
	s.flTotal = 4 + s.flDraw;
	s.bHudApart = true;
	Step a[ kSteps ];
	const size_t n = Steps( Explain( s ), s, Id::Draw, a );
	CHECK( Summary( a, n ) == "Upscaling 0.6, Shaders 0.3, final picture 0.2" );
	// Without the menu the HUD cannot be told from the pass it is in, and nothing is made up.
	s.bHudApart = false;
	s.stages[ Stage::Output ] += std::exchange( s.stages[ Stage::Hud ], 0.0 );
	const size_t m = Steps( Explain( s ), s, Id::Draw, a );
	bool bSaid = false;
	for ( size_t i = 0; i < m; i++ )
	{
		CHECK( std::string( a[ i ].szLabel ) != "HUD" );
		bSaid |= std::string( a[ i ].szLabel ) == "Final picture with the HUD";
	}
	CHECK( bSaid );
}

TEST_CASE( "delay stages: what Ultra low latency saves", "[delay_stages]" )
{
	StageTimes t = StagesOf( 10 * kS, 10 * kS + 3 * kMs, Times() );
	// Another scaling filter stays, so it is still drawn: only the effects go, and the wake-up comes later by them.
	Snapshot s = Shown( kEffects | kHud | kReadout | kFilter, kFxBloom, t );
	s.flHead = 0.75;
	s.flTotal = 3 + s.flDraw + s.flHead;
	CHECK( UltraSaves( s ) == Approx( 0.5 ) );
	// Nothing else is drawn (FSR and NIS act as Linear): the whole pass goes, and with tearing the picture does not wait.
	s.uWhy = ( s.uWhy & ~kFilter ) | kFsr;
	s.bGoesAtOnce = true;
	CHECK( UltraSaves( s ) == Approx( s.flTotal - 0.4 - 0.2 ) );
	// Frame generation's hold goes with it.
	s.flHold = 6;
	s.flTotal += 6;
	CHECK( UltraSaves( s ) == Approx( s.flTotal - 0.6 ) );
	// Its own timer goes too: the refresh paces the pictures again.
	s.bGoesAtOnce = false;
	s.flExtraShare = 1;
	s.flRefresh = 6.9;
	CHECK( UltraSaves( s ) == Approx( s.flTotal - 0.6 - 3.45 - 0.9 ) );
	// Nothing to gain, nothing promised.
	Snapshot n;
	n.bPlayed = true;
	n.flLine = 0; n.flWait = 0; n.flDraw = 0.3; n.flHead = 0; n.flTotal = 0.3;
	CHECK( UltraSaves( n ) == 0 );
}
