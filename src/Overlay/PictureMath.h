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
