// PaneFx.h -- drawing a picture's image or text through an effect of our own (shaders/pane_fx.h): the
// inverted HUD text, the zoom's sharpening, the upscaling filters, a picture without colour and
// a see-through crosshair, in the menu's own pass.
//
//     const bool bFx = panefx::Begin( pDl, panefx::Fx::Unsharp );
//     ... AddImage with the parameters in its colour if bFx, a plain one else ...
//     if ( bFx ) panefx::End( pDl );
//
// Their shader is made on a thread the first time one is wanted; until then Begin() says false.
#pragma once

#include "imgui.h"

namespace gamescope::panefx
{
	// In the order of pane_fx.h's modes.
	enum class Fx { Invert, Unsharp, Nearest, Linear, Pixel, Fsr, Nis, Grey, Blend, Count };

	bool Begin( ImDrawList *pDl, Fx eFx );
	void End( ImDrawList *pDl );

	// The colour for the filters. flRawSharpness: 0 (most) .. 1. bHalve: make the game half as large
	// first. flTimes: how much it is enlarged on the screen, 1..8.
	ImU32 FilterParams( float flRawSharpness, bool bHalve, float flTimes );
}
