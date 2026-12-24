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

TEST_CASE( "hud pixel font: every glyph row has the face's width, 37 glyphs each", "[hud_pixel_font]" )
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

TEST_CASE( "hud pixel font: line width drops the gap after the last glyph", "[hud_pixel_font]" )
{
	const Step s = MakeStep( 0, 2 ); // 3x5 at x2
	REQUIRE( s.face == 0 );
	REQUIRE( s.scale == 2 );
	REQUIRE( LineWidth( 3, s ) == 22 );
	REQUIRE( LineWidth( 1, MakeStep( 1, 1 ) ) == 5 );
	REQUIRE( LineWidth( 0, s ) == 0 );
}

TEST_CASE( "hud pixel font: heights are whole multiples of the face", "[hud_pixel_font]" )
{
	for ( int nScale = 1; nScale <= 4; nScale++ )
	{
		REQUIRE( MakeStep( 0, nScale ).height == 5 * nScale );
		REQUIRE( MakeStep( 1, nScale ).height == 7 * nScale );
	}
}

TEST_CASE( "hud pixel font: every character of the Strip and Panel texts has a glyph", "[hud_pixel_font]" )
{
	for ( int nFace = 0; nFace < 2; nFace++ )
		for ( const char *p = "FPS LOW FRAME CPU GPU POWER VRAM RAM MS GB W % \xC2\xB0" "C / 0123456789.->"; *p; )
			REQUIRE( GlyphRows( nFace, DecodeUtf8( p ) ) != nullptr );
}
