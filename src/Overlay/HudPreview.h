// HudPreview.h -- the Inspector's picture of the HUD as it is configured right now:
// the HUD's own drawing code over a half dark, half bright ground. In FpsDisplay.cpp;
// see superdoc/features/hud-styles.md.
#pragma once

#include "UI/Controls.h"

namespace gamescope::overlay
{
	// The block's height; depends on the style only, so rows below it do not move
	// while a slider is dragged.
	float HudPreview_Height();
	void HudPreview_Draw( const ImRect &rcBlock );
	// Only the HUD, flScale times as large as in the game, its top left at vAt; nStyle -1 is the
	// style that is set. Returns its size at scale 1. flAlpha 0 only measures.
	ImVec2 HudPreview_At( ImDrawList *pDrawList, ImVec2 vAt, float flScale, int nStyle, float flAlpha );
}
