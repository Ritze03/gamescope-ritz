// The pointer shapes (Cursor > Style) as DATA, and everything about them that is
// pure arithmetic (2026-12-24, superdoc/features/cursor-pipeline-overlay-pointer.md).
// A new pointer is one entry in the table in CursorShapes.cpp: the ImGui renderer
// (CursorArt_Draw), the ARGB bitmap for the game side (CursorArt_Rasterise), the
// Style row and the config all read that table. No ImGui here.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gamescope::overlay
{
	struct CursorPoint { float x = 0.0f, y = 0.0f; };

	// Whose colour: the user's two, or the overlay's accent.
	enum class CursorColour : uint8_t { Outline, Inlay, Accent };

	// An optional solid polygon on top of the inlay (a dot, a stripe, an inner cut).
	struct CursorDetail
	{
		std::span<const CursorPoint> points;
		CursorColour eColour = CursorColour::Outline;
	};

	// ("CursorShape" is a macro in X11/X.h.)
	struct PointerShape
	{
		const char *pszId;      // what the config stores; never rename one
		const char *pszLabel;   // the Style row's option

		// One closed outline, concave allowed, not crossing itself. Pixels at size
		// 1.0; the Default pointer is 13.5 x 20. Filled with the inlay colour,
		// stroked with the outline colour, centred on this path.
		std::span<const CursorPoint> outline;

		// The hotspot. With a tip vertex (an index into `outline`) it is the VISIBLE
		// tip, i.e. it moves out with the outline's thickness. -1 = the fixed point
		// `hot` (a ring, a cross).
		int         nTipVertex = 0;
		CursorPoint hot;

		std::span<const CursorDetail> details = {};
		bool bLikeDefault = false;   // covers what the Default pointer covers, see CursorMiteredOutline()
	};

	std::span<const PointerShape> PointerShapes();
	int                PointerShapeIndex( std::string_view sId );   // unknown: 0, the Default pointer
	const PointerShape &PointerShapeById( std::string_view sId );

	// How far the drawn tip lies outside the tip vertex, for a stroke of
	// flStroke pixels. The two renderers join a corner differently: ImGui's
	// AddPolyline miters it, (w/2)/sin(angle/2) out along the bisector; the bitmap is
	// a distance fill, which rounds it, w/2 out. {0,0} without a tip vertex.
	CursorPoint CursorTipOffset( const PointerShape &shape, float flStroke, bool bMitered );

	// The outline as ImGui should draw it. A sharp corner's miter sticks out far, a round one does not:
	// a bLikeDefault shape is stretched until it covers what the Default pointer covers with a stroke of
	// flStroke (before the scale). The bitmap rounds every corner and needs nothing.
	std::vector<CursorPoint> CursorMiteredOutline( const PointerShape &shape, float flStroke );

	bool CursorIsConvex( std::span<const CursorPoint> points );

	// Signed distance to a closed polygon, negative inside (even-odd).
	float CursorDistance( std::span<const CursorPoint> points, float x, float y );

	struct CursorPaint
	{
		float    flScale = 1.0f;     // applied to the stroke too
		float    flStroke = 2.0f;    // before the scale
		uint32_t uOutlineRgb = 0, uInlayRgb = 0, uAccentRgb = 0;   // 0xRRGGBB
		uint32_t Rgb( CursorColour e ) const
		{
			return e == CursorColour::Outline ? uOutlineRgb : e == CursorColour::Inlay ? uInlayRgb : uAccentRgb;
		}
	};

	struct CursorBitmap
	{
		std::vector<uint32_t> argb;   // premultiplied ARGB32
		int nWidth = 0, nHeight = 0, nHotX = 0, nHotY = 0;
	};

	// Empty bitmap for a degenerate shape.
	CursorBitmap RasteriseCursor( const PointerShape &shape, const CursorPaint &paint );
}
