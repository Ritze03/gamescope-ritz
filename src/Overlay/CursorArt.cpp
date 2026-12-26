#include "CursorArt.h"

#include <algorithm>
#include <cmath>

#include "Palette.h"
#include "PanelCursor.h"

#include "imgui.h"

namespace gamescope::overlay
{
	namespace
	{
		// 0xRRGGBB to an opaque ImU32 in ImGui's own byte order.
		ImU32 PackOpaque( uint32_t uRgb )
		{
			return IM_COL32( ( uRgb >> 16 ) & 0xffu, ( uRgb >> 8 ) & 0xffu, uRgb & 0xffu, 255 );
		}
	}

	uint32_t CursorArt_AccentRgb()
	{
		// kAccent is ImU32, i.e. IM_COL32's little-endian R,G,B,A byte order.
		const ImU32 uAccent = palette::kAccent;
		const uint32_t uR = ( uAccent >> IM_COL32_R_SHIFT ) & 0xffu;
		const uint32_t uG = ( uAccent >> IM_COL32_G_SHIFT ) & 0xffu;
		const uint32_t uB = ( uAccent >> IM_COL32_B_SHIFT ) & 0xffu;
		return ( uR << 16 ) | ( uG << 8 ) | uB;
	}

	CursorPaint CursorArt_Paint()
	{
		// Clamped here although the Cursor page's sliders have these ranges: a
		// hand-edited global.json reaches this too.
		const gamescope::CursorAppearance a = gamescope::GetCursorAppearance();
		CursorPaint p;
		p.flScale     = std::clamp( a.flScale, 0.5f, 3.0f );
		p.flStroke    = std::clamp( a.flOutlineWidth, 1.0f, 6.0f );
		p.uOutlineRgb = a.uOutlineRgb;
		p.uInlayRgb   = a.uInlayRgb;
		p.uAccentRgb  = CursorArt_AccentRgb();
		return p;
	}

	void CursorArt_DrawShape( ImDrawList *pDrawList, const PointerShape &shapeIn, const CursorPaint &paint,
	                          float flHotX, float flHotY )
	{
		PointerShape shape = shapeIn;
		const std::vector<CursorPoint> outline = CursorMiteredOutline( shapeIn, paint.flStroke );
		shape.outline = outline;
		const int n = (int)shape.outline.size();
		if ( !pDrawList || n < 3 || n > 64 || !( paint.flScale > 0.0f ) )
			return;

		const float flScale = paint.flScale;
		const float flStroke = paint.flStroke * flScale;
		const CursorPoint hot = shape.nTipVertex >= 0 && shape.nTipVertex < n ? shape.outline[ shape.nTipVertex ] : shape.hot;
		const CursorPoint off = CursorTipOffset( shape, flStroke, /* bMitered = */ true );
		auto Place = [&]( std::span<const CursorPoint> pts, ImVec2 *pOut )
		{
			for ( size_t i = 0; i < pts.size(); i++ )
				pOut[ i ] = ImVec2( flHotX - off.x + ( pts[ i ].x - hot.x ) * flScale,
				                    flHotY - off.y + ( pts[ i ].y - hot.y ) * flScale );
		};

		ImVec2 v[ 64 ];
		Place( shape.outline, v );

		// Inlay first, outline over it: the stroke straddles the path, so filling
		// underneath leaves no seam. A concave fill is several triangles; with
		// anti-aliasing their shared edges would show, and the stroke covers the
		// hard outer edge anyway.
		if ( CursorIsConvex( shape.outline ) )
		{
			pDrawList->AddConvexPolyFilled( v, n, PackOpaque( paint.uInlayRgb ) );
		}
		else
		{
			const ImDrawListFlags uOld = pDrawList->Flags;
			pDrawList->Flags &= ~ImDrawListFlags_AntiAliasedFill;
			pDrawList->AddConcavePolyFilled( v, n, PackOpaque( paint.uInlayRgb ) );
			pDrawList->Flags = uOld;
		}
		pDrawList->AddPolyline( v, n, PackOpaque( paint.uOutlineRgb ), ImDrawFlags_Closed, flStroke );

		for ( const CursorDetail &d : shape.details )
		{
			if ( d.points.size() < 3 || d.points.size() > 64 )
				continue;
			Place( d.points, v );
			pDrawList->AddConcavePolyFilled( v, (int)d.points.size(), PackOpaque( paint.Rgb( d.eColour ) ) );
		}
	}

	void CursorArt_Draw( ImDrawList *pDrawList, float flTipX, float flTipY, float flScale )
	{
		CursorPaint paint = CursorArt_Paint();
		if ( flScale > 0.0f )
			paint.flScale *= flScale;
		CursorArt_DrawShape( pDrawList, CursorArt_CurrentShape(), paint, flTipX, flTipY );
	}

	bool CursorArt_Rasterise( std::vector<uint32_t> &vecArgb,
	                          int *pnWidth, int *pnHeight,
	                          int *pnHotX, int *pnHotY )
	{
		CursorBitmap bmp = RasteriseCursor( CursorArt_CurrentShape(), CursorArt_Paint() );
		if ( bmp.argb.empty() )
			return false;
		vecArgb = std::move( bmp.argb );
		if ( pnWidth )  *pnWidth  = bmp.nWidth;
		if ( pnHeight ) *pnHeight = bmp.nHeight;
		if ( pnHotX )   *pnHotX   = bmp.nHotX;
		if ( pnHotY )   *pnHotY   = bmp.nHotY;
		return true;
	}
}
