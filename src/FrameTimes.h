// The game's last frame times, HUD or not (2026-12-24, superdoc/ui/THEME-API.md).
// One writer (the thread that signals commits, commit.cpp), any reader, no lock: one
// relaxed store and one release store per game frame. Pure; tests/test_theme_api.cpp.
//
// A sample is the time between two finished game frames. A game that finishes frames
// in batches writes ~0 and ~2x pairs (superdoc/features/fps-display.md); a graph
// that should look calm averages neighbours.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace frametimes
{
	constexpr size_t kFrames = 240;

	class Ring
	{
	public:
		void Push( uint64_t ulFrametimeNs )
		{
			const uint64_t n = m_ulCount.load( std::memory_order_relaxed );
			m_aflMs[ n % kSlots ].store( float( ulFrametimeNs ) / 1e6f, std::memory_order_relaxed );
			m_ulCount.store( n + 1, std::memory_order_release );
		}

		// Frames ever counted: changed = there is something new to draw.
		uint64_t Count() const { return m_ulCount.load( std::memory_order_acquire ); }

		// The newest frames in ms, oldest first; returns how many (0..kFrames).
		size_t Read( float ( &aflOut )[ kFrames ] ) const
		{
			const uint64_t n = Count();
			const size_t uHave = (size_t)std::min<uint64_t>( n, kFrames );
			for ( size_t i = 0; i < uHave; i++ )
				aflOut[ i ] = m_aflMs[ ( n - uHave + i ) % kSlots ].load( std::memory_order_relaxed );
			return uHave;
		}

	private:
		// Longer than what is read, so a writer that keeps going cannot overtake a reader.
		static constexpr size_t kSlots = 512;
		std::atomic<float> m_aflMs[ kSlots ] = {};
		std::atomic<uint64_t> m_ulCount{ 0 };
	};

	inline Ring &Global()
	{
		static Ring s_Ring;
		return s_Ring;
	}
}
