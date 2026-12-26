#include "CursorShapes.h"
#include "CursorArt.h"   // kTip/kFoot/kWing: the Default triangle, shared with the rail icon

#include <algorithm>
#include <cmath>

namespace gamescope::overlay
{
	namespace
	{
		// ================== THE TABLE. A theme adds its pointers here. ==================

		// Default: the classic silhouette reduced to three corners.
		constexpr CursorPoint kDefault[] = { { kTipX, kTipY }, { kFootX, kFootY }, { kWingX, kWingY } };

		// Pointy: slimmer and sharper, concave at the third point. The design
		// workbench's path M5 3 L15 9 L10.5 10.5 L8.5 15 Z, tip moved to the origin
		// and scaled to the Default pointer's height.
		constexpr float kP = kFootY / 12.0f;
		constexpr CursorPoint kPointy[] = {
			{ 0.0f, 0.0f }, { 10.0f * kP, 6.0f * kP }, { 5.5f * kP, 7.5f * kP }, { 3.5f * kP, 12.0f * kP } };

		// Soft: the Default triangle with corners of radius 1.8, stretched to cover what that covers
		// (0..13.5 x 0..20), so both are the same size at every setting. The first point is the middle of
		// the rounded tip, so CursorTipOffset() gives the visible tip for every outline width.
		constexpr CursorPoint kSoft[] = {
			{ 1.25f, 0.15f }, { 1.83f, 0.00f }, { 2.41f, 0.04f }, { 2.97f, 0.28f }, { 3.43f, 0.68f }, { 12.95f, 11.76f },
			{ 13.24f, 12.19f }, { 13.42f, 12.67f }, { 13.50f, 13.19f }, { 13.46f, 13.72f }, { 13.31f, 14.22f }, { 13.05f, 14.67f },
			{ 12.71f, 15.04f }, { 12.30f, 15.30f }, { 2.78f, 19.83f }, { 2.30f, 19.98f }, { 1.81f, 20.00f }, { 1.33f, 19.89f },
			{ 0.90f, 19.65f }, { 0.52f, 19.29f }, { 0.24f, 18.85f }, { 0.06f, 18.35f }, { 0.00f, 17.81f }, { 0.00f, 2.19f },
			{ 0.09f, 1.55f }, { 0.34f, 0.96f }, { 0.74f, 0.48f },
		};

		constexpr PointerShape kShapes[] = {
			{ .pszId = "default", .pszLabel = "Default", .outline = kDefault },   // the fallback: keep it first
			{ .pszId = "pointy",  .pszLabel = "Pointy",  .outline = kPointy },
			{ .pszId = "soft",    .pszLabel = "Soft",    .outline = kSoft, .bLikeDefault = true },
		};
	}

	std::span<const PointerShape> PointerShapes() { return kShapes; }

	int PointerShapeIndex( std::string_view sId )
	{
		for ( size_t i = 0; i < std::size( kShapes ); i++ )
			if ( sId == kShapes[ i ].pszId )
				return (int)i;
		return 0;
	}

	const PointerShape &PointerShapeById( std::string_view sId ) { return kShapes[ PointerShapeIndex( sId ) ]; }

	CursorPoint CursorTipOffset( const PointerShape &shape, float flStroke, bool bMitered )
	{
		const int n = (int)shape.outline.size();
		if ( shape.nTipVertex < 0 || shape.nTipVertex >= n || n < 3 )
			return {};
		const CursorPoint tip  = shape.outline[ shape.nTipVertex ];
		const CursorPoint next = shape.outline[ ( shape.nTipVertex + 1 ) % n ];
		const CursorPoint prev = shape.outline[ ( shape.nTipVertex + n - 1 ) % n ];
		const float l1 = std::hypot( next.x - tip.x, next.y - tip.y );
		const float l2 = std::hypot( prev.x - tip.x, prev.y - tip.y );
		if ( l1 <= 0.0001f || l2 <= 0.0001f )
			return {};
		const float u1x = ( next.x - tip.x ) / l1, u1y = ( next.y - tip.y ) / l1;
		const float u2x = ( prev.x - tip.x ) / l2, u2y = ( prev.y - tip.y ) / l2;

		// Outward: the negated sum of the two edge directions.
		const float bx = -( u1x + u2x ), by = -( u1y + u2y );
		const float bl = std::hypot( bx, by );
		const float flSinHalf = std::sin( std::acos( std::clamp( u1x * u2x + u1y * u2y, -1.0f, 1.0f ) ) * 0.5f );
		if ( bl <= 0.0001f || flSinHalf <= 0.0001f )
			return {};
		const float flLength = flStroke * 0.5f / ( bMitered ? flSinHalf : 1.0f );
		return { bx / bl * flLength, by / bl * flLength };
	}

