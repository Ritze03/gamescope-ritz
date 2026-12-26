// Where the HUD's visible pixels end up (src/Overlay/HudStyles.cpp): drawn with the real fonts into
// a bitmap and compared with the margin, for every place, font, size, outline and style.
// superdoc/features/fps-display-margin.md.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Overlay/Fonts.h"
#include "Overlay/FpsDisplay.h"
#include "Overlay/HudLayout.h"
#include "Overlay/HudStyles.h"

#include "imgui.h"

using namespace gamescope;

uint64_t get_time_in_nanos() { return 0; }     // main.cpp, not linked here

// HudSensors.cpp, not linked here: the test shows made-up values.
namespace gamescope::hudsensors
{
	bool Available( Source ) { return true; }
	std::vector<Frame> FramesSince( uint64_t ) { return {}; }
}

namespace
{
	// One for all cases (fonts::Get() knows contexts by their address), current while a case runs.
	struct Context
	{
		static inline ImGuiContext *p = nullptr;
		ImGuiContext *pOld = ImGui::GetCurrentContext();
		Context()
		{
			const bool bNew = !p;
			if ( bNew )
				p = ImGui::CreateContext();
			ImGui::SetCurrentContext( p );
			if ( !bNew )
				return;
			ImGuiIO &io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = ImVec2( 4096, 4096 );
			io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
			fonts::Load( 1.0f );
			ImGui::NewFrame();
		}
		~Context() { ImGui::SetCurrentContext( pOld ); }
	};

	// What reaches the screen: how opaque the black (outline, plate) and the text are.
	struct Bitmap
	{
		int w, h;
		std::vector<float> black, text;
		Bitmap( int w_, int h_ ) : w( w_ ), h( h_ ), black( size_t( w_ * h_ ) ), text( size_t( w_ * h_ ) ) {}

		// Everything the HUD draws is an upright quad on whole pixels (the rounded plate apart).
		// Returns false when a visible pixel lies outside the bitmap.
		bool Draw( const ImDrawList &dl )
		{
			bool bInside = true;
			const ImTextureData *pTex = ImGui::GetIO().Fonts->TexData;
			for ( const ImDrawCmd &cmd : dl.CmdBuffer )
				for ( unsigned i = 0; i + 5 < cmd.ElemCount; i += 6 )
				{
					const ImDrawIdx *pIdx = dl.IdxBuffer.Data + cmd.IdxOffset + i;
					const ImDrawVert &a = dl.VtxBuffer[ int( pIdx[0] + cmd.VtxOffset ) ], &b = dl.VtxBuffer[ int( pIdx[2] + cmd.VtxOffset ) ];
					const int x0 = (int)std::lround( a.pos.x ), y0 = (int)std::lround( a.pos.y ), x1 = (int)std::lround( b.pos.x ), y1 = (int)std::lround( b.pos.y );
					const bool bBlack = ( a.col & 0x00ffffffu ) == 0;
					const float flAlpha = (float)( a.col >> 24 ) / 255.0f;
					for ( int y = y0; y < y1; y++ )
						for ( int x = x0; x < x1; x++ )
						{
							const float u = a.uv.x + ( b.uv.x - a.uv.x ) * ( (float)( x - x0 ) + 0.5f ) / (float)( x1 - x0 ),
							            v = a.uv.y + ( b.uv.y - a.uv.y ) * ( (float)( y - y0 ) + 0.5f ) / (float)( y1 - y0 );
							const uint8_t *pPx = (const uint8_t *)const_cast<ImTextureData *>( pTex )->GetPixelsAt( std::min( (int)( u * (float)pTex->Width ), pTex->Width - 1 ), std::min( (int)( v * (float)pTex->Height ), pTex->Height - 1 ) );
							const float c = flAlpha * (float)( pTex->BytesPerPixel == 4 ? pPx[3] : pPx[0] ) / 255.0f;
							if ( x < 0 || y < 0 || x >= w || y >= h )
							{
								bInside &= c * 255.0f < (float)( bBlack ? fpsmath::kInkFloorOutline : fpsmath::kInkFloorFixed );
								continue;
							}
							float &fl = ( bBlack ? black : text )[ size_t( y * w + x ) ];
							fl = 1.0f - ( 1.0f - fl ) * ( 1.0f - c );
						}
				}
			return bInside;
		}
		struct Gaps { int l, t, r, b; };
		Gaps Visible( int nTextFloor ) const
		{
			Gaps g{ w, h, w, h };
			for ( int y = 0; y < h; y++ )
				for ( int x = 0; x < w; x++ )
					if ( black[ size_t( y * w + x ) ] * 255.0f >= (float)fpsmath::kInkFloorOutline - 0.01f || text[ size_t( y * w + x ) ] * 255.0f >= (float)nTextFloor - 0.01f )
						g = { std::min( g.l, x ), std::min( g.t, y ), std::min( g.r, w - 1 - x ), std::min( g.b, h - 1 - y ) };
			return g;
		}
	};

