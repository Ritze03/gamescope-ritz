// When a new game frame is painted as soon as it is ready instead of on the next refresh-timer
// tick, on a host that tears. Pure (no clock, no globals), tests/test_arrival_paint.cpp.
// Behaviour and why: superdoc/features/backend-wayland.md, "Tearing".
#pragma once

#include <cstdint>

namespace arrivalpaint
{
	// Proof from presentation feedback that the host really tears. Fed with `presented` of
	// commits that carried the async hint and a new buffer: without the VSYNC kind flag the
	// picture was shown without waiting for a refresh. Unlike the VsyncVerdict (HostShown.h,
	// which starts as "tearing") this starts as NOT proven: painting composited frames on
	// arrival on a host that waits for its vblank only costs GPU time and may queue frames.
	//   - proven after kEngage torn pictures in a row;
	//   - lost at once when 2 of the last 8 waited for the refresh (one alone is tolerated);
	//   - every loss doubles the run needed for the next proof (up to kEngageMax), so a host
	//     that alternates does not switch back and forth; kForget torn in a row reset that.
	class TearProof
	{
	public:
		static constexpr uint32_t kEngage = 16, kEngageMax = 1024, kForget = 2048;

		bool Note( bool bTorn )
		{
			m_uRecent = uint8_t( ( m_uRecent << 1 ) | ( bTorn ? 0u : 1u ) );
			m_uRun = bTorn ? m_uRun + 1 : 0;
			if ( m_bProven )
			{
				if ( __builtin_popcount( m_uRecent ) >= 2 )
				{
					m_bProven = false;
					m_uRun = 0;
					if ( m_uNeed < kEngageMax )
						m_uNeed *= 2;
				}
				else if ( m_uRun >= kForget )
					m_uNeed = kEngage;
			}
			else if ( m_uRun >= m_uNeed )
			{
				m_bProven = true;
				m_uRecent = 0;
			}
			return m_bProven;
		}

		bool Proven() const { return m_bProven; }

	private:
		uint32_t m_uRun = 0, m_uNeed = kEngage;
		uint8_t m_uRecent = 0;   // 1 bits: waited for the refresh
		bool m_bProven = false;
	};

	// The bound on composited paints on arrival (tearing and VRR): at most nPerRefresh of them per
	// refresh, so a game far above the refresh does not have every frame composited for pictures
	// nobody sees. A commit held back stays pending: the next one, or the refresh-timer tick,
	// paints the newest. 0 per refresh = no bound.
	constexpr bool TooSoon( uint64_t ulNow, uint64_t ulLastPaint, uint64_t ulRefreshNs, int nPerRefresh )
	{
		return nPerRefresh > 0 && ulLastPaint && ulNow - ulLastPaint < ulRefreshNs / uint32_t( nPerRefresh );
	}

	// The main loop's tearing case (the game asks for async, Allow tearing is on, the backend can
	// tear, no VRR, frame generation not pacing): paint this commit now?
	//   bOverlayUp      an overlay window is up (Steam, mangoapp): never torn, as before;
	//   bLastComposited the last paint was a full composite;
	//   bHostTears      TearProof, fed by the nested Wayland backend only (false elsewhere, so
	//                   DRM, SDL and OpenVR keep painting composites on the tick).
	// A passthrough paint goes on arrival with or without proof, as it always has.
	constexpr bool PaintOnArrival( bool bOverlayUp, bool bLastComposited, bool bHostTears )
	{
		return !bOverlayUp && ( !bLastComposited || bHostTears );
	}
}
