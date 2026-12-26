// src/DelaySavings.h and the lead arithmetic of src/vblankmanager.hpp: what the two low-latency
// switches save per frame, the splits, and their sums in delayprofile::Explain().
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "DelayProfile.h"
#include "vblankmanager.hpp"

#include <cmath>
#include <cstring>
#include <string>

using Catch::Approx;
using namespace delaysave;
namespace dp = delayprofile;
using gamescope::CVBlankTimer;
using gamescope::vblanksched::UpstreamLead;

namespace
{
	constexpr uint64_t kMs = 1'000'000ull, kS = 1000 * kMs, kT0 = 100 * kS;
	constexpr uint64_t kRed = CVBlankTimer::kDefaultVBlankRedZone, kFloor = CVBlankTimer::kDefaultVBlankDrawTimeMinCompositing;
	constexpr uint64_t k280 = 3'571'428, k144 = 6'944'444, k60 = 16'666'666;

	uint64_t Upstream( UpstreamLead &u, uint64_t ulDraw, uint64_t ulRefresh, bool bPreemptive = false )
	{
		return u.Next( ulDraw, kRed, CVBlankTimer::kDefaultVBlankRateOfDecayPercentage, CVBlankTimer::kVBlankRateOfDecayMax, ulRefresh, bPreemptive );
	}
	// Both leads, settled, for a steady draw time.
	double SettledSaving( uint64_t ulDraw, bool bComposited, uint64_t ulRefresh )
	{
		UpstreamLead u{ CVBlankTimer::kStartingVBlankDrawTime };
		uint64_t ul = 0;
		for ( int i = 0; i < 1000; i++ )
			ul = Upstream( u, bComposited ? std::max( ulDraw, kFloor ) : ulDraw, ulRefresh );
		return ( double( ul ) - double( CVBlankTimer::MeasuredLead( ulDraw, ulRefresh ) ) ) / 1e6;
	}

	// A redrawn picture of a V-Sync-less game on a tearing nested host, painted on the tick.
	FrameFacts Facts( Cause e = Cause::Tick )
	{
		FrameFacts f;
		f.eCause = e;
		f.bWasComposited = f.bTearing = f.bNested = f.bAsyncGame = true;
		f.eTears = Tears::Yes;
		f.ulRefresh = k144;
		f.ulLead = 1500'000;
		f.ulOtherLead = 4050'000;
		f.ulWake = kT0;
		f.ulTarget = e == Cause::Tick ? kT0 + f.ulLead : 0;
		f.ulNextWake = kT0 + 5 * kMs;
		return f;
	}
}

