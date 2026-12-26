#include "OverlayRaster.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <string_view>

namespace gamescope::raster
{
	// Bodies that differ, or the linker may give them one address.
	static volatile int s_nNever;
	void Linear( const ImDrawList *, const ImDrawCmd * )  { s_nNever = 1; }
	void Nearest( const ImDrawList *, const ImDrawCmd * ) { s_nNever = 2; }
	void Effect( const ImDrawList *, const ImDrawCmd * )  { s_nNever = 3; }
	void Reset( const ImDrawList *, const ImDrawCmd * )   { s_nNever = 4; }

	uint64_t HashDrawData( const ImDrawData *pData, uint64_t ulSeed )
	{
		uint64_t ulHash = ulSeed;
		auto Mix = [ &ulHash ]( const void *p, size_t cb )
		{
			ulHash = ulHash * 0x9E3779B97F4A7C15ull ^ std::hash<std::string_view>{}( std::string_view( (const char *)p, cb ) );
		};
		for ( const ImDrawList *pList : pData->CmdLists )
		{
			Mix( pList->VtxBuffer.Data, size_t( pList->VtxBuffer.Size ) * sizeof( ImDrawVert ) );
			Mix( pList->IdxBuffer.Data, size_t( pList->IdxBuffer.Size ) * sizeof( ImDrawIdx ) );
			Mix( pList->CmdBuffer.Data, size_t( pList->CmdBuffer.Size ) * sizeof( ImDrawCmd ) );
		}
		return ulHash | 1;
	}

	bool TexturesWait()
	{
		return std::ranges::any_of( ImGui::GetPlatformIO().Textures, []( const ImTextureData *p )
			{ return p->Status != ImTextureStatus_OK && p->Status != ImTextureStatus_Destroyed; } );
	}

	static int64_t Pixel( int64_t q ) { return q >> kSubPixelBits; }                                    // the one q is in
	static int CeilPixel( int q ) { return ( q + kSubPixel / 2 - 1 ) >> kSubPixelBits; }                 // the first whose middle is at q or beyond
	// To the nearest, half to even, without lrintf()'s call: the last bits of a number this large are ones.
	static int Round( float fl ) { return (int)std::bit_cast<int64_t>( double( fl ) + 6755399441055744.0 ); }
	static uint32_t Pack( int x, int y ) { return ( uint32_t( x ) & 0xffff ) | uint32_t( y ) << 16; }

