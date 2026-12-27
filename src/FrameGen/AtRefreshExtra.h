// Frame generation at the display refresh on a backend that can exceed it: which timer
// paces the output, and at what interval. Pure, so tests/test_framegen_pacing.cpp can
// pin it; the host (steamcompmgr.cpp FrameGen_*) supplies the numbers.
//
// The library's ExtraTimer() band stops at o < 0.98 tick, so Target "display refresh"
// (o == tick exactly) is driven by the vblank timer, where a paint that overruns its
// vblank (the game's GPU burst delays our queued composite) loses that output for good.
// A target above the refresh is driven by the extra timer and does not. Why this lives
// here and not in the library: the fix is a host choice of timer, the library's plan
// (o, delay, content time) is unchanged.
#pragma once

namespace fgatrefresh
{
	// o within this fraction of one tick counts as "at the refresh".
	constexpr double kBand = 0.02;
	// The time between two paints at the refresh, in refreshes. One picture per refresh (2026-12-27);
	// with the Legacy switch framegen.extra_pictures kOversupply, what everybody had from 2026-11-03
	// on: a little surplus, for a host that shows only the newest buffer per vblank. Why no longer
	// the default: on a variable-refresh screen the surplus beats against the refresh
	// (superdoc/features/frame-generation-pacing.md, "One picture per refresh").
	constexpr double kOversupply = 0.9;
	constexpr double Pace( bool bExtraPictures ) { return bExtraPictures ? kOversupply : 1.0; }

	inline bool AtRefresh( double flOutMs, double flTickMs )
	{
		return flOutMs > 0.0 && flOutMs >= flTickMs * ( 1.0 - kBand ) && flOutMs <= flTickMs * ( 1.0 + kBand );
	}

	// Should the extra timer drive this output? bCanExceed: the backend can show a present
	// between vblanks; bPause: the cap at the refresh is on (Pause at refresh rate).
	inline bool UseExtraTimer( bool bCanExceed, bool bPause, double flOutMs, double flTickMs )
	{
		return bCanExceed && !bPause && AtRefresh( flOutMs, flTickMs );
	}

	// Can Pace() count with these settings at all? With a target it has to be the refresh (0 is). A fixed
	// multiplier (pass 0) may land on it whatever it is. bPause: as in fghost::Config, never set with a target.
	inline bool PaceCounts( int nTargetFps, bool bPause, double flTickMs )
	{
		return !bPause && ( nTargetFps <= 0 || AtRefresh( 1000.0 / nTargetFps, flTickMs ) );
	}

	// The interval the extra timer ticks at for plan interval flOutMs.
	inline double TimerIntervalMs( double flOutMs, double flTickMs, bool bExtraPictures )
	{
		return flOutMs >= flTickMs * ( 1.0 - kBand ) ? flTickMs * Pace( bExtraPictures ) : flOutMs;
	}
}
