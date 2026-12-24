// See HudSensors.h.
#include "HudSensors.h"

#include "../rendervulkan.hpp"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <thread>

#include <pthread.h>
#include <sys/sysmacros.h>
#include <unistd.h>

extern uint64_t get_time_in_nanos();

namespace gamescope::hudsensors
{
	// Everything the sensor thread (or a late commit) can touch is allocated once and
	// never destroyed: the thread is detached and still waiting when main() returns,
	// and destroying a condition variable somebody waits on blocks the exit for good.
	static FrameRing &Ring()
	{
		static FrameRing *s_pRing = new FrameRing;
		return *s_pRing;
	}
	static std::atomic<bool> s_bRecording{ false };

	void SetRecording( bool bOn ) { s_bRecording.store( bOn, std::memory_order_relaxed ); }
	void PushFrame( uint64_t ulNowNs, uint64_t ulFrametimeNs )
	{
		if ( ulFrametimeNs != 0 && s_bRecording.load( std::memory_order_relaxed ) )
			Ring().Push( ulNowNs, std::clamp( (float)( (double)ulFrametimeNs / 1e6 ), 0.0f, 2000.0f ) );
	}
	std::vector<Frame> FramesSince( uint64_t ulSinceNs ) { return Ring().Since( ulSinceNs ); }

	static bool ReadFile( const std::string &sPath, char *pBuf, size_t cb )
	{
		if ( sPath.empty() )
			return false;
		FILE *pFile = fopen( sPath.c_str(), "re" );
		if ( !pFile )
			return false;
		const size_t n = fread( pBuf, 1, cb - 1, pFile );
		fclose( pFile );
		pBuf[n] = '\0';
		return n > 0;
	}

	static std::optional<double> ReadNumber( const std::string &sPath )
	{
		char sz[64];
		if ( !ReadFile( sPath, sz, sizeof( sz ) ) )
			return std::nullopt;
		char *pEnd = nullptr;
		const double fl = strtod( sz, &pEnd );
		return pEnd != sz ? std::optional<double>( fl ) : std::nullopt;
	}

	static std::string Line( const std::string &sPath )
	{
		char sz[128];
		if ( !ReadFile( sPath, sz, sizeof( sz ) ) )
			return {};
		std::string s = sz;
		while ( !s.empty() && isspace( (unsigned char)s.back() ) )
			s.pop_back();
		return s;
	}

	// The temperature input in a hwmon folder whose label is one of `labels` (in order
	// of preference), else temp1.
	static std::string TempInput( const std::string &sDir, std::initializer_list<const char *> labels )
	{
		for ( const char *pszLabel : labels )
			for ( int i = 1; i <= 12; i++ )
				if ( Line( sDir + "/temp" + std::to_string( i ) + "_label" ) == pszLabel )
					return sDir + "/temp" + std::to_string( i ) + "_input";
		return sDir + "/temp1_input";
	}

	struct Paths { std::string sCpuTemp, sGpuBusy, sVramUsed, sVramTotal, sGpuTemp, sGpuPower; };

	// hwmon numbers change between boots, so everything is found by name; the graphics
	// card by the device gamescope renders on, not "the first card".
	static const Paths &GetPaths()
	{
		static const Paths &s_Paths = *new Paths( []
		{
			Paths p;
			std::error_code ec;
			for ( const auto &entry : std::filesystem::directory_iterator( "/sys/class/hwmon", ec ) )
			{
				const std::string sDir = entry.path().string();
				const std::string sName = Line( sDir + "/name" );
				if ( sName == "coretemp" || sName == "k10temp" || sName == "zenpower" || sName == "cpu_thermal" )
				{
					p.sCpuTemp = TempInput( sDir, { "Package id 0", "Tdie", "Tctl" } );
					break;
				}
			}
			if ( g_device.hasDrmPrimaryDevId() )
			{
				const dev_t dev = g_device.primaryDevId();
				const std::string sDev = "/sys/dev/char/" + std::to_string( major( dev ) ) + ":" + std::to_string( minor( dev ) ) + "/device";
				p.sGpuBusy = sDev + "/gpu_busy_percent";
				p.sVramUsed = sDev + "/mem_info_vram_used";
				p.sVramTotal = sDev + "/mem_info_vram_total";
				for ( const auto &entry : std::filesystem::directory_iterator( sDev + "/hwmon", ec ) )
				{
					const std::string sDir = entry.path().string();
					p.sGpuTemp = TempInput( sDir, { "edge" } );
					p.sGpuPower = sDir + "/power1_average";
					if ( !ReadNumber( p.sGpuPower ) )
						p.sGpuPower = sDir + "/power1_input";
					break;
				}
			}
			return p;
		}() );
		return s_Paths;
	}

