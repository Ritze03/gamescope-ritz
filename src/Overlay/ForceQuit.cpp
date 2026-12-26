// See ForceQuit.h.
#include "ForceQuit.h"

#include <signal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "Utils/Process.h"
#include "log.hpp"
#include "steamcompmgr.hpp"

static LogScope log_forcequit( "forcequit" );

namespace gamescope
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		std::atomic<pid_t> s_nGamePid{ 0 };

		// Never destroyed: exit() would wait forever for the detached thread that waits on it.
		std::mutex &s_Mutex = *new std::mutex;
		std::condition_variable &s_Cv = *new std::condition_variable;
		forcequit::HoldGate s_Gate;
		uint64_t s_ulGeneration = 0;   // one per press; a stale worker sees it moved on

		double NowMs()
		{
			return std::chrono::duration<double, std::milli>( Clock::now().time_since_epoch() ).count();
		}

		// WHICH PROCESSES: every descendant of the launched wrapper (the
		// gamescopereaper), NOT the wrapper itself and never gamescope. The
		// reaper is a subreaper, so Proton/Wine children that daemonised or
		// were orphaned are still below it. Leaving the reaper alone is
		// deliberate: when its game dies it exits by itself, which is the
		// existing "game ended" path that shuts gamescope down. Killing it
		// would also lose the tree before the SIGKILL fallback could walk it.
		void KillGame( pid_t nRoot )
		{
			std::vector<pid_t> vecTree = Process::GetDescendantPids( nRoot );
			if ( vecTree.empty() )
			{
				log_forcequit.warnf( "force quit: nothing is running under pid %d", nRoot );
				return;
			}

			log_forcequit.infof( "force quit: SIGTERM to %zu process(es) under pid %d", vecTree.size(), nRoot );
			for ( pid_t nPid : vecTree )
				Process::KillProcess( nPid, SIGTERM );

			std::this_thread::sleep_for( std::chrono::milliseconds( forcequit::kGraceMs ) );

			// A frozen game ignores SIGTERM. Whatever is still alive, from the
			// first list or newly spawned under the wrapper, gets SIGKILL. The
			// old list is kept because if the wrapper exited meanwhile, its
			// survivors were re-parented away from it and a fresh walk
			// would not see them.
			for ( pid_t nPid : Process::GetDescendantPids( nRoot ) )
				if ( std::find( vecTree.begin(), vecTree.end(), nPid ) == vecTree.end() )
					vecTree.push_back( nPid );
			for ( pid_t nPid : vecTree )
			{
				if ( kill( nPid, 0 ) == 0 )
				{
					log_forcequit.infof( "force quit: SIGKILL to pid %d", nPid );
					Process::KillProcess( nPid, SIGKILL );
				}
			}
		}

		void Worker( uint64_t ulGen )
		{
			pthread_setname_np( pthread_self(), "gs-forcequit" );
			std::unique_lock lk( s_Mutex );
			// This thread runs the action, not the painting one: a picture that cannot be drawn must
			// not keep a frozen game alive.
			for ( ;; )
			{
				if ( s_ulGeneration != ulGen || !s_Gate.bDown )
					return;   // released early: nothing happens
				const double flNow = NowMs();
				if ( s_Gate.Poll( flNow ) )
					break;
				const double t = flNow - s_Gate.flPressMs;
				if ( t >= forcequit::kQuietMs )
					force_repaint();   // the first picture of the message; a game that hangs asks for none
				s_Cv.wait_for( lk, std::chrono::duration<double, std::milli>( ( t < forcequit::kQuietMs ? forcequit::kQuietMs : forcequit::kHoldMs ) - t ) );
			}
			lk.unlock();

			KillGame( s_nGamePid.load() );
		}
	}

	forcequit::Notice ForceQuit_Notice()
	{
		std::lock_guard lk( s_Mutex );
		return s_Gate.At( NowMs() );
	}

	void ForceQuit_SetGamePid( pid_t nPid ) { s_nGamePid = nPid; }

	void ForceQuit_OnChord( bool bDown )
	{
		std::lock_guard lk( s_Mutex );
		if ( !bDown )
		{
			s_Gate.Release( NowMs() );
			s_Cv.notify_all();
			return;
		}
		if ( s_Gate.bDown || s_nGamePid.load() <= 0 )
			return;   // without a game there is nothing to close, and nothing to announce
		s_Gate.Press( NowMs() );
		std::thread( Worker, ++s_ulGeneration ).detach();
	}
}