	std::vector<CursorPoint> CursorMiteredOutline( const PointerShape &shape, float flStroke )
	{
		std::vector<CursorPoint> v( shape.outline.begin(), shape.outline.end() );
		if ( !shape.bLikeDefault )
			return v;
		struct Box { CursorPoint lo{ 1e9f, 1e9f }, hi{ -1e9f, -1e9f }; void Add( CursorPoint p ) { lo = { std::min( lo.x, p.x ), std::min( lo.y, p.y ) }; hi = { std::max( hi.x, p.x ), std::max( hi.y, p.y ) }; } };
		Box is, want;
		for ( const CursorPoint &p : v )
			is.Add( p );
		PointerShape corner = kShapes[ 0 ];
		for ( corner.nTipVertex = 0; corner.nTipVertex < (int)corner.outline.size(); corner.nTipVertex++ )
		{
			const CursorPoint p = corner.outline[ corner.nTipVertex ], o = CursorTipOffset( corner, flStroke, true );
			want.Add( { p.x + o.x, p.y + o.y } );
		}
		const float h = flStroke * 0.5f;   // what the stroke adds to a round corner
		for ( CursorPoint &p : v )
			p = { want.lo.x + h + ( p.x - is.lo.x ) / ( is.hi.x - is.lo.x ) * ( want.hi.x - want.lo.x - flStroke ),
			      want.lo.y + h + ( p.y - is.lo.y ) / ( is.hi.y - is.lo.y ) * ( want.hi.y - want.lo.y - flStroke ) };
		return v;
	}

	bool CursorIsConvex( std::span<const CursorPoint> p )
	{
		int nPositive = 0, nNegative = 0;
		for ( size_t i = 0; i < p.size(); i++ )
		{
			const CursorPoint a = p[ i ], b = p[ ( i + 1 ) % p.size() ], c = p[ ( i + 2 ) % p.size() ];
			const float flCross = ( b.x - a.x ) * ( c.y - b.y ) - ( b.y - a.y ) * ( c.x - b.x );
			nPositive += flCross > 0.0f;
			nNegative += flCross < 0.0f;
		}
		return nPositive == 0 || nNegative == 0;
	}

	float CursorDistance( std::span<const CursorPoint> p, float x, float y )
	{
		float flDistSq = 1e30f;
		bool bInside = false;
		for ( size_t i = 0, j = p.size() - 1; i < p.size(); j = i++ )
		{
			const float ex = p[ i ].x - p[ j ].x, ey = p[ i ].y - p[ j ].y;
			const float vx = x - p[ j ].x, vy = y - p[ j ].y;
			const float flLenSq = ex * ex + ey * ey;
			const float t = flLenSq > 0.0f ? std::clamp( ( vx * ex + vy * ey ) / flLenSq, 0.0f, 1.0f ) : 0.0f;
			const float dx = vx - ex * t, dy = vy - ey * t;
			flDistSq = std::min( flDistSq, dx * dx + dy * dy );
			if ( ( p[ i ].y > y ) != ( p[ j ].y > y ) && x < p[ j ].x + ex * ( y - p[ j ].y ) / ey )
				bInside = !bInside;
		}
		return std::sqrt( flDistSq ) * ( bInside ? -1.0f : 1.0f );
	}

