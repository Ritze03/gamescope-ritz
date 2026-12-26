#pragma once

// ForceQuit.h -- the `force_quit` keybind action (2026-12-15): hold its chord
// (Ctrl+Alt+Shift+Q by default) and the hosted game, never gamescope, is closed:
// half a second of nothing, then a message whose line fills for three seconds. See superdoc/features/force-quit.md.

#include <algorithm>
#include <cstdint>
#include <sys/types.h>

namespace gamescope
{
	namespace forcequit
	{
		constexpr double kQuietMs = 500.0;    // nothing is said yet: a slip of the hand
		constexpr double kFillMs  = 3000.0;   // the line of the message fills
		constexpr double kHoldMs  = kQuietMs + kFillMs;   // how long the chord must stay down
		constexpr double kFadeMs  = 160.0;    // the message comes and goes
		constexpr double kBackMs  = 200.0;    // let go early: the line runs back
		constexpr uint64_t kGraceMs = 1500;   // SIGTERM -> SIGKILL

		// What the message shows at one moment.
		struct Notice { float flShow = 0.0f, flFill = 0.0f; bool bFired = false; };

		// The hold decision, free of clocks and threads so a test can drive it
		// with plain milliseconds. Press() arms it, Release() disarms it, and
		// Poll() is true exactly once per press, once kHoldMs have passed with
		// the chord still down. At() is the message's line, out of the same
		// numbers: it is full at the very moment Poll() turns true.
		struct HoldGate
		{
			bool     bDown = false;
			bool     bFired = false;
			double   flPressMs = 0.0;
			Notice   left;               // as the message stood when it was let go
			double   flLeftMs = -1e9;

			void Press( double flNowMs )
			{
				if ( bDown ) return;   // key repeat / a second device
				if ( bFired ) { left = At( flNowMs ); flLeftMs = flNowMs - kBackMs; }
				bDown = true; bFired = false; flPressMs = flNowMs;
			}
			void Release( double flNowMs )
			{
				if ( bDown && !bFired ) { left = At( flNowMs ); flLeftMs = flNowMs; }
				bDown = false;
			}
			bool Poll( double flNowMs )
			{
				if ( !bDown || bFired || flNowMs - flPressMs < kHoldMs )
					return false;
				bFired = true;
				return true;
			}
			Notice At( double flNowMs ) const
			{
				const auto Part = []( double t, double flOf ) { return (float)std::clamp( t / flOf, 0.0, 1.0 ); };
				const double t = flNowMs - flPressMs - kQuietMs;
				if ( bFired )   // until the game was given its time to close
					return { 1.0f - Part( t - kFillMs - (double)kGraceMs, kFadeMs ), 1.0f, true };
				if ( bDown && t > 0.0 )
					return { Part( t, kFadeMs ), Part( t, kFillMs ), false };
				const double s = flNowMs - flLeftMs;
				return { left.flShow * ( 1.0f - Part( s - kBackMs, kFadeMs ) ), left.bFired ? 1.0f : left.flFill * ( 1.0f - Part( s, kBackMs ) ), left.bFired };
			}
		};
	}

	// The pid gamescope launched the game under (the reaper wrapper). Set once at launch.
	void ForceQuit_SetGamePid( pid_t nPid );

	// The message as it stands now (Notifications.cpp draws it); flShow 0 = none.
	forcequit::Notice ForceQuit_Notice();

	// The chord went down (true) or came apart (false). wlserver thread; cheap.
	void ForceQuit_OnChord( bool bDown );
}
