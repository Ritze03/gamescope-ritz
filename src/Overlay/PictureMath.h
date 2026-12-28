// PictureMath.h -- the arithmetic behind the menu's pictures (Pictures*.cpp). Pure: no ImGui,
// no config, no globals; tests/test_pictures.cpp. superdoc/ui/THEME-API.md.
#pragma once

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

namespace gamescope::pictures
{
	// The middle value; reorders the samples. 0 for none.
	inline float Median( std::span<float> v )
	{
		if ( v.empty() )
			return 0.0f;
		std::nth_element( v.begin(), v.begin() + v.size() / 2, v.end() );
		return v[ v.size() / 2 ];
	}

	// ---- a bar whose parts come and go -------------------------------------------
	// Every part is a share of one fixed length, whatever the sizes are at this moment: a part that grows
	// takes from the others and nothing leaves the bar. The gap between two parts is cut out of both; at
	// the ends of the bar it fades out, so that a last part that vanishes does not leave a hole there.
	struct BarPart { float flSize = 0.0f, x = 0.0f, W = 0.0f; };   // flSize: what glides, any unit
	inline void LayBar( std::span<BarPart> v, float w, float flGap )
	{
		float flAll = 0.0f, at = 0.0f;
		for ( const BarPart &p : v )
			flAll += std::max( 0.0f, p.flSize );
		const auto Cut = [ & ]( float x ) { return flGap * 0.5f * std::min( 1.0f, std::max( 0.0f, std::min( x, w - x ) ) / std::max( flGap, 0.001f ) ); };
		for ( BarPart &p : v )
		{
			const float a = std::min( at, w ), b = std::min( w, a + ( flAll > 0.0f ? std::max( 0.0f, p.flSize ) / flAll * w : 0.0f ) );
			at = &p == &v.back() && flAll > 0.0f ? w : b;
			p.x = a + Cut( a );
			p.W = std::max( 0.0f, at - Cut( at ) - p.x );
		}
	}

	// ---- frame generation -------------------------------------------------------
	// The hold the settings lead to with a steady game (LowLatencyDelayMs / SmoothnessDelayMs in
	// gpu/pacing.h without their jitter share).
	inline float SteadyHold( float flGame, float flOut, bool bSmoothness )
	{
		return bSmoothness ? flGame + std::min( 2.0f, flGame * 0.5f ) : std::max( 0.0f, flGame - flOut );
	}

	// Picture j on the screen, counted from the one that belongs to game frame 0, with r (1 or more)
	// pictures for one frame of a steady game: what the pacer (gpu/pacing.h, Generate) puts there.
	// Smoothness: every picture is made for its own moment. The hold is longer than one frame of the
	// game, so the content never reaches the newest frame, and an older one is never shown as it is,
	// however close the moment is. Low latency: the content reaches the newest frame with the last
	// picture before the next frame comes, so each frame of the game is shown once; the pictures
	// before it lie in the pair that ends with it. tests/test_framegen_pacing.cpp runs the pacer
	// against this.
	struct ShownPicture
	{
		int   nFrame = 0;     // the frame of the game, or the first of the two a made one lies between
		float flAt = 0.0f;    // 0..1 between them
		bool  bMade = false;
	};
	inline ShownPicture ShownAt( int j, float r, bool bSmoothness )
	{
		constexpr float e = 0.002f;
		const auto Split = [ & ]( float x ) { const int n = (int)std::floor( x + e ); return ShownPicture{ n, std::max( 0.0f, x - (float)n ), true }; };
		if ( bSmoothness )
			return Split( (float)j / r );
		const int n = Split( (float)j / r ).nFrame;
		if ( j == 0 || n > Split( (float)( j - 1 ) / r ).nFrame )
			return { n, 0.0f, false };
		ShownPicture s = Split( (float)( j - 1 ) / r );
		s.flAt = std::min( s.flAt + 1.0f / r, 0.98f );
		return s;
	}
	// The ratio the row of pictures is drawn with: it stays while the rates only wobble (3 %), and
	// one that is nearly whole is whole.
	inline float CalmRatio( float flShown, float flNow )
	{
		if ( const float n = std::round( flNow ); n >= 1.0f && std::fabs( flNow - n ) < 0.02f * n )
			flNow = n;
		return flShown > 0.0f && std::fabs( flNow - flShown ) < 0.03f * flShown ? flShown : flNow;
	}

