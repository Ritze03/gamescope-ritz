// Unit tests for Mouse warp's pure parts: FrameGen/MouseEvents.h (the event store) and FrameGen/MouseWarp.h (when it is in
// force, the forced UI protection, the fallback order, the camera-fit hand-over, the status words);
// superdoc/features/frame-generation-mouse-warp.md.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <vector>

#include "FrameGen/FrameGenDebug.h"
#include "FrameGen/MouseEvents.h"
#include "FrameGen/MouseWarp.h"

using namespace fghost;
using Catch::Matchers::WithinAbs;

TEST_CASE( "mouse events: not wanted stores nothing", "[mouse_warp]" )
{
	static fgmouse::Store s;
	static fgmouse::Event out[ fgmouse::kCap ];
	REQUIRE( !s.Wanted() );
	s.Push( 1, 1.0f, 2.0f );
	REQUIRE( s.Count() == 0 );
	REQUIRE( s.Drain( out ) == 0 );
}

TEST_CASE( "mouse events: order and receive times kept, a state change empties", "[mouse_warp]" )
{
	static fgmouse::Store s;
	static fgmouse::Event out[ fgmouse::kCap ];
	s.SetWanted( true );
	s.Push( 10, 1.0f, -1.0f );
	s.Push( 20, 2.0f, -2.0f );
	REQUIRE( s.Drain( out ) == 2 );
	REQUIRE( out[ 0 ].ns == 10 );
	REQUIRE( out[ 1 ].ns == 20 );
	REQUIRE( out[ 1 ].dy == -2.0f );
	REQUIRE( s.Drain( out ) == 0 );
	s.Push( 30, 1.0f, 1.0f );
	s.SetWanted( false );
	REQUIRE( s.Count() == 0 );
}

TEST_CASE( "mouse events: a full store folds its oldest half, keeping the sum", "[mouse_warp]" )
{
	static fgmouse::Store s;
	static fgmouse::Event out[ fgmouse::kCap ];
	s.SetWanted( true );
	for ( int i = 0; i < fgmouse::kCap; i++ )
		s.Push( uint64_t( i + 1 ), 1.0f, 2.0f );
	s.Push( 5000, 7.0f, 8.0f );
	const int n = s.Drain( out );
	REQUIRE( n == fgmouse::kCap / 2 + 2 );
	REQUIRE( out[ 0 ].dx == float( fgmouse::kCap / 2 ) );
	REQUIRE( out[ 0 ].ns == uint64_t( fgmouse::kCap / 2 ) );
	REQUIRE( out[ n - 1 ].ns == 5000 );
}

namespace
{
	Config Warp()
	{
		Config c;
		c.enabled = true;
		c.motion = Motion::V3;
		c.v4 = true;
		c.mouseWarp = true;
		return c;
	}
}

TEST_CASE( "mouse warp: in force only with frame generation, V4 and the switch", "[mouse_warp]" )
{
	REQUIRE( MouseWarpInForce( Warp() ) );
	Config c = Warp();
	c.v4 = false;
	REQUIRE( !MouseWarpInForce( c ) );
	c = Warp();
	c.enabled = false;
	REQUIRE( !MouseWarpInForce( c ) );
	c = Warp();
	c.mouseWarp = false;
	REQUIRE( !MouseWarpInForce( c ) );
}

TEST_CASE( "mouse warp: off leaves the library key alone whatever catch-up and fov say", "[mouse_warp]" )
{
	REQUIRE( Config{}.mouseCatchUp == 100 );
	REQUIRE( !Config{}.mouseWarp );
	Config c = Warp();
	c.mouseWarp = false;
	for ( int nCatch : { 0, 55, 100 } )
		for ( int nFov : { 30, 90, 150 } )
		{
			c.mouseCatchUp = nCatch;
			c.mouseFov = nFov;
			REQUIRE( MouseLibraryKey( c ) == 0 );
		}
	// On: the field of view re-applies, catch-up (the pacer's) does not.
	c = Warp();
	const uint32_t uKey = MouseLibraryKey( c );
	REQUIRE( uKey != 0 );
	c.mouseCatchUp = 10;
	REQUIRE( MouseLibraryKey( c ) == uKey );
	c.mouseFov = 100;
	REQUIRE( MouseLibraryKey( c ) != uKey );
}

