// The icons of the menu, drawn on a 24-unit grid: data only, no ImGui, so a test can look at them.
// Drawn and not baked: no font has them, and an icon font would be rebuilt at every UI scale.
// controls.cpp's glyph::RailIcon() turns a shape into draw calls.
#pragma once

#include <cstddef>

#include "Registry.h"   // ui::RailGroup

namespace gamescope::ui
{
	struct IconPt
	{
		float x = 0.0f, y = 0.0f;
	};

	enum class IconOp : unsigned char
	{
		Polyline,   // open stroked path through nPoints points
		Loop,       // closed stroked path (a rectangle is four points)
		Circle,     // stroked; pt[0] is the centre, flRadius the radius
		FillRect,   // filled; pt[0] is the min corner, pt[1] the max
		FillPoly,   // filled closed path through nPoints points
		HalfDisc,   // filled right half; pt[0] centre, flRadius radius -- HDR
		Teardrop,   // stroked; pt[0] apex, pt[1] centre, flRadius radius
		RoundRect,  // stroked; pt[0] min corner, pt[1] max corner, flRadius corner radius
		Disc,       // filled; pt[0] centre, flRadius radius
	};

	// Eight points is the most any glyph below needs (the small star of Shaders). A
	// fixed array rather than a pointer keeps the whole set constexpr and
	// keeps the data in one contiguous block the compiler can fold.
	inline constexpr size_t kIconMaxPts = 8;

	struct IconShape
	{
		IconOp  eOp       = IconOp::Polyline;
		size_t  nPoints   = 0;
		float   flRadius  = 0.0f;
		IconPt  pts[ kIconMaxPts ] {};
		bool    bHeart    = false;   // takes the accent while the area is on
	};

	// Six shapes is the most any glyph below needs (Mixer's two faders).
	inline constexpr size_t kIconMaxShapes = 6;

	struct Icon
	{
		const char *pszKey  = nullptr;   // the area id this glyph belongs to
		size_t      nShapes = 0;
		IconShape   shapes[ kIconMaxShapes ] {};
	};

	// The set, in rail order. Exposed as a span-like pair rather than a
	// std::vector so it stays a compile-time table with no initialisation
	// order to reason about.
	const Icon *IconSet();
	size_t      IconCount();

	// The glyph for an area id, or nullptr when the id has none.
	//
	// A MISSING ICON IS NOT AN ERROR HERE, on purpose: a new area registered
	// tomorrow must not disappear from the rail because nobody drew it a
	// glyph yet. DrawRail falls back to the area's initial, which is exactly
	// what the whole rail did before this file existed -- so the failure mode
	// of a forgotten icon is the old behaviour for one item, not a blank rail.
	const Icon *IconFor( const char *pszAreaId );

	// A category's icon. Its own table: categories are not areas. RailGroup::Nothing has none.
	const Icon *IconForRailGroup( RailGroup eGroup );

	inline constexpr float kIconGrid   = 24.0f;
	inline constexpr float kIconStroke = 1.5f;
}
