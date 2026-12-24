// HudSensors.h -- what the HUD's Strip and Panel styles show besides the frame rate:
// load, temperatures, power, memory, and the game's frame times.
//
// One background thread reads the files once a second, and only while a shown module
// asks for one; the paint only copies the last finished values. See
// superdoc/features/hud-styles.md.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gamescope::hudsensors
{
	enum class Source : unsigned char { CpuLoad, CpuTemp, GpuLoad, GpuTemp, GpuPower, Vram, Ram, Low, FrameTime, Count };
	inline constexpr uint32_t Bit( Source e ) { return 1u << (unsigned)e; }

	// The last finished values. Unset: no such sensor, nothing read yet, or the reads
	// have failed for longer than kStaleNs. Never a made-up 0.
	struct Snapshot
	{
		std::array<std::optional<float>, (size_t)Source::Count> v;   // %, °C, W, GiB used, fps, ms
		float flVramTotalGiB = 0.0f, flRamTotalGiB = 0.0f;
		const std::optional<float> &operator[]( Source e ) const { return v[(size_t)e]; }
	};
	inline constexpr uint64_t kStaleNs = 3'000'000'000ull;

	// ---- pure parts (tests/test_hud_layout.cpp) --------------------------------

	struct CpuTimes { uint64_t ulBusy = 0, ulTotal = 0; };

	// The first line of /proc/stat. idle and iowait are not busy; guest time is already
	// inside user / nice.
	inline bool ParseProcStat( const char *psz, CpuTimes &out )
	{
		unsigned long long t[8] = {};
		if ( sscanf( psz, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7] ) < 4 )
			return false;
		out = {};
		for ( int i = 0; i < 8; i++ )
			out.ulTotal += t[i];
		out.ulBusy = out.ulTotal - t[3] - t[4];
		return true;
	}

	inline std::optional<float> CpuLoadPercent( const CpuTimes &a, const CpuTimes &b )
	{
		// iowait may run backwards, so guard both differences.
		if ( b.ulTotal <= a.ulTotal || b.ulBusy < a.ulBusy )
			return std::nullopt;
		return std::clamp( 100.0f * float( b.ulBusy - a.ulBusy ) / float( b.ulTotal - a.ulTotal ), 0.0f, 100.0f );
	}

	// A "Key:   123 kB" line of /proc/meminfo, in GiB.
	inline std::optional<float> MeminfoGiB( const char *psz, const char *pszKey )
	{
		const char *p = strstr( psz, pszKey );
		if ( !p )
			return std::nullopt;
		return (float)( (double)strtoull( p + strlen( pszKey ), nullptr, 10 ) / ( 1024.0 * 1024.0 ) );
	}

	struct Frame { uint64_t ulTimeNs; float flMs; };

	// "1% low": the frame rate of the slowest 1% of the frames (their mean time; at
	// least one frame). Needs a little history, so a start does not show nonsense.
	inline std::optional<float> OnePercentLow( std::vector<float> ms )
	{
		if ( ms.size() < 100 )
			return std::nullopt;
		const size_t n = ms.size() / 100;
		std::nth_element( ms.begin(), ms.begin() + ( n - 1 ), ms.end(), std::greater<float>() );
		double fl = 0.0;
		for ( size_t i = 0; i < n; i++ )
			fl += ms[i];
		return fl > 0.0 ? std::optional<float>( (float)( 1000.0 * (double)n / fl ) ) : std::nullopt;
	}

	// The graph: the slowest frame in each of nCols equal slices ending at ulEndNs
	// (0 = no frame ended there). A slice is a fixed piece of absolute time, so bars
	// scroll without changing height.
	inline std::vector<float> GraphColumns( const std::vector<Frame> &frames, uint64_t ulEndNs, uint64_t ulSliceNs, int nCols )
	{
		std::vector<float> cols( (size_t)std::max( nCols, 0 ), 0.0f );
		if ( ulSliceNs == 0 )
			return cols;
		const int64_t nLast = (int64_t)( ulEndNs / ulSliceNs );
		for ( const Frame &f : frames )
		{
			const int64_t i = (int64_t)nCols - 1 - ( nLast - (int64_t)( f.ulTimeNs / ulSliceNs ) );
			if ( i >= 0 && i < nCols )
				cols[(size_t)i] = std::max( cols[(size_t)i], f.flMs );
		}
		// A frame longer than a slice leaves empty slices before it: they belong to it.
		for ( size_t i = cols.size(); i-- > 1; )
			if ( cols[i - 1] == 0.0f && cols[i] > (float)( (double)ulSliceNs / 1e6 ) )
			{
				const float flLeft = cols[i];
				size_t n = (size_t)( (double)flLeft * 1e6 / (double)ulSliceNs );
				for ( size_t k = i; k-- > 0 && n > 0 && cols[k] == 0.0f; n-- )
					cols[k] = flLeft;
			}
		return cols;
	}

	// The game's last frames, written per commit, read by the thread and the graph.
	class FrameRing
	{
	public:
		void Push( uint64_t ulNowNs, float flMs )
		{
			std::lock_guard lock( m_Mutex );
			m_Frames[m_nHead++ % kCapacity] = Frame{ ulNowNs, flMs };
		}
		// Frames newer than ulSinceNs, oldest first.
		std::vector<Frame> Since( uint64_t ulSinceNs ) const
		{
			std::lock_guard lock( m_Mutex );
			const uint64_t nHave = std::min<uint64_t>( m_nHead, kCapacity );
			uint64_t n = 0;
			while ( n < nHave && m_Frames[( m_nHead - 1 - n ) % kCapacity].ulTimeNs > ulSinceNs )
				n++;
			std::vector<Frame> out( n );
			for ( uint64_t i = 0; i < n; i++ )
				out[i] = m_Frames[( m_nHead - n + i ) % kCapacity];
			return out;
		}
	private:
		static constexpr uint64_t kCapacity = 16384;   // 30 s up to 546 fps; above that, less time
		mutable std::mutex m_Mutex;
		std::array<Frame, kCapacity> m_Frames{};
		uint64_t m_nHead = 0;
	};

	// ---- the live side (HudSensors.cpp) ----------------------------------------

	// Whether PushFrame() records at all: on only while the HUD is Strip or Panel.
	void SetRecording( bool bOn );
	// Called per game commit (commit.cpp), possibly off the main thread.
	void PushFrame( uint64_t ulNowNs, uint64_t ulFrametimeNs );
	std::vector<Frame> FramesSince( uint64_t ulSinceNs );

	// Whether this machine can report it; checked once.
	bool Available( Source e );

	// The values for these sources. Also keeps the thread reading them: it goes back to
	// sleep a few seconds after the last call.
	Snapshot Read( uint32_t uWanted );
}