	struct Case { std::string sFont; float flSize; int nScale; };

	// The smallest gap at each anchored edge over all digits, and whether anything was cut off.
	Bitmap::Gaps Gaps( const config::FpsDisplaySettings &cfg, int nStyle, const char *pszSeparator, int nVert, int nHoriz, float flMargin, bool *pbInside, int nW, int nH )
	{
		Bitmap::Gaps all{ 1 << 20, 1 << 20, 1 << 20, 1 << 20 };
		const int nFloor = cfg.color_mode == "inverted" ? fpsmath::kInkFloorInverted : fpsmath::kInkFloorFixed;
		ImVec2 atFirst( -1, -1 );
		for ( char d = '0'; d <= '9'; d++ )
		{
			const std::string s( 3, d ), sText = *pszSeparator ? s + pszSeparator + s : s, sPinned = *pszSeparator ? std::string( "000" ) + pszSeparator + "000" : "000";
			ImDrawList dl( ImGui::GetDrawListSharedData() );
			dl._ResetForNewFrame();
			dl.PushTexture( ImGui::GetIO().Fonts->TexRef );
			dl.PushClipRect( ImVec2( -500, -500 ), ImVec2( 5000, 5000 ) );
			ImVec2 at;
			const auto Place = [ & ]( ImVec2 size )
			{
				at = ImVec2( hudlayout::PlaceAxis( nHoriz, (float)nW, size.x, flMargin ), hudlayout::PlaceAxis( nVert, (float)nH, size.y, flMargin ) );
				return at;
			};
			if ( nStyle == 0 )
			{
				const hudstyle::NumberBox box = hudstyle::LayOutNumber( cfg, sText.c_str(), sPinned.c_str(), nHoriz );
				hudstyle::DrawNumber( &dl, Place( box.size ), cfg, box, sText.c_str(), IM_COL32_WHITE );
			}
			else
			{
				config::FpsDisplaySettings c = cfg;
				c.style = nStyle == 1 ? "strip" : "panel";
				const hudstyle::Hud hud( c, hudstyle::SampleValues( sText, sPinned, IM_COL32_WHITE ), nHoriz );
				hud.Draw( &dl, Place( hud.Size() ) );
			}
			if ( atFirst.x >= 0 )     // the value moves nothing
			{
				REQUIRE( at.x == atFirst.x );
				REQUIRE( at.y == atFirst.y );
			}
			atFirst = at;
			Bitmap bmp( nW, nH );
			*pbInside &= bmp.Draw( dl );
			const Bitmap::Gaps g = bmp.Visible( nFloor );
			all = { std::min( all.l, g.l ), std::min( all.t, g.t ), std::min( all.r, g.r ), std::min( all.b, g.b ) };
		}
		return all;
	}

