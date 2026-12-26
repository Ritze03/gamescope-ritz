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
	// Room for what is drawn past the screen's edges, so nothing cut off goes unseen.
	constexpr int kPast = 12;
	struct Bitmap
	{
		int w, h;
		std::vector<float> black, text;
		Bitmap( int w_, int h_ ) : w( w_ + 2 * kPast ), h( h_ + 2 * kPast ), black( size_t( w * h ) ), text( size_t( w * h ) ) {}

		// Everything the HUD draws is an upright quad on whole pixels (the rounded plate apart).
		// `bWhole`: check that, or the screen would show it blurred where this does not.
		void Draw( const ImDrawList &dl, bool bWhole )
		{
			const ImTextureData *pTex = ImGui::GetIO().Fonts->TexData;
			for ( const ImDrawCmd &cmd : dl.CmdBuffer )
				for ( unsigned i = 0; i + 5 < cmd.ElemCount; i += 6 )
				{
					const ImDrawIdx *pIdx = dl.IdxBuffer.Data + cmd.IdxOffset + i;
					const ImDrawVert &a = dl.VtxBuffer[ int( pIdx[0] + cmd.VtxOffset ) ], &b = dl.VtxBuffer[ int( pIdx[2] + cmd.VtxOffset ) ];
					const int x0 = (int)std::lround( a.pos.x ), y0 = (int)std::lround( a.pos.y ), x1 = (int)std::lround( b.pos.x ), y1 = (int)std::lround( b.pos.y );
					if ( bWhole )
						for ( const auto &[ fl, n ] : { std::pair{ a.pos.x, x0 }, std::pair{ a.pos.y, y0 }, std::pair{ b.pos.x, x1 }, std::pair{ b.pos.y, y1 } } )
							if ( std::fabs( fl - (float)n ) > 0.01f )
								FAIL( "off the pixel grid: " << fl );
					const bool bBlack = ( a.col & 0x00ffffffu ) == 0;
					const float flAlpha = bBlack ? (float)( a.col >> 24 ) / 255.0f : 1.0f;     // dimmed text (a unit) ends where it would undimmed
					for ( int y = std::max( y0, -kPast ); y < std::min( y1, h - kPast ); y++ )
						for ( int x = std::max( x0, -kPast ); x < std::min( x1, w - kPast ); x++ )
						{
							const float u = a.uv.x + ( b.uv.x - a.uv.x ) * ( (float)( x - x0 ) + 0.5f ) / (float)( x1 - x0 ),
							            v = a.uv.y + ( b.uv.y - a.uv.y ) * ( (float)( y - y0 ) + 0.5f ) / (float)( y1 - y0 );
							const uint8_t *pPx = (const uint8_t *)const_cast<ImTextureData *>( pTex )->GetPixelsAt( std::min( (int)( u * (float)pTex->Width ), pTex->Width - 1 ), std::min( (int)( v * (float)pTex->Height ), pTex->Height - 1 ) );
							const float c = flAlpha * (float)( pTex->BytesPerPixel == 4 ? pPx[3] : pPx[0] ) / 255.0f;
							float &fl = ( bBlack ? black : text )[ size_t( ( y + kPast ) * w + x + kPast ) ];
							fl = 1.0f - ( 1.0f - fl ) * ( 1.0f - c );
						}
				}
		}
		// How much a pixel changes the screen: the drawn opacity, or what the text's own blend makes of it.
		struct Gaps { int l, t, r, b; };
		Gaps Visible( int nTextFloor ) const
		{
			Gaps g{ w, h, w, h };
			for ( int y = 0; y < h; y++ )
				for ( int x = 0; x < w; x++ )
				{
					const float b = black[ size_t( y * w + x ) ], t = text[ size_t( y * w + x ) ];
					if ( ( b > 0.0f && ( 1.0f - ( 1.0f - b ) * ( 1.0f - t ) ) * 255.0f >= (float)fpsmath::kEdgeFloorDrawn - 0.01f ) || t * 255.0f >= (float)nTextFloor - 0.01f )
						g = { std::min( g.l, x - kPast ), std::min( g.t, y - kPast ), std::min( g.r, w - 1 - x - kPast ), std::min( g.b, h - 1 - y - kPast ) };
				}
			return g;
		}
	};

	struct Case { std::string sFont; float flSize; int nScale; };

	// The smallest gap at each anchored edge over all digits, and whether anything was cut off.
	Bitmap::Gaps Gaps( const config::FpsDisplaySettings &cfg, int nStyle, const char *pszSeparator, int nVert, int nHoriz, float flMargin, int nW, int nH )
	{
		Bitmap::Gaps all{ 1 << 20, 1 << 20, 1 << 20, 1 << 20 };
		const int nFloor = cfg.color_mode == "inverted" ? fpsmath::kEdgeFloorInverted : fpsmath::kEdgeFloorFixed;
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
			bmp.Draw( dl, nStyle == 0 );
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
				const Bitmap::Gaps g = Gaps( cfg, nStyle, pszSeparator, nVert, nHoriz, flMargin, nW, nH );
				INFO( cfg.font << " size " << cfg.font_size << " scale " << cfg.font_scale_3x5 << " outline " << cfg.outline_strength << " " << cfg.color_mode << " style " << nStyle
					<< " '" << pszSeparator << "' margin " << flMargin << " place " << nVert << nHoriz << ": " << g.l << " " << g.t << " " << g.r << " " << g.b );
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
		for ( float flOutline : { 0.0f, 1.0f, 2.0f, 2.5f, 3.25f, 4.0f } )
			for ( bool bInverted : { false, true } )
				Check( Settings( c, flOutline, bInverted ), 0, "", 0.0f, 260, 130 );
}

