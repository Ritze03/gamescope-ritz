#pragma once

// ForceQuit.h -- the `force_quit` keybind action (2026-12-15): hold its chord
// (Ctrl+Alt+Shift+Q by default) for two seconds and the hosted game, never
// gamescope, is closed. See superdoc/features/force-quit.md.

#include <cstdint>
#include <sys/types.h>

namespace gamescope
{
	namespace forcequit
	{
		constexpr uint64_t kHoldMs  = 2000;   // how long the chord must stay down
		constexpr uint64_t kGraceMs = 1500;   // SIGTERM -> SIGKILL

		// The hold decision, free of clocks and threads so a test can drive it
		// with plain milliseconds. Press() arms it, Release() disarms it, and
		// Poll() is true exactly once per press, once kHoldMs have passed with
		// the chord still down.
		struct HoldGate
		{
			bool     bDown = false;
			bool     bFired = false;
			uint64_t ulPressMs = 0;

			void Press( uint64_t ulNowMs )
			{
				if ( bDown ) return;   // key repeat / a second device
				bDown = true; bFired = false; ulPressMs = ulNowMs;
			}
			void Release() { bDown = false; }
			bool Poll( uint64_t ulNowMs )
			{
				if ( !bDown || bFired || ulNowMs - ulPressMs < kHoldMs )
					return false;
				bFired = true;
				return true;
			}
		};
	}

	// The pid gamescope launched the game under (the reaper wrapper). Set once at launch.
	void ForceQuit_SetGamePid( pid_t nPid );

	// Shows the toast a fired force quit asked for. steamcompmgr thread, once per paint.
	void ForceQuit_Tick();

	// The chord went down (true) or came apart (false). wlserver thread; cheap.
	void ForceQuit_OnChord( bool bDown );
}