TEST_CASE( "mouse warp: the packed word round-trips and clamps", "[mouse_warp]" )
{
	Config c;
	c.mouseWarp = true;
	c.mouseCatchUp = 37;
	c.mouseFov = 110;
	Config out;
	UnpackMouse( PackMouse( c ), &out );
	REQUIRE( out.mouseWarp );
	REQUIRE( out.mouseCatchUp == 37 );
	REQUIRE( out.mouseFov == 110 );
	c.mouseCatchUp = 900;
	c.mouseFov = 1;
	UnpackMouse( PackMouse( c ), &out );
	REQUIRE( out.mouseCatchUp == 100 );
	REQUIRE( out.mouseFov == kMouseFovMin );
	for ( MouseDynamic e : { MouseDynamic::Off, MouseDynamic::CatchUp, MouseDynamic::Whole } )
	{
		c.mouseDynamic = e;
		UnpackMouse( PackMouse( c ), &out );
		REQUIRE( out.mouseDynamic == e );
		REQUIRE( out.mouseFov == kMouseFovMin );
	}
	// Dynamic is the pacer's: it re-applies no library setting.
	Config on = Warp();
	const uint32_t uKey = MouseLibraryKey( on );
	on.mouseDynamic = MouseDynamic::Whole;
	REQUIRE( MouseLibraryKey( on ) == uKey );
}

TEST_CASE( "mouse warp: field of view to focal length", "[mouse_warp]" )
{
	REQUIRE_THAT( MouseFocal( 90 ), WithinAbs( 2.0 / 3.0, 1e-6 ) );
	REQUIRE( MouseFocal( kMouseFovMin ) < 10.0f );
	REQUIRE( MouseFocal( kMouseFovMax ) > 0.1f );
}

TEST_CASE( "mouse warp: captured = the game hides its cursor and the overlay is closed", "[mouse_warp]" )
{
	REQUIRE( PointerCaptured( false, false, false ) );
	REQUIRE( PointerCaptured( true, true, false ) );
	REQUIRE( !PointerCaptured( true, false, false ) );
	REQUIRE( !PointerCaptured( false, true, true ) );
}

TEST_CASE( "mouse warp: Crosshair V2 is forced only while turning", "[mouse_warp]" )
{
	for ( UiProt e : { UiProt::Off, UiProt::Crosshair, UiProt::WholeScreen, UiProt::CrosshairV2 } )
	{
		REQUIRE( EffectiveUi( e, false ) == e );
		REQUIRE( EffectiveUi( e, true ) == UiProt::CrosshairV2 );
	}
}

namespace
{
	struct Req { bool mouseTurn = false; int v = 4; };
}

TEST_CASE( "mouse warp: a refused request is retried without the turn first", "[mouse_warp]" )
{
	std::vector<std::pair<bool, int>> seen;
	const auto Drop = []( Req &r ) { r.mouseTurn = false; };

	// The turn is the problem: V4 is kept.
	Req r{ true, 4 };
	REQUIRE( TryWithoutTurnFirst( r, Drop, [&]( const Req &x ) { seen.push_back( { x.mouseTurn, x.v } ); return !x.mouseTurn; } ) );
	REQUIRE( seen == std::vector<std::pair<bool, int>>{ { true, 4 }, { false, 4 } } );
	REQUIRE( !r.mouseTurn );

	// Something else is: it still fails, without the turn, for the V3 fallback that follows.
	seen.clear();
	r = Req{ true, 4 };
	REQUIRE( !TryWithoutTurnFirst( r, Drop, [&]( const Req &x ) { seen.push_back( { x.mouseTurn, x.v } ); return false; } ) );
	REQUIRE( !r.mouseTurn );
	REQUIRE( seen.size() == 2 );

	// No turn asked: one attempt, as before.
	seen.clear();
	r = Req{ false, 4 };
	REQUIRE( !TryWithoutTurnFirst( r, Drop, [&]( const Req &x ) { seen.push_back( { x.mouseTurn, x.v } ); return false; } ) );
	REQUIRE( seen.size() == 1 );
}

