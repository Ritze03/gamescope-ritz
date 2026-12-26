// The overlays' triangles and tiles (Overlay/OverlayRaster.h): what cs_overlay.comp reads must name
// exactly the pixels a graphics card would draw, in the order they were drawn.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <set>
#include <vector>

#include "Overlay/OverlayRaster.h"

using namespace gamescope;

static constexpr int W = 200, H = 120;   // not whole tiles

struct Scene
{
	ImGuiContext *pBefore = ImGui::GetCurrentContext(), *pCtx = ImGui::CreateContext();
	ImDrawList list{ nullptr };
	ImDrawData data;
	Scene()
	{
		ImGui::SetCurrentContext( pCtx );
		data.Valid = true;
		data.DisplaySize = ImVec2( W, H );
		data.FramebufferScale = ImVec2( 1, 1 );
		data.CmdLists.push_back( &list );
		data.CmdListsCount = 1;
	}
	~Scene() { ImGui::DestroyContext( pCtx ); ImGui::SetCurrentContext( pBefore ); }
	void Command( ImVec4 clip, int nTexture )
	{
		ImDrawCmd c;
		c.ClipRect = clip;
		c.TexRef = ImTextureRef( (ImTextureID)nTexture );
		c.IdxOffset = list.IdxBuffer.Size;
		list.CmdBuffer.push_back( c );
	}
	void Shape( std::vector<ImVec2> at, std::vector<int> index, ImU32 col = ~0u )
	{
		const int n = list.VtxBuffer.Size;
		for ( ImVec2 p : at )
			list.VtxBuffer.push_back( { p, ImVec2( p.x, p.y ), col } );
		for ( int i : index )
			list.IdxBuffer.push_back( n + i );
		list.CmdBuffer.back().ElemCount += index.size();
	}
};

static int X( uint32_t u ) { return (int16_t)( u & 0xffff ); }
static int Y( uint32_t u ) { return (int16_t)( u >> 16 ); }

// As cs_overlay.comp does it.
static bool Covers( const raster::Triangle &t, bool bWholeTile, int x, int y )
{
	if ( bWholeTile )
		return true;
	bool b = x >= X( t.uClipMin ) && y >= Y( t.uClipMin ) && x < X( t.uClipMax ) && y < Y( t.uClipMax );
	for ( const raster::Edge &e : t.edge )
		b &= int64_t( e.a ) * ( x - X( e.uFrom ) ) + int64_t( e.b ) * ( y - Y( e.uFrom ) ) + e.c >= 0;
	return b;
}

// Shapes drawn at every pixel, in order.
static std::vector<std::vector<uint32_t>> Drawn( const raster::Frame &f )
{
	std::vector<std::vector<uint32_t>> r( W * H );
	std::set<uint32_t> seen;
	for ( const raster::Tile &t : f.tiles )
	{
		CHECK( seen.insert( t.uAt ).second );   // one tile, one entry: two would draw on each other
		REQUIRE( t.uFirst + t.uCount <= f.refs.size() );
		for ( uint32_t i = t.uFirst; i < t.uFirst + t.uCount; i++ )
			for ( int y = Y( t.uAt ) * raster::kTile; y < std::min( H, ( Y( t.uAt ) + 1 ) * raster::kTile ); y++ )
				for ( int x = X( t.uAt ) * raster::kTile; x < std::min( W, ( X( t.uAt ) + 1 ) * raster::kTile ); x++ )
					if ( const uint32_t n = f.refs[ i ] & ~raster::kWholeTile; Covers( f.triangles[ n ], f.refs[ i ] & raster::kWholeTile, x, y ) )
						r[ y * W + x ].push_back( n );
	}
	return r;
}

// The rule itself, worked out for one pixel: corners on the 1/256 grid, a pixel's middle inside, and on
// an edge only if that is a top or a left one.
static bool Inside( const ImVec2 *v, int x, int y )
{
	int64_t q[ 3 ][ 2 ];
	for ( int i = 0; i < 3; i++ )
		q[ i ][ 0 ] = std::llrint( double( v[ i ].x ) * 256 ), q[ i ][ 1 ] = std::llrint( double( v[ i ].y ) * 256 );
	const int64_t px = x * 256 + 128, py = y * 256 + 128;
	int64_t nArea = ( q[ 1 ][ 0 ] - q[ 0 ][ 0 ] ) * ( q[ 2 ][ 1 ] - q[ 0 ][ 1 ] ) - ( q[ 1 ][ 1 ] - q[ 0 ][ 1 ] ) * ( q[ 2 ][ 0 ] - q[ 0 ][ 0 ] );
	if ( nArea == 0 )
		return false;
	for ( int i = 0; i < 3; i++ )
	{
		const int64_t *a = q[ i ], *b = q[ ( i + 1 ) % 3 ];
		if ( nArea < 0 )
			std::swap( a, b );
		const int64_t n = ( b[ 0 ] - a[ 0 ] ) * ( py - a[ 1 ] ) - ( b[ 1 ] - a[ 1 ] ) * ( px - a[ 0 ] );
		const bool bTop = a[ 1 ] == b[ 1 ] && b[ 0 ] > a[ 0 ], bLeft = b[ 1 ] < a[ 1 ];
		if ( n < 0 || ( n == 0 && !bTop && !bLeft ) )
			return false;
	}
	return true;
}

