// Frame generation on its own output timer: which paint takes longer than the others, by how much, and so when it has
// to start. Pure, so tests/test_framegen_pacing.cpp can pin it; the host (steamcompmgr.cpp FrameGen_*) supplies the numbers.
//
// A paint that is the first to see a new game frame copies it and looks for the UI in it; one that is the first to show
// a new pair of game frames works out their motion. Each hands its picture over later by what that costs (measured: 1.0
// and 0.7 ms on top of 1.1 ms, a third of the game's frames both at once), and an uneven hand-over is seen on a screen
// that tears. Both are known before the paint starts, and the cost hardly varies: so such a paint starts earlier instead.
//
// Why not do that work between two paints: every submission of ours lists the output images, and the host's flip waits
// for the ones still running (superdoc/planning/low-latency-analysis.md, row 12). Work handed to the GPU right after a
// picture would hold up that very picture. Before its own paint it holds up nothing.
#pragma once

#include <algorithm>
#include <cstdint>

namespace fgheadstart
{
	enum Kind : int { Plain = 0, NewFrame = 1, NewPair = 2, Both = NewFrame | NewPair, Kinds = 4 };

	// The last picture's flip is through this long after its hand-over (measured on a tearing host: it lands after 0.3 ms).
	constexpr uint64_t kFlipNs = 500'000;

	class HeadStart
	{
	public:
		// What a paint with these frames has to do; the last paint's are remembered by Paint().
		Kind KindOf( uint64_t ulNewest, uint64_t ulPrev, uint64_t ulCurr ) const
		{
			const bool bPair = ulPrev != 0 && ulCurr != 0 && ulPrev != ulCurr;
			return Kind( ( ulNewest != m_ulNewest ? NewFrame : 0 ) | ( bPair && ( ulPrev != m_ulPrev || ulCurr != m_ulCurr ) ? NewPair : 0 ) );
		}

		Kind Paint( uint64_t ulNewest, uint64_t ulPrev, uint64_t ulCurr )
		{
			const Kind eKind = KindOf( ulNewest, ulPrev, ulCurr );
			m_ulNewest = ulNewest;
			if ( eKind & NewPair )
			{
				m_ulPrev = ulPrev;
				m_ulCurr = ulCurr;
			}
			return eKind;
		}

		// How long a paint of this kind took. Followed in small steps, which settle at the median: one slow paint moves it by 3 %.
		void Took( Kind eKind, double flMs )
		{
			double &fl = m_flMs[ eKind ];
			fl = fl > 0.0 ? fl + std::clamp( flMs - fl, -fl / 32.0, fl / 32.0 ) : flMs;
		}

		// By how much such a paint takes longer than a plain one. 0 until both are known.
		double ExtraMs( Kind eKind ) const
		{
			return m_flMs[ eKind ] > 0.0 && m_flMs[ Plain ] > 0.0 ? std::max( 0.0, m_flMs[ eKind ] - m_flMs[ Plain ] ) : 0.0;
		}

		// When the paint for ulTarget starts: earlier by that much, never later than the target.
		uint64_t StartNs( uint64_t ulTarget, Kind eKind, uint64_t ulLastPaintEnd ) const
		{
			const uint64_t ulExtra = uint64_t( ExtraMs( eKind ) * 1e6 );
			return std::min( ulTarget, std::max( ulTarget - std::min( ulTarget, ulExtra ), ulLastPaintEnd + kFlipNs ) );
		}

	private:
		uint64_t m_ulNewest = 0, m_ulPrev = 0, m_ulCurr = 0;
		double m_flMs[ Kinds ] = {};
	};
}