	void Frame::Add( const ImDrawVert *const v[ 3 ], bool bRect, uint32_t uWhat )
	{
		// The vertex shader and the viewport, in the same steps and the same precision, then the
		// hardware's rounding. Beyond the 16 bits of a pixel nothing sensible is drawn.
		int q[ 3 ][ 2 ];
		for ( int i = 0; i < 3; i++ )
			for ( int k = 0; k < 2; k++ )
			{
				const float flAt = ( ( &v[ i ]->pos.x )[ k ] * m_flScale[ k ] + m_flMove[ k ] ) * m_flHalf[ k ] + m_flHalf[ k ];
				if ( !( std::fabs( flAt ) < 32000.0f ) )
					q[ i ][ k ] = flAt > 0.0f ? 32000 * kSubPixel : -32000 * kSubPixel;
				else
					q[ i ][ k ] = Round( flAt * kSubPixel );
			}

		const int64_t x1 = q[ 1 ][ 0 ] - q[ 0 ][ 0 ], y1 = q[ 1 ][ 1 ] - q[ 0 ][ 1 ], x2 = q[ 2 ][ 0 ] - q[ 0 ][ 0 ], y2 = q[ 2 ][ 1 ] - q[ 0 ][ 1 ];
		const int64_t nArea = x1 * y2 - y1 * x2;
		if ( nArea == 0 )
			return;

		int x0 = CeilPixel( std::min( { q[ 0 ][ 0 ], q[ 1 ][ 0 ], q[ 2 ][ 0 ] } ) ), y0 = CeilPixel( std::min( { q[ 0 ][ 1 ], q[ 1 ][ 1 ], q[ 2 ][ 1 ] } ) );
		int xEnd = CeilPixel( std::max( { q[ 0 ][ 0 ], q[ 1 ][ 0 ], q[ 2 ][ 0 ] } ) + ( bRect ? 0 : 1 ) );
		int yEnd = CeilPixel( std::max( { q[ 0 ][ 1 ], q[ 1 ][ 1 ], q[ 2 ][ 1 ] } ) + ( bRect ? 0 : 1 ) );
		x0 = std::max( x0, m_nClip[ 0 ] ); y0 = std::max( y0, m_nClip[ 1 ] ); xEnd = std::min( xEnd, m_nClip[ 2 ] ); yEnd = std::min( yEnd, m_nClip[ 3 ] );
		if ( x0 >= xEnd || y0 >= yEnd )
			return;

		const uint32_t uIndex = (uint32_t)triangles.size();
		Triangle &t = triangles.emplace_back();
		const int nFromX = (int)Pixel( q[ 0 ][ 0 ] ), nFromY = (int)Pixel( q[ 0 ][ 1 ] );
		t.flFrom[ 0 ] = float( q[ 0 ][ 0 ] - nFromX * kSubPixel - kSubPixel / 2 ) / kSubPixel;
		t.flFrom[ 1 ] = float( q[ 0 ][ 1 ] - nFromY * kSubPixel - kSubPixel / 2 ) / kSubPixel;
		t.uClipMin = Pack( x0, y0 );
		t.uClipMax = Pack( xEnd, yEnd );
		for ( int i = 0; i < 3; i++ )
			t.uColor[ i ] = v[ i ]->col;
		if ( v[ 0 ]->col == v[ 1 ]->col && v[ 0 ]->col == v[ 2 ]->col )
			uWhat |= kFlat;
		t.uWhat = uWhat;

		const double flPer = double( kSubPixel ) / double( nArea );
		const double w[ 4 ] = { y2 * flPer, -x2 * flPer, -y1 * flPer, x1 * flPer };
		for ( int i = 0; i < 4; i++ )
			t.flWeight[ i ] = (float)w[ i ];
		for ( int k = 0; k < 2; k++ )
		{
			const double flA = double( ( &v[ 1 ]->uv.x )[ k ] ) - ( &v[ 0 ]->uv.x )[ k ], flB = double( ( &v[ 2 ]->uv.x )[ k ] ) - ( &v[ 0 ]->uv.x )[ k ];
			t.flUv[ k ] = ( &v[ 0 ]->uv.x )[ k ];
			t.flUv[ 2 + k ] = float( flA * w[ 0 ] + flB * w[ 2 ] );
			t.flUv[ 4 + k ] = float( flA * w[ 1 ] + flB * w[ 3 ] );
		}

		// Clockwise on the screen from here on. An edge's own pixels belong to the triangle below or to
		// the right of it: the top-left rule.
		if ( nArea < 0 )
			std::swap( q[ 1 ], q[ 2 ] );
		for ( int i = 0; i < 3; i++ )
		{
			const int *from = q[ i ], *to = q[ ( i + 1 ) % 3 ];
			const int64_t a = from[ 1 ] - to[ 1 ], b = to[ 0 ] - from[ 0 ];
			const int bx = (int)Pixel( from[ 0 ] ), by = (int)Pixel( from[ 1 ] );
			const bool bOwn = a > 0 || ( a == 0 && b > 0 );
			const int64_t c = a * ( bx * kSubPixel + kSubPixel / 2 - from[ 0 ] ) + b * ( by * kSubPixel + kSubPixel / 2 - from[ 1 ] );
			t.edge[ i ] = { (int32_t)a, (int32_t)b, (int32_t)Pixel( bOwn ? c : c - 1 ), Pack( bx, by ) };
		}

		const int tx0 = x0 / kTile, ty0 = y0 / kTile, tx1 = ( xEnd - 1 ) / kTile, ty1 = ( yEnd - 1 ) / kTile;
		if ( bRect )
		{
			for ( int ty = ty0; ty <= ty1; ty++ )
				for ( int tx = tx0; tx <= tx1; tx++ )
				{
					const bool bWhole = tx * kTile >= x0 && ty * kTile >= y0 && ( tx + 1 ) * kTile <= xEnd && ( ty + 1 ) * kTile <= yEnd;
					Bin( ty * m_nTilesX + tx, uIndex | ( bWhole ? kWholeTile : 0 ) );
				}
			for ( Edge &e : t.edge )
				e.a = e.b = e.c = 0;   // its sides are its clip rectangle
			return;
		}
		if ( tx1 - tx0 < 2 && ty1 - ty0 < 2 )
		{
			for ( int ty = ty0; ty <= ty1; ty++ )
				for ( int tx = tx0; tx <= tx1; tx++ )
					Bin( ty * m_nTilesX + tx, uIndex );
			return;
		}
		// Row by row: where the edges cut it, solved instead of walked, as the menu's rounded panels are
		// fans of long slivers. The hair's breadth is for the rounding in here. It may name a tile
		// too many and call one whole too few, and the shader tests every pixel of those exactly.
		constexpr double kHair = 1e-6;
		struct Side { double flRow, flPerRow, flPer, flMost, flLeast; bool bLeft; } sides[ 3 ];
		for ( int i = 0; i < 3; i++ )
		{
			const Edge &e = t.edge[ i ];
			const double flA = double( e.a ) * ( kTile - 1 ), flB = double( e.b ) * ( kTile - 1 );
			sides[ i ] = {
				.flRow = double( e.a ) * -(int16_t)( e.uFrom & 0xffff ) + double( e.b ) * ( ty0 * kTile - (int16_t)( e.uFrom >> 16 ) ) + e.c,
				.flPerRow = double( e.b ) * kTile,
				.flPer = -1.0 / ( e.a ? double( e.a ) * kTile : 1e-9 ),     // a level edge: all of the row or nothing
				.flMost = std::max( flA, 0.0 ) + std::max( flB, 0.0 ),      // at a tile's best pixel, and at its worst
				.flLeast = std::min( flA, 0.0 ) + std::min( flB, 0.0 ),
				.bLeft = e.a >= 0 };
		}
		for ( int ty = ty0; ty <= ty1; ty++ )
		{
			double flFirst = tx0, flLast = tx1, flWholeFirst = tx0, flWholeLast = tx1;
			for ( Side &s : sides )
			{
				const double flMost = ( s.flRow + s.flMost ) * s.flPer, flLeast = ( s.flRow + s.flLeast ) * s.flPer;
				if ( s.bLeft )
					flFirst = std::max( flFirst, flMost - kHair ), flWholeFirst = std::max( flWholeFirst, flLeast + kHair );
				else
					flLast = std::min( flLast, flMost + kHair ), flWholeLast = std::min( flWholeLast, flLeast - kHair );
				s.flRow += s.flPerRow;
			}
			if ( flFirst > flLast )
				continue;
			const bool bWholeRow = ty * kTile >= y0 && ( ty + 1 ) * kTile <= yEnd;
			for ( int tx = (int)flFirst + ( (int)flFirst < flFirst ); tx <= flLast; tx++ )
			{
				const bool bWhole = bWholeRow && tx >= flWholeFirst && tx <= flWholeLast && tx * kTile >= x0 && ( tx + 1 ) * kTile <= xEnd;
				Bin( ty * m_nTilesX + tx, uIndex | ( bWhole ? kWholeTile : 0 ) );
			}
		}
	}

