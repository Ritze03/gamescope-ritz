// src/DelayMenu.h: the delay behind the open menu has to be the one of play.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "DelayMenu.h"

using Catch::Approx;
using namespace delayprofile;
using namespace delaysave;

namespace
{
	constexpr uint64_t kMs = 1'000'000ull, kS = 1000 * kMs, k144 = 6'944'444;
	uint64_t Ns( double ms ) { return uint64_t( ms * 1e6 ); }

	struct Scene
	{
		bool bComposited = true;      // in play
		bool bTearing = false;
		bool bWakeOn = true;
		double flDraw = 1.2;          // in play; the menu makes it 3 ms longer
		uint32_t uWhy = kHud | kReadout;
	};
	double MeasuredLead( double flDraw ) { return std::max( flDraw, 0.75 ) + 0.75; }

	// One picture on the tick with nTicks'th refresh as its target; flDraw and flLead as they are then.
	Paint OnTick( const Scene &c, int n, double flDraw, double flLead, bool bMenu )
	{
		Paint p;
		FrameFacts &f = p.facts;
		f.eCause = Cause::Tick;
		f.ulRefresh = k144;
		f.ulTarget = 10 * kS + (uint64_t)n * k144;
		f.ulLead = Ns( flLead );
		f.ulOtherLead = Ns( c.bWakeOn ? 4.05 : MeasuredLead( flDraw ) );
		f.bWakeOn = c.bWakeOn;
		f.bNested = f.bAsyncGame = true;
		f.bTearing = c.bTearing;
		f.eTears = c.bTearing ? Tears::Yes : Tears::Unknown;
		f.bWasComposited = bMenu || c.bComposited;
		f.ulWake = p.ulStart = f.ulTarget - f.ulLead;
		f.ulNextWake = p.ulStart + k144;
		p.ulEnd = p.ulStart + Ns( flDraw );
		p.ulReady = p.ulStart - Ns( 1.0 + ( n % 5 ) );
		f.ulNewest = f.ulReceived = p.ulReady;
		p.flLeadMs = (float)flLead;
		p.uWhy = c.uWhy;
		p.bComposited = c.bComposited;
		return p;
	}
	Snapshot Played( const Scene &c )
	{
		Profiler P;
		for ( int i = 0; i < 600; i++ )
		{
			Paint p = OnTick( c, i, c.flDraw, c.bWakeOn ? MeasuredLead( c.flDraw ) : 4.05, false );
			if ( c.bTearing )   // goes out as it comes
			{
				p.facts.eCause = Cause::Arrival;
				p.facts.ulTarget = 0;
				p.bOnArrival = true;
				p.ulReady = p.ulStart - Ns( 0.05 );
			}
			P.Note( p );
		}
		return P.Read();
	}
	// The same with the menu in every picture.
	Snapshot Behind( Menu &m, const Scene &c, const Snapshot &play, int nFrom = 1000, int nFrames = 600 )
	{
		const double flMenuDraw = c.flDraw + 3.0;
		for ( int i = nFrom; i < nFrom + nFrames; i++ )
		{
			const Paint p = OnTick( c, i, flMenuDraw, c.bWakeOn ? MeasuredLead( flMenuDraw ) : 4.05, true );
			GpuTimes g;
			g.ulRecord = p.ulStart + Ns( 0.1 );
			g.ulSubmit = p.ulStart + Ns( 0.3 );
			g.ulDone = p.ulEnd - Ns( 0.1 );
			g.flExec = double( g.ulDone - g.ulSubmit ) / 1e6;
			// Alone it would be 0.3 + 0.1 on the CPU and the rest on the graphics card.
			g.aMs[ (size_t)Mark::PlayFull ] = c.flDraw - 0.4;
			g.aMs[ (size_t)Mark::PlayBare ] = c.flDraw - 0.5;
			g.aMs[ (size_t)Mark::Menu ] = g.flExec - 2 * c.flDraw + 0.9;
			g.bPlay = g.bHudApart = true;
			m.Stages( p.ulStart, p.ulEnd, p.ulEnd, g, 0.0, c.bComposited );
			m.Note( p, play );
		}
		return m.Live( play );
	}
}

