// The lag spike buffer's "off" is 0 ms, through the library's pacer (pacing.h, no
// GPU, no clock: every time is passed in). Host-side guard for the Lag spike buffer
// area's Status line ("Off - buffer 0 ms") and for removing Force minimum: with the
// switch off the buffer the pacer reports is 0 once the ramp is done, and nothing
// else about the buffer (Max buffer, a Force maximum test mode) has any effect on it.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <catch2/catch_approx.hpp>

#include "FrameGen/AtRefreshExtra.h"
#include "FrameGen/HeadStart.h"
#include "Overlay/PictureMath.h"
#include "pacing.h"

namespace fgpacing = framegen::pacing;

namespace
{
	constexpr fgpacing::Ns kMs = fgpacing::kNsPerMs;

	struct Run
	{
		fgpacing::Pacer pacer;
		fgpacing::LagBufferSettings lag;
		fgpacing::Ns now = 0;
		uint64_t id = 0;
		const double flIntervalMs = 1000.0 / 60.0;
		const double flRefreshHz = 240.0;
		double flNextArrival = 3.0;   // ms
		double flNextVblank = 0.0;    // ms
		bool bWantPaint = false;
		bool bForced = false;

		fgpacing::Pacer::Inputs Inputs( fgpacing::Ns t ) const
		{
			fgpacing::Pacer::Inputs in;
			in.now = t;
			in.presentNs = t;
			in.mode = fgpacing::Mode::Fixed;
			in.multiplier = 2;
			in.refreshHz = flRefreshHz;
			in.frameGen = false;   // real-rate planning: the buffer alone, as with Frame generation off
			in.lagBuffer = lag;
			return in;
		}

		// Real frames at 60 fps, one two-frame gap at `flSpikeAtMs` (-1: none), a present
		// tick every 1/240 s, for `flDurMs`. Returns the last report.
		fgpacing::Pacer::Report Go( double flDurMs, double flSpikeAtMs = -1.0 )
		{
			const double flEnd = double( now ) / 1e6 + flDurMs;
			for ( ;; )
			{
				const bool bSpike = flSpikeAtMs >= 0.0 && flNextArrival >= flSpikeAtMs && flNextArrival < flSpikeAtMs + 2.0 * flIntervalMs;
				if ( flNextArrival <= flNextVblank && flNextArrival < flEnd )
				{
					if ( !bSpike )
					{
						id++;
						pacer.OnArrival( id, fgpacing::Ns( flNextArrival * 1e6 ), 1, fgpacing::FrameFormat{ 1920, 1080, 87 } );
						bWantPaint = true;
					}
					flNextArrival += flIntervalMs;
				}
				else if ( flNextVblank < flEnd )
				{
					const fgpacing::Ns t = fgpacing::Ns( flNextVblank * 1e6 );
					now = t;
					if ( bWantPaint || bForced )
					{
						bWantPaint = false;
						const fgpacing::Pacer::Decision d = pacer.OnPaint( Inputs( t ), id, true, false );
						bForced = d.repaintNext;
					}
					flNextVblank += 1000.0 / flRefreshHz;
				}
				else
					break;
			}
			now = fgpacing::Ns( flEnd * 1e6 );
			return pacer.TakeStatus( Inputs( now ), now );
		}
	};
}

TEST_CASE( "framegen pacing: a lag buffer switched off ramps to 0 ms and Max buffer has no effect", "[framegen_pacing]" )
{
	// On first: a spike builds a buffer.
	Run r;
	r.lag.enabled = true;
	r.lag.maxBufferMs = 100.0;
	r.Go( 10000.0, 4000.0 );
	REQUIRE( r.pacer.BufferMs() > 10.0 );

	// Switched off (the Max buffer and a Force maximum test mode left set): the buffer
	// ramps down and the report says 0, target included.
	r.lag.enabled = false;
	r.lag.maxBufferMs = 250.0;
	r.lag.testMode = fgpacing::LagTestMode::ForceMax;
	const fgpacing::Pacer::Report rep = r.Go( 10000.0 );
	CHECK( r.pacer.BufferMs() == 0.0 );
	CHECK( rep.bufferDelayMs == 0.0f );
	CHECK( rep.bufferTargetMs == 0.0f );
}