	bool Available( Source e )
	{
		static const uint32_t s_uAvailable = []
		{
			const Paths &p = GetPaths();
			uint32_t u = Bit( Source::Low ) | Bit( Source::FrameTime );
			char sz[256];
			if ( ReadFile( "/proc/stat", sz, sizeof( sz ) ) )    u |= Bit( Source::CpuLoad );
			if ( ReadFile( "/proc/meminfo", sz, sizeof( sz ) ) ) u |= Bit( Source::Ram );
			if ( ReadNumber( p.sCpuTemp ) )  u |= Bit( Source::CpuTemp );
			if ( ReadNumber( p.sGpuBusy ) )  u |= Bit( Source::GpuLoad );
			if ( ReadNumber( p.sGpuTemp ) )  u |= Bit( Source::GpuTemp );
			if ( ReadNumber( p.sGpuPower ) ) u |= Bit( Source::GpuPower );
			if ( ReadNumber( p.sVramUsed ) && ReadNumber( p.sVramTotal ).value_or( 0 ) > 0 ) u |= Bit( Source::Vram );
			return u;
		}();
		return s_uAvailable & Bit( e );
	}

	namespace
	{
		std::mutex &s_Mutex = *new std::mutex;   // s_Shot, s_ulReadNs
		std::condition_variable &s_Wake = *new std::condition_variable;
		Snapshot s_Shot;
		std::array<uint64_t, (size_t)Source::Count> s_ulReadNs{};
		std::atomic<uint32_t> s_uWanted{ 0 };
		std::atomic<uint64_t> s_ulAskedNs{ 0 };
		constexpr uint64_t kSleepAfterNs = 5'000'000'000ull;

		bool NobodyAsks()
		{
			// The stamp first: read the other way round, a Read() in between would
			// make the difference wrap and look like hours.
			const uint64_t ulAsked = s_ulAskedNs.load( std::memory_order_relaxed );
			const uint64_t ulNow = get_time_in_nanos();
			return ulNow > ulAsked && ulNow - ulAsked > kSleepAfterNs;
		}

		// A reading outside [flMin, flMax] is a broken sensor, not a value.
		void Put( Snapshot &shot, uint32_t &uGot, Source e, std::optional<double> v, double flMin = 0.0, double flMax = 1e6 )
		{
			if ( v && *v >= flMin && *v <= flMax )
			{
				shot.v[(size_t)e] = (float)*v;
				uGot |= Bit( e );
			}
		}