TEST_CASE( "delay menu: behind the menu it is what it is in play", "[delay_menu]" )
{
	for ( const Scene &c : { Scene{}, Scene{ .flDraw = 0.6 }, Scene{ .bWakeOn = false } } )
	{
		INFO( c.flDraw << " wake " << c.bWakeOn );
		const Snapshot play = Played( c );
		Menu m;
		const Snapshot s = Behind( m, c, play );
		REQUIRE( s.bPlayed );
		CHECK( s.bMenu );
		CHECK( s.flDraw == Approx( play.flDraw ).margin( 0.01 ) );
		CHECK( s.flHead == Approx( play.flHead ).margin( 0.02 ) );
		CHECK( s.flWait == Approx( play.flWait ).margin( 0.15 ) );
		CHECK( s.flTotal == Approx( play.flTotal ).margin( 0.15 ) );
		CHECK( s.flMenu == Approx( 3.0 ).margin( 0.01 ) );
		CHECK( s.stages[ Stage::Hud ] == Approx( 0.1 ).margin( 1e-6 ) );
		CHECK( Explain( s ).flTotal == Approx( s.flTotal ) );
	}
}

TEST_CASE( "delay menu: a picture that would be passed on is not counted as drawn", "[delay_menu]" )
{
	const Scene c{ .bComposited = false, .bTearing = true, .flDraw = 0.4, .uWhy = 0 };
	const Snapshot play = Played( c );
	Menu m;
	const Snapshot s = Behind( m, c, play );
	CHECK_FALSE( s.bComposited );
	CHECK( s.flArrivalShare == Approx( 1.0 ) );
	CHECK( s.flWait == Approx( 0.05 ).margin( 0.02 ) );
	CHECK( s.flDraw < 0.25 );   // the CPU's way to the desktop
	CHECK( s.flHead == 0 );
	CHECK( std::string( Explain( s )[ Id::Draw ].szText ) == "nothing is drawn over the game" );
}

TEST_CASE( "delay menu: Frame generation that only the menu pauses counts as it was", "[delay_menu]" )
{
	Scene c;
	Snapshot play = Played( c );
	play.uWhy |= kFrameGen;
	play.flWait = 3; play.flHold = 5; play.flMissed = 0;
	play.flTotal = play.flWait + play.flHold + play.flDraw + play.flHead;
	Menu m;
	const auto Run = [ & ]( int nFrom )
	{
		for ( int i = nFrom; i < nFrom + 600; i++ )
		{
			Paint p = OnTick( c, i, 4.2, 4.95, true );
			p.uWhy |= kFrameGen;
			p.facts.bFrameGen = true;
			GpuTimes g;
			g.ulRecord = g.ulSubmit = p.ulStart + Ns( 0.3 );
			g.ulDone = p.ulEnd - Ns( 0.1 );
			g.flExec = 3.8;
			g.aMs[ (size_t)Mark::PlayFull ] = 0.8;
			g.bPlay = true;
			m.Stages( p.ulStart, p.ulEnd, p.ulEnd, g, 0.0, true );
			m.Note( p, play );
		}
		return m.Live( play );
	};
	const Snapshot s = Run( 1000 );
	CHECK( s.bPausedByMenu );
	CHECK( s.flHold == Approx( 5.0 ).margin( 0.01 ) );
	CHECK( s.flWait == Approx( 3.0 ).margin( 0.01 ) );
	CHECK( std::string( Explain( s )[ Id::FrameGen ].szText ) == "as it was while you played, paused in this menu" );
	// Its settings were changed in the menu: worked out from them, and it says so.
	m.Changed();
	m.FrameGenAsPlayed( false );
	const Snapshot x = Run( 1700 );
	CHECK_FALSE( x.bPausedByMenu );
	CHECK( x.bFgUnknown );
	CHECK( x.flHold < 0 );
	m.Changed();
	m.FrameGenAsPlayed( false, 9.7, 1.5 );
	const Snapshot y = Run( 2400 );
	CHECK( y.bFgUnknown );
	CHECK( y.flHold + y.flWait == Approx( 9.7 ).margin( 0.05 ) );
	CHECK( std::string( Explain( y )[ Id::FrameGen ].szText ) == "worked out, it is paused in this menu" );
}