TEST_CASE( "framegen pacing: with the lag buffer off, Max buffer and test mode leave the delay untouched", "[framegen_pacing]" )
{
	double adDelay[ 3 ] = {};
	for ( int i = 0; i < 3; i++ )
	{
		Run r;
		r.lag.enabled = false;
		r.lag.maxBufferMs = i == 0 ? 0.0 : 250.0;
		r.lag.testMode = i == 2 ? fgpacing::LagTestMode::ForceMax : fgpacing::LagTestMode::Off;
		const fgpacing::Pacer::Report rep = r.Go( 6000.0, 3000.0 );
		CHECK( r.pacer.BufferMs() == 0.0 );
		CHECK( rep.bufferDelayMs == 0.0f );
		adDelay[ i ] = r.pacer.DelayMs();
	}
	CHECK( adDelay[ 0 ] == adDelay[ 1 ] );
	CHECK( adDelay[ 0 ] == adDelay[ 2 ] );
}

// ---- the vblank timer's measured wake-up lead (Display > General "Low-latency wake-up") ----
// src/vblankmanager.hpp's pure CVBlankTimer::MeasuredLead(): the largest recent draw
// time + 0.75 ms, the draw floored at 0.75 ms (a direct-scanout frame measures tiny
// draws), capped at one refresh, and 3 ms assumed before anything is measured.
#include "vblankmanager.hpp"