namespace
{
	struct Fit { float shiftPx[ 2 ]; bool valid; uint32_t serial; };

	// The library's side: a ring of 4, read = the oldest with a serial above `after`.
	struct Ring
	{
		std::vector<Fit> v;
		void Add( uint32_t u ) { v.push_back( { { float( u ), -float( u ) }, true, u } ); if ( v.size() > 4 ) v.erase( v.begin() ); }
		auto Read() { return [ this ]( Fit &out, uint32_t after ) { for ( const Fit &f : v ) if ( f.serial > after ) { out = f; return true; } return false; }; }
	};

	std::vector<uint32_t> TakeAll( CameraFits &q )
	{
		std::vector<uint32_t> v;
		CameraFitMsg m;
		while ( q.Take( &m ) )
		{
			REQUIRE( m.currId == m.prevId + 1 );
			REQUIRE( m.prevId == m.serial * 10 );
			REQUIRE( m.shiftX == float( m.serial ) );
			v.push_back( m.serial );
		}
		return v;
	}

	void Estimate( CameraFits &q, Ring &ring, uint32_t u, uint64_t ulSeq )
	{
		q.NoteEstimate( u - 1, u, u * 10, u * 10 + 1 );
		q.Submitted( ulSeq );
		ring.Add( u );
	}
}

TEST_CASE( "mouse warp fits: each serial once, in order", "[mouse_warp]" )
{
	CameraFits q;
	Ring ring;
	Estimate( q, ring, 1, 100 );
	Estimate( q, ring, 2, 101 );
	q.Drain<Fit>( ring.Read(), 101 );
	q.Drain<Fit>( ring.Read(), 101 );
	Estimate( q, ring, 3, 102 );
	q.NoteEstimate( 3, 3, 999, 999 );   // the same serial again: nothing new was recorded
	q.Drain<Fit>( ring.Read(), 102 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 1, 2, 3 } );
}

TEST_CASE( "mouse warp fits: none from a command buffer still in flight", "[mouse_warp]" )
{
	CameraFits q;
	Ring ring;
	Estimate( q, ring, 1, 100 );
	Estimate( q, ring, 2, 101 );
	q.NoteEstimate( 2, 3, 30, 31 );   // recorded, not yet submitted
	ring.Add( 3 );
	q.Drain<Fit>( ring.Read(), 99 );
	REQUIRE( TakeAll( q ).empty() );
	q.Drain<Fit>( ring.Read(), 100 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 1 } );
	q.Drain<Fit>( ring.Read(), 1000 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 2 } );
}

TEST_CASE( "mouse warp fits: forgotten on reset, and a restarted numbering is not blocked", "[mouse_warp]" )
{
	CameraFits q;
	Ring ring;
	for ( uint32_t u = 1; u <= 3; u++ )
		Estimate( q, ring, u, 100 + u );
	q.Drain<Fit>( ring.Read(), 103 );
	q.Reset();
	REQUIRE( TakeAll( q ).empty() );

	// The library re-created: serials start over, below what was last read, with and without a Reset().
	for ( uint32_t u = 4; u <= 6; u++ )
		Estimate( q, ring, u, 100 + u );
	q.Drain<Fit>( ring.Read(), 106 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 4, 5, 6 } );
	Ring fresh;
	Estimate( q, fresh, 1, 200 );
	q.Drain<Fit>( fresh.Read(), 200 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 1 } );
}

TEST_CASE( "mouse warp fits: old fits never come back under another pair's ids", "[mouse_warp]" )
{
	CameraFits q;
	Ring ring;
	for ( uint32_t u = 1; u <= 3; u++ )
		Estimate( q, ring, u, 100 + u );
	q.Drain<Fit>( ring.Read(), 103 );
	TakeAll( q );
	q.Reset();
	// The turn inactive: the estimate leaves the serial at 3, which belongs to the old pair.
	q.NoteEstimate( 3, 3, 500, 501 );
	q.Submitted( 200 );
	q.Drain<Fit>( ring.Read(), 200 );
	REQUIRE( TakeAll( q ).empty() );
	// Active again: only the new serial is delivered, though the library still returns 1..3.
	Estimate( q, ring, 4, 201 );
	q.Drain<Fit>( ring.Read(), 201 );
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 4 } );
}

