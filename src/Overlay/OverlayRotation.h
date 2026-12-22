// Which of an overlay's textures is drawn into next and which one the composite samples
// (2026-12-22; superdoc/features/fps-display.md, "Drawing off the paint's path"). Pure: no
// Vulkan, only the values of two timelines, so tests/test_overlay_rotation.cpp covers it.
//
// Why: the overlay is drawn on the general queue, behind whatever the game has in flight
// there. A paint must not wait for that, so it shows the newest COMPLETE picture and the
// new one appears a paint later.
#pragma once

#include <array>
#include <cstdint>

namespace gamescope
{
	// A slot is: drawing (its draw point has not completed), ready (complete and the newest:
	// shown), read (an unfinished composite still samples it) or free. ulDrawDone and
	// ulReadDone are the completed values of the draw and the composite-read timelines.
	template <int N = 2>
	class OverlayRotation
	{
		static_assert( N >= 2 );
	public:
		static constexpr int kSlots = N;

		// The slot the composite samples: the newest complete picture. With none complete
		// (first frame, resize) the newest submitted one, which the composite has to wait
		// for. -1 = there is no picture.
		int Shown( uint64_t ulDrawDone ) const
		{
			int nBest = -1, nNewest = -1;
			for ( int i = 0; i < N; i++ )
			{
				const uint64_t ulPoint = m_Slots[ i ].ulDraw;
				if ( !ulPoint )
					continue;
				if ( nNewest < 0 || ulPoint > m_Slots[ nNewest ].ulDraw )
					nNewest = i;
				if ( ulPoint <= ulDrawDone && ( nBest < 0 || ulPoint > m_Slots[ nBest ].ulDraw ) )
					nBest = i;
			}
			return nBest >= 0 ? nBest : nNewest;
		}

		// The slot to draw into now, -1 = do not draw: one draw at a time (ImGui's vertex
		// buffers and the crosshair's staging buffer are single-buffered), never the shown
		// picture, never one a composite still reads. With no picture at all any slot does:
		// the draw then has to depend on ReadPoint() on the GPU.
		int Target( uint64_t ulDrawDone, uint64_t ulReadDone ) const
		{
			if ( InFlight( ulDrawDone ) )
				return -1;
			const int nShown = Shown( ulDrawDone );
			int nBest = -1;
			for ( int i = 0; i < N; i++ )
			{
				if ( i == nShown || m_Slots[ i ].ulRead > ulReadDone )
					continue;
				if ( nBest < 0 || m_Slots[ i ].ulDraw < m_Slots[ nBest ].ulDraw )
					nBest = i;
			}
			if ( nBest < 0 && Empty() )
				nBest = 0;
			return nBest;
		}

		bool InFlight( uint64_t ulDrawDone ) const { return ulDrawDone < m_ulSubmitted; }

		bool Empty() const
		{
			for ( const Slot &slot : m_Slots )
				if ( slot.ulDraw )
					return false;
			return true;
		}

		// A draw into nSlot was submitted; it completes the draw timeline's ulPoint.
		void Drawn( int nSlot, uint64_t ulPoint )
		{
			m_Slots[ nSlot ].ulDraw = ulPoint;
			m_ulSubmitted = ulPoint;
		}
		// A composite that samples nSlot was submitted; it completes the read timeline's ulPoint.
		void Read( int nSlot, uint64_t ulPoint ) { m_Slots[ nSlot ].ulRead = ulPoint; }
		// No picture is wanted any more. Draws in flight and reads still count.
		void Invalidate()
		{
			for ( Slot &slot : m_Slots )
				slot.ulDraw = 0;
		}

		uint64_t DrawPoint( int nSlot ) const { return m_Slots[ nSlot ].ulDraw; }
		uint64_t ReadPoint( int nSlot ) const { return m_Slots[ nSlot ].ulRead; }

	private:
		struct Slot { uint64_t ulDraw = 0, ulRead = 0; };
		std::array<Slot, N> m_Slots{};
		uint64_t m_ulSubmitted = 0;
	};
}
