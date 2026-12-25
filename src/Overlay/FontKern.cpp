// The pairs of letters that stand closer together, read from the face's own table. ImGui reads no
// kerning, and its copy of this reader cannot be reached; it also clashes with imgui_internal.h, so
// this file includes no ImGui header.
#include "Fonts.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "imstb_truetype.h"
#pragma GCC diagnostic pop

#include <array>
#include <memory>
#include <unordered_map>

namespace gamescope::fonts
{
	constexpr float kUnknown = 1e3f;

	float Kern( const void *pFontData, uint32_t a, uint32_t b )
	{
		struct Table { stbtt_fontinfo info; float flEm = 0.0f; std::array<float, 65536> em; };
		static std::unordered_map<const void *, std::unique_ptr<Table>> s_Tables;
		if ( a > 255 || b > 255 || !pFontData )
			return 0.0f;
		std::unique_ptr<Table> &p = s_Tables[ pFontData ];
		if ( !p )
		{
			p = std::make_unique<Table>();
			if ( stbtt_InitFont( &p->info, (const unsigned char *)pFontData, 0 ) )
				p->flEm = stbtt_ScaleForMappingEmToPixels( &p->info, 1.0f );
			p->em.fill( kUnknown );
		}
		float &fl = p->em[ (size_t)a << 8 | b ];
		if ( fl == kUnknown )
			fl = p->flEm > 0.0f ? p->flEm * (float)stbtt_GetCodepointKernAdvance( &p->info, (int)a, (int)b ) : 0.0f;
		return fl;
	}
}
