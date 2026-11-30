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

TEST_CASE( "hud pixel font: PickStep takes the nearest height, a tie the smaller", "[hud_pixel_font]" )
{
	REQUIRE( PickStep( 1.0f ).height == 5 );
	REQUIRE( PickStep( 6.0f ).height == 5 );
	REQUIRE( PickStep( 12.0f ).height == 10 );
	REQUIRE( PickStep( 17.5f ).height == 14 );
	REQUIRE( PickStep( 18.0f ).height == 21 );
	REQUIRE( PickStep( 100.0f ).height == 35 );
	for ( const Step &s : kSteps )
		REQUIRE( s.height == kFaces[s.face].h * s.scale );
}

TEST_CASE( "hud pixel font: line width drops the gap after the last glyph", "[hud_pixel_font]" )
{
	const Step &s = PickStep( 10.0f ); // 3x5 at x2
	REQUIRE( s.face == 0 );
	REQUIRE( s.scale == 2 );
	REQUIRE( LineWidth( 3, s ) == 22 );
	REQUIRE( LineWidth( 1, PickStep( 7.0f ) ) == 5 );
	REQUIRE( LineWidth( 0, s ) == 0 );
}