		void Thread()
		{
			pthread_setname_np( pthread_self(), "gs-hudsensors" );
			std::optional<CpuTimes> oPrev;
			uint64_t ulPrevNs = 0;
			const Paths &p = GetPaths();
			for ( ;; )
			{
				const uint32_t uWanted = s_uWanted.load( std::memory_order_relaxed );
				const uint64_t ulNow = get_time_in_nanos();
				Snapshot shot;
				uint32_t uGot = 0;
				auto Want = [uWanted]( Source e ) { return ( uWanted & Bit( e ) ) != 0; };
				char sz[2048];

				if ( Want( Source::CpuLoad ) )
				{
					CpuTimes now;
					// A new module wakes the thread early; over a few milliseconds the
					// kernel's 10 ms ticks give nonsense, so the old start is kept.
					if ( ( !oPrev || ulNow - ulPrevNs >= 200'000'000ull ) && ReadFile( "/proc/stat", sz, sizeof( sz ) ) && ParseProcStat( sz, now ) )
					{
						if ( oPrev )
							Put( shot, uGot, Source::CpuLoad, CpuLoadPercent( *oPrev, now ) );
						oPrev = now;
						ulPrevNs = ulNow;
					}
				}
				else
					oPrev.reset();
				auto Scaled = []( std::optional<double> v, double fl ) { return v ? std::optional<double>( *v * fl ) : v; };
				if ( Want( Source::CpuTemp ) )  Put( shot, uGot, Source::CpuTemp,  Scaled( ReadNumber( p.sCpuTemp ), 1e-3 ), 1, 150 );
				if ( Want( Source::GpuLoad ) )  Put( shot, uGot, Source::GpuLoad,  ReadNumber( p.sGpuBusy ), 0, 100 );
				if ( Want( Source::GpuTemp ) )  Put( shot, uGot, Source::GpuTemp,  Scaled( ReadNumber( p.sGpuTemp ), 1e-3 ), 1, 150 );
				if ( Want( Source::GpuPower ) ) Put( shot, uGot, Source::GpuPower, Scaled( ReadNumber( p.sGpuPower ), 1e-6 ), 0, 2000 );
				if ( Want( Source::Vram ) )
				{
					constexpr double kGiB = 1.0 / ( 1024.0 * 1024.0 * 1024.0 );
					Put( shot, uGot, Source::Vram, Scaled( ReadNumber( p.sVramUsed ), kGiB ) );
					shot.flVramTotalGiB = (float)( ReadNumber( p.sVramTotal ).value_or( 0 ) * kGiB );
				}
				if ( Want( Source::Ram ) && ReadFile( "/proc/meminfo", sz, sizeof( sz ) ) )
				{
					const auto oTotal = MeminfoGiB( sz, "MemTotal:" ), oFree = MeminfoGiB( sz, "MemAvailable:" );
					if ( oTotal && oFree )
					{
						Put( shot, uGot, Source::Ram, *oTotal - *oFree );
						shot.flRamTotalGiB = *oTotal;
					}
				}
				if ( Want( Source::Low ) )
				{
					std::vector<float> ms;
					for ( const Frame &f : Ring().Since( ulNow - std::min<uint64_t>( ulNow, 30'000'000'000ull ) ) )
						ms.push_back( f.flMs );
					Put( shot, uGot, Source::Low, OnePercentLow( std::move( ms ) ) );
				}
				if ( Want( Source::FrameTime ) )
				{
					double fl = 0.0;
					const std::vector<Frame> frames = Ring().Since( ulNow - std::min<uint64_t>( ulNow, 1'000'000'000ull ) );
					for ( const Frame &f : frames )
						fl += f.flMs;
					if ( !frames.empty() )
						Put( shot, uGot, Source::FrameTime, fl / (double)frames.size() );
				}

				std::unique_lock lock( s_Mutex );
				for ( size_t i = 0; i < (size_t)Source::Count; i++ )
				{
					if ( uGot & ( 1u << i ) )
						s_ulReadNs[i] = ulNow;
					else
						shot.v[i] = ulNow - s_ulReadNs[i] < kStaleNs ? s_Shot.v[i] : std::nullopt;
				}
				if ( !( uGot & Bit( Source::Vram ) ) ) shot.flVramTotalGiB = s_Shot.flVramTotalGiB;
				if ( !( uGot & Bit( Source::Ram ) ) )  shot.flRamTotalGiB = s_Shot.flRamTotalGiB;
				s_Shot = shot;

				// Until the next second, or until another module is switched on. The first
				// CPU reading only starts the measurement, so its second comes sooner.
				const bool bCpuStarting = Want( Source::CpuLoad ) && !( uGot & Bit( Source::CpuLoad ) );
				s_Wake.wait_for( lock, std::chrono::milliseconds( bCpuStarting ? 250 : 1000 ),
					[uWanted]{ return ( s_uWanted.load( std::memory_order_relaxed ) & ~uWanted ) != 0; } );
				// Nobody has asked for a while: sleep until somebody does.
				if ( NobodyAsks() )
				{
					oPrev.reset();
					s_Shot = {};
					s_Wake.wait( lock, []{ return !NobodyAsks(); } );
				}
			}
		}
	}

	Snapshot Read( uint32_t uWanted )
	{
		const uint64_t ulNow = get_time_in_nanos();
		const uint32_t uOld = s_uWanted.exchange( uWanted, std::memory_order_relaxed );
		const bool bAsleep = ulNow - s_ulAskedNs.exchange( ulNow, std::memory_order_relaxed ) > kSleepAfterNs;
		if ( uWanted == 0 )
			return {};
		static std::once_flag s_Once;
		std::call_once( s_Once, []{ std::thread( Thread ).detach(); } );

		std::lock_guard lock( s_Mutex );
		if ( bAsleep || ( uWanted & ~uOld ) )
			s_Wake.notify_one();
		return s_Shot;
	}
}
