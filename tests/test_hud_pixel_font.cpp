// Unit tests for src/Overlay/HudPixelFont.h: the HUD's Pixel font tables, step
// picking and line width. Pure functions, no ImGui. See
// superdoc/features/hud-pixel-font.md.

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "Overlay/HudPixelFont.h"

using namespace gamescope::hudpixel;

namespace
{
	void CheckFace( const Glyph *pTable, const Face &face )
	{
		for ( size_t i = 0; i < kGlyphCount; i++ )
		{
			for ( int r = 0; r < face.h; r++ )
			{
				REQUIRE( pTable[i].rows[r] != nullptr );
				REQUIRE( (int)std::strlen( pTable[i].rows[r] ) == face.w );
				for ( int c = 0; c < face.w; c++ )
					REQUIRE( ( pTable[i].rows[r][c] == '#' || pTable[i].rows[r][c] == '.' ) );
			}
			for ( int r = face.h; r < 7; r++ )
				REQUIRE( pTable[i].rows[r] == nullptr );
			for ( size_t j = 0; j < i; j++ )
				REQUIRE( pTable[j].cp != pTable[i].cp );
		}
	}
}

TEST_CASE( "hud pixel font: every glyph row has the face's width, 22 glyphs each", "[hud_pixel_font]" )
{
	CheckFace( kGlyphs3x5, kFaces[0] );
	CheckFace( kGlyphs5x7, kFaces[1] );
	STATIC_REQUIRE( sizeof( kGlyphs3x5 ) / sizeof( Glyph ) == kGlyphCount );
	STATIC_REQUIRE( sizeof( kGlyphs5x7 ) / sizeof( Glyph ) == kGlyphCount );
}

TEST_CASE( "hud pixel font: glyph lookup decodes UTF-8 and misses unknown codepoints", "[hud_pixel_font]" )
{
	const char *psz = "7\xC2\xB7\xC3\x97\xE2\x96\xB8\xE2\x97\x86 Z";
	for ( int nFace = 0; nFace < 2; nFace++ )
	{
		const char *p = psz;
		int nFound = 0, nCells = 0;
		while ( *p )
		{
			nFound += GlyphRows( nFace, DecodeUtf8( p ) ) != nullptr;
			nCells++;
		}
		REQUIRE( nCells == 7 );
		REQUIRE( nFound == 6 ); // all but Z
	}
	REQUIRE( CountCells( psz ) == 7 );
}

TEST_CASE( "hud pixel font: PickScale rounds to a whole scale of the face, a tie to the smaller", "[hud_pixel_font]" )
{
	// 3x5 (face 0): heights 5, 10, 15, ...
	REQUIRE( PickScale( 0, 1.0f ).scale == 1 );
	REQUIRE( PickScale( 0, 5.0f ).scale == 1 );
	REQUIRE( PickScale( 0, 7.0f ).scale == 1 );
	REQUIRE( PickScale( 0, 7.5f ).scale == 1 );
	REQUIRE( PickScale( 0, 8.0f ).scale == 2 );
	REQUIRE( PickScale( 0, 18.0f ).scale == 4 );
	REQUIRE( PickScale( 0, 48.0f ).scale == 10 );
	// 5x7 (face 1): heights 7, 14, 21, ...
	REQUIRE( PickScale( 1, 5.0f ).scale == 1 );
	REQUIRE( PickScale( 1, 10.0f ).scale == 1 );
	REQUIRE( PickScale( 1, 10.5f ).scale == 1 );
	REQUIRE( PickScale( 1, 11.0f ).scale == 2 );
	REQUIRE( PickScale( 1, 18.0f ).scale == 3 );
	REQUIRE( PickScale( 1, 48.0f ).scale == 7 );
	for ( int nFace = 0; nFace < 2; nFace++ )
	{
		const Step s = PickScale( nFace, 18.0f );
		REQUIRE( s.face == nFace );
		REQUIRE( s.height == kFaces[nFace].h * s.scale );
	}
}

TEST_CASE( "hud pixel font: line width drops the gap after the last glyph", "[hud_pixel_font]" )
{
	const Step s = PickScale( 0, 10.0f ); // 3x5 at x2
	REQUIRE( s.face == 0 );
	REQUIRE( s.scale == 2 );
	REQUIRE( LineWidth( 3, s ) == 22 );
	REQUIRE( LineWidth( 1, PickScale( 1, 7.0f ) ) == 5 );
	REQUIRE( LineWidth( 0, s ) == 0 );
}
