// MouseLog.cpp -- the file side of `ritz_mouse_log`: see MouseLog.h and
// superdoc/features/mouse-motion-log.md.

#include "MouseLog.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <span>

#include "convar.h"
#include "log.hpp"
#include "main.hpp"
#include "rc.h"
#include "steamcompmgr.hpp"

static LogScope mouselog_log( "mouse_log" );

namespace mouselog
{
	std::atomic<bool> g_bOn{ false };

	namespace
	{
		// ponytail: one mutex and buffered stdio on the input path; a writer thread if a disk stall
		// ever shows in the log's own timing.
		std::mutex g_mutex;
		FILE *g_pFile = nullptr;
		std::string g_sPath;
		uint64_t g_ulEndNs = 0;
		uint64_t g_nM = 0, g_nF = 0, g_nP = 0;

		// Caller holds g_mutex.
		void CloseLocked( const char *pszReason )
		{
			if ( !g_pFile )
				return;
			fprintf( g_pFile, "# end %s m=%llu f=%llu p=%llu\n", pszReason, (unsigned long long)g_nM, (unsigned long long)g_nF, (unsigned long long)g_nP );
			const bool bOk = fclose( g_pFile ) == 0;
			g_pFile = nullptr;
			g_bOn.store( false, std::memory_order_relaxed );
			mouselog_log.infof( "ritz_mouse_log: stopped (%s%s): m=%llu f=%llu p=%llu, %s", pszReason, bOk ? "" : ", the file could not be closed cleanly",
				(unsigned long long)g_nM, (unsigned long long)g_nF, (unsigned long long)g_nP, g_sPath.c_str() );
		}

		// Caller holds g_mutex and has g_pFile. Time limit and write errors end the log here.
		void AfterWriteLocked( uint64_t ulNs, int nLen, const char *pBuf )
		{
			if ( fwrite( pBuf, 1, size_t( nLen ), g_pFile ) != size_t( nLen ) )
				CloseLocked( "error" );
			else if ( ulNs >= g_ulEndNs )
				CloseLocked( "time" );
		}

		std::string CacheBase()
		{
			const char *pszXdg = getenv( "XDG_CACHE_HOME" );
			std::string s;
			if ( pszXdg && *pszXdg )
				s = pszXdg;
			else
			{
				const char *pszHome = getenv( "HOME" );
				s = std::string( pszHome && *pszHome ? pszHome : "." ) + "/.cache";
			}
			return s + "/gamescope-ritz/mouse-log";
		}

		void Start( int nSeconds )
		{
			std::lock_guard<std::mutex> lock( g_mutex );
			if ( g_pFile )
			{
				mouselog_log.errorf( "ritz_mouse_log: a log is already running (%s); `ritz_mouse_log 0` stops it", g_sPath.c_str() );
				return;
			}
			const std::string sBase = CacheBase();
			std::error_code ec;
			std::filesystem::create_directories( sBase, ec );
			if ( ec )
			{
				mouselog_log.errorf( "ritz_mouse_log: could not create %s: %s", sBase.c_str(), ec.message().c_str() );
				return;
			}
			char szStamp[ 32 ];
			struct tm tmLocal;
			const time_t tNow = time( nullptr );
			localtime_r( &tNow, &tmLocal );
			strftime( szStamp, sizeof( szStamp ), "%Y%m%d-%H%M%S", &tmLocal );
			std::string sPath = sBase + "/" + szStamp + ".txt";
			FILE *f = nullptr;
			for ( int n = 1; n <= 99; n++ )
			{
				f = fopen( sPath.c_str(), "wxe" );
				if ( f || errno != EEXIST )
					break;
				sPath = sBase + "/" + szStamp + "-" + std::to_string( n ) + ".txt";
			}
			if ( !f )
			{
				mouselog_log.errorf( "ritz_mouse_log: could not create %s: %s", sPath.c_str(), strerror( errno ) );
				return;
			}
			setvbuf( f, nullptr, _IOFBF, 1 << 20 );

			struct timespec tsReal;
			clock_gettime( CLOCK_REALTIME, &tsReal );
			const uint64_t ulNow = get_time_in_nanos();
			fprintf( f, "# gamescope-ritz mouse log, format 1\n# clock CLOCK_MONOTONIC ns\n" );
			fprintf( f, "# start_monotonic_ns %llu\n# start_realtime_ns %llu\n", (unsigned long long)ulNow,
				(unsigned long long)tsReal.tv_sec * 1000000000ull + (unsigned long long)tsReal.tv_nsec );
			fprintf( f, "# game %dx%d\n# refresh_mhz %d %d\n# mouse_sensitivity %.6f\n", int( g_nNestedWidth ), int( g_nNestedHeight ),
				int( g_nNestedRefresh ), int( g_nOutputRefresh ), double( g_mouseSensitivity ) );
			fprintf( f, "# m <t_ns> <in_dx> <in_dy> <out_dx> <out_dy> <locked> <cursor_image> <hw_time_us>\n"
				"# f <arrival_ns> <commit_id> <received_ns>\n# p <t_ns> <commit_id> <present_target_ns>\n" );

			g_pFile = f;
			g_sPath = sPath;
			g_nM = g_nF = g_nP = 0;
			g_ulEndNs = ulNow + uint64_t( nSeconds ) * 1000000000ull;
			g_bOn.store( true, std::memory_order_relaxed );
			mouselog_log.infof( "ritz_mouse_log: logging for %d s to %s", nSeconds, sPath.c_str() );
		}

