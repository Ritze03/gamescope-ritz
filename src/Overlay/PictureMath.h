// PictureMath.h -- the arithmetic behind the menu's pictures (Pictures*.cpp). Pure: no ImGui,
// no config, no globals; tests/test_pictures.cpp. superdoc/ui/THEME-API.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace gamescope::pictures
{
	// ---- the frame-time history ------------------------------------------------
	// nCols columns out of the newest samples (oldest first), nSlots samples wide, newest at the
	// right; a column holding several samples shows the highest. Returns the highest of all.
	inline float HistoryColumns( std::span<const float> samples, size_t nSlots, std::span<float> cols )
	{
		std::fill( cols.begin(), cols.end(), 0.0f );
		float flTop = 0.0f;
		if ( cols.empty() || nSlots == 0 )
			return flTop;
		const size_t nSkip = samples.size() > nSlots ? samples.size() - nSlots : 0;
		const size_t nPad = nSlots - ( samples.size() - nSkip );
		for ( size_t i = nSkip; i < samples.size(); i++ )
		{
			float &c = cols[ std::min( cols.size() - 1, ( nPad + i - nSkip ) * cols.size() / nSlots ) ];
			c = std::max( c, samples[ i ] );
			flTop = std::max( flTop, samples[ i ] );
		}
		return flTop;
	}

	// The middle value; reorders the samples. 0 for none.
	inline float Median( std::span<float> v )
	{
		if ( v.empty() )
			return 0.0f;
		std::nth_element( v.begin(), v.begin() + v.size() / 2, v.end() );
		return v[ v.size() / 2 ];
	}

	// ---- frame generation -------------------------------------------------------
	// The hold the settings lead to with a steady game (LowLatencyDelayMs / SmoothnessDelayMs in
	// gpu/pacing.h without their jitter share).
	inline float SteadyHold( float flGame, float flOut, bool bSmoothness )
	{
		return bSmoothness ? flGame + std::min( 2.0f, flGame * 0.5f ) : std::max( 0.0f, flGame - flOut );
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

	// The whole factor that shows nW x nH pixels as large as they fit in w x h; at least 1.
	inline int WholeZoom( float w, float h, int nW, int nH, int nMax )
	{
		if ( nW <= 0 || nH <= 0 )
			return 1;
		return std::clamp( (int)std::min( w / (float)nW, h / (float)nH ), 1, nMax );
	}
}
