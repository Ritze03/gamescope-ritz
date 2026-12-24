// PictureMath.h -- the arithmetic behind the menu's pictures (Pictures*.cpp). Pure: no ImGui,
// no config, no globals; tests/test_pictures.cpp. superdoc/ui/THEME-API.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace gamescope::pictures
{
	struct Span { float a = 0.0f, b = 0.0f; float Width() const { return b - a; } };

	// Lays values end to end into 0..flWidth, each as wide as its share, flGap apart. A value
	// above 0 is at least flMin wide, so a small one stays visible; the others give way for it.
	// 0 or less: an empty span where it would have been.
	inline void StackSpans( std::span<const float> values, std::span<Span> out, float flWidth, float flMin, float flGap )
	{
		size_t n = 0;
		for ( float v : values )
			n += v > 0.0f;
		const float flRoom = std::max( 0.0f, flWidth - flGap * (float)( n > 0 ? n - 1 : 0 ) );
		flMin = n ? std::min( flMin, flRoom / (float)n ) : 0.0f;

		// Which ones are at the minimum: raising one shrinks the rest, so repeat until stable.
		float flUnit = 0.0f;   // width per value for those that are not
		size_t nSmall = 0;
		for ( size_t nPass = 0; nPass <= n; nPass++ )
		{
			float flBig = 0.0f;
			size_t nNow = 0;
			for ( float v : values )
				if ( v > 0.0f )
					( nPass > 0 && v * flUnit < flMin ) ? (void)nNow++ : (void)( flBig += v );
			const bool bStable = nPass > 0 && nNow == nSmall;
			nSmall = nNow;
			flUnit = flBig > 0.0f ? ( flRoom - flMin * (float)nSmall ) / flBig : 0.0f;
			if ( bStable )
				break;
		}

		float x = 0.0f;
		bool bFirst = true;
		for ( size_t i = 0; i < values.size() && i < out.size(); i++ )
		{
			if ( values[ i ] > 0.0f && !bFirst )
				x += flGap;
			const float w = values[ i ] > 0.0f ? std::max( flMin, values[ i ] * flUnit ) : 0.0f;
			out[ i ] = { x, x + w };
			x += w;
			bFirst = bFirst && !( values[ i ] > 0.0f );
		}
	}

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

	// ---- game frames meeting screen refreshes ----------------------------------
	enum class Present { Refresh, Vrr, Tear };   // wait for the next refresh; the screen follows; at once
	struct Meeting
	{
		float flReady = 0.0f, flShown = 0.0f;   // ms
		bool  bSkipped = false;                 // a newer frame took its place
	};

	// Frames finished every flGame ms from flFirst on, on a screen with a refresh every flRefresh
	// ms (at 0, flRefresh, ...). Of two frames for one refresh the newer is shown.
	inline size_t MeetRefreshes( float flGame, float flRefresh, float flFirst, Present eHow, std::span<Meeting> out )
	{
		if ( !( flGame > 0.0f ) || !( flRefresh > 0.0f ) )
			return 0;
		float flFree = 0.0f;   // VRR: the earliest moment the screen can start again
		for ( size_t i = 0; i < out.size(); i++ )
		{
			Meeting &m = out[ i ];
			m.flReady = flFirst + flGame * (float)i;
			const float flNext = m.flReady + flGame;
			switch ( eHow )
			{
				case Present::Tear:    m.flShown = m.flReady; break;
				case Present::Refresh: m.flShown = std::ceil( m.flReady / flRefresh - 1e-3f ) * flRefresh; break;
				case Present::Vrr:     m.flShown = std::max( m.flReady, flFree ); break;
			}
			m.bSkipped = eHow != Present::Tear && m.flShown > m.flReady && flNext <= m.flShown + flRefresh * 1e-3f;
			if ( eHow == Present::Vrr && !m.bSkipped )
				flFree = m.flShown + flRefresh;
		}
		return out.size();
	}

	// ---- frame generation -------------------------------------------------------
	struct Output { float flAt = 0.0f; bool bReal = false; };

	// Pictures shown from flFrom to flTo: one every flOut ms, each showing the game flHold ms
	// earlier (gpu/pacing.h's model). Where that moment is a game frame (every flGame ms from 0 on),
	// the real frame is shown.
	inline size_t GeneratedOutputs( float flGame, float flOut, float flHold, float flFrom, float flTo, std::span<Output> out )
	{
		if ( !( flGame > 0.0f ) || !( flOut > 0.0f ) )
			return 0;
		size_t n = 0;
		for ( int k = (int)std::ceil( ( flFrom - flHold ) / flOut - 1e-3f ); n < out.size(); k++ )
		{
			const float t = flHold + flOut * (float)k;
			if ( t > flTo )
				break;
			const float flFrame = ( t - flHold ) / flGame;
			out[ n++ ] = { t, std::fabs( flFrame - std::round( flFrame ) ) < 0.02f };
		}
		return n;
	}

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
