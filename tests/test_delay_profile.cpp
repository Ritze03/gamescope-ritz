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

TEST_CASE( "delay profile: parts add up to the total, the desktop is never in it", "[delay_profile]" )
{
	Profiler P;
	CHECK_FALSE( P.Read().bPlayed );
	Paint p = At( 10 * kS, 2 * kMs, 1 * kMs );
	p.facts.ulTarget = p.ulEnd + 2 * kMs;
	p.facts.ulRefresh = 7 * kMs;
	P.Note( p );
	Snapshot s = P.Read();
	CHECK( s.flWait == Approx( 2.0 ) );
	CHECK( s.flDraw == Approx( 1.0 ) );
	CHECK( s.flHead == Approx( 2.0 ) );   // ready before its refresh: known without a desktop
	CHECK( s.flHost < 0 );
	CHECK( s.flTotal == Approx( 5.0 ) );
	CHECK( Explain( s ).bHostMissing );
	P.Host( p.ulEnd, p.facts.ulTarget + kMs, p.facts.ulTarget, p.facts.ulRefresh, delaysave::Shown::OnRefresh );
	s = P.Read();
	CHECK( s.flHost == Approx( 1.0 ) );
	CHECK( s.flTotal == Approx( 5.0 ) );
	CHECK( Explain( s )[ Id::Host ].eKind == Kind::Outside );
	// On DRM there is no desktop: nothing is missing.
	p.bDesktop = false;
	p.ulReady += kS * 9; p.ulStart += kS * 9; p.ulEnd += kS * 9;
	P.Note( p );
	CHECK_FALSE( Explain( P.Read() ).bHostMissing );
	CHECK( Explain( P.Read() )[ Id::Host ].eKind == Kind::Off );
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
	StageTimes t;
	t[ Stage::Output ] = 0.5;
	P.Stages( 10 * kS + 2 * kMs, 10 * kS + 2 * kMs, t );
	P.Overlay( 11 * kS );
	P.Note( At( 11 * kS + kMs, 20 * kMs, 5 * kMs ) );
	P.Host( 11 * kS + kMs, 11 * kS + 30 * kMs );
	t[ Stage::Output ] = 0.9;
	P.Stages( 11 * kS + kMs, 11 * kS + 2 * kMs, t );
	CHECK_FALSE( P.GpuDue( 11 * kS + kMs ) );
	const Snapshot s = P.Read();
	CHECK( s.flWait == Approx( 2.0 ) );
	CHECK( s.stages[ Stage::Output ] == Approx( 0.5 ) );
	CHECK( s.stages.Sum() == Approx( s.flDraw ) );
	CHECK( s.flHost < 0 );
	CHECK( s.uWhy == kHud );
}