TEST_CASE( "every triangle covers its pixels and no other, in order", "[overlay_raster]" )
{
	std::mt19937 rng( 7 );
	raster::Frame f;
	for ( int nRound = 0; nRound < 60; nRound++ )
	{
		Scene s;
		// Whole pixels and middles too: there the edges' own pixels are decided. Otherwise a little off
		// the 1/256 grid, never half-way on it, where the card's own arithmetic decides. Sizes from
		// slivers to far beyond the picture.
		const float flSpread = nRound % 4 == 3 ? 3000.0f : nRound % 4 == 2 ? 12.0f : 150.0f, flGrid = nRound % 3 == 0 ? 2.0f : 256.0f, flPast = flGrid == 2.0f ? 0.0f : 1.0f / 1024;
		std::uniform_real_distribution<float> mid( 0.0f, W ), off( -flSpread, flSpread );
		std::vector<ImVec2> all;
		s.Command( ImVec4( 0, 0, W, H ), 1 );
		for ( int i = 0; i < 30; i++ )
		{
			const float cx = mid( rng ), cy = mid( rng ) * H / W;
			std::vector<ImVec2> v;
			for ( int k = 0; k < 3; k++ )
				v.push_back( ImVec2( std::round( ( cx + off( rng ) ) * flGrid ) / flGrid + flPast, std::round( ( cy + off( rng ) ) * flGrid ) / flGrid + flPast ) );
			s.Shape( v, { 0, 1, 2 }, 0x01020304u * ( i + 1 ) );
			all.insert( all.end(), v.begin(), v.end() );
		}
		f.Build( &s.data );
		const auto drawn = Drawn( f );
		int nWrong = 0;
		for ( int y = 0; y < H; y++ )
			for ( int x = 0; x < W; x++ )
			{
				std::vector<uint32_t> want;
				for ( int i = 0; i < 30; i++ )
					if ( Inside( &all[ i * 3 ], x, y ) )
						want.push_back( 0x01020304u * ( i + 1 ) );
				std::vector<uint32_t> got;
				for ( uint32_t n : drawn[ y * W + x ] )
					got.push_back( f.triangles[ n ].uColor[ 0 ] );
				nWrong += want != got;
			}
		CAPTURE( nRound, flSpread, flGrid );
		CHECK( nWrong == 0 );
	}
}

TEST_CASE( "a rectangle is one shape, clipped, and marks the tiles it fills", "[overlay_raster]" )
{
	Scene s;
	s.Command( ImVec4( 10, 5, 90.7f, 300 ), 1 );
	s.Shape( { { 0.25f, 0 }, { 150, 0 }, { 150, 40.5f }, { 0.25f, 40.5f } }, { 0, 1, 2, 0, 2, 3 } );
	s.Shape( { { 20, 20 }, { 30, 21 }, { 30, 30 }, { 20, 30 } }, { 0, 1, 2, 0, 2, 3 } );   // not one
	raster::Frame f;
	f.Build( &s.data );
	REQUIRE( f.triangles.size() == 3 );
	const auto drawn = Drawn( f );
	int nWrong = 0, nWhole = 0;
	for ( int y = 0; y < H; y++ )
		for ( int x = 0; x < W; x++ )
			nWrong += ( std::ranges::count( drawn[ y * W + x ], 0u ) != ( x >= 10 && x < 90 && y >= 5 && y < 40 ) );   // 40.5: the middle of row 40 is on the edge, and that is a bottom one
	for ( uint32_t u : f.refs )
		nWhole += ( u & raster::kWholeTile ) != 0;
	CHECK( nWrong == 0 );
	CHECK( nWhole == 4 );   // 16 to 80 across, 16 to 32 down
}

TEST_CASE( "textures, samplers and effects of the commands", "[overlay_raster]" )
{
	Scene s;
	const std::vector<ImVec2> box = { { 0, 0 }, { 9, 0 }, { 9, 9 }, { 0, 9 } };
	const auto Callback = [ & ]( ImDrawCallback fn, int n ) { ImDrawCmd c; c.UserCallback = fn; c.UserCallbackData = (void *)(intptr_t)n; s.list.CmdBuffer.push_back( c ); };
	s.Command( ImVec4( 0, 0, W, H ), 7 ); s.Shape( box, { 0, 1, 2, 0, 2, 3 } );
	Callback( raster::Nearest, 0 );
	s.Command( ImVec4( 0, 0, W, H ), 8 ); s.Shape( box, { 0, 1, 2, 0, 2, 3 } );
	raster::Frame f;
	f.Build( &s.data );
	REQUIRE( f.triangles.size() == 2 );
	CHECK( f.textures == std::vector<ImTextureID>{ 7, 8 } );
	CHECK( !f.bEffects );
	Callback( raster::Effect, 3 );
	s.Command( ImVec4( 0, 0, W, H ), 7 ); s.Shape( box, { 0, 1, 2, 0, 2, 3 } );
	Callback( raster::Reset, 0 );
	s.Command( ImVec4( 0, 0, W, H ), 7 ); s.Shape( box, { 0, 1, 2, 0, 2, 3 } );
	f.Build( &s.data );
	REQUIRE( f.triangles.size() == 4 );
	CHECK( f.bEffects );
	CHECK( ( f.triangles[ 1 ].uWhat & ( raster::kTextureMask | raster::kNearest ) ) == ( 1 | raster::kNearest ) );
	CHECK( f.triangles[ 2 ].uWhat >> raster::kEffectShift == 3 );
	CHECK( ( f.triangles[ 2 ].uWhat & raster::kNearest ) );
	CHECK( ( f.triangles[ 3 ].uWhat & ~raster::kFlat ) == 0 );
}
