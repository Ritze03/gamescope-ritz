// Pictures.h -- the ONE place that draws the pictures rows and areas declare
// (ui::PictureKind in UI/Registry.h; superdoc/ui/THEME-API.md).
//
// A picture draws into the rectangle it is given, at any size, with colour roles
// (ui::Col, ui::Accent) and ui::Px() only: no fixed colours beyond the shading of a game
// image, so every theme and accent works. It reads state, it never changes any.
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
}