	void Check( const config::FpsDisplaySettings &cfg, int nStyle, const char *pszSeparator, float flMargin, int nW, int nH )
	{
		for ( int nVert = 0; nVert < 3; nVert++ )
			for ( int nHoriz = 0; nHoriz < 3; nHoriz++ )
			{
				bool bInside = true;
				const Bitmap::Gaps g = Gaps( cfg, nStyle, pszSeparator, nVert, nHoriz, flMargin, &bInside, nW, nH );
				INFO( cfg.font << " size " << cfg.font_size << " scale " << cfg.font_scale_3x5 << " outline " << cfg.outline_strength << " " << cfg.color_mode << " style " << nStyle
					<< " '" << pszSeparator << "' margin " << flMargin << " place " << nVert << nHoriz << ": " << g.l << " " << g.t << " " << g.r << " " << g.b );
				REQUIRE( bInside );
				const int m = (int)flMargin;
				if ( nHoriz == 0 ) REQUIRE( g.l == m );
				if ( nHoriz == 2 ) REQUIRE( g.r == m );
				if ( nVert == 0 ) REQUIRE( g.t == m );
				if ( nVert == 2 ) REQUIRE( g.b == m );
				if ( nVert == 1 ) REQUIRE( std::abs( g.t - g.b ) <= 1 );
			}
	}

	std::vector<Case> Fonts()
	{
		std::vector<Case> v;
		for ( float fl = 10.0f; fl <= 96.0f; fl += fl < 48.0f ? 1.0f : 8.0f )
			v.push_back( { "current", fl, 1 } );
		for ( int n = 1; n <= 4; n++ )
			for ( const char *psz : { "3x5", "5x7" } )
				v.push_back( { psz, 18.0f, n } );
		return v;
	}
	config::FpsDisplaySettings Settings( const Case &c, float flOutline, bool bInverted )
	{
		config::FpsDisplaySettings cfg;
		cfg.font = c.sFont;
		cfg.font_size = c.flSize;
		cfg.font_scale_3x5 = cfg.font_scale_5x7 = c.nScale;
		cfg.outline_strength = flOutline;
		cfg.color_mode = bInverted ? "inverted" : "fixed";
		cfg.background = 0.0f;
		return cfg;
	}
}

TEST_CASE( "hud ink: the number is exactly the margin away from its edges, at every size and outline", "[hud_ink]" )
{
	Context ctx;
	for ( const Case &c : Fonts() )
		for ( float flOutline : { 0.0f, 0.25f, 1.0f, 2.0f, 2.5f, 3.25f, 4.0f } )
			for ( bool bInverted : { false, true } )
				Check( Settings( c, flOutline, bInverted ), 0, "", 0.0f, 260, 130 );
}

TEST_CASE( "hud ink: every margin, and both forms of two numbers", "[hud_ink]" )
{
	Context ctx;
	for ( const Case &c : { Case{ "current", 18, 1 }, Case{ "current", 36, 1 }, Case{ "3x5", 18, 4 }, Case{ "5x7", 18, 3 } } )
		for ( float flOutline : { 0.0f, 1.5f } )
			for ( const char *pszSeparator : { "", " > ", " - " } )
				for ( float flMargin : { 0.0f, 4.0f, 24.0f, 128.0f } )
					Check( Settings( c, flOutline, false ), 0, pszSeparator, flMargin, 420, 300 );
}

TEST_CASE( "hud ink: Strip and Panel without a plate", "[hud_ink]" )
{
	Context ctx;
	for ( const Case &c : { Case{ "current", 10, 1 }, Case{ "current", 14, 1 }, Case{ "current", 18, 1 }, Case{ "current", 23, 1 }, Case{ "3x5", 18, 4 }, Case{ "3x5", 18, 1 }, Case{ "5x7", 18, 3 } } )
		for ( float flOutline : { 0.0f, 2.5f } )
			for ( int nStyle : { 1, 2 } )
				for ( float flMargin : { 0.0f, 8.0f } )
					Check( Settings( c, flOutline, false ), nStyle, "", flMargin, 1700, 330 );
}
