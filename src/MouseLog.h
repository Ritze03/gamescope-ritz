#pragma once

// MouseLog.h -- the `ritz_mouse_log` troubleshooting aid (superdoc/features/mouse-motion-log.md):
// one text line per relative mouse motion sent to the game, per real game frame received and per
// paint, on one clock (CLOCK_MONOTONIC ns), to a file, so a recording can be checked offline
// for how well mouse motion predicts the camera.
//
// OFF COST: every hook is `if ( mouselog::On() ) ...`, one relaxed atomic load. Nothing else.
// THREADS: the console command starts or stops the file itself (Start/Stop, on the console thread), under the mutex; the Log* calls take the same mutex
// (input thread writes `m`, steamcompmgr writes `f` and `p`).
//
// The formatting and the argument parsing are inline here and unit tested
// (tests/test_mouse_log.cpp); the file handling is MouseLog.cpp.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace mouselog
{
	constexpr int kDefaultSeconds = 60;
	constexpr int kMaxSeconds = 3600;

	extern std::atomic<bool> g_bOn;
	inline bool On() { return g_bOn.load( std::memory_order_relaxed ); }

	// `ritz_mouse_log [seconds]`: none = 60, 0 = stop, 1..3600 = that long.
	struct Arg { bool ok = false; int seconds = kDefaultSeconds; std::string error; };

	inline Arg ParseSeconds( std::string_view sArg, bool bHas )
	{
		Arg r;
		if ( !bHas )
		{
			r.ok = true;
			return r;
		}
		if ( sArg.empty() || sArg.size() > 6 )
		{
			r.error = "ritz_mouse_log: the argument must be a whole number of seconds, 1..3600, or 0 to stop";
			return r;
		}
		int n = 0;
		for ( char c : sArg )
		{
			if ( c < '0' || c > '9' )
			{
				r.error = "ritz_mouse_log: the argument must be a whole number of seconds, 1..3600, or 0 to stop";
				return r;
			}
			n = n * 10 + ( c - '0' );
		}
		if ( n > kMaxSeconds )
		{
			r.error = "ritz_mouse_log: at most 3600 seconds";
			return r;
		}
		r.ok = true;
		r.seconds = n;
		return r;
	}

	// The three record kinds. Each returns the length written (snprintf's), newline included.
	inline int FormatMotion( char *pBuf, size_t cb, uint64_t ulNs, double flInDx, double flInDy, double flOutDx, double flOutDy,
		bool bLocked, bool bCursorImage, uint64_t ulHwTimeUs )
	{
		return snprintf( pBuf, cb, "m %llu %.6f %.6f %.6f %.6f %d %d %llu\n", (unsigned long long)ulNs, flInDx, flInDy, flOutDx, flOutDy,
			bLocked ? 1 : 0, bCursorImage ? 1 : 0, (unsigned long long)ulHwTimeUs );
	}
	inline int FormatFrame( char *pBuf, size_t cb, uint64_t ulArrivalNs, uint64_t ulCommitId, uint64_t ulReceivedNs )
	{
		return snprintf( pBuf, cb, "f %llu %llu %llu\n", (unsigned long long)ulArrivalNs, (unsigned long long)ulCommitId, (unsigned long long)ulReceivedNs );
	}
	inline int FormatPaint( char *pBuf, size_t cb, uint64_t ulNs, uint64_t ulCommitId, uint64_t ulPresentTargetNs )
	{
		return snprintf( pBuf, cb, "p %llu %llu %llu\n", (unsigned long long)ulNs, (unsigned long long)ulCommitId, (unsigned long long)ulPresentTargetNs );
	}

	// The hooks. Call only after On() is true (they re-check under the lock anyway).
	void LogMotion( uint64_t ulNs, double flInDx, double flInDy, double flOutDx, double flOutDy, bool bLocked, bool bCursorImage, uint64_t ulHwTimeUs );
	void LogFrame( uint64_t ulArrivalNs, uint64_t ulCommitId, uint64_t ulReceivedNs );
	void LogPaint( uint64_t ulNs, uint64_t ulCommitId, uint64_t ulPresentTargetNs );
}
