// The automatic scale: how much bigger the overlay is drawn on a bigger output
// (2026-12-24, superdoc/features/appearance.md). Pure, no ImGui.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace gamescope::ui
{
	// std::isfinite() may fold to `true`: the project builds with -ffast-math. The
	// exponent bits cannot.
	inline bool IsFiniteBits( double fl )
	{
		return ( ( std::bit_cast<uint64_t>( fl ) >> 52 ) & 0x7FF ) != 0x7FF;
	}

	// THE ONE FUNCTION A THEME REPLACES. Output size -> base factor; the user's
	// UI scale multiplies it.
	//
	// The height decides: the overlay is authored for 1080 lines, and below that
	// it keeps its size and scrolls. The width only holds it back, so a portrait
	// output does not get a menu too wide for it, while 21:9 follows its height.
	inline float AutoScaleFor( uint32_t uWidth, uint32_t uHeight )
	{
		// Not in proportion: with a plain factor 2 at 4K you would see exactly as much as at 1080p.
		// ^.8 shows 15 % more there. In steps of .05, so fonts are baked for few sizes.
		const float flRaw = std::max( std::min( (float)uHeight / 1080.0f, (float)uWidth / 1440.0f ), 1.0f );
		return std::clamp( std::round( std::pow( flRaw, 0.8f ) * 20.0f ) / 20.0f, 1.0f, 3.0f );
	}

	// A scale stored before the automatic factor existed was the WHOLE scale, so
	// it is divided by the factor: the menu then opens at the size it had.
	// Exactly 1.0 stays: that user never chose a size and gets the automatic one.
	inline float ConvertStoredScale( float flStored, float flAutoScale )
	{
		if ( flStored == 1.0f || !IsFiniteBits( flStored ) || !( flAutoScale > 0.0f ) )
			return 1.0f;
		return std::clamp( flStored / flAutoScale, 0.5f, 2.0f );
	}

	// The user's factor: the new key, or the old one converted while there is none.
	inline float UserScale( const std::optional<float> &oNew, float flOldKey, float flAutoScale )
	{
		return oNew ? std::clamp( *oNew, 0.5f, 2.0f ) : ConvertStoredScale( flOldKey, flAutoScale );
	}

	// Decides when a new output size is acted on. The first one counts at once
	// (nothing is on screen yet); a later one only after it has stood still, so
	// dragging a window edge does not re-bake the fonts at every step.
	class ScaleSettler
	{
	public:
		static constexpr uint64_t kSettleNanos = 400'000'000ull;

		// Every frame. Returns the size to act on, once per change.
		struct Size { uint32_t uWidth = 0, uHeight = 0; bool operator==( const Size & ) const = default; };
		std::optional<Size> Update( Size now, uint64_t ulNowNanos )
		{
			if ( now.uWidth == 0 || now.uHeight == 0 )
				return std::nullopt;
			if ( !( now == m_Seen ) )
			{
				m_Seen = now;
				m_ulSince = ulNowNanos;
				m_bSettled = false;
				if ( m_Applied.uWidth == 0 )
				{
					m_Applied = now;
					return now;
				}
			}
			if ( m_bSettled || ulNowNanos - m_ulSince < kSettleNanos )
				return std::nullopt;
			m_bSettled = true;
			if ( now == m_Applied )
				return std::nullopt;
			m_Applied = now;
			return now;
		}

		// The current size has stood still for kSettleNanos.
		bool Settled() const { return m_bSettled; }

	private:
		Size     m_Seen, m_Applied;
		uint64_t m_ulSince = 0;
		bool     m_bSettled = false;
	};
}