TEST_CASE( "delay profile: what a feature no longer does is not shown", "[delay_profile]" )
{
	Profiler P;
	Paint p = At( 10 * kS, 6 * kMs, kMs, kEffects | kFrameGen );
	p.uEffects = kFxBloom;
	p.bPaced = true;
	p.flOwnWaitMs = 1.0f;
	P.Note( p );
	CHECK( P.Read().uEffects == kFxBloom );
	CHECK( P.Read().flHold == Approx( 5.0 ) );
	P.Note( At( 12 * kS, kMs, kMs ) );   // passed straight through now
	const Snapshot s = P.Read();
	CHECK( Explain( s )[ Id::FrameGen ].eKind == Kind::Off );
	CHECK( s.flHold < 0 );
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

// Frame generation as the pacer runs it: the content of every picture runs D behind the refresh it is
// for. The total has to be D, whatever the rates, and each part what removing it would save.
TEST_CASE( "delay profile: with Frame generation the total is the way of the content", "[delay_profile]" )
{
	struct Case { double flGame, flHz, flBehindMs; };
	for ( const Case c : { Case{ 60, 144, 9.7 }, Case{ 60, 144, 18.7 }, Case{ 120, 280, 4.8 }, Case{ 120, 280, 12.5 }, Case{ 72, 144, 7.0 } } )
	{
		INFO( c.flGame << " to " << c.flHz << ", " << c.flBehindMs );
		Profiler P;
		const double flRefresh = 1000.0 / c.flHz, flGame = 1000.0 / c.flGame, flLead = 2.0, flDraw = 1.25;
		const auto Ns = []( double ms ) { return uint64_t( 10e9 + ms * 1e6 ); };
		double flOwn = 0;
		int nOwn = 0;
		int64_t nLastFrame = -1;
		for ( int i = 10; i < 600; i++ )
		{
			const double flShown = i * flRefresh, flStart = flShown - flLead, flTau = flShown - c.flBehindMs;
			Paint p;
			p.uWhy = kFrameGen;
			p.bComposited = p.bPaced = p.facts.bFrameGen = p.facts.bGenerating = true;
			p.ulReady = Ns( flTau );
			p.ulStart = Ns( flStart );
			p.ulEnd = Ns( flStart + flDraw );
			p.facts.ulTarget = Ns( flShown );
			p.facts.ulRefresh = uint64_t( flRefresh * 1e6 );
			p.facts.ulLead = p.facts.ulOtherLead = uint64_t( flLead * 1e6 );
			if ( const int64_t n = int64_t( flStart / flGame ); n != nLastFrame )
			{
				nLastFrame = n;
				p.flOwnWaitMs = float( flStart - double( n ) * flGame );
			}
			P.Note( p );
			if ( i > 300 && p.flOwnWaitMs >= 0 )
				flOwn += p.flOwnWaitMs, nOwn++;
		}
		const Snapshot s = P.Read();
		const Breakdown b = Explain( s );
		CHECK( b.flTotal == Approx( c.flBehindMs ).margin( 0.01 ) );
		CHECK( s.flWait == Approx( flOwn / nOwn ).margin( 0.3 ) );
		CHECK( b[ Id::FrameGen ].flMs == Approx( c.flBehindMs - flLead - s.flWait ).margin( 0.01 ) );
		CHECK( b.aSavings[ 0 ].flMs == 0 );
	}
}

TEST_CASE( "delay profile: with Motion blur the picture is half its window older", "[delay_profile]" )
{
	Profiler P;
	Paint p = At( 10 * kS, 3 * kMs, kMs, kMotionBlur );
	p.bPaced = true;
	p.flOwnWaitMs = 3.0f;
	p.flBlurMs = 4.0f;
	P.Note( p );
	StageTimes t;
	t[ Stage::Prepare ] = 0.4;
	t[ Stage::FrameGen ] = 0.6;
	P.Stages( p.ulStart, p.ulEnd, t );
	const Breakdown b = Explain( P.Read() );
	CHECK( b.flTotal == Approx( 8.0 ) );
	CHECK( b[ Id::MotionBlur ].flMs == Approx( 4.6 ) );   // with making it
	CHECK( b[ Id::Draw ].flMs == Approx( 0.4 ) );
	CHECK( b[ Id::FrameGen ].eKind == Kind::Off );
}

// 60 fps on 144 Hz: a frame waits for the next refresh, half of one on average. The pictures after a
// longer gap are those that waited longer, so a mean weighted by the gaps reads 0.55 refreshes.
TEST_CASE( "The gliding mean counts every picture the same", "[delay_profile]" )
{
	Mean glide( Smooth::Glide );
	const double flRefresh = 1e9 / 144.0;
	double flSum = 0.0;
	int n = 0;
	for ( int i = 1; i < 1200; i++ )
	{
		const double flArrives = i * ( 1e9 / 60.2 ), flPaint = std::ceil( flArrives / flRefresh ) * flRefresh;
		glide.Add( ( flPaint - flArrives ) / 1e6, uint64_t( flPaint ) );
		if ( i > 300 )
			flSum += glide.Get( uint64_t( flPaint ) ), n++;
	}
	CHECK( std::abs( flSum / n - 3.472 ) < 0.05 );
}
