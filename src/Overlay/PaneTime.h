// PaneTime.h -- rates and times the pictures about frames share (PaneFrames, PaneTiming,
// PaneDelay). Everything here is measured or says that it is not.
#pragma once

#include "DelayLive.h"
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
	Free FreeRunning();

	// Frame generation's numbers, for its page, its card and its pictures (PaneFrames.cpp): counted
	// and measured while it works, else worked out from the settings and a measured table. All of
	// them move like the HUD's number in its Smoothing mode (fpsmath::SmoothNumber).
	struct FrameGenView
	{
		float flGame = 60.0f, flOut = 60.0f;   // frames of the game, and pictures on the screen, a second
		float flRatio = 1.0f;                  // the one to the other, standing still while the rates only wobble
		float flPace = 1.0f;                   // refreshes from picture to picture at the refresh; under 1 with Extra pictures
		float flCost = 0.0f;                   // ms of the graphics card for one frame of the game
		bool  bMeasured = false;               // a game runs; else its rate is an example
		bool  bLive = false;                   // it makes frames right now, flOut is counted
		bool  bIdle = false;                   // it is on, but the game is fast enough alone and nothing is made
		bool  bCostMeasured = false;           // flCost is this graphics card's
		bool  bNoFigure = false;               // not measured here and no stored figure for these settings
		bool  bGliding = false;
	};
	FrameGenView FrameGenNow();
	// What it holds back (delayprofile::HoldNow(), which says when there is no number), smoothed the
	// same way. flTo: where it glides to. Only from the thread that draws the menu.
	struct HeldView { delayprofile::LiveHold::State eState = delayprofile::LiveHold::State::Off; float flMs = 0.0f, flTo = 0.0f; };
	HeldView HeldNow();
	// What a Priority leads to with a steady game at these rates.
	float SteadyHoldMs( bool bSmoothness );

	// What Frame generation adds to the delay with a Pacing: the number of the Delay profiler, General
	// and the top bar while that Pacing is at work, worked out from it for the other one. The one
	// number for the Frame generation page. (PaneDelay.cpp)
	struct FrameGenAdded { float flMs = 0.0f; bool bMeasured = false, bAsPlayed = false; };   // bAsPlayed: from before this menu paused it
	FrameGenAdded FrameGenAdds( bool bSmoothness );

	// Sets a row as a click on it would (its limits and locks hold).
	void SetRow( const char *pszId, int nValue );
}
