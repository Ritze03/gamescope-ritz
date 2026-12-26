// Which of an overlay's textures is drawn into next and which one the composite samples
// (2026-12-22; superdoc/features/fps-display.md, "Drawing off the paint's path"). Pure: no
// Vulkan, only the values of two timelines, so tests/test_overlay_rotation.cpp covers it.
//
// Why: an overlay's draw is a submission of its own, and until 2026-12-26 it stood behind the
// game's work on the graphics queue. A paint must not wait for it, so it shows the newest COMPLETE picture and the
// new one appears a paint later. OverlayStep() is what a paint does about it, the same for the
// HUD, the messages and the menu; MenuPace is when the menu draws itself.
#pragma once

#include <algorithm>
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

		// The slot the composite samples: the newest complete picture, -1 = there is none yet.
		int Shown( uint64_t ulDrawDone ) const
		{
			int nBest = -1;
			for ( int i = 0; i < N; i++ )
				if ( const uint64_t ulPoint = m_Slots[ i ].ulDraw; ulPoint && ulPoint <= ulDrawDone && ( nBest < 0 || ulPoint > m_Slots[ nBest ].ulDraw ) )
					nBest = i;
			return nBest;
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

	// One paint and its overlay picture. bGameRuns: the game delivers frames, so there is one to
	// hold up: then this never waits, whatever is or is not finished. Otherwise it does, for a moment,
	// and shows what it has just drawn (a changed setting over a still game is then current). A long
	// hitch of the game looks the same from here, so the wait has an end: then the last picture stays.
	// bDraw: there is something new to draw. Returns the slot to show, -1 = none yet.
	// Gpu: Drain() waits a moment for the draw in flight, DrawDone() and ReadDone() are the completed values
	// of the two timelines, Draw( nSlot ) submits a draw and reports it to the rotation.
	template <int N, typename Gpu>
	int OverlayStep( OverlayRotation<N> &rotation, Gpu &&gpu, bool bGameRuns, bool bDraw )
	{
		if ( !bGameRuns )
			gpu.Drain();
		if ( bDraw )
			if ( const int nSlot = rotation.Target( gpu.DrawDone(), gpu.ReadDone() ); nSlot >= 0 )
				gpu.Draw( nSlot );
		if ( !bGameRuns )
			gpu.Drain();
		return rotation.Shown( gpu.DrawDone() );
	}

	// A paint somebody asked for: what to do when it is due. ulMade: when it was last asked for,
	// ulPaint: when the last paint began, bFlow: Frame generation makes more than enough pictures, and one
	// between them only disturbs its pacing. So then only when none has come for a while: the game may
	// have stopped. A paint that began after the asking has seen why, and has asked again if need be.
	constexpr uint64_t kPaintServed = ~0ull;
	constexpr uint64_t kFlowGapNs = 20'000'000ull;
	// 0 = ask now, kPaintServed = no need any more, else: look again at that time.
	inline uint64_t PaintAskedFor( uint64_t ulNow, uint64_t ulMade, uint64_t ulPaint, bool bFlow )
	{
		if ( ulPaint > ulMade )
			return kPaintServed;
		return bFlow && ulNow < ulPaint + kFlowGapNs ? ulPaint + kFlowGapNs : 0;
	}

	// When the menu draws itself while the game runs. Not for every picture: with frame generation
	// there are hundreds a second. Its own work comes after the picture is handed over, and it is
	// seen in the next one. Only while the graphics card finishes the menu within kPatience the
	// menu draws before and is in the same picture, so that the pointer is not a picture later on a
	// slow screen; once it does not, nothing waits for a second.
	struct MenuPace
	{
		static constexpr uint64_t kPatience = 500'000ull, kRetry = 1'000'000'000ull;
		enum class When { NotYet, Before, After };

		bool bQuick = true;
		uint64_t ulTryAgain = 0, ulLast = 0;

		// The screen's refresh, from 240 Hz on every second one, from 360 on every third: 120 to
		// 240 a second. Half a refresh early, so that a paint that comes a little sooner counts.
		static uint64_t Interval( int nRefreshMilliHz )
		{
			const uint64_t ulHz = std::max( nRefreshMilliHz, 30'000 ) / 1000;
			const uint64_t ulPeriod = 1'000'000'000ull / ulHz;
			return ulPeriod * std::max<uint64_t>( ulHz / 120, 1 ) - ulPeriod / 2;
		}
		uint64_t Next( int nRefreshMilliHz ) const { return ulLast + Interval( nRefreshMilliHz ); }
		When At( uint64_t ulNow, int nRefreshMilliHz ) const
		{
			return ulNow < Next( nRefreshMilliHz ) ? When::NotYet : bQuick ? When::Before : When::After;
		}
		// Whether a draw is worth waiting for, up to kPatience.
		bool Tries( uint64_t ulNow ) const { return bQuick || ulNow >= ulTryAgain; }
		void Waited( bool bFinished, uint64_t ulNow )
		{
			bQuick = bFinished;
			ulTryAgain = ulNow + kRetry;
		}
	};
}
