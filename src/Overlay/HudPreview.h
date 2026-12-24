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
}
