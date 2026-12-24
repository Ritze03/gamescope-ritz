// Pictures.h -- the ONE place that draws the pictures rows and areas declare
// (ui::PictureKind in UI/Registry.h; the list with data and sizes: superdoc/ui/THEME-API.md).
//
// A picture draws into the rectangle it is given, at any size, with colour roles
// (ui::Col, ui::Accent) and ui::Px() only: no fixed colours beyond the shading of a game
// image, so every theme and accent works. It reads state, it never changes any, and it costs
// nothing while it is not drawn.
#pragma once

#include "UI/Controls.h"
#include "UI/Registry.h"

namespace gamescope::overlay
{
	// The picture's natural size for a content width; never wider than flWidth. Asked
	// BEFORE drawing, and the same whether or not the picture has data yet, so nothing
	// below it moves.
	ImVec2 Pictures_Size( ui::PictureKind eKind, float flWidth );
	void   Pictures_Draw( ui::PictureKind eKind, const ImRect &rc );

	// The menu has just opened over a running game (steamcompmgr): the delay values are frozen
	// from here on, so the settings they were measured with are noted.
	void Pictures_PlayEnded();

	// For looking at pictures at any size (console: overlay_e2_picture); nothing by default.
	void Pictures_DrawTestSheet();
}