	CursorBitmap RasteriseCursor( const PointerShape &shape, const CursorPaint &paint )
	{
		CursorBitmap out;
		if ( shape.outline.size() < 3 || !( paint.flScale > 0.0f ) )
			return out;

		const float flScale = paint.flScale;
		const float flStroke = paint.flStroke * flScale;
		const float flHalf = flStroke * 0.5f;
		const float flPad = flHalf + 1.0f;   // half the stroke, plus a pixel of falloff

		CursorPoint lo = shape.outline[ 0 ], hi = lo;
		auto Grow = [&]( std::span<const CursorPoint> pts )
		{
			for ( const CursorPoint &p : pts )
			{
				lo = { std::min( lo.x, p.x ), std::min( lo.y, p.y ) };
				hi = { std::max( hi.x, p.x ), std::max( hi.y, p.y ) };
			}
		};
		Grow( shape.outline );
		for ( const CursorDetail &d : shape.details )
			Grow( d.points );

		auto Placed = [&]( std::span<const CursorPoint> pts )
		{
			std::vector<CursorPoint> v;
			for ( const CursorPoint &p : pts )
				v.push_back( { ( p.x - lo.x ) * flScale + flPad, ( p.y - lo.y ) * flScale + flPad } );
			return v;
		};
		const std::vector<CursorPoint> outline = Placed( shape.outline );
		std::vector<std::vector<CursorPoint>> details;
		for ( const CursorDetail &d : shape.details )
			details.push_back( Placed( d.points ) );

		out.nWidth  = (int)std::ceil( ( hi.x - lo.x ) * flScale + flPad * 2.0f );
		out.nHeight = (int)std::ceil( ( hi.y - lo.y ) * flScale + flPad * 2.0f );
		out.argb.assign( (size_t)out.nWidth * out.nHeight, 0u );

		struct Rgb { float r, g, b; };
		auto Unpack = []( uint32_t u ) { return Rgb{ (float)( ( u >> 16 ) & 0xff ), (float)( ( u >> 8 ) & 0xff ), (float)( u & 0xff ) }; };
		auto Mix = []( Rgb a, Rgb b, float t ) { return Rgb{ a.r + ( b.r - a.r ) * t, a.g + ( b.g - a.g ) * t, a.b + ( b.b - a.b ) * t }; };
		const Rgb outlineRgb = Unpack( paint.uOutlineRgb ), inlayRgb = Unpack( paint.uInlayRgb );

		for ( int y = 0; y < out.nHeight; y++ )
		{
			for ( int x = 0; x < out.nWidth; x++ )
			{
				const float px = (float)x + 0.5f, py = (float)y + 0.5f;
				const float flDist = CursorDistance( outline, px, py );

				// The silhouette fades across the pixel at the stroke's outer edge,
				// outline to inlay across the one at its inner edge.
				float flAlpha = std::clamp( flHalf - flDist + 0.5f, 0.0f, 1.0f );
				Rgb c = Mix( outlineRgb, inlayRgb, std::clamp( -flHalf - flDist + 0.5f, 0.0f, 1.0f ) );

				for ( size_t i = 0; i < details.size(); i++ )
				{
					const float flCover = std::clamp( 0.5f - CursorDistance( details[ i ], px, py ), 0.0f, 1.0f );
					if ( flCover <= 0.0f )
						continue;
					// "Over": a detail may stick out of the silhouette.
					const float flAfter = flCover + flAlpha * ( 1.0f - flCover );
					c = Mix( c, Unpack( paint.Rgb( shape.details[ i ].eColour ) ), flCover / flAfter );
					flAlpha = flAfter;
				}
				if ( flAlpha <= 0.0f )
					continue;

				// PictStandardARGB32 is premultiplied.
				const uint32_t uA = (uint32_t)std::lround( flAlpha * 255.0f );
				const uint32_t uR = (uint32_t)std::lround( c.r * flAlpha );
				const uint32_t uG = (uint32_t)std::lround( c.g * flAlpha );
				const uint32_t uB = (uint32_t)std::lround( c.b * flAlpha );
				out.argb[ (size_t)y * out.nWidth + x ] = ( uA << 24 ) | ( uR << 16 ) | ( uG << 8 ) | uB;
			}
		}

		const bool bTip = shape.nTipVertex >= 0 && shape.nTipVertex < (int)shape.outline.size();
		const CursorPoint hot = bTip ? shape.outline[ shape.nTipVertex ] : shape.hot;
		const CursorPoint off = CursorTipOffset( shape, flStroke, /* bMitered = */ false );
		out.nHotX = std::clamp( (int)std::lround( ( hot.x - lo.x ) * flScale + flPad + off.x ), 0, out.nWidth - 1 );
		out.nHotY = std::clamp( (int)std::lround( ( hot.y - lo.y ) * flScale + flPad + off.y ), 0, out.nHeight - 1 );
		return out;
	}
}