		void Stop()
		{
			std::lock_guard<std::mutex> lock( g_mutex );
			if ( !g_pFile )
			{
				mouselog_log.infof( "ritz_mouse_log: no log is running" );
				return;
			}
			CloseLocked( "stopped" );
		}
	}

	void LogMotion( uint64_t ulNs, double flInDx, double flInDy, double flOutDx, double flOutDy, bool bLocked, bool bCursorImage, uint64_t ulHwTimeUs )
	{
		char sz[ 256 ];
		const int n = FormatMotion( sz, sizeof( sz ), ulNs, flInDx, flInDy, flOutDx, flOutDy, bLocked, bCursorImage, ulHwTimeUs );
		if ( n <= 0 || n >= int( sizeof( sz ) ) )
			return;
		std::lock_guard<std::mutex> lock( g_mutex );
		if ( !g_pFile )
			return;
		g_nM++;
		AfterWriteLocked( ulNs, n, sz );
	}

	void LogFrame( uint64_t ulArrivalNs, uint64_t ulCommitId, uint64_t ulReceivedNs )
	{
		char sz[ 128 ];
		const int n = FormatFrame( sz, sizeof( sz ), ulArrivalNs, ulCommitId, ulReceivedNs );
		if ( n <= 0 || n >= int( sizeof( sz ) ) )
			return;
		std::lock_guard<std::mutex> lock( g_mutex );
		if ( !g_pFile )
			return;
		g_nF++;
		AfterWriteLocked( get_time_in_nanos(), n, sz );
	}

	void LogPaint( uint64_t ulNs, uint64_t ulCommitId, uint64_t ulPresentTargetNs )
	{
		char sz[ 128 ];
		const int n = FormatPaint( sz, sizeof( sz ), ulNs, ulCommitId, ulPresentTargetNs );
		if ( n <= 0 || n >= int( sizeof( sz ) ) )
			return;
		std::lock_guard<std::mutex> lock( g_mutex );
		if ( !g_pFile )
			return;
		g_nP++;
		AfterWriteLocked( ulNs, n, sz );
	}
}

// `gamescopectl ritz_mouse_log [seconds]` -- the console thread; it only starts or stops the file.
static gamescope::ConCommand cc_ritz_mouse_log(
	"ritz_mouse_log",
	"Troubleshooting: write one line per relative mouse motion sent to the game, per real game frame and per paint "
	"to ~/.cache/gamescope-ritz/mouse-log/<time>.txt. ritz_mouse_log = 60 seconds; ritz_mouse_log <seconds> (1..3600); "
	"ritz_mouse_log 0 stops it now.",
	[]( std::span<std::string_view> args )
	{
		const mouselog::Arg r = mouselog::ParseSeconds( args.size() > 1 ? args[ 1 ] : std::string_view(), args.size() > 1 );
		if ( !r.ok )
		{
			console_log.errorf( "%s", r.error.c_str() );
			return;
		}
		if ( r.seconds == 0 )
			mouselog::Stop();
		else
			mouselog::Start( r.seconds );
	} );