TEST_CASE( "vblank measured lead: max draw + 0.75 ms, floored, clamped to a refresh", "[framegen_pacing]" )
{
	using gamescope::CVBlankTimer;
	constexpr uint64_t kMsNs = 1'000'000ull;
	const uint64_t k240 = 4'166'667ull;
	const uint64_t k280 = 3'571'429ull;

	// The headline case: a 1.1 ms worst draw wakes 1.85 ms ahead.
	REQUIRE( CVBlankTimer::MeasuredLead( 1'100'000ull, k240 ) == 1'850'000ull );
	// Nothing measured yet: the starting 3 ms draw, still capped.
	REQUIRE( CVBlankTimer::MeasuredLead( 0, 8 * kMsNs ) == 3'750'000ull );
	REQUIRE( CVBlankTimer::MeasuredLead( 0, k280 ) == k280 );
	// Clamped to one refresh.
	REQUIRE( CVBlankTimer::MeasuredLead( 5 * kMsNs, k240 ) == k240 );
	REQUIRE( CVBlankTimer::MeasuredLead( 3 * kMsNs, k280 ) == k280 );
	// Floor: a tiny (direct-scanout) draw never takes the lead under 1.5 ms.
	REQUIRE( CVBlankTimer::MeasuredLead( 50'000ull, k240 ) == 1'500'000ull );
	REQUIRE( CVBlankTimer::MeasuredLead( 750'000ull, k240 ) == 1'500'000ull );
	// ...but the floor itself never exceeds a refresh.
	REQUIRE( CVBlankTimer::MeasuredLead( 50'000ull, 1'000'000ull ) == 1'000'000ull );
}

TEST_CASE( "at the refresh the extra timer drives the output where it can exceed it", "[framegen_pacing]" )
{
	const double flTick = 1000.0 / 280.0;

	REQUIRE( fgpacing::OutputIntervalMs( fgpacing::Mode::Target, 2, 0, 1000.0 / 60.0, 280.0, false ) == Catch::Approx( flTick ) );

	REQUIRE( fgatrefresh::UseExtraTimer( true, false, flTick, flTick ) );
	REQUIRE( fgatrefresh::UseExtraTimer( true, false, flTick * 1.019, flTick ) );
	// Not at the refresh: left to the vblank cadence / the library's own band.
	REQUIRE_FALSE( fgatrefresh::UseExtraTimer( true, false, flTick * 1.05, flTick ) );
	REQUIRE_FALSE( fgatrefresh::UseExtraTimer( true, false, flTick * 0.97, flTick ) );
	REQUIRE_FALSE( fgatrefresh::UseExtraTimer( true, false, 0.0, flTick ) );
	// Backend cannot exceed the refresh, or Pause at refresh rate is on: unchanged.
	REQUIRE_FALSE( fgatrefresh::UseExtraTimer( false, false, flTick, flTick ) );
	REQUIRE_FALSE( fgatrefresh::UseExtraTimer( true, true, flTick, flTick ) );

	// Timer spacing at the refresh: exactly the tick, also for a plan a little beside it; 0.9 of it with Extra
	// pictures (Legacy). Untouched elsewhere by either.
	for ( const double o : { 0.985, 1.0, 1.015 } )
	{
		REQUIRE( fgatrefresh::TimerIntervalMs( flTick * o, flTick, false ) == Catch::Approx( flTick ) );
		REQUIRE( fgatrefresh::TimerIntervalMs( flTick * o, flTick, true ) == Catch::Approx( flTick * 0.9 ) );
	}
	for ( const bool bExtra : { false, true } )
		REQUIRE( fgatrefresh::TimerIntervalMs( flTick * 0.5, flTick, bExtra ) == Catch::Approx( flTick * 0.5 ) );

	// Where the switch is shown: a target of the refresh, or a multiplier without the cap.
	REQUIRE( fgatrefresh::PaceCounts( 0, false, flTick ) );
	REQUIRE( fgatrefresh::PaceCounts( 280, false, flTick ) );
	REQUIRE_FALSE( fgatrefresh::PaceCounts( 240, false, flTick ) );
	REQUIRE_FALSE( fgatrefresh::PaceCounts( 320, false, flTick ) );
	REQUIRE_FALSE( fgatrefresh::PaceCounts( 0, true, flTick ) );

	// Late paints: 6.3 ms every 10th paint, 2.6 ms otherwise (the user's journal). A timer
	// at exactly the tick loses time on each late one; at 0.9 tick the mean leaves slack
	// and it delivers more than one commit per tick on average. That is what Extra pictures is for.
	auto commits = [&]( double flIntervalMs ) {
		fgpacing::Ns last = 0, now = 0;
		int n = 0;
		for ( int i = 0; now < 1000ull * 1000000ull; i++ )
		{
			const fgpacing::Ns target = fgpacing::NextExtraTargetNs( last, now, flIntervalMs );
			last = target;
			now = target + fgpacing::Ns( ( i % 10 == 9 ? 6.3 : 2.6 ) * 1e6 );
			n++;
		}
		return n;
	};
	REQUIRE( commits( fgatrefresh::TimerIntervalMs( flTick, flTick, true ) ) > 280 );
	REQUIRE( commits( fgatrefresh::TimerIntervalMs( flTick, flTick, false ) ) < 280 );
}

TEST_CASE( "a costly paint starts earlier by what it costs more", "[framegen_pacing]" )
{
	using namespace fgheadstart;
	HeadStart h;
	// Paint 1 copies frame 1; the pair 1-2 is new once; a real frame (no pair) is none; the pair 2-3 comes with frame 3.
	CHECK( h.Paint( 1, 0, 0 ) == NewFrame );
	CHECK( h.Paint( 2, 1, 2 ) == Both );
	CHECK( h.Paint( 2, 1, 2 ) == Plain );
	CHECK( h.Paint( 2, 0, 0 ) == Plain );
	CHECK( h.Paint( 3, 1, 2 ) == NewFrame );
	CHECK( h.KindOf( 3, 2, 3 ) == NewPair );
	CHECK( h.KindOf( 3, 2, 3 ) == NewPair );   // only asked: nothing remembered
	CHECK( h.Paint( 3, 2, 3 ) == NewPair );

	constexpr uint64_t kT = 1'000'000'000;
	CHECK( h.StartNs( kT, Both, 0 ) == kT );   // nothing measured yet
	h.Took( Both, 2.8 );
	CHECK( h.StartNs( kT, Both, 0 ) == kT );
	h.Took( Plain, 1.1 );
	CHECK( h.StartNs( kT, Both, 0 ) == Catch::Approx( double( kT - 1'700'000 ) ).margin( 2 ) );
	CHECK( h.StartNs( kT, Plain, 0 ) == kT );
	// Not while the last picture's flip may still be waiting for the GPU, and never after the target.
	CHECK( h.StartNs( kT, Both, kT - 2'000'000 ) == kT - 1'500'000 );
	CHECK( h.StartNs( kT, Both, kT - 100'000 ) == kT );
	// One paint stuck behind something is no new measure; a lasting change is followed.
	h.Took( Both, 40.0 );
	CHECK( h.ExtraMs( Both ) < 1.8 );
	for ( int i = 0; i < 60; i++ )
		h.Took( Both, 4.1 );
	CHECK( h.ExtraMs( Both ) == Catch::Approx( 3.0 ).margin( 0.05 ) );
}

// The output timer's loop with the library's pacer, 280 Hz, a game at 45 to 65 fps, paints that cost what was measured
// on a real screen: with the head start the pictures are the same ones (pair, t) and their hand-over keeps the beat.
TEST_CASE( "the head start evens the hand-over and changes no picture", "[framegen_pacing]" )
{
	struct Shown { uint64_t prev, curr; float t; double flHandOver; };
	for ( const auto ePriority : { fgpacing::Priority::Smoothness, fgpacing::Priority::LowLatency } )
	{
		std::vector<Shown> run[ 2 ];
		for ( const bool bHead : { false, true } )
		{
			fgpacing::Pacer pacer;
			fgheadstart::HeadStart head;
			fgpacing::Pacer::Inputs in;
			in.mode = fgpacing::Mode::Target;
			in.targetFps = 0;
			in.refreshHz = 280.0;
			in.priority = ePriority;
			in.pauseAtRefresh = false;
			in.canExceedRefresh = true;
			in.rendererOk = true;
			const double flStep = fgatrefresh::TimerIntervalMs( 1000.0 / 280.0, 1000.0 / 280.0, false );
			const auto Ns = []( double flMs ) { return fgpacing::Ns( flMs * 1e6 ); };
			const auto Arrival = []( uint64_t id ) { return 5.0 + 18.9 * double( id ) + 3.4 * std::sin( double( id ) * 1.7 ); };   // ms
			uint64_t id = 0;
			double flTarget = 5.0 + 18.9, flEnd = 0.0;
			const auto Arrive = [&]( double flNow ) {
				while ( Arrival( id + 1 ) <= flNow )
				{
					id++;
					pacer.OnArrival( id, Ns( Arrival( id ) ), 1, fgpacing::FrameFormat{ 1920, 1080, 87 } );
				}
			};
			Arrive( flTarget );
			for ( int k = 0; k < 3000; k++, flTarget = std::max( flTarget + flStep, flEnd ) )
			{
				const auto Start = [&] {
					if ( !bHead )
						return flTarget;
					fgpacing::Pacer next = pacer;
					in.now = Ns( flEnd );
					in.presentNs = Ns( flTarget );
					const auto d = next.OnPaint( in, id, true );
					return double( head.StartNs( Ns( flTarget ), head.KindOf( d.newestId, d.prevId, d.currId ), Ns( flEnd ) ) ) / 1e6;
				};
				double flStart = std::max( Start(), flEnd );
				// A frame that comes while the timer waits: armed anew.
				while ( Arrival( id + 1 ) <= flStart )
				{
					const double flNow = Arrival( id + 1 );
					Arrive( flNow );
					flStart = std::max( { Start(), flNow, flEnd } );
				}
				in.now = Ns( flStart );
				in.presentNs = Ns( flTarget );
				const auto d = pacer.OnPaint( in, id, true );
				const auto eKind = head.Paint( d.newestId, d.prevId, d.currId );
				const double flCost = 1.1 + ( eKind & fgheadstart::NewFrame ? 1.0 : 0.0 ) + ( eKind & fgheadstart::NewPair ? 0.7 : 0.0 );
				head.Took( eKind, flCost );
				flEnd = flStart + flCost;
				run[ bHead ].push_back( { d.prevId, d.currId, d.t, flEnd - flTarget } );
			}
		}
		// Off the beat = handed over more than 0.3 ms later or earlier after its target than a plain paint is.
		int nOff[ 2 ] = {}, nOther = 0, nLater = 0;
		double flSum[ 2 ] = {};
		for ( size_t i = 300; i < run[ 0 ].size(); i++ )
		{
			for ( const int b : { 0, 1 } )
			{
				nOff[ b ] += std::abs( run[ b ][ i ].flHandOver - 1.1 ) > 0.3;
				flSum[ b ] += run[ b ][ i ].flHandOver;
			}
			nOther += run[ 0 ][ i ].prev != run[ 1 ][ i ].prev || run[ 0 ][ i ].curr != run[ 1 ][ i ].curr || run[ 0 ][ i ].t != run[ 1 ][ i ].t;
			nLater += run[ 1 ][ i ].flHandOver > run[ 0 ][ i ].flHandOver + 1e-3;
		}
		INFO( "priority " << int( ePriority ) << ": off the beat " << nOff[ 0 ] << " -> " << nOff[ 1 ] << " of " << run[ 0 ].size() - 300
			<< ", hand-over after the target " << flSum[ 0 ] / 2700 << " -> " << flSum[ 1 ] / 2700 << " ms, other pictures " << nOther << ", later " << nLater );
		CHECK( nOther == 0 );
		CHECK( nLater == 0 );
		CHECK( nOff[ 0 ] > 400 );
		// What is left: frames that come so late before the target that no time is left to start early.
		CHECK( nOff[ 1 ] * 3 < nOff[ 0 ] * 2 );
	}
}

// The picture on the Frame generation page says which pictures on the screen are the game's own
// (pictures::ShownAt). What the pacer really does with a steady game is the truth it is held to.
TEST_CASE( "the menu's row of pictures is what the pacer shows", "[framegen_pacing][pictures]" )
{
	struct Rates { double flGame, flOut; };
	for ( const bool bSmooth : { false, true } )
		for ( const Rates &r : { Rates{ 120, 280 }, { 60, 144 }, { 90, 144 }, { 72, 144 }, { 100, 280 }, { 140, 280 } } )
		{
			fgpacing::Pacer pacer;
			std::vector<bool> made;
			uint64_t id = 0;
			for ( int k = 0; k < 2000; k++ )
			{
				const double V = 0.4 + k * 1000.0 / r.flOut;
				while ( double( id + 1 ) * 1000.0 / r.flGame <= V )
				{
					id++;
					pacer.OnArrival( id, fgpacing::Ns( double( id ) * 1e9 / r.flGame ), 1, fgpacing::FrameFormat{ 1920, 1080, 87 } );
				}
				if ( !id )
					continue;
				fgpacing::Pacer::Inputs in;
				in.now = in.presentNs = fgpacing::Ns( V * 1e6 );
				in.mode = fgpacing::Mode::Target;
				in.refreshHz = r.flOut;
				in.priority = bSmooth ? fgpacing::Priority::Smoothness : fgpacing::Priority::LowLatency;
				const fgpacing::Pacer::Decision d = pacer.OnPaint( in, id, true, false );
				if ( k >= 1000 )
				{
					REQUIRE( d.newOutput );
					made.push_back( d.prevId != 0 && d.t1 < 1.0f );   // fghost::ShowsMadeFrame()
				}
			}
			const float flRatio = float( r.flOut / r.flGame );
			std::vector<bool> drawn;
			for ( int j = 0; j < 1100; j++ )
			{
				const gamescope::pictures::ShownPicture s = gamescope::pictures::ShownAt( j, flRatio, bSmooth );
				REQUIRE( ( s.flAt >= 0.0f && s.flAt < 1.0f && ( s.bMade || s.flAt == 0.0f ) ) );
				drawn.push_back( s.bMade );
			}
			// The same row, begun at another of its pictures.
			bool bSame = false;
			for ( int nFrom = 0; nFrom < 100 && !bSame; nFrom++ )
				bSame = std::equal( made.begin(), made.begin() + 900, drawn.begin() + nFrom );
			INFO( r.flGame << " -> " << r.flOut << ( bSmooth ? " Smoothness" : " Low latency" ) );
			REQUIRE( bSame );
			const auto nOwn = std::count( made.begin(), made.end(), false );
			if ( bSmooth )
				REQUIRE( nOwn == 0 );
			else
				REQUIRE( std::fabs( double( nOwn ) / double( made.size() ) - 1.0 / flRatio ) < 0.003 );
		}
}
