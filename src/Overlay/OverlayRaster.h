// OverlayRaster.h -- an ImGui frame made ready for the overlays' own shader (shaders/cs_overlay.comp):
// what the graphics card's fixed hardware does with triangles (which pixels each covers, in which
// order they are drawn), split into tiles and done in a compute shader. No Vulkan in here.
//
// `Why:` drawn as graphics, an overlay had to use the game's queue and stood behind the game's frame;
// for that long the desktop held back our finished pictures. superdoc/features/overlay-drawing.md
#pragma once

#include <cstdint>
#include <vector>

#include "imgui.h"

namespace gamescope::raster
{
	constexpr int kGroup = 8, kTile = 16;     // pixels a side: cs_overlay.comp's groups, a tile is 2x2 of them
	constexpr int kMaxTextures = 64;          // in one frame; its descriptor array
	constexpr int kSubPixelBits = 8, kSubPixel = 1 << kSubPixelBits;   // the hardware's grid for corners

	// The bits of Triangle::uWhat below the effect.
	constexpr uint32_t kTextureMask = 0xff, kNearest = 1u << 8, kFlat = 1u << 9, kWhite = 1u << 10, kEffectShift = 16;
	constexpr uint32_t kWholeTile = 1u << 31;   // in Frame::refs: covers its tile, nothing to test

	// As in cs_overlay.comp.
	struct Edge { int32_t a, b, c; uint32_t uFrom; };   // inside: a * x + b * y + c >= 0, x and y counted from pixel uFrom
	struct Triangle
	{
		Edge edge[ 3 ];
		float flFrom[ 2 ];           // the first corner within its pixel, from the pixel's middle
		float flUv[ 6 ];             // there, and per pixel to the right and down
		float flWeight[ 4 ];         // of the second and the third corner, per pixel to the right and down
		uint32_t uColor[ 3 ];
		uint32_t uClipMin, uClipMax; // pixels, x | y << 16, max excluded
		uint32_t uWhat;
	};
	struct Tile { uint32_t uAt, uFirst, uCount; };      // x | y << 16 in tiles; its refs

	struct Frame
	{
		std::vector<Triangle> triangles;
		std::vector<Tile> tiles;             // only those with something in them
		std::vector<uint32_t> refs;          // triangles of each tile, in drawing order
		std::vector<ImTextureID> textures;
		bool bEffects = false;               // needs the shader with the menu's effects
		bool bTooManyTextures = false;       // some were left out

		void Build( const ImDrawData *pData );

	private:
		void Add( const ImDrawVert *const v[ 3 ], bool bRect, uint32_t uWhat );
		void Bin( uint32_t uTile, uint32_t uRef ) { m_pairs.push_back( { uTile, uRef } ); m_counts[ uTile ]++; }
		struct Pair { uint32_t uTile, uRef; };
		std::vector<Pair> m_pairs;
		std::vector<uint32_t> m_counts;
		float m_flScale[ 2 ], m_flMove[ 2 ], m_flHalf[ 2 ];
		int m_nClip[ 4 ], m_nTilesX = 0;
	};

	// What a draw of this frame would put in the texture: the same number, the same picture. Unless a texture
	// got new content under its old name; that has to be in ulSeed. Never 0.
	uint64_t HashDrawData( const ImDrawData *pData, uint64_t ulSeed = 0 );
	// The current context has a font texture that the next draw is to make, fill or drop.
	bool TexturesWait();

	// Never run, only recognised by Build(): ImDrawList::AddCallback( raster::Effect, (void *)nEffect ),
	// nEffect 0 = none.
	void Linear( const ImDrawList *, const ImDrawCmd * );
	void Nearest( const ImDrawList *, const ImDrawCmd * );
	void Effect( const ImDrawList *, const ImDrawCmd * );
	void Reset( const ImDrawList *, const ImDrawCmd * );
}