TEST_CASE( "delay menu: Motion blur counts alone and with Frame generation, also paused", "[delay_menu]" )
{
	Scene c;
	Snapshot play = Played( c );
	const auto Run = [ & ]( bool bFg, bool bPlayed, float flLive )
	{
		Menu m;
		m.FrameGenAsPlayed( bPlayed, bFg ? 9.7 : -1, 1.5 );
		for ( int i = 1000; i < 1600; i++ )
		{
			Paint p = OnTick( c, i, 4.2, 4.95, true );
			p.uWhy |= kMotionBlur | ( bFg ? kFrameGen : 0u );
			p.facts.bBlur = true;
			p.facts.bFrameGen = bFg;
			if ( flLive >= 0 )   // this menu does not pause it
			{
				p.bPaced = true;
				p.flBlurMs = flLive;
				p.flOwnWaitMs = float( Ms( p.ulStart - p.ulReady ) );
			}
			GpuTimes g;
			g.ulRecord = g.ulSubmit = p.ulStart + Ns( 0.3 );
			g.ulDone = p.ulEnd - Ns( 0.1 );
			g.flExec = 3.8;
			g.aMs[ (size_t)Mark::PlayFull ] = 0.8;
			g.bPlay = true;
			m.Stages( p.ulStart, p.ulEnd, p.ulEnd, g, 0.0, true );
			m.Note( p, play );
		}
		const Snapshot s = m.Live( play );
		if ( !bFg && flLive >= 0 )   // the menu wakes earlier than play would: no longer wait for that
			CHECK( s.flWait == Approx( 3.0 ).margin( 0.15 ) );
		const Breakdown b = Explain( s );
		double fl = 0;
		for ( Id e : kCauses )
			fl += std::max( 0.0, b[ e ].flMs );
		CHECK( fl == Approx( b.flTotal ) );
		return b[ Id::MotionBlur ].flMs;
	};
	CHECK( Run( false, true, 2.0f ) == Approx( 2.0 ) );   // it runs behind the menu
	CHECK( Run( false, false, -1 ) == Approx( 1.5 ) );    // paused and new: from its settings
	play.uWhy |= kMotionBlur;
	play.flBlur = 2.5;
	CHECK( Run( false, true, -1 ) == Approx( 2.5 ) );     // paused: as it was played
	play.uWhy |= kFrameGen;
	play.flHold = 5; play.flWait = 3; play.flMissed = 0;
	CHECK( Run( true, true, -1 ) == Approx( 2.5 ) );
	CHECK( Run( true, false, -1 ) == Approx( 1.5 ) );
}

TEST_CASE( "delay menu: the calm number changes at most every two seconds", "[delay_menu]" )
{
	const Scene c;
	const Snapshot play = Played( c );
	Menu m;
	int nChanges = 0;
	double flLast = -1;
	for ( int i = 0; i < 144 * 9; i++ )
	{
		Behind( m, c, play, 1000 + i, 1 );
		const double fl = m.Steady().bPlayed ? m.Steady().flTotal : -1;
		nChanges += fl != flLast;
		flLast = fl;
	}
	CHECK( flLast > 0 );
	CHECK( nChanges <= 9 );   // a few quick ones to settle, then every two seconds
	Menu::Point a[ kHistory ];
	const size_t n = m.History( a );
	CHECK( n > 80 );
	CHECK( n < 95 );
	CHECK( a[ 0 ].ulAt < a[ n - 1 ].ulAt );
	// The seconds of play before the menu are part of the graph, and closing it keeps them.
	Profiler P;
	Menu k;
	for ( int i = 1000 - 144 * 5; i < 1000; i++ )
	{
		const Paint p = OnTick( c, i, c.flDraw, MeasuredLead( c.flDraw ), false );
		REQUIRE( P.Note( p ) );
		k.Played( P, p.ulEnd );
	}
	const size_t nPlay = k.History( a );
	CHECK( nPlay > 45 );
	Behind( k, c, play, 1000, 144 * 5 );
	const size_t nBoth = k.History( a );
	CHECK( nBoth > nPlay + 40 );
	float flPlay = 0, flEnd = 0;
	for ( size_t i = 0; i < std::size( kCauses ); i++ )
		flPlay += a[ nPlay - 1 ].aflMs[ i ], flEnd += a[ nBoth - 1 ].aflMs[ i ];
	CHECK( flPlay == Approx( flEnd ).margin( 0.3 ) );
	for ( size_t i = 1; i < nBoth; i++ )
		CHECK( a[ i ].ulAt - a[ i - 1 ].ulAt < 500 * kMs );
	// A change of a setting starts it again, and soon.
	m.Changed();
	CHECK_FALSE( m.Steady().bPlayed );
	Behind( m, c, play, 1000 + 144 * 9, 60 );   // 0.42 s
	CHECK( m.Steady().bPlayed );
}