// ---- the two leads ----------------------------------------------------------
TEST_CASE( "delay savings: upstream's lead is the old code", "[delay_savings]" )
{
	// CalcNextWakeupTime() as it was before both leads were kept (8ff5492), word for word.
	uint64_t ulOldRolling = CVBlankTimer::kStartingVBlankDrawTime;
	const auto Old = [ & ]( uint64_t ulLastDraw, bool bCompositing, uint64_t ulRefreshInterval, bool bPreemptive )
	{
		const uint64_t ulRedZone = kRed, ulDecayAlpha = 980ul;
		uint64_t ulDrawTime = ulLastDraw;
		if ( bCompositing )
			ulDrawTime = std::max( ulDrawTime, kFloor );
		uint64_t ulNewRollingDrawTime;
		if ( int64_t( ulDrawTime ) - int64_t( ulRedZone / 2 ) > int64_t( ulOldRolling ) )
			ulNewRollingDrawTime = ulDrawTime;
		else
			ulNewRollingDrawTime = ( ( ulDecayAlpha * ulOldRolling ) + ( 1000ul - ulDecayAlpha ) * ulDrawTime ) / 1000ul;
		ulNewRollingDrawTime = std::min( ulNewRollingDrawTime, ulRefreshInterval - ulRedZone );
		if ( !bPreemptive )
			ulOldRolling = ulNewRollingDrawTime;
		return ulNewRollingDrawTime + ulRedZone;
	};
	UpstreamLead u{ CVBlankTimer::kStartingVBlankDrawTime };
	uint64_t r = 12345;
	for ( int i = 0; i < 200'000; i++ )
	{
		r = r * 6364136223846793005ull + 1442695040888963407ull;
		const uint64_t ulDraw = ( r >> 33 ) % ( i % 50 ? 1500'000 : 12'000'000 );
		const bool bComposited = r & ( 1ull << 20 ), bPreemptive = ( r & ( 7ull << 21 ) ) == 0;
		const uint64_t ulRefresh = i % 3 == 0 ? k280 : i % 3 == 1 ? k144 : k60;
		const uint64_t ulWant = Old( ulDraw, bComposited, ulRefresh, bPreemptive );
		if ( Upstream( u, bComposited ? std::max( ulDraw, kFloor ) : ulDraw, ulRefresh, bPreemptive ) != ulWant || u.ulRolling != ulOldRolling )
			FAIL( "differs at step " << i );
	}
}

TEST_CASE( "delay savings: what the wake-up saves in the plan's situations", "[delay_savings]" )
{
	CHECK( SettledSaving( 50'000, false, k144 ) == Approx( 0.2 ).margin( 0.05 ) );   // passed straight through
	CHECK( SettledSaving( 500'000, true, k60 ) == Approx( 2.55 ).margin( 0.05 ) );
	CHECK( SettledSaving( 500'000, true, k144 ) == Approx( 2.55 ).margin( 0.05 ) );
	CHECK( SettledSaving( 500'000, true, k280 ) == Approx( 2.07 ).margin( 0.05 ) );
	CHECK( SettledSaving( 1500'000, true, k144 ) == Approx( 1.8 ).margin( 0.05 ) );
	CHECK( SettledSaving( 1500'000, true, k280 ) == Approx( 1.32 ).margin( 0.05 ) );
	CHECK( SettledSaving( 3000'000, true, k280 ) == Approx( 0.0 ).margin( 0.01 ) );   // both at the cap
}

TEST_CASE( "delay savings: after one slow draw upstream's lead is the shorter one", "[delay_savings]" )
{
	UpstreamLead u{ kFloor };
	uint64_t ul = Upstream( u, 5200'000, k144 );
	for ( int i = 0; i < 59; i++ )
		ul = Upstream( u, kFloor, k144 );
	const uint64_t ulMeasured = CVBlankTimer::MeasuredLead( 5200'000, k144 );   // still in the ring
	CHECK( ul < ulMeasured );
	FrameFacts f = Facts();
	f.ulLead = ulMeasured;
	f.ulOtherLead = ul;
	const Saved s = Of( f, kT0 - kMs, kT0 );
	CHECK( s.flWake < 0 );   // kept signed for the mean
	CHECK( s.eWake == Why::SlowPicture );
}

// ---- wake-up ------------------------------------------------------------------
TEST_CASE( "delay savings: wake-up saves only where a picture waits for a refresh", "[delay_savings]" )
{
	const auto Wake = []( const FrameFacts &f ) { return Of( f, kT0 - 2 * kMs, kT0 ); };
	FrameFacts f = Facts();
	CHECK( Wake( f ).flWake == Approx( 2.55 ) );
	CHECK( Wake( f ).eWake == Why::LateStart );
	// Off: the same number from the other side.
	std::swap( f.ulLead, f.ulOtherLead );
	f.bWakeOn = false;
	CHECK( Wake( f ).flWake == Approx( 2.55 ) );
	f = Facts();
	f.ulOtherLead = f.ulLead;
	CHECK( Wake( f ).eWake == Why::DrawLong );
	f = Facts( Cause::Arrival );
	CHECK( Wake( f ).flWake == 0 );
	CHECK( Wake( f ).eWake == Why::OnArrival );
	f = Facts( Cause::Extra );
	f.bFrameGen = true;
	CHECK( Wake( f ).eWake == Why::FrameGen );
	f.bFrameGen = false;
	f.bBlur = true;
	CHECK( Wake( f ).eWake == Why::Blur );
	f = Facts();
	f.bVrr = true;
	CHECK( Wake( f ).flWake == 0 );
	CHECK( Wake( f ).eWake == Why::Vrr );
	f = Facts();
	f.bTorn = true;
	CHECK( Wake( f ).eWake == Why::AtOnce );
}

// ---- output -------------------------------------------------------------------
TEST_CASE( "delay savings: painted on arrival, and the reason of every 0", "[delay_savings]" )
{
	const auto Out = []( const FrameFacts &f ) { return Of( f, kT0, kT0 + kMs / 10 ); };
	const FrameFacts arrival = Facts( Cause::Arrival );
	CHECK( Out( arrival ).flOutput == Approx( 4.9 ) );   // until the armed wake-up
	CHECK( Out( arrival ).eOutput == Why::OnArrival );
	CHECK( Out( arrival ).bAtLeast );
	const auto Reason = [ & ]( auto fn, Why e )
	{
		for ( bool bOn : { true, false } )
			for ( Cause c : { Cause::Arrival, Cause::Tick } )
			{
				FrameFacts f = Facts( c );
				f.bOutputOn = bOn;
				fn( f );
				const Saved s = Out( f );
				CHECK( s.flOutput == 0 );
				CHECK( s.eOutput == e );
				CHECK( std::strlen( Text( s.eOutput ) ) > 0 );
			}
	};
	Reason( []( FrameFacts &f ) { f.bVrr = true; }, Why::Vrr );
	Reason( []( FrameFacts &f ) { f.bFrameGen = true; }, Why::FrameGen );
	Reason( []( FrameFacts &f ) { f.bBlur = true; }, Why::Blur );
	Reason( []( FrameFacts &f ) { f.bWasComposited = false; }, Why::NothingDrawn );
	Reason( []( FrameFacts &f ) { f.bTearing = false; }, Why::NoTearing );
	Reason( []( FrameFacts &f ) { f.bNested = false; }, Why::NotNested );
	Reason( []( FrameFacts &f ) { f.bOverlayUp = true; }, Why::OverlayUp );
	Reason( []( FrameFacts &f ) { f.bAsyncGame = false; }, Why::GameVsync );
	Reason( []( FrameFacts &f ) { f.eTears = Tears::No; }, Why::HostWaits );

	// Off: what it would save is the measured wait, but only if the host is known to tear.
	FrameFacts off = Facts();
	off.bOutputOn = false;
	CHECK( Of( off, kT0 - 3 * kMs, kT0 ).flOutput == Approx( 3.0 ) );
	off.eTears = Tears::Unknown;
	CHECK( Of( off, kT0 - 3 * kMs, kT0 ).flOutput == 0 );
	CHECK( Of( off, kT0 - 3 * kMs, kT0 ).eOutput == Why::HostUnknown );
}

TEST_CASE( "delay savings: commits that were ready when imported", "[delay_savings]" )
{
	FrameFacts f = Facts();
	f.bTearing = false;
	f.bReady = f.bReadySamePass = f.bReadyInTick = true;
	Saved s = Of( f, kT0, kT0 );
	CHECK( s.flOutput == Approx( 6.944 ).margin( 0.001 ) );   // missed the tick otherwise
	CHECK( s.eOutput == Why::SamePass );
	// On arrival: until the loop wakes anyway; if it never slept there is nothing to say.
	f = Facts( Cause::Arrival );
	f.bWasComposited = false;
	f.bReady = f.bReadySamePass = true;
	CHECK( Of( f, kT0, kT0 ).flOutput == 0 );
	f.ulNextPass = kT0 + kMs;
	CHECK( Of( f, kT0, kT0 ).flOutput == Approx( 1.0 ) );
	f.ulNextPass = kT0 + 9 * kMs;
	CHECK( Of( f, kT0, kT0 ).flOutput == Approx( 5.0 ) );   // the timer first
	// Both at once count once, the larger one.
	f.bWasComposited = true;
	f.ulNextPass = kT0 + kMs;
	CHECK( Of( f, kT0, kT0 ).flOutput == Approx( 5.0 ) );
	// Off: taken a pass later.
	f = Facts();
	f.bTearing = false;
	f.bOutputOn = false;
	f.bReady = f.bReadyInTick = true;
	f.ulReceived = kT0 - k144;
	CHECK( Of( f, kT0 - k144, kT0 ).flOutput == Approx( 6.944 ).margin( 0.001 ) );
	f.bReadyInTick = false;   // it would have waited for the tick either way
	CHECK( Of( f, kT0 - k144, kT0 ).flOutput == 0 );
}

TEST_CASE( "delay savings: an FPS limit is words while on, the measured queue while off", "[delay_savings]" )
{
	FrameFacts f = Facts();
	f.bTearing = f.bAsyncGame = false;
	f.bHeld = true;
	f.bLimitFreed = true;
	CHECK( Of( f, kT0 - kMs, kT0 ).flOutput == 0 );
	CHECK( Of( f, kT0 - kMs, kT0 ).eOutput == Why::Limit );
	f.bLimitFreed = false;
	f.bLimitQueues = true;
	f.bOutputOn = false;
	f.ulNewest = kT0 - 3 * k144 - 2 * kMs;
	CHECK( InLineMs( f ) == Approx( 3 * 6.944 ).margin( 0.01 ) );
	CHECK( Of( f, f.ulNewest, kT0 ).flOutput == Approx( 3 * 6.944 ).margin( 0.01 ) );
	CHECK( Of( f, f.ulNewest, kT0 ).eOutput == Why::Limit );
}

// ---- splits -------------------------------------------------------------------
TEST_CASE( "delay savings: in line is whole refreshes, one missed tick is not", "[delay_savings]" )
{
	FrameFacts f = Facts();
	f.bHeld = true;
	f.ulNewest = kT0 - k144 - 100'000;   // just missed a tick
	CHECK( InLineMs( f ) == 0 );
	f.ulNewest = kT0 - k144 - kMs;
	CHECK( InLineMs( f ) == Approx( 6.944 ).margin( 0.001 ) );
	f.bHeld = false;                     // nothing holds it: it waits, but in no line
	CHECK( InLineMs( f ) == 0 );
	f.bHeld = f.bVrr = true;
	CHECK( InLineMs( f ) == 0 );
}

TEST_CASE( "delay savings: a commit until shown, split", "[delay_savings]" )
{
	const uint64_t ulTarget = kT0 + 2 * kMs;
	HostSplit h = SplitHost( kT0, ulTarget + 700'000, ulTarget, k144, Shown::OnRefresh );
	CHECK( h.flDesktop == Approx( 0.7 ) );
	CHECK_FALSE( h.bLate );
	h = SplitHost( kT0, ulTarget + k144 + 700'000, ulTarget, k144, Shown::OnRefresh );
	CHECK( h.bLate );
	CHECK( h.flMissed == Approx( 6.944 ).margin( 0.001 ) );
	CHECK( h.flDesktop == Approx( 0.7 ).margin( 0.001 ) );
	// Shown at once, or painted for no refresh: all of it is the desktop's.
	CHECK( SplitHost( kT0, kT0 + 5 * kMs, ulTarget, k144, Shown::AtOnce ).flDesktop == Approx( 5.0 ) );
	CHECK( SplitHost( kT0, kT0 + 5 * kMs, 0, k144, Shown::OnRefresh ).flDesktop == Approx( 5.0 ) );
	// On Frame generation's own timer: the way to the next refresh is a wait like any other picture's.
	h = SplitHost( kT0, kT0 + 5 * kMs, kNextRefresh, k144, Shown::OnRefresh );
	CHECK( h.flRest == Approx( 5.0 ) );
	CHECK( h.flDesktop == Approx( 0.0 ) );
	h = SplitHost( kT0, kT0 + 5 * kMs + k144, kNextRefresh, k144, Shown::OnRefresh );
	CHECK( h.flRest == Approx( 5.0 ) );
	CHECK( h.flDesktop == Approx( 6.944 ).margin( 0.001 ) );
	h = SplitHost( kT0, kT0 + 5 * kMs, kNextRefresh, k144, Shown::AtOnce );
	CHECK( h.flRest == 0 );
	CHECK( h.flDesktop == Approx( 5.0 ) );
	// Whatever the times: head start + missed + desktop = commit to shown, none negative.
	for ( uint64_t ulCommit = kT0; ulCommit < kT0 + 6 * kMs; ulCommit += 333'333 )
		for ( uint64_t ulShown = ulCommit; ulShown < kT0 + 30 * kMs; ulShown += 777'777 )
		{
			const HostSplit x = SplitHost( ulCommit, ulShown, ulTarget, k144, Shown::OnRefresh );
			const double flHead = Ms( Since( ulCommit, std::min( ulTarget, ulShown ) ) );
			REQUIRE( x.flDesktop >= -1e-9 );
			REQUIRE( x.flMissed >= 0 );
			REQUIRE( flHead + x.flMissed + x.flDesktop == Approx( Ms( ulShown - ulCommit ) ).margin( 1e-9 ) );
		}
}

TEST_CASE( "delay savings: a game faster than the refresh counts all its frames", "[delay_savings]" )
{
	ArrivalMean m;
	for ( int i = 0; i < 4; i++ )
		m.Add( kT0 + i * kMs );
	CHECK( m.Take( kT0 + 3 * kMs ) == kT0 + 1500'000 );
	CHECK( m.Take( kT0 + 9 * kMs ) == kT0 + 9 * kMs );   // nothing counted: the frame itself
	m.Add( kT0 );
	CHECK( m.Take( kT0 - 1 ) == kT0 - 1 );               // another window's frame
	m.Add( kT0 );
	m.Add( kT0 + 2 * kS );                               // a pause without paints
	CHECK( m.Take( kT0 + 2 * kS ) == kT0 + 2 * kS );
}

// ---- the lead difference against a replay --------------------------------------
TEST_CASE( "delay savings: the lead difference is what replaying the ticks gives", "[delay_savings]" )
{
	// Frames finish at random; each is painted by the first wake-up after it and shown at that
	// wake-up's refresh. A single frame gains 0 or a whole refresh, the mean the difference.
	for ( uint64_t ulFrame : { 2'300'000ull, 5'000'000ull, 9'700'000ull } )
	{
		const uint64_t ulL = 1500'000, ulOther = 4050'000;
		uint64_t r = 99;
		double flSum = 0;
		constexpr int n = 400'000;
		uint64_t ulReady = kT0;
		const auto Shown = []( uint64_t ulReady, uint64_t ulLead ) { return ( ( ulReady + ulLead + k144 - 1 ) / k144 ) * k144; };
		for ( int i = 0; i < n; i++ )
		{
			r = r * 6364136223846793005ull + 1442695040888963407ull;
			ulReady += ulFrame - 500'000 + ( r >> 33 ) % 1'000'000;
			flSum += Ms( Shown( ulReady, ulOther ) ) - Ms( Shown( ulReady, ulL ) );
		}
		CHECK( flSum / n == Approx( Ms( ulOther - ulL ) ).epsilon( 0.02 ) );
	}
}

// ---- the sums, over all switch combinations ------------------------------------
namespace
{
	double Causes( const dp::Breakdown &b )
	{
		double fl = 0;
		for ( const dp::Entry &e : b.aEntries )
			if ( e.eKind == dp::Kind::Added )
				fl += e.flMs;
		return fl;
	}
	int CauseTenths( const dp::Breakdown &b )
	{
		int n = 0;
		for ( dp::Id e : dp::kCauses )
			n += b[ e ].nTenths;
		return n;
	}
	void CheckSums( const dp::Breakdown &b )
	{
		REQUIRE( Causes( b ) == Approx( b.flTotal ).margin( 1e-9 ) );
		REQUIRE( CauseTenths( b ) == b.nTotal );
		double flOn = 0;
		int nOn = 0;
		for ( const dp::Saving &x : b.aSavings )
		{
			REQUIRE( x.flMs >= 0 );
			REQUIRE( ( x.eNumber == dp::Saving::Number::Saves ) == ( x.flMs > 0 || x.nTenths > 0 ) );
			REQUIRE( x.szWhy[ 0 ] );
			if ( x.bOn )
				flOn += x.flMs, nOn += x.nTenths;
		}
		REQUIRE( b.flTotal + flOn == Approx( b.flWithout ).margin( 1e-9 ) );
		REQUIRE( b.nTotal + nOn == b.nWithout );
		for ( dp::Id e : dp::kCauses )
			REQUIRE( ( ( b[ e ].flMs >= -1e-9 || b[ e ].eKind == dp::Kind::Off ) && b[ e ].nTenths >= 0 && b[ e ].szText[ 0 ] ) );
	}
}

TEST_CASE( "delay savings: now + saved = without, for every combination", "[delay_savings]" )
{
	int nSaves = 0;
	// Bits: wake, output, VRR, tearing, composited, async game, frame generation, blur, in line,
	// limit, host tears, ready in the same pass.
	for ( uint32_t u = 0; u < ( 1u << 12 ); u++ )
	{
		const auto Bit = [ u ]( int i ) { return ( u >> i & 1 ) != 0; };
		dp::Profiler P;
		for ( int i = 0; i < 3; i++ )
		{
			const uint64_t ulAt = kT0 + i * 600 * kMs;
			dp::Paint p;
			FrameFacts &f = p.facts;
			f.bWakeOn = Bit( 0 );
			f.bOutputOn = Bit( 1 );
			f.bVrr = Bit( 2 );
			f.bTearing = Bit( 3 );
			f.bWasComposited = p.bComposited = Bit( 4 );
			f.bAsyncGame = Bit( 5 );
			f.bFrameGen = Bit( 6 );
			f.bBlur = Bit( 7 );
			f.bHeld = Bit( 8 );
			f.bLimitFreed = Bit( 9 ) && f.bOutputOn;
			f.bLimitQueues = Bit( 9 ) && !f.bOutputOn;
			f.eTears = Bit( 10 ) ? Tears::Yes : Tears::Unknown;
			f.bReady = Bit( 11 );
			f.bReadySamePass = f.bReadyInTick = Bit( 11 ) && f.bOutputOn;
			f.bNested = true;
			const bool bMidway = f.bFrameGen || f.bBlur;
			const bool bArrives = !bMidway && ( f.bVrr || ( f.bTearing && f.bAsyncGame && ( !f.bWasComposited || ( f.bOutputOn && Bit( 10 ) ) ) ) );
			f.eCause = bArrives ? Cause::Arrival : Cause::Tick;
			f.ulRefresh = k144;
			f.ulLead = f.bVrr ? 2700'000 : f.bWakeOn ? 1777'000 : 4050'000;
			f.ulOtherLead = f.bVrr ? 2700'000 : f.bWakeOn ? 4050'000 : 1777'000;
			f.ulWake = ulAt;
			f.ulNextWake = ulAt + 2345'000;
			f.ulNextPass = ulAt + 1111'000;
			f.ulTarget = bArrives ? 0 : ulAt + f.ulLead;
			p.ulReady = f.ulNewest = f.ulReceived = bArrives ? ulAt - 40'000 : ulAt - ( f.bHeld ? 2 * k144 : 0 ) - 3123'000;
			p.ulStart = ulAt + 10'000;
			p.ulEnd = p.ulStart + 777'000;
			p.bOnArrival = bArrives;
			p.uWhy = dp::kHud;
			P.Note( p );
			// The desktop: another time in each round, and it must not matter.
			P.Host( p.ulEnd, std::max( p.ulEnd, f.ulTarget ) + ( u % 7 ) * 300'000, f.ulTarget, k144, Shown::OnRefresh );
		}
		const dp::Snapshot s = P.Read();
		const dp::Breakdown b = dp::Explain( s );
		CheckSums( b );
		REQUIRE_FALSE( b.bWorkedOut );
		REQUIRE( b[ dp::Id::Host ].eKind == dp::Kind::Outside );
		nSaves += b.nSaved > 0;
		// Every click on the two switches: the sums still hold, "without" stays what it was
		// unless a switch that was off is asked what it would save, and back is back.
		for ( int n = 0; n < 4; n++ )
		{
			const dp::Switches now{ ( n & 1 ) != 0, ( n & 2 ) != 0 };
			const dp::Breakdown x = dp::Explain( s, now );
			CheckSums( x );
			REQUIRE( x.bWorkedOut == ( now.bWake != s.bWakeOn || now.bOutput != s.bOutputOn ) );
			REQUIRE( x.flWithout == Approx( b.flWithout ).margin( 1e-9 ) );
			// Off never makes it faster.
			REQUIRE( x.flTotal <= dp::Explain( s, { false, false } ).flTotal + 1e-9 );
		}
	}
	CHECK( nSaves > 500 );
}

TEST_CASE( "delay savings: the design's example adds up in the printed tenths", "[delay_savings]" )
{
	dp::Snapshot s;
	s.bPlayed = s.bComposited = true;
	s.uWhy = dp::kFrameGen | dp::kEffects | dp::kHud | dp::kReadout | dp::kCrosshair;
	s.uEffects = dp::kFxSharpener | dp::kFxBloom;
	s.flLine = 0;
	s.flWait = 3.14; s.flDraw = 1.24; s.flHead = 1.44; s.flTotal = 5.82;
	s.flHost = 0.7;
	s.flWakeSaves = 1.36;
	s.eWake = Why::LateStart;
	s.eOutput = Why::FrameGen;
	const dp::Breakdown b = dp::Explain( s );
	CHECK( b.nTotal == 58 );
	CHECK( b[ dp::Id::Wait ].nTenths + b[ dp::Id::Draw ].nTenths + b[ dp::Id::HeadStart ].nTenths == 58 );
	CHECK( b.nWithout == 72 );
	CHECK( std::string( b[ dp::Id::Draw ].szText ) == "for 2 effects, the HUD and more" );
	CHECK( std::string( b[ dp::Id::HeadStart ].szText ) == "begins early, to be ready in time" );
	CHECK( std::string( b.aSavings[ 0 ].szWhy ) == "starts drawing as late as possible" );
	CHECK( std::string( b.aSavings[ 1 ].szWhy ) == "Frame generation sets the timing itself" );
	CHECK( b.aSavings[ 1 ].eNumber == dp::Saving::Number::Nothing );
	// Wake-up switched off in the menu: 7.2 now, "would save 1.4".
	const dp::Breakdown off = dp::Explain( s, { false, true } );
	CHECK( off.bWorkedOut );
	CHECK( off.nTotal == 72 );
	CHECK( off.nWithout == 72 );
	CHECK( off[ dp::Id::HeadStart ].flMs == Approx( 2.8 ) );
	CHECK( off.aSavings[ 0 ].nTenths == 14 );
	CHECK_FALSE( off.aSavings[ 0 ].bOn );
}

TEST_CASE( "delay savings: late pictures count as waiting and hide the wake-up's number", "[delay_savings]" )
{
	dp::Profiler P;
	FrameFacts f = Facts();
	f.bTearing = false;
	for ( int i = 0; i < 20; i++ )
	{
		dp::Paint p;
		const uint64_t ulAt = kT0 + i * 60 * kMs;
		p.facts = f;
		p.facts.ulWake = ulAt;
		p.facts.ulTarget = ulAt + f.ulLead;
		p.ulReady = ulAt - 2 * kMs;
		p.ulStart = ulAt;
		p.ulEnd = ulAt + 500'000;
		P.Note( p );
		P.Host( p.ulEnd, p.facts.ulTarget + ( i % 2 ? k144 : 0 ), p.facts.ulTarget, k144, Shown::OnRefresh );
	}
	const dp::Snapshot s = P.Read();
	CHECK( s.flLateShare == Approx( 0.5 ).margin( 0.05 ) );
	CHECK( s.flHost == Approx( 0.0 ).margin( 1e-6 ) );
	CHECK( s.flWait == Approx( 2.0 + 6.944 * s.flLateShare ).margin( 0.01 ) );
	const dp::Breakdown b = dp::Explain( s );
	CHECK( b.aSavings[ 0 ].eNumber == dp::Saving::Number::WordsOnly );
	CHECK( b.aSavings[ 0 ].flMs == 0 );
	CHECK( std::string( b.aSavings[ 0 ].szWhy ).find( "a refresh late, try it off" ) != std::string::npos );
	CHECK( b.flWithout == Approx( b.flTotal ) );
}

TEST_CASE( "delay savings: a host that shows pictures at once has no head start", "[delay_savings]" )
{
	dp::Profiler P;
	dp::Paint p;
	p.facts = Facts();
	p.ulReady = kT0 - 2 * kMs;
	p.ulStart = kT0;
	p.ulEnd = kT0 + 500'000;
	P.Host( p.ulEnd - 10 * kMs, p.ulEnd - 9 * kMs, p.facts.ulTarget, k144, Shown::AtOnce );
	P.Note( p );
	const dp::Breakdown b = dp::Explain( P.Read() );
	CHECK( b[ dp::Id::HeadStart ].flMs == 0 );
	CHECK( b.aSavings[ 0 ].flMs == 0 );
	CHECK( b.aSavings[ 0 ].eWhy == Why::AtOnce );
	CHECK( b.flTotal == Approx( 2.5 ) );
}

TEST_CASE( "delay savings: a host that shows at once is not one that says nothing", "[delay_savings]" )
{
	CHECK( ShownAs( true, true, true ) == Shown::OnRefresh );
	CHECK( ShownAs( true, false, true ) == Shown::OnRefresh );
	CHECK( ShownAs( false, true, true ) == Shown::AtOnce );     // a torn picture on a real screen
	CHECK( ShownAs( true, true, false ) == Shown::AtOnce );     // the host's own VRR
	CHECK( ShownAs( false, false, true ) == Shown::Unknown );   // headless: no flag at all
	CHECK( ShownAs( false, false, false ) == Shown::Unknown );

	const char *const pszSilent = Text( Why::HostSilent );
	for ( Cause eCause : { Cause::Tick, Cause::Arrival } )
		for ( int nHost = 0; nHost < 4; nHost++ )   // the three kinds, and no report ever
		{
			dp::Profiler P;
			for ( int i = 0; i < 3; i++ )
			{
				const uint64_t ulAt = kT0 + i * 600 * kMs;
				dp::Paint p;
				p.facts = Facts( eCause );
				p.facts.ulWake = ulAt;
				p.facts.ulTarget = eCause == Cause::Tick ? ulAt + p.facts.ulLead : 0;
				p.bOnArrival = eCause == Cause::Arrival;
				p.ulReady = ulAt - 2 * kMs;
				p.ulStart = ulAt;
				p.ulEnd = ulAt + 500'000;
				if ( nHost < 3 )
					P.Host( p.ulEnd, p.ulEnd + 2 * kMs, p.facts.ulTarget, k144, Shown( nHost ) );
				P.Note( p );
			}
			const dp::Breakdown b = dp::Explain( P.Read() );
			const std::string sWake = b.aSavings[ 0 ].szWhy, sWait = b[ dp::Id::Wait ].szText;
			const Shown eShown = nHost < 3 ? Shown( nHost ) : Shown::Unknown;
			INFO( sWake << " / " << sWait );
			CheckSums( b );
			if ( eCause == Cause::Arrival )
			{
				CHECK( sWait == "hardly any, it goes out at once" );
				CHECK( sWake == Text( eShown == Shown::AtOnce ? Why::AtOnce : Why::OnArrival ) );
				continue;
			}
			switch ( eShown )
			{
				case Shown::Unknown:
					CHECK( sWake == pszSilent );
					CHECK( sWait == pszSilent );
					CHECK( b.aSavings[ 0 ].eNumber == dp::Saving::Number::Unknown );
					CHECK( std::string( dp::Explain( P.Read(), { false, true } ).aSavings[ 0 ].szWhy ) == pszSilent );
					CHECK( b[ dp::Id::HeadStart ].flMs == Approx( 1.0 ) );   // ours, whatever the host does
					break;
				case Shown::AtOnce:
					CHECK( sWake == Text( Why::AtOnce ) );
					CHECK( sWait == "until the next refresh, then it shows at once" );
					CHECK( b.aSavings[ 0 ].eNumber == dp::Saving::Number::Nothing );
					break;
				case Shown::OnRefresh:
					CHECK( sWake == Text( Why::LateStart ) );
					CHECK( sWait == "until its next refresh" );
					CHECK( b.aSavings[ 0 ].eNumber == dp::Saving::Number::Saves );
					break;
			}
		}
}

// ---- frame generation's hold ----------------------------------------------------
TEST_CASE( "delay savings: the live hold is smooth, printed calmly, and says when it is old", "[delay_savings]" )
{
	using L = dp::LiveHold;
	L h;
	CHECK( h.Update( kT0, false, true, 9, 8 ).eState == L::State::Off );
	CHECK( h.Update( kT0, true, false, 9, -1 ).eState == L::State::Off );
	L::Out o = h.Update( kT0, true, false, 9, 8 );   // only the menu paused it
	CHECK( ( o.eState == L::State::LastPlay && o.flShown == 8 ) );
	o = h.Update( kT0, true, true, 10, 8 );
	CHECK( ( o.eState == L::State::Live && o.flMs == 10 ) );
	int nChanges = 0;
	double flLast = o.flShown;
	for ( int i = 1; i <= 100; i++ )   // a step to 20, one second at 100 fps
	{
		o = h.Update( kT0 + i * 10 * kMs, true, true, 20, 8 );
		nChanges += o.flShown != flLast;
		flLast = o.flShown;
		if ( i == 70 )
			CHECK( o.flMs == Approx( 20 - 10 / 2.71828 ).margin( 0.05 ) );
	}
	CHECK( nChanges == 4 );
}
