#pragma once

// MouseEvents.h -- Mouse warp's store of relative mouse events (superdoc/features/frame-generation-mouse-warp.md).
//
// The input side (wlserver_mousemotion(), wlserver lock held) Push()es every motion the game is sent, stamped with
// the time it is received; the steamcompmgr thread Drain()s them once per paint into Pacer::Inputs::mouse. Pure
// logic, header only, unit tested (tests/test_mouse_warp.cpp). Its own POD, so wlserver.cpp needs no pacing.h.
//
// OFF COST: a store that is not wanted is one relaxed atomic load per Push() and Drain(); no lock, no write. The
// steamcompmgr thread sets the flag (SetWanted) to "Mouse warp is in force this paint".
//
// FULL STORE: when kCap events are held, the oldest half is folded into ONE event (dx / dy summed, the time of the
// last one folded) and the rest stays in order. `Why a fold and not a drop:` the pacer works on running sums of the
// counts, so a lost event would shift every sum after it; a coarser time for the oldest events only blurs them.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace fgmouse
{
	constexpr int kCap = 2048;

	struct Event { uint64_t ns = 0; float dx = 0.0f, dy = 0.0f; };

	class Store
	{
	public:
		bool Wanted() const { return m_bWanted.load( std::memory_order_relaxed ); }

		// steamcompmgr thread. Any change of state empties the store, so events from before a pause never reach a
		// later paint.
		void SetWanted( bool bWanted )
		{
			if ( m_bWanted.load( std::memory_order_relaxed ) == bWanted )
				return;
			m_bWanted.store( bWanted, std::memory_order_relaxed );
			std::lock_guard<std::mutex> lock( m_Mutex );
			m_nCount = 0;
		}

		// Input side. One relaxed load while not wanted.
		void Push( uint64_t ulNs, float flDx, float flDy )
		{
			if ( !m_bWanted.load( std::memory_order_relaxed ) )
				return;
			// ponytail: one mutex on the input path while Mouse warp is on; a lock-free ring if contention ever shows
			std::lock_guard<std::mutex> lock( m_Mutex );
			if ( m_nCount >= kCap )
				FoldOldestHalf();
			m_Ev[ m_nCount++ ] = Event{ ulNs, flDx, flDy };
		}

		// steamcompmgr thread: moves every stored event, oldest first, to pOut (which holds kCap) and empties the
		// store. Returns the count; 0 without a lock while not wanted.
		int Drain( Event ( &pOut )[ kCap ] )
		{
			if ( !m_bWanted.load( std::memory_order_relaxed ) )
				return 0;
			std::lock_guard<std::mutex> lock( m_Mutex );
			const int n = m_nCount;
			std::memcpy( pOut, m_Ev, size_t( n ) * sizeof( Event ) );
			m_nCount = 0;
			return n;
		}

		int Count() const
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			return m_nCount;
		}

	private:
		void FoldOldestHalf()
		{
			constexpr int nHalf = kCap / 2;
			Event e = m_Ev[ nHalf - 1 ];
			e.dx = 0.0f;
			e.dy = 0.0f;
			for ( int i = 0; i < nHalf; i++ )
			{
				e.dx += m_Ev[ i ].dx;
				e.dy += m_Ev[ i ].dy;
			}
			m_Ev[ 0 ] = e;
			std::memmove( m_Ev + 1, m_Ev + nHalf, size_t( m_nCount - nHalf ) * sizeof( Event ) );
			m_nCount = m_nCount - nHalf + 1;
		}

		std::atomic<bool> m_bWanted{ false };
		mutable std::mutex m_Mutex;
		int m_nCount = 0;
		Event m_Ev[ kCap ];
	};

	// The one store: written by wlserver_mousemotion(), drained by FrameGen_PrePaint().
	inline Store g_Store;
	inline Store &Get() { return g_Store; }
}