	// ImDrawList::PrimRect(), PrimRectUV() and a letter: two triangles that make a rectangle, one colour.
	static bool IsRect( const ImDrawIdx *i, const ImDrawVert *v )
	{
		if ( i[ 3 ] != i[ 0 ] || i[ 4 ] != i[ 2 ] )
			return false;
		const ImDrawVert &a = v[ i[ 0 ] ], &b = v[ i[ 1 ] ], &c = v[ i[ 2 ] ], &d = v[ i[ 5 ] ];
		return a.pos.x == d.pos.x && b.pos.x == c.pos.x && a.pos.y == b.pos.y && c.pos.y == d.pos.y
			&& a.uv.x == d.uv.x && b.uv.x == c.uv.x && a.uv.y == b.uv.y && c.uv.y == d.uv.y
			&& a.col == b.col && a.col == c.col && a.col == d.col;
	}

	void Frame::Build( const ImDrawData *pData )
	{
		triangles.clear();
		tiles.clear();
		refs.clear();
		textures.clear();
		m_pairs.clear();
		bEffects = bTooManyTextures = false;

		const int nWidth = (int)pData->DisplaySize.x, nHeight = (int)pData->DisplaySize.y;
		if ( nWidth <= 0 || nHeight <= 0 )
			return;
		m_nTilesX = ( nWidth + kTile - 1 ) / kTile;
		m_counts.assign( size_t( m_nTilesX ) * ( ( nHeight + kTile - 1 ) / kTile ), 0 );
		m_flScale[ 0 ] = 2.0f / pData->DisplaySize.x;
		m_flScale[ 1 ] = 2.0f / pData->DisplaySize.y;
		m_flMove[ 0 ] = -1.0f - pData->DisplayPos.x * m_flScale[ 0 ];
		m_flMove[ 1 ] = -1.0f - pData->DisplayPos.y * m_flScale[ 1 ];
		m_flHalf[ 0 ] = float( nWidth ) * 0.5f;
		m_flHalf[ 1 ] = float( nHeight ) * 0.5f;

		const ImFontAtlas *pAtlas = ImGui::GetIO().Fonts;
		const ImTextureID atlas = pAtlas->TexData ? pAtlas->TexData->TexID : ImTextureID_Invalid;
		uint32_t uState = 0;
		for ( const ImDrawList *pList : pData->CmdLists )
			for ( const ImDrawCmd &cmd : pList->CmdBuffer )
			{
				if ( cmd.UserCallback )
				{
					if ( cmd.UserCallback == Linear )
						uState &= ~kNearest;
					else if ( cmd.UserCallback == Nearest )
						uState |= kNearest;
					else if ( cmd.UserCallback == Reset )
						uState = 0;
					else if ( cmd.UserCallback == Effect )
						uState = ( uState & kNearest ) | uint32_t( (intptr_t)cmd.UserCallbackData ) << kEffectShift;
					else
						cmd.UserCallback( pList, &cmd );
					continue;
				}
				// As ImGui's backend makes its scissor.
				const float x0 = std::max( cmd.ClipRect.x - pData->DisplayPos.x, 0.0f ), y0 = std::max( cmd.ClipRect.y - pData->DisplayPos.y, 0.0f );
				const float x1 = std::min( cmd.ClipRect.z - pData->DisplayPos.x, float( nWidth ) ), y1 = std::min( cmd.ClipRect.w - pData->DisplayPos.y, float( nHeight ) );
				if ( !( x1 > x0 && y1 > y0 ) )
					continue;
				m_nClip[ 0 ] = (int)x0;
				m_nClip[ 1 ] = (int)y0;
				m_nClip[ 2 ] = m_nClip[ 0 ] + int( x1 - x0 );
				m_nClip[ 3 ] = m_nClip[ 1 ] + int( y1 - y0 );

				const ImTextureID id = cmd.GetTexID();
				size_t nTexture = std::find( textures.begin(), textures.end(), id ) - textures.begin();
				if ( nTexture == textures.size() )
				{
					if ( nTexture == kMaxTextures )
					{
						bTooManyTextures = true;
						continue;
					}
					textures.push_back( id );
				}
				bEffects |= ( uState >> kEffectShift ) != 0;
				const uint32_t uWhat = uState | (uint32_t)nTexture;
				const ImDrawIdx *i = pList->IdxBuffer.Data + cmd.IdxOffset, *const iEnd = i + cmd.ElemCount;
				const ImDrawVert *v = pList->VtxBuffer.Data + cmd.VtxOffset;
				const auto White = [ & ]( const ImDrawVert *a, const ImDrawVert *b, const ImDrawVert *c )
				{
					const ImVec2 w = pAtlas->TexUvWhitePixel;
					return id == atlas && a->uv.x == w.x && a->uv.y == w.y && b->uv.x == w.x && b->uv.y == w.y && c->uv.x == w.x && c->uv.y == w.y ? kWhite : 0u;
				};
				for ( ; i + 3 <= iEnd; i += 3 )
				{
					const ImDrawVert *const c[ 3 ] = { &v[ i[ 0 ] ], &v[ i[ 1 ] ], &v[ i[ 2 ] ] };
					const bool bRect = i + 6 <= iEnd && IsRect( i, v );
					Add( c, bRect, uWhat | White( c[ 0 ], c[ 1 ], c[ 2 ] ) );
					if ( bRect )
						i += 3;
				}
			}

		// Each tile's references together, in the order they were made.
		refs.resize( m_pairs.size() );
		uint32_t uAt = 0;
		for ( uint32_t t = 0; t < m_counts.size(); t++ )
			if ( const uint32_t n = m_counts[ t ] )
			{
				tiles.push_back( { Pack( t % m_nTilesX, t / m_nTilesX ), uAt, n } );
				m_counts[ t ] = uAt;
				uAt += n;
			}
		for ( const Pair &p : m_pairs )
			refs[ m_counts[ p.uTile ]++ ] = p.uRef;
	}
}