TEST_CASE( "mouse warp fits: a full queue drops the oldest", "[mouse_warp]" )
{
	CameraFits q;
	Ring ring;
	for ( uint32_t u = 1; u <= CameraFits::kQueue + 2; u++ )
	{
		Estimate( q, ring, u, u );
		q.Drain<Fit>( ring.Read(), u );
	}
	REQUIRE( TakeAll( q ) == std::vector<uint32_t>{ 3, 4, 5, 6, 7, 8, 9, 10 } );
}

TEST_CASE( "mouse warp: status texts", "[mouse_warp]" )
{
	MouseWarpState s;
	REQUIRE( MouseWarpText( s ).empty() );
	REQUIRE( MouseWarpLogText( s ).empty() );
	s.bOn = true;
	REQUIRE( MouseWarpText( s ) == "Not active: needs V4.0 or V4.0 Hybrid" );
	s.bV4 = true;
	REQUIRE( MouseWarpText( s ) == "Not active: cannot turn the picture right now" );
	s.bActive = true;
	REQUIRE( MouseWarpText( s ) == "paused: a menu or the overlay is open" );
	s.flGain = -0.8f;   // learned: the pacer's factor is negative
	REQUIRE( MouseWarpText( s ) == "paused: a menu or the overlay is open (learned)" );
	s.bCaptured = true;
	REQUIRE( MouseWarpText( s ) == "ready, no generated pictures right now" );
	s.flGain = 0.0f;
	REQUIRE( MouseWarpText( s ) == "paused: not generating frames" );
	s.bGenerating = true;
	REQUIRE( MouseWarpText( s ) == "learning, move the mouse" );
	// Learned, not in use (spectating; the picture follows less than expected): not "learning".
	s.flGain = -0.8f;
	s.bReady = false;
	REQUIRE( MouseWarpText( s ) == "paused: the picture does not follow the mouse" );
	s.bReady = true;
	s.flStrength = 0.5f;
	REQUIRE( MouseWarpText( s ) == "active" );
	REQUIRE( MouseWarpLogText( s ).rfind( "mouse warp: active, in use yes strength 0.50 gain -0.800", 0 ) == 0 );
}

TEST_CASE( "mouse warp: a stored Whole screen V2 keeps its whole-frame box, the other modes get the box", "[mouse_warp]" )
{
	const auto Box = []( UiProt eUser, bool bWholeFrame )
	{
		float flFrac = 0.0f;
		uint32_t uW = 1, uH = 1;
		const UiProt e = EffectiveUi( eUser, true );
		UiBoxSettings( e == UiProt::CrosshairV2, bWholeFrame, 25, &flFrac, &uW, &uH );
		REQUIRE( e == UiProt::CrosshairV2 );
		return uW;
	};
	REQUIRE( Box( UiProt::CrosshairV2, true ) == kWholeFrameBoxPx );   // Whole screen V2 as stored
	for ( UiProt e : { UiProt::Off, UiProt::Crosshair, UiProt::WholeScreen, UiProt::CrosshairV2 } )
		REQUIRE( Box( e, false ) == 0u );
}

TEST_CASE( "mouse warp dynamic: the fade curve", "[mouse_warp]" )
{
	REQUIRE( MouseFade( 95.0f ) == 1.0f );
	REQUIRE( MouseFade( 60.0f ) == 0.0f );
	REQUIRE_THAT( MouseFade( 77.5f ), WithinAbs( 0.5, 1e-6 ) );
	REQUIRE( MouseFade( 240.0f ) == 1.0f );
	REQUIRE( MouseFade( 30.0f ) == 0.0f );
	REQUIRE( MouseFade( 60.5f ) == 0.0f );   // the 2 % floor
	REQUIRE( MouseFade( 61.0f ) > 0.0f );
	REQUIRE( MouseFade( 0.0f ) == 1.0f );    // no rate yet
}

namespace
{
	// nFrames arrivals flMs apart, continuing at *pNs.
	void Feed( GameRate &r, uint64_t *pNs, double flMs, int nFrames, uint64_t ulKey = 1 )
	{
		for ( int i = 0; i < nFrames; i++ )
			r.Arrive( *pNs += uint64_t( flMs * 1e6 ), ulKey );
	}
}

