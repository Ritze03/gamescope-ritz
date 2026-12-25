// RateTrace.h -- the game's rate over the last seconds and the number the HUD shows for it, for the
// picture of the HUD's Update mode. No drawing, so tests/test_pictures.cpp can check it.
#pragma once

#include "FpsDisplay.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>

namespace gamescope::pictures
{
	// The game's rate in slices of a thirtieth of a second, and the HUD's number worked out
	// from them the way FpsDisplay.cpp does it from the frames.
	inline constexpr int kPerSecond = 30, kShown = 3 * kPerSecond;
	struct RateTrace
	{
		std::deque<float> aBins;      // fps
		uint64_t ulFirst = 0;         // the number of aBins[ 0 ], counted since the start
		double flTime = 0.0;          // ms in the slice being filled
		double flSum = 0.0;           // ms of the nIn frames since the last slice
		int nIn = 0;

		void Push( float fps )
		{
			aBins.push_back( fps );
			while ( aBins.size() > 5 * kPerSecond )
			{
				aBins.pop_front();
				ulFirst++;
			}
		}
		void Frame( float ms )
		{
			flTime += ms;
			flSum += ms;
			nIn++;
			constexpr double kSlice = 1000.0 / kPerSecond;
			if ( flTime < kSlice )
				return;
			const float fps = (float)( 1000.0 * nIn / flSum );
			int n = 0;
			for ( ; flTime >= kSlice && n < 5 * kPerSecond; flTime -= kSlice, n++ )
				Push( fps );
			nIn = 0;
			flSum = 0.0;
		}
		void Example()
		{
			*this = RateTrace();
			for ( int i = -2 * kPerSecond; i <= kShown; i++ )
				Push( 72.0f + 9.0f * std::sin( (float)i / 7.0f ) + 6.0f * std::sin( (float)i / 2.3f + 1.0f ) + 4.0f * std::sin( (float)i * 1.7f ) + ( i > 52 && i < 57 ? -22.0f : 0.0f ) );
		}
		float Mean( int64_t a, int64_t b ) const   // of the slices a .. b-1
		{
			float sum = 0.0f;
			int n = 0;
			for ( int64_t i = std::max<int64_t>( a, (int64_t)ulFirst ); i < b && i < (int64_t)( ulFirst + aBins.size() ); i++, n++ )
				sum += aBins[ i - ulFirst ];
			return n ? sum / (float)n : 0.0f;
		}
		float Hud( int64_t i, bool bImmediate ) const
		{
			if ( bImmediate )   // the last finished tenth of a second
			{
				constexpr int k = kPerSecond / 10;
				const int64_t a = i / k * k;
				return Mean( a - k, a );
			}
			const int64_t a = i / kPerSecond * kPerSecond;
			const float to = Mean( a - kPerSecond, a ), from = Mean( a - 2 * kPerSecond, a - kPerSecond );
			return from <= 0.0f ? to : fpsmath::GlideValue( from, to, (uint64_t)( i - a ) * 1'000'000'000ull / kPerSecond );
		}
	};
}
