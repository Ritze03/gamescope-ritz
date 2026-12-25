// HudPreview.h -- the HUD exactly as it is configured right now, for the menu's picture of it
// (PaneGame.cpp): the HUD's own measuring, placing and drawing code. In FpsDisplay.cpp; see
// superdoc/features/hud-styles.md. All sizes and places are output pixels.
#pragma once

#include "UI/Controls.h"

namespace gamescope::overlay
{
	struct HudPlace { int nVert = 0, nHoriz = 2, nMarginX = 0, nMarginY = 0; };   // 0..2: top/left, middle, bottom/right

	ImVec2   HudPreview_Size();
	ImVec2   HudPreview_At( const HudPlace &at, ImVec2 vScreen );   // its top left on a screen that large
	HudPlace HudPreview_Place();
	void     HudPreview_SetPlace( const HudPlace &at );
	int      HudPreview_Fps();                // the number it compares with "Hide above"
	bool     HudPreview_Live();               // false: a test shows a made-up rate

	// Draws it with its top left at `at`, flScale times its size. bStutter: as in a lag spike.
	// Inverted text is drawn white: the caller chooses the blending.
	void     HudPreview_Draw( ImDrawList *pDl, ImVec2 at, float flScale, float flAlpha, bool bStutter );
	// Only the HUD, flScale times as large as in the game, its top left at vAt; nStyle -1 is the
	// style that is set, bGrey for a HUD that is off. Returns its size at scale 1. flAlpha 0 only measures.
	ImVec2 HudPreview_At( ImDrawList *pDrawList, ImVec2 vAt, float flScale, int nStyle, float flAlpha, bool bGrey = false );
}
