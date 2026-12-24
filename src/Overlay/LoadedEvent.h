// The "loaded" moment: gamescope-ritz is up and says how to open its settings
// (2026-12-24, superdoc/features/notifications.md). SettingsOverlay.cpp owns WHEN
// (once per launch, after the warm-up, only with overlay.startup_announce_enabled);
// a painter owns HOW LONG and WHAT IT LOOKS LIKE. A theme replaces the painter.
#pragma once

#include "imgui.h"

#include <algorithm>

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
		void ( *WarmGlyphs )( ImDrawList *pDrawList, float flWrapWidth, float flScale ) = nullptr;
	};

	// THE ONE FUNCTION A THEME REPLACES. Today's toast is the default.
	const LoadedPainter &GetLoadedPainter();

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