TEST_CASE( "mouse warp dynamic: the game's rate", "[mouse_warp]" )
{
	GameRate r;
	uint64_t ns = 1000000000;
	REQUIRE( r.Fps() == 0.0f );
	Feed( r, &ns, 1000.0 / 120.0, 1 );   // the first frame: still no interval
	REQUIRE( r.Fps() == 0.0f );
	REQUIRE( MouseFade( r.Fps() ) == 1.0f );
	Feed( r, &ns, 1000.0 / 120.0, 1 );
	REQUIRE_THAT( r.Fps(), WithinAbs( 120.0, 0.01 ) );

	// One 50 ms hitch at 120 FPS counts as 16.7 ms with weight 1/60: 118 FPS, the fade stays full.
	Feed( r, &ns, 1000.0 / 120.0, 200 );
	Feed( r, &ns, 50.0, 1 );
	REQUIRE_THAT( r.Fps(), WithinAbs( 118.0, 0.1 ) );
	REQUIRE( MouseFade( r.Fps() ) == 1.0f );

	// A pause or loading screen is not an interval.
	const float flBefore = r.Fps();
	Feed( r, &ns, 8000.0, 1 );
	REQUIRE( r.Fps() == flBefore );

	// A real change is followed in about half a second.
	Feed( r, &ns, 1000.0 / 50.0, 50 );   // 1 s at 50 FPS
	REQUIRE( r.Fps() < 60.0f );
	REQUIRE( MouseFade( r.Fps() ) == 0.0f );

	// Another window starts over.
	Feed( r, &ns, 1000.0 / 120.0, 1, 2 );
	REQUIRE( r.Fps() == 0.0f );
}

TEST_CASE( "mouse warp dynamic: what each mode hands the pacer", "[mouse_warp]" )
{
	// The slider counts with Dynamic off only; in the other two modes Catch-up is 100 % before fading.
	for ( int nSlider : { 0, 50 } )
	{
		const MouseStrengths off = ApplyMouseDynamic( MouseDynamic::Off, nSlider, 0.25f );
		REQUIRE( off.flAmount == 1.0f );
		REQUIRE_THAT( off.flCatchUp, WithinAbs( nSlider / 100.0, 1e-6 ) );
		const MouseStrengths catchUp = ApplyMouseDynamic( MouseDynamic::CatchUp, nSlider, 0.25f );
		REQUIRE( catchUp.flAmount == 1.0f );
		REQUIRE( catchUp.flCatchUp == 0.25f );
		const MouseStrengths whole = ApplyMouseDynamic( MouseDynamic::Whole, nSlider, 0.25f );
		REQUIRE( whole.flAmount == 0.25f );
		REQUIRE( whole.flCatchUp == 1.0f );
	}
}

TEST_CASE( "mouse warp dynamic: status texts", "[mouse_warp]" )
{
	MouseWarpState s;
	s.bOn = s.bV4 = s.bActive = s.bCaptured = s.bGenerating = s.bReady = true;
	s.flGain = -0.8f;
	s.flStrength = 0.5f;
	s.flFade = 0.57f;
	REQUIRE( MouseWarpText( s ) == "active" );
	s.eDynamic = MouseDynamic::CatchUp;
	REQUIRE( MouseWarpText( s ) == "active, dynamic catch-up 57 %" );
	REQUIRE( MouseWarpStateText( s ) == "active" );
	s.eDynamic = MouseDynamic::Whole;
	REQUIRE( MouseWarpText( s ) == "active, dynamic 57 %" );
	s.flStrength = 0.0f;
	s.flFade = 0.0f;
	REQUIRE( MouseWarpText( s ) == "paused: the game runs at 60 FPS or less (Dynamic Catch-up)" );
	// The pacer's own refusal and the learning state keep their words.
	s.bReady = false;
	REQUIRE( MouseWarpText( s ) == "paused: the picture does not follow the mouse, dynamic 0 %" );
	s.flGain = 0.0f;
	REQUIRE( MouseWarpText( s ) == "learning, move the mouse, dynamic 0 %" );
}
