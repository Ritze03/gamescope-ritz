//
// The HUD's "Pixel" font (2026-11-30): two monospaced bitmap faces, 3x5 and 5x7,
// drawn only at whole multiples so every lit pixel is a hard-edged square. Pure
// data and arithmetic, no ImGui, so tests/test_hud_pixel_font.cpp can pin it down.
// The spec, with the reasons, is superdoc/features/hud-pixel-font.md.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace gamescope::hudpixel
{
	constexpr int kGap = 1; // px between glyphs, at scale 1

	struct Face { int w, h; };
	constexpr Face kFaces[2] = { { 3, 5 }, { 5, 7 } };

	// One glyph: a codepoint and up to seven rows, '#' lit, '.' off.
	struct Glyph { uint32_t cp; const char *rows[7]; };

	// Same 22 glyphs in both faces: digits, F P S G, > - · | ×, ▸ ◆, space.
	constexpr Glyph kGlyphs3x5[] = {
		{ '0', { "###", "#.#", "#.#", "#.#", "###" } },
		{ '1', { ".#.", "##.", ".#.", ".#.", "###" } },
		{ '2', { "###", "..#", "###", "#..", "###" } },
		{ '3', { "###", "..#", "###", "..#", "###" } },
		{ '4', { "#.#", "#.#", "###", "..#", "..#" } },
		{ '5', { "###", "#..", "###", "..#", "###" } },
		{ '6', { "###", "#..", "###", "#.#", "###" } },
		{ '7', { "###", "..#", ".#.", ".#.", ".#." } },
		{ '8', { "###", "#.#", "###", "#.#", "###" } },
		{ '9', { "###", "#.#", "###", "..#", "###" } },
		{ '>', { "#..", ".#.", "..#", ".#.", "#.." } },
		{ '-', { "...", "...", "###", "...", "..." } },
		{ 0xB7, { "...", "...", ".#.", "...", "..." } },   // ·
		{ '|', { ".#.", ".#.", ".#.", ".#.", ".#." } },
		{ 0xD7, { "...", "#.#", ".#.", "#.#", "..." } },   // ×
		{ 0x25B8, { "#..", "##.", "###", "##.", "#.." } }, // ▸
		{ 0x25C6, { ".#.", "###", "###", "###", ".#." } }, // ◆
		{ 'F', { "###", "#..", "##.", "#..", "#.." } },
		{ 'P', { "###", "#.#", "###", "#..", "#.." } },
		{ 'S', { ".##", "#..", ".#.", "..#", "##." } },
		{ 'G', { "###", "#..", "#.#", "#.#", "###" } },
		{ ' ', { "...", "...", "...", "...", "..." } },
	};

	constexpr Glyph kGlyphs5x7[] = {
		{ '0', { ".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###." } },
		{ '1', { "..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###." } },
		{ '2', { ".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####" } },
		{ '3', { "####.", "....#", "....#", ".###.", "....#", "....#", "####." } },
		{ '4', { "...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#." } },
		{ '5', { "#####", "#....", "####.", "....#", "....#", "#...#", ".###." } },
		{ '6', { "..##.", ".#...", "#....", "####.", "#...#", "#...#", ".###." } },
		{ '7', { "#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..." } },
		{ '8', { ".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###." } },
		{ '9', { ".###.", "#...#", "#...#", ".####", "....#", "...#.", ".##.." } },
		{ '>', { "#....", ".#...", "..#..", "...#.", "..#..", ".#...", "#...." } },
		{ '-', { ".....", ".....", ".....", "#####", ".....", ".....", "....." } },
		{ 0xB7, { ".....", ".....", ".....", "..#..", ".....", ".....", "....." } },   // ·
		{ '|', { "..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.." } },
		{ 0xD7, { ".....", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "....." } },   // ×
		{ 0x25B8, { "#....", "##...", "###..", "####.", "###..", "##...", "#...." } }, // ▸
		{ 0x25C6, { "..#..", ".###.", "#####", "#####", "#####", ".###.", "..#.." } }, // ◆
		{ 'F', { "#####", "#....", "#....", "####.", "#....", "#....", "#...." } },
		{ 'P', { "####.", "#...#", "#...#", "####.", "#....", "#....", "#...." } },
		{ 'S', { ".####", "#....", "#....", ".###.", "....#", "....#", "####." } },
		{ 'G', { ".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".####" } },
		{ ' ', { ".....", ".....", ".....", ".....", ".....", ".....", "....." } },
	};

	constexpr size_t kGlyphCount = 22;

	// The eight allowed heights. `face` indexes kFaces.
	struct Step { int height, face, scale; };
	constexpr Step kSteps[8] = {
		{ 5, 0, 1 }, { 7, 1, 1 }, { 10, 0, 2 }, { 14, 1, 2 },
		{ 21, 1, 3 }, { 25, 0, 5 }, { 28, 1, 4 }, { 35, 1, 5 },
	};

	// The step whose height is nearest to `fSize`; a tie goes to the smaller step.
	inline const Step &PickStep( float fSize )
	{
		const Step *pBest = &kSteps[0];
		for ( const Step &s : kSteps )
			if ( std::fabs( fSize - (float)s.height ) < std::fabs( fSize - (float)pBest->height ) )
				pBest = &s;
		return *pBest;
	}

	inline int Advance( const Step &s ) { return ( kFaces[s.face].w + kGap ) * s.scale; }

	// `nCells` glyph cells, the gap after the last one dropped.
	inline int LineWidth( int nCells, const Step &s )
	{
		return nCells <= 0 ? 0 : nCells * Advance( s ) - kGap * s.scale;
	}

	// Decodes one UTF-8 codepoint and advances `p`; a malformed byte yields U+FFFD.
	inline uint32_t DecodeUtf8( const char *&p )
	{
		const unsigned char c = (unsigned char)*p++;
		if ( c < 0x80 )
			return c;
		int nExtra = ( c >= 0xF0 ) ? 3 : ( c >= 0xE0 ) ? 2 : ( c >= 0xC0 ) ? 1 : -1;
		if ( nExtra < 0 )
			return 0xFFFD;
		uint32_t cp = c & ( 0x3F >> nExtra );
		while ( nExtra-- > 0 )
		{
			if ( ( (unsigned char)*p & 0xC0 ) != 0x80 )
				return 0xFFFD;
			cp = ( cp << 6 ) | ( (unsigned char)*p++ & 0x3F );
		}
		return cp;
	}

	// The glyph's rows for `cp` in face `nFace`, or nullptr (a blank cell).
	inline const char *const *GlyphRows( int nFace, uint32_t cp )
	{
		const Glyph *pTable = nFace == 0 ? kGlyphs3x5 : kGlyphs5x7;
		for ( size_t i = 0; i < kGlyphCount; i++ )
			if ( pTable[i].cp == cp )
				return pTable[i].rows;
		return nullptr;
	}

	// Number of glyph cells in a UTF-8 string (one per codepoint).
	inline int CountCells( const char *psz )
	{
		int n = 0;
		while ( *psz )
		{
			DecodeUtf8( psz );
			n++;
		}
		return n;
	}
}