	// Graphics card time per frame of the game, ms, on a Radeon RX 7900 XTX at 1080p with one new
	// frame in between; what each further one adds; and the same with Quality on Performance.
	// Measured: superdoc/features/frame-generation-v4.md, "Cost". Learned: the library's
	// ML-FG-TESTING.md; each further frame is made the way V1 makes it. V1's and V2's Performance:
	// its INTEGRATION.md, another run (bRough). In the order of the Motion version's values.
	struct MotionCost { float flQuality, flPerformance, flMore; bool bRough; };
	inline constexpr MotionCost kMotionCost[] = {
		{ 0.36f, 0.19f, 0.08f, true },  { 0.34f, 0.19f, 0.125f, true }, { 1.40f, 1.10f, 0.08f, false },
		{ 1.13f, 0.60f, 0.265f, false }, { 1.20f, 0.67f, 0.34f, false }, { 1.48f, 0.82f, 0.27f, false },
		{ 1.56f, 0.89f, 0.34f, false }, { 1.00f, 0.64f, 0.305f, false }, { 1.08f, 0.73f, 0.37f, false } };
	// V4's advanced edge detection (framegen.v4_edge_detection): what it adds to the above under V4 and V4 Hybrid, Performance first,
	// then Quality. Measured the same way, against V4 without it in the same run (frame-generation-v4.md, "Time in the product").
	// Quality's figures are provisional (V4 Hybrid's on one hard pair, used for V4 too) and not measured on Performance (< 0).
	inline constexpr MotionCost kEdgeCost[ 2 ][ 2 ] = {
		{ { 0.054f, 0.005f, 0.001f, false }, { 0.056f, 0.005f, 0.002f, false } },
		{ { 0.65f, -1.0f, 0.125f, false }, { 0.65f, -1.0f, 0.125f, false } } };
	// flMade: pictures made for one frame of the game (not whole with a target).
	inline float MotionCostMs( int nVersion, bool bPerformance, float flMade = 1.0f )
	{
		const MotionCost &c = kMotionCost[ nVersion ];
		return ( bPerformance ? c.flPerformance : c.flQuality ) + c.flMore * ( std::max( 0.0f, flMade ) - 1.0f );
	}
	// What the edge detection (1 Performance, 2 Quality) adds to the above for Motion version V4 (nVersion 7) or V4 Hybrid (8), 0 for
	// Off, every other version and a figure that was not measured (EdgeCostUnmeasured).
	inline float EdgeCostMs( int nVersion, int nEdges, bool bPerformance, float flMade = 1.0f )
	{
		if ( ( nVersion != 7 && nVersion != 8 ) || nEdges < 1 || nEdges > 2 )
			return 0.0f;
		const MotionCost &e = kEdgeCost[ nEdges - 1 ][ nVersion - 7 ];
		if ( bPerformance && e.flPerformance < 0.0f )
			return 0.0f;
		return ( bPerformance ? e.flPerformance : e.flQuality ) + e.flMore * ( std::max( 0.0f, flMade ) - 1.0f );
	}
	inline bool EdgeCostUnmeasured( int nVersion, int nEdges, bool bPerformance )
	{
		return bPerformance && ( nVersion == 7 || nVersion == 8 ) && nEdges >= 1 && nEdges <= 2
			&& kEdgeCost[ nEdges - 1 ][ nVersion - 7 ].flPerformance < 0.0f;
	}

	// ---- motion blur --------------------------------------------------------------
	// Sample i of n: its weight against the strongest one. Gaussian: the ends carry e^-2 of the middle.
	inline float BlurWeight( int i, int n, bool bGaussian )
	{
		if ( !bGaussian || n < 2 )
			return 1.0f;
		const float x = 2.0f * (float)i / (float)( n - 1 ) - 1.0f;
		return std::exp( -2.0f * x * x );
	}

	// ---- audio dynamics --------------------------------------------------------------
	// The steady output level for a steady input level, dB: the soft-knee compressor, the make-up
	// and the limiter of Audio/Dynamics.cpp.
	inline constexpr float kKneeDb = 6.0f;
	inline float DynamicsOutDb( float flIn, float flThreshold, float flRatio, float flMakeup, float flCeiling )
	{
		const float flSlope = 1.0f - 1.0f / std::max( 1.0f, flRatio ), flOver = flIn - flThreshold;
		float flReduction = 0.0f;
		if ( 2.0f * flOver >= kKneeDb )
			flReduction = flSlope * flOver;
		else if ( 2.0f * flOver > -kKneeDb )
		{
			const float k = flOver + 0.5f * kKneeDb;
			flReduction = flSlope * k * k / ( 2.0f * kKneeDb );
		}
		return std::min( flIn - flReduction + flMakeup, flCeiling );
	}

	// ---- shapes in shapes --------------------------------------------------------------
	struct Box { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };

	// The largest box of shape w : h in the middle of `in`.
	inline Box Fit( const Box &in, float w, float h )
	{
		if ( !( w > 0.0f ) || !( h > 0.0f ) )
			return { in.x + in.w * 0.5f, in.y + in.h * 0.5f, 0.0f, 0.0f };
		const float s = std::min( in.w / w, in.h / h );
		return { in.x + ( in.w - w * s ) * 0.5f, in.y + ( in.h - h * s ) * 0.5f, w * s, h * s };
	}

	// ---- the "?" -----------------------------------------------------------------------
	// It stands in a corner of the picture: 0 bottom right, 1 top right, 2 bottom left, 3 top left.
	inline Box HelpAt( int nCorner, float w, float h )
	{
		const float r = 10.0f, e = 17.0f;
		return { ( nCorner & 2 ? e : w - e ) - r, ( nCorner & 1 ? e : h - e ) - r, 2.0f * r, 2.0f * r };
	}
	// The one that hides nothing of `taken` (texts and named parts): where it is, as long as that is
	// free, else the first free one; if none is, where it covers least. What fills half of the
	// picture is its ground and counts for nothing.
	inline int HelpCorner( int nNow, float w, float h, const std::vector<Box> &taken )
	{
		int nBest = nNow;
		float flBest = FLT_MAX;
		for ( const int n : { nNow, 0, 1, 2, 3 } )
		{
			const Box at = HelpAt( n, w, h );
			float flHidden = 0.0f;
			for ( const Box &b : taken )
				if ( b.w * b.h < 0.5f * w * h )
					flHidden += std::max( 0.0f, std::min( at.x + at.w, b.x + b.w ) - std::max( at.x, b.x ) ) * std::max( 0.0f, std::min( at.y + at.h, b.y + b.h ) - std::max( at.y, b.y ) );
			if ( flHidden < flBest )
			{
				flBest = flHidden;
				nBest = n;
			}
		}
		return nBest;
	}

}
