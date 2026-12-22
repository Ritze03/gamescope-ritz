#pragma once

// The Frame limiter's pacing rules, shared by the compositor and the WSI layer. Pure, so
// tests/test_limiter_pace.cpp can pin them. See superdoc/features/frame-limiter.md.

#include <cstdint>

namespace limiterpace
{
	// Does the WSI layer pace the game (true), or does the compositor hold its commits to
	// the vblank grid? On the grid a limit is locked to the display, but the game renders
	// ahead until its swapchain is full and those frames wait in line (+100 ms at 40 on
	// 280 Hz). So with Low-latency output on, every limit below the refresh goes to the
	// layer's timer, which holds the game before its next frame. With it off, only what
	// the grid cannot do: on it, 120 on 280 Hz is really 140, and a game freed at a paint
	// lands its GPU burst on the next one. A limit equal to the refresh needs the grid's
	// phase lock (Auto V-Sync). nTargetFps is the limit already clamped to the refresh.
	inline bool LayerPaces( bool bVRR, bool bFrameGen, bool bLowLatency, int nRefreshHz, int nTargetFps )
	{
		return bVRR || bFrameGen || ( bLowLatency && nTargetFps < nRefreshHz ) || nRefreshHz % nTargetFps != 0;
	}

	// The end of the next frame's slot. Absolute, so the rate is exact and a late frame
	// does not lower it (the next one is simply not held as long); a game more than a
	// slot behind starts a new schedule rather than rushing to catch up.
	inline uint64_t NextDeadline( uint64_t ulPrevDeadline, uint64_t ulNow, uint32_t uFps )
	{
		const uint64_t ulInterval = 1'000'000'000ull / uFps;
		const uint64_t ulDeadline = ulPrevDeadline + ulInterval;
		return ulDeadline + ulInterval < ulNow ? ulNow : ulDeadline;
	}
}
