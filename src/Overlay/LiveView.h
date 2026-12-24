// LiveView.h -- the running game as a picture inside the menu (superdoc/ui/THEME-API.md).
//
// The game's own frame: no menu, no blur, no darkening, before the scaling to the screen, and
// both without and with the Shaders effects. Ten pictures a second at most, a few frames old,
// and only while one of the calls below is made every frame; nothing waits for the GPU.
// Not available for HDR games: then the calls draw the reason instead.
//
// Whole: the frame averaged down to at most 640 x 400. Crop: up to 640 x 400 game pixels around
// flCenterX/Y (0..1), one to one; draw it at that size to judge sharpness.
#pragma once

#include "imgui.h"
#include "imgui_internal.h"   // ImRect

namespace gamescope::overlay
{
	enum class LiveSource { Whole, Crop };

	struct LivePicture
	{
		bool         bReady = false;        // false: show pszReason
		const char  *pszReason = "";
		ImTextureRef texBefore, texAfter;   // for ImDrawList::AddImage; the same with no effect on
		ImVec2       uvMax;                 // the picture's bottom right in both; the top left is 0,0
		int          nWidth = 0, nHeight = 0;   // picture pixels
		int          nGameWidth = 0, nGameHeight = 0;
		bool         bEffects = false;      // an effect is on, before and after differ
	};

	// For a painter of its own. Call it every frame the picture is shown.
	const LivePicture &LiveView_Get( LiveSource eSource, float flCenterX = 0.5f, float flCenterY = 0.5f );

	// Ready-made: the whole frame fitted into rc (bars where the shapes differ), left of
	// flSplit (0..1) without the effects and right of it with them; 0 = all with, 1 = all without.
	// Crop is drawn in real pixels, centred, cut to rc. Returns where the picture is.
	ImRect LiveView_DrawCompare( const ImRect &rc, float flSplit, LiveSource eSource = LiveSource::Whole );

	// The frame builder: a picture is being shown, so frames are needed even in a still game.
	bool LiveView_WantsFrame();
}
