// The "loaded" moment: gamescope-ritz is up and says how to open its settings
// (superdoc/features/notifications.md). SettingsOverlay.cpp owns WHEN (once per launch, after the
// warm-up, only with overlay.startup_announce_enabled); a painter owns HOW LONG and WHAT IT LOOKS LIKE.
#pragma once

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace gamescope
{
	// One frame of the timeline. The progress values are linear, 0..1; the painter
	// eases them. All three are 1/1/0 in between: in, then hold, then out.
	struct LoadedEvent
	{
		float  flSeconds = 0.0f;   // since the start
		float  flIn      = 0.0f;   // entrance
		float  flHold    = 0.0f;   // the time in the middle
		float  flOut     = 0.0f;   // exit
		bool   bMove     = true;   // false = nothing may travel or grow (Animations: Reduced, Off)
		float  flScale   = 1.0f;   // the automatic factor from the output size
		ImVec2 vScreen;            // output size, pixels
		const char *pszHotkey = "";   // the live chord that opens the settings
	};

	struct LoadedPainter
	{
		// Seconds at Animations: Full. Reduced and Off shorten in and out by
		// themselves (ui::MotionDuration()); the hold stays, it is reading time.
		float flIn = 0.0f, flHold = 0.0f, flOut = 0.0f;
		void ( *Paint )( ImDrawList *pDrawList, const LoadedEvent &ev ) = nullptr;
		// Draws every (font, size) Paint() uses once, unseen, before the launch:
		// a glyph that is baked later costs a hitch in the middle of the animation.
		void ( *WarmGlyphs )( ImDrawList *pDrawList, const LoadedEvent &ev ) = nullptr;
	};

	// The painter for the Animations setting of now: Full has a longer timeline than the other two.
	const LoadedPainter &GetLoadedPainter();

	// Tests and screenshots, `gamescopectl overlay_e2_loaded "<ms>|play|off"`: the animation stands
	// still at a time (ms, -1 = it does not), or runs once more.
	int  LoadedEvent_FrozenMs();
	bool LoadedEvent_TakeReplay();

	// True while the icon stands in the middle of the screen: the crosshair stays away.
	bool LoadedEvent_CoversMiddle();
	void LoadedEvent_Over();
	bool LoadedEvent_Running();   // it is in the picture, at any strength

	// The program's icon from its shapes (icon.svg): q px wide, on a square with its corner at pos. The
	// two strengths are for the frame and for the block in it.
	void DrawProgramIcon( ImDrawList *pDrawList, ImVec2 pos, float q, float flFrame, float flBlock );

	// 0 before a, 1 after b, at rest at both ends. Every movement of the animation is made of it, so
	// nothing starts or stops hard and a dropped frame changes nothing.
	inline float LoadedStep( float t, float a, float b )
	{
		const float x = std::clamp( ( t - a ) / ( b - a ), 0.0f, 1.0f );
		return x * x * x * ( x * ( 6.0f * x - 15.0f ) + 10.0f );
	}

	// The icon's screen as a window onto the game: its outline, and how blurred the game is around it
	// and how clear inside. Drawn and masked (rendervulkan.hpp, BlurWindow_t) from the same numbers.
	struct LoadedWindow
	{
		float  flBlur  = 0.0f;   // outside, 0..1 of the menu's blur
		float  flClear = 0.0f;   // inside, 0 = as blurred as outside, 1 = the game itself
		float  flOpen  = 0.0f;   // how far it has grown
		ImVec2 a, b;
		float  flRound = 0.0f, flLine = 0.0f;
		bool   bWhole  = false;  // nothing of the screen is outside any more
	};

	// Animations: Full, at ms. k: the size of everything, vIcon and q: where the icon is and its width.
	inline LoadedWindow LoadedWindowAt( float ms, ImVec2 vScreen, float k, ImVec2 vIcon, float q )
	{
		LoadedWindow win;
		// Clear just before it visibly grows: the first of its movement is less than a pixel.
		win.flClear = LoadedStep( ms, 3200.0f, 3340.0f );
		win.flOpen  = LoadedStep( ms, 3260.0f, 4100.0f );
		const float o = win.flOpen, u = q / 304.0f, M = 24.0f * k, fx0 = vIcon.x + 16.0f * u, fy0 = vIcon.y + 56.0f * u, fw0 = 272.0f * u, fh0 = 192.0f * u;
		const auto Lerp = []( float v, float z, float t ) { return v + ( z - v ) * t; };
		const auto Grow = [ & ]( float v, float z ) { return std::exp( Lerp( std::log( v ), std::log( z ), o ) ); };   // even to the eye
		const float w = Grow( fw0, vScreen.x + 2.0f * M ), h = Grow( fh0, vScreen.y + 2.0f * M );
		const float v = std::clamp( ( w - fw0 ) / ( vScreen.x + 2.0f * M - fw0 ), 0.0f, 1.0f ), vh = std::clamp( ( h - fh0 ) / ( vScreen.y + 2.0f * M - fh0 ), 0.0f, 1.0f );
		win.a = ImVec2( Lerp( fx0, -M, v ), Lerp( fy0, -M, vh ) );
		win.b = ImVec2( win.a.x + w, win.a.y + h );
		win.flRound = Lerp( 40.0f * u, 18.0f * k, v );
		win.flLine  = Lerp( 32.0f * u, 3.0f * k, std::min( 1.0f, o * 1.6f ) );
		// The part of a corner that the rounding takes away: ( 1 - 1/sqrt 2 ) of the radius each way.
		const float flIn = 0.3f * win.flRound + 0.5f;
		win.bWhole = win.a.x + flIn <= 0.0f && win.a.y + flIn <= 0.0f && win.b.x - flIn >= vScreen.x && win.b.y - flIn >= vScreen.y;
		win.flBlur = win.bWhole ? 0.0f : LoadedStep( ms, 0.0f, 420.0f );
		return win;
	}

	// The one of the frame that was painted last.
	const LoadedWindow &LoadedEvent_Window();

	// Fills the three progress values for `flSeconds`; false once it is over.
	inline bool LoadedEventAt( float flSeconds, float flIn, float flHold, float flOut, LoadedEvent *pEv )
	{
		auto Part = []( float t, float flLength ) { return flLength > 0.0f ? std::clamp( t / flLength, 0.0f, 1.0f ) : ( t >= 0.0f ? 1.0f : 0.0f ); };
		if ( flSeconds < 0.0f || flSeconds >= flIn + flHold + flOut )
			return false;
		pEv->flSeconds = flSeconds;
		pEv->flIn   = Part( flSeconds, flIn );
		pEv->flHold = Part( flSeconds - flIn, flHold );
		pEv->flOut  = Part( flSeconds - flIn - flHold, flOut );
		return true;
	}
}
