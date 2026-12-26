// What Low-latency wake-up and Low-latency output save on one new game frame, and what its
// delay is made of. Pure (every time comes in with the call), tests/test_delay_savings.cpp.
// The model, its limits and the bench check: superdoc/features/delay-profiler.md, "Savings".
//
// A saving is worked out, never measured: it is what the frame would have waited longer with
// the switch off (or shorter with it on), from stamps of the frame that was really painted.
// Nothing here may influence a paint.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace delaysave
{
	// What started the paint: the refresh timer, frame generation's own timer, or the frame's
	// arrival (tearing, VRR).
	enum class Cause : uint8_t { Tick, Extra, Arrival };
	// Does the host show pictures without waiting for a refresh?
	enum class Tears : uint8_t { Unknown, No, Yes };

	// Why a switch saves something, or nothing. One text each (Text()).
	enum class Why : uint8_t
	{
		NoData,         // nothing played yet
		// wake-up
		LateStart,      // saves: it starts drawing later
		DrawLong,       // 0: both leads are as long as the drawing needs
		SlowPicture,    // 0: after one slow picture the measured lead is wider for a while
		AtOnce,         // 0: the picture does not wait for a refresh
		LateHost,       // no number: too many pictures miss their refresh (text with the share)
		// output
		OnArrival,      // saves: painted when it arrived
		SamePass,       // saves: taken in the pass that imported it
		Limit,          // saves: an FPS limit without a queue (words only while it is on)
		NothingDrawn,   // 0: passed straight through, it goes out at once anyway
		NoTearing,      // 0: Allow tearing is off
		NotNested,      // 0: this output cannot tear a drawn picture
		OverlayUp,      // 0: an overlay window is up, which is never torn
		GameVsync,      // 0: the game asks for V-Sync
		HostWaits,      // 0: the host waits for its refresh
		HostSilent,     // the host's reports do not say whether it waits for a refresh
		HostUnknown,    // no number: whether the host tears is only known with the switch on
		// both
		Vrr,            // 0: VRR shows every frame as it comes
		FrameGen,       // 0: frame generation sets the timing
		Blur,           // 0: motion blur sets the timing
		Count,
	};

	// Words for the menu, from the approved design where it has them.
	constexpr const char *Text( Why e )
	{
		switch ( e )
		{
			case Why::LateStart:    return "starts drawing as late as possible";
			case Why::DrawLong:     return "drawing takes too long to start later";
			case Why::SlowPicture:  return "starts early for a moment, after a slow picture";
			case Why::AtOnce:       return "your screen shows pictures at once";
			case Why::LateHost:     return "many pictures reach the screen a refresh late";
			case Why::OnArrival:    return "pictures go out as soon as they are ready";
			case Why::SamePass:     return "new pictures are picked up at once";
			case Why::Limit:        return "keeps pictures from waiting in line at your FPS limit";
			case Why::NothingDrawn: return "nothing is drawn over the game";
			case Why::NoTearing:    return "only helps with Allow tearing on";
			case Why::NotNested:    return "only helps in a window on a Wayland desktop";
			case Why::OverlayUp:    return "an overlay is open over the game";
			case Why::GameVsync:    return "the game waits for the screen itself";
			case Why::HostWaits:    return "your screen only shows pictures at its refresh";
			case Why::HostSilent:   return "your desktop does not report when pictures show";
			case Why::HostUnknown:  return "unknown until switched on";
			case Why::Vrr:          return "Adaptive sync shows every picture as it comes";
			case Why::FrameGen:     return "Frame generation sets the timing itself";
			case Why::Blur:         return "Motion blur sets the timing itself";
			default:                return "play a moment first";
		}
	}

	// One painted new game frame: what the main loop knew when it decided the paint. Times in ns.
	struct FrameFacts
	{
		Cause eCause = Cause::Tick;
		bool bWakeOn = true, bOutputOn = true;   // the two switches during this paint
		bool bVrr = false;
		bool bFrameGen = false, bBlur = false;   // switched on (they pace the paints, generating or not)
		bool bGenerating = false;                // frame generation chose the moment this picture shows
		bool bWasComposited = false;             // the last paint was a full composite: what the paint path is decided by
		bool bTearing = false;                   // Allow tearing on, and the backend can
		bool bNested = false;                    // nested Wayland
		bool bAsyncGame = false;                 // the game does not ask for V-Sync
		bool bOverlayUp = false;
		Tears eTears = Tears::Unknown;
		bool bTorn = false;                      // sent as a tearing flip by a backend that shows it at once (DRM)
		bool bHeld = false;                      // released one per tick (V-Sync, or an FPS limit on the grid)
		bool bLimitFreed = false;                // the FPS limit is paced in the game only because output is on
		bool bLimitQueues = false;               // ... and would be, but output is off
		bool bReady = false;                     // finished when it was imported ...
		bool bReadySamePass = false;             // ... by the main-loop pass that paints it now
		bool bReadyInTick = false;               // ... by a pass the refresh timer woke
		uint64_t ulReceived = 0;                 // imported
		uint64_t ulNewest = 0;                   // the painted frame itself finished (Paint::ulReady may be a mean)
		uint64_t ulWake = 0;                     // Tick: when the timer was to wake
		uint64_t ulTarget = 0;                   // Tick: the refresh it aims at, 0 = none
		uint64_t ulNextWake = 0;                 // the timer's next wake-up, armed at the paint; 0 = none
		uint64_t ulNextPass = 0;                 // Arrival: when the loop woke again after sleeping, 0 = it did not sleep
		uint64_t ulRefresh = 0;                  // one refresh
		uint64_t ulLead = 0, ulOtherLead = 0;    // Tick: the lead in use, and with wake-up the other way
	};

	// How the host says it showed a picture (the kind flags of `presented`). A real screen always
	// reports its hardware: with the VSYNC flag it waited for a refresh, without it the picture
	// went out at once. No hardware flag at all, as from a headless host, says nothing.
	enum class Shown : uint8_t { Unknown, AtOnce, OnRefresh };
	constexpr Shown ShownAs( bool bVsyncFlag, bool bHardwareFlag, bool bFixedRefresh )
	{
		return bVsyncFlag && bFixedRefresh ? Shown::OnRefresh : bVsyncFlag || bHardwareFlag ? Shown::AtOnce : Shown::Unknown;
	}

	constexpr double Ms( uint64_t ulNs ) { return double( ulNs ) / 1e6; }
	constexpr uint64_t Since( uint64_t ulFrom, uint64_t ulTo ) { return ulFrom && ulTo > ulFrom ? ulTo - ulFrom : 0; }
	constexpr double kShown = 0.05;   // less than this is shown as 0.0 ms: call it nothing

	struct Saved
	{
		// ms, positive = the switch being ON is the faster position. Wake-up keeps its sign.
		double flWake = 0, flOutput = 0;
		Why eWake = Why::NoData, eOutput = Why::NoData;
		bool bAtLeast = false;     // the output number is a lower bound
	};

	namespace detail
	{
		constexpr void Wake( const FrameFacts &f, Saved &s )
		{
			if ( f.bVrr )
				s.eWake = Why::Vrr;
			else if ( f.eCause == Cause::Extra )
				s.eWake = f.bFrameGen ? Why::FrameGen : Why::Blur;
			else if ( f.bGenerating )
				s.eWake = Why::FrameGen;   // the picture is made for its refresh, whenever drawing starts
			else if ( f.bTorn )
				s.eWake = Why::AtOnce;
			else if ( f.eCause == Cause::Arrival )
				s.eWake = Why::OnArrival;
			else
			{
				// Upstream's lead minus the measured one, whichever is in use. The saving is not in the
				// wait for the tick (half a refresh on average with any lead) but in the head start.
				const double fl = Ms( f.ulOtherLead ) - Ms( f.ulLead );
				s.flWake = f.bWakeOn ? fl : -fl;
				s.eWake = s.flWake >= kShown ? Why::LateStart : s.flWake <= -kShown ? Why::SlowPicture : Why::DrawLong;
			}
		}

		// Why painting on arrival does not come into it, or NoData if it does.
		constexpr Why NoArrival( const FrameFacts &f )
		{
			if ( f.bVrr )             return Why::Vrr;
			if ( f.bFrameGen )        return Why::FrameGen;
			if ( f.bBlur )            return Why::Blur;
			if ( !f.bWasComposited )  return Why::NothingDrawn;
			if ( !f.bTearing )        return Why::NoTearing;
			if ( !f.bNested )         return Why::NotNested;
			if ( f.bOverlayUp )       return Why::OverlayUp;
			if ( !f.bAsyncGame )      return Why::GameVsync;
			if ( f.eTears == Tears::Unknown ) return Why::HostUnknown;
			if ( f.eTears == Tears::No )      return Why::HostWaits;
			return Why::NoData;
		}

		constexpr void Take( Saved &s, double flMs, Why e, bool bAtLeast )
		{
			if ( flMs < kShown || flMs <= s.flOutput )
				return;
			s.flOutput = flMs;
			s.eOutput = e;
			s.bAtLeast = bAtLeast;
		}

		constexpr void OutputOn( const FrameFacts &f, uint64_t ulStart, Saved &s )
		{
			const Why eNo = NoArrival( f );
			// On, a host that has not proven to tear yet gets its frames on the tick, like one that does not.
			s.eOutput = f.bLimitFreed ? Why::Limit : eNo == Why::HostUnknown ? Why::HostWaits
				: eNo == Why::NoData ? Why::OnArrival : eNo;
			// Painted on arrival only because of the switch: otherwise it waits for the timer. "At
			// least": with the switch off the tearing hint goes as well.
			if ( f.eCause == Cause::Arrival && eNo == Why::NoData )
				Take( s, Ms( Since( ulStart, f.ulNextWake ) ), Why::OnArrival, true );
			// Taken in the pass that imported it: otherwise the next pass that paints takes it.
			if ( f.bReadySamePass && f.eCause == Cause::Tick )
				Take( s, Ms( f.ulRefresh ), Why::SamePass, false );
			else if ( f.bReadySamePass && f.eCause == Cause::Arrival && f.ulNextPass )
				Take( s, Ms( Since( ulStart, f.ulNextWake ? std::min( f.ulNextWake, f.ulNextPass ) : f.ulNextPass ) ), Why::SamePass, true );
		}

		constexpr void OutputOff( const FrameFacts &f, uint64_t ulReady, uint64_t ulStart, double flInLine, Saved &s )
		{
			const Why eNo = NoArrival( f );
			s.eOutput = eNo == Why::NoData ? Why::OnArrival : eNo;
			if ( f.eCause == Cause::Tick && eNo == Why::NoData )
				Take( s, Ms( Since( ulReady, ulStart ) ), Why::OnArrival, false );
			if ( f.bReady && !f.bReadySamePass && ( f.bReadyInTick || f.eCause == Cause::Arrival ) )
				Take( s, Ms( Since( f.ulReceived, ulStart ) ), Why::SamePass, false );
			if ( f.bLimitQueues )
				Take( s, flInLine, Why::Limit, true );   // the frames behind it wait in the game, unseen
			s.flOutput = std::min( s.flOutput, Ms( Since( ulReady, ulStart ) ) );   // it cannot save more than was waited
		}
	}

	// When the frames a paint stands for finished, on average. A game faster than the refresh
	// finishes several per paint and only the newest is shown: its wait alone would be half a
	// *game* frame, although what the player did waited half a refresh.
	struct ArrivalMean
	{
		uint64_t ulFirst = 0, ulLast = 0, ulSum = 0, ulCount = 0;   // ulSum: after ulFirst

		constexpr void Add( uint64_t ul )
		{
			// Nothing was painted for a while (or the clock stepped back): only from here on.
			if ( !ulCount || ul < ulLast || ul - ulFirst > 1'000'000'000ull )
				*this = { .ulFirst = ul };
			ulLast = ul;
			ulSum += ul - ulFirst;
			ulCount++;
		}
		// For a paint that shows the frame ulNewest; starts over.
		constexpr uint64_t Take( uint64_t ulNewest )
		{
			const uint64_t ul = ulCount && ulLast == ulNewest ? ulFirst + ulSum / ulCount : ulNewest;
			*this = {};
			return ul;
		}
	};

	// Of the wait before the paint, the whole refreshes a frame that is released one per tick
	// stood in line behind older ones (V-Sync, FPS limit); the rest is waiting for one refresh.
	constexpr double InLineMs( const FrameFacts &f )
	{
		if ( !f.bHeld || f.bVrr || f.eCause != Cause::Tick || !f.ulRefresh )
			return 0.0;
		// To the wake-up, not to the paint, and with some air: a frame that just missed a tick
		// waits a refresh and the loop's few microseconds, which is not a queue.
		const uint64_t ul = Since( f.ulNewest, f.ulWake ), ulAir = f.ulRefresh / 16;
		return ul > ulAir ? Ms( ( ul - ulAir ) / f.ulRefresh * f.ulRefresh ) : 0.0;
	}

	// ulReady: the frame finished (or the mean of all frames this paint stands for); ulStart: the paint began.
	constexpr Saved Of( const FrameFacts &f, uint64_t ulReady, uint64_t ulStart )
	{
		Saved s;
		detail::Wake( f, s );
		if ( f.bOutputOn )
			detail::OutputOn( f, ulStart, s );
		else
			detail::OutputOff( f, ulReady, ulStart, InLineMs( f ), s );
		return s;
	}

	// Drawn before the refresh it was meant for: the early start that was not needed. 0 where a
	// picture does not wait for a refresh.
	constexpr double HeadStartMs( const FrameFacts &f, uint64_t ulEnd )
	{
		return f.eCause == Cause::Tick && !f.bVrr && !f.bTorn ? Ms( Since( ulEnd, f.ulTarget ) ) : 0.0;
	}

	// The time from a commit to the host until it was shown, split. The head start before the
	// target is not in here: it is known without the host (HeadStartMs()).
	struct HostSplit
	{
		double flDesktop = 0;    // the host's own: also there without gamescope
		double flMissed = 0;     // whole refreshes the picture came too late for: ours
		double flRest = 0;       // kNextRefresh: the wait for the refresh, which every other picture has before its commit: ours
		bool bLate = false;
	};
	// A target that is none: painted on Frame generation's own timer, for whichever refresh comes next.
	constexpr uint64_t kNextRefresh = 1;
	// ulTarget: the refresh the paint aimed at, 0 = none (arrival, VRR). Shown at
	// once: there was no target to miss. Unknown: the head start counts, so it is not the
	// desktop's, but whether a refresh was missed is not known.
	constexpr HostSplit SplitHost( uint64_t ulCommit, uint64_t ulPresented, uint64_t ulTarget, uint64_t ulRefresh, Shown eShown )
	{
		HostSplit h;
		if ( ulTarget == kNextRefresh && ulRefresh && eShown == Shown::OnRefresh )
		{
			const uint64_t ul = Since( ulCommit, ulPresented ), ulRest = ul % ulRefresh;
			h.flRest = Ms( ul == ulRefresh ? ul : ulRest );
			h.flDesktop = Ms( ul ) - h.flRest;
			return h;
		}
		if ( eShown == Shown::AtOnce || ulTarget <= kNextRefresh || !ulRefresh )
		{
			h.flDesktop = Ms( Since( ulCommit, ulPresented ) );
			return h;
		}
		const uint64_t ulAfter = Since( std::max( ulTarget, ulCommit ), ulPresented );
		if ( eShown == Shown::OnRefresh && ulPresented > ulTarget && ulPresented - ulTarget > ulRefresh / 2 )
		{
			h.bLate = true;
			const uint64_t ulWhole = ( ulPresented - ulTarget + ulRefresh / 2 ) / ulRefresh * ulRefresh;
			h.flMissed = Ms( std::min( ulWhole, ulAfter ) );
		}
		h.flDesktop = Ms( ulAfter ) - h.flMissed;
		return h;
	}
}