TEST_CASE( "hud ink: a fainter outline does not move the number", "[hud_ink]" )
{
	Context ctx;
	for ( const Case &c : Fonts() )
		if ( c.sFont == "current" )
			for ( float flOutline : { 0.25f, 0.5f, 0.75f } )
			{
				const auto a = hudstyle::LayOutNumber( Settings( c, flOutline, false ), "123", "000", 2 ), b = hudstyle::LayOutNumber( Settings( c, 1.0f, false ), "123", "000", 2 );
				REQUIRE( ( a.size.x == b.size.x && a.size.y == b.size.y && a.pen.x == b.pen.x && a.pen.y == b.pen.y ) );
			}
}

// The user's picture (2026-12-26): 13 px, outline 1, bottom right, margin 0, and the last row of the screen
// was the game. The old check called 6 % black a visible row, so it passed. Here a person's view of it: the
// last row and column hold solid black, and nothing darker than a haze is lost past them.
TEST_CASE( "hud ink: 102 > 216 at 13 px stands on the last row", "[hud_ink]" )
{
	Context ctx;
	const config::FpsDisplaySettings cfg = Settings( { "current", 13, 1 }, 1.0f, false );
	const hudstyle::NumberBox box = hudstyle::LayOutNumber( cfg, "102 > 216", "000 > 000", 2 );
	ImDrawList dl( ImGui::GetDrawListSharedData() );
	dl._ResetForNewFrame();
	dl.PushTexture( ImGui::GetIO().Fonts->TexRef );
	dl.PushClipRect( ImVec2( -500, -500 ), ImVec2( 5000, 5000 ) );
	hudstyle::DrawNumber( &dl, ImVec2( 97.0f - box.size.x, 36.0f - box.size.y ), cfg, box, "102 > 216", IM_COL32_WHITE );
	Bitmap bmp( 97, 36 );
	bmp.Draw( dl, true );
	const auto Black = [ & ]( bool bRow, int n )
	{
		float fl = 0.0f;
		for ( int i = 0; i < ( bRow ? bmp.w : bmp.h ); i++ )
			fl = std::max( fl, bmp.black[ size_t( bRow ? ( n + kPast ) * bmp.w + i : i * bmp.w + n + kPast ) ] );
		return fl;
	};
	INFO( "rows 33..36: " << Black( true, 33 ) << " " << Black( true, 34 ) << " " << Black( true, 35 ) << " " << Black( true, 36 ) << "; columns 95..97: " << Black( false, 95 ) << " " << Black( false, 96 ) << " " << Black( false, 97 ) );
	CHECK( Black( true, 35 ) > 0.9f );
	CHECK( Black( true, 36 ) < 0.2f );
	CHECK( Black( false, 96 ) > 0.5f );
	CHECK( Black( false, 97 ) < 0.1f );
}

TEST_CASE( "hud ink: every margin, and both forms of two numbers", "[hud_ink]" )
{
	Context ctx;
	for ( const Case &c : { Case{ "current", 18, 1 }, Case{ "current", 36, 1 }, Case{ "3x5", 18, 4 }, Case{ "5x7", 18, 3 } } )
		for ( float flOutline : { 0.0f, 1.5f } )
			for ( const char *pszSeparator : { "", " > ", " - " } )
				for ( float flMargin : { 0.0f, 4.0f, 24.0f, 128.0f } )
					Check( Settings( c, flOutline, false ), 0, pszSeparator, flMargin, 420, 300 );
	// The user's "FPS shown: both", in the corners' two extremes, at every size.
	for ( const Case &c : Fonts() )
		for ( float flOutline : { 0.0f, 1.0f } )
			for ( const char *pszSeparator : { " > ", " - " } )
				Check( Settings( c, flOutline, false ), 0, pszSeparator, 0.0f, 520, 120 );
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
