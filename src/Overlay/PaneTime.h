// PaneTime.h -- rates and times the pictures about frames share (PaneFrames, PaneTiming,
// PaneDelay). Everything here is measured or says that it is not.
#pragma once

#include "Fonts.h"
#include "Palette.h"
#include "Pane.h"

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace gamescope::overlay::panetime
{
	using namespace gamescope::ui;

	inline std::string Fmt( const char *pszFormat, ... ) __attribute__(( format( printf, 1, 2 ) ));
	inline std::string Fmt( const char *pszFormat, ... )
	{
		char sz[ 256 ];
		va_list a;
		va_start( a, pszFormat );
		vsnprintf( sz, sizeof( sz ), pszFormat, a );
		va_end( a );
		return sz;
	}
	inline float Lerp( float a, float b, float t ) { return a + ( b - a ) * t; }
	inline std::string Ms( float fl ) { return Fmt( "%.1f ms", fl ); }

	float RefreshHz();      // the screen's, as the host granted it
	int   LimitFps();       // the limit that acts on the game: the user's, and Auto V-Sync's if lower; 0 = none

	// The game's rate: the median of its last frames in whole fps, read twice a second so that a
	// picture stands still. Nothing running: the limit or an example, and bMeasured is false.
	struct Rate
	{
		float flFps = 60.0f;
		bool  bMeasured = false;
		std::string Text() const { return Fmt( bMeasured ? "%.0f fps" : "e.g. %.0f fps", flFps ); }
	};
	Rate GameRate();

	// The game's frame times while nothing held it back: now, or the last time this session. A
	// limit hides them: then only that the game is slower than the limit can be seen.
	struct Free
	{
		std::vector<float> aMs;     // some successive frames, oldest first; empty: never seen
		float flMedian = 0.0f;      // 0: not known
		bool  bNow = false;         // no limit acts at this moment
	};
	const Free &FreeRunning();

	// Frame generation with today's settings: what it shows a second, and what one frame of the
	// game costs the graphics card by the measured table. (PaneFrames.cpp)
	// bIdle: it is on, but the game is fast enough alone and nothing is made.
	struct FrameGenView { float flOut = 60.0f, flCost = 0.0f; bool bMeasured = false, bIdle = false; };
	FrameGenView FrameGenNow();

	// Sets a row as a click on it would (its limits and locks hold).
	void SetRow( const char *pszId, int nValue );
}
