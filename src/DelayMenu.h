// The delay while the menu is open: always what Gamescope-Ritz adds while you play, without this
// menu. The pictures the menu is in are measured and worked out for play: the menu's own work is
// taken out, the passes it changes are replaced by the ones play has (drawn beside it and timed),
// and what play would pace differently is put back. Pure (every time comes in with the call),
// tests/test_delay_menu.cpp. superdoc/features/delay-profiler.md, "While the menu is open".
#pragma once

#include "DelayProfile.h"

#include <array>

namespace delayprofile
{
	constexpr uint64_t kSteadyEvery = 2'000'000'000ull;    // the calm number: one mean per window
	constexpr uint64_t kSteadyFirst =   350'000'000ull;    // ... the first ones after a change come sooner
	constexpr int      kSteadyQuick = 5;                   // ... so many of them
	constexpr double   kSteadyStay = 0.08;                 // ... and a smaller difference than this is none
	constexpr size_t   kHistory = 256;
	constexpr uint64_t kHistoryEvery = 100'000'000ull;

	class Menu
	{
	public:
		// One moment of the graph: the causes in kCauses' order, together the total.
		struct Point { uint64_t ulAt = 0; float aflMs[ std::size( kCauses ) ] = {}; };

		// The stages of a composited menu picture, when the graphics card's times arrive.
		void Stages( uint64_t ulStart, uint64_t ulEnd, uint64_t ulNow, const GpuTimes &g, double flMenuCpu, bool bComposited )
		{
			std::scoped_lock lock( m_Mutex );
			m_Pass.Take( g );
			if ( bComposited && !m_Pass.bKnown )
				return;   // not before the first one: nothing to put in place of the menu's passes
			const StageTimes t = StagesOf( ulStart, ulEnd, g, flMenuCpu, &m_Pass, bComposited );
			m_flDraw = t.Sum();
			m_bDrawnAsComposite = bComposited;
			m_Live.Stages( ulStart, ulNow, t, true );
			m_Steady.Stages( ulStart, ulNow, t, true );
		}

		// One picture as painted; uWhy and bComposited as they would be without the menu. play: the
		// last of play (Global().Read()); it may be empty.
		void Note( const Paint &painted, const Snapshot &play )
		{
			std::scoped_lock lock( m_Mutex );
			const uint64_t ulNow = painted.ulEnd;
			if ( ulNow > m_ulLast + kWindow )
				Reset( play );
			m_ulLast = ulNow;
			if ( m_flDraw < 0 || m_bDrawnAsComposite != painted.bComposited )
				return;   // its stages are not measured yet
			bool bPaused = false;
			const Paint p = Project( painted, play, bPaused );
			m_bPaused = bPaused;
			m_Live.Note( p );
			m_Steady.Note( p );

			if ( HistoryDue( ulNow ) )
				Keep( ulNow, Finish( m_Live.Read( &play ) ) );
			if ( !m_ulWindow )
				m_ulWindow = ulNow;
			if ( ulNow - m_ulWindow >= ( m_nWindows < kSteadyQuick ? kSteadyFirst : kSteadyEvery ) )
			{
				m_nWindows++;
				const Snapshot s = Finish( m_Steady.Read( &play ) );
				if ( !m_Shown.bPlayed || s.uWhy != m_Shown.uWhy || std::abs( s.flTotal - m_Shown.flTotal ) >= kSteadyStay )
					m_Shown = s;
				m_Steady.Restart();
				m_ulWindow = ulNow;
			}
		}

		// A picture of play, noted in P: the graph also shows the seconds before the menu was opened.
		void Played( const Profiler &P, uint64_t ulNow )
		{
			std::scoped_lock lock( m_Mutex );
			if ( HistoryDue( ulNow ) )
				Keep( ulNow, P.Read() );
		}

		// Something that changes the delay was set: old samples say nothing about it.
		void Changed()
		{
			std::scoped_lock lock( m_Mutex );
			m_Live.Restart();
			m_Steady.Restart();
			m_ulWindow = 0;
			m_nWindows = 0;
			m_Shown = {};
			m_flDraw = -1;
			m_uDraws = 0;
			m_Pass = {};
		}

		// Frame generation's and Motion blur's settings are the ones they were played with. If not, and this
		// menu pauses them, what they come to is worked out: how far the pictures run behind the game, and
		// half of what the blur mixes (ms; < 0 = nobody knows).
		void FrameGenAsPlayed( bool b, double flHeld = -1, double flBlur = -1 )
		{
			std::scoped_lock lock( m_Mutex );
			m_bFgSame = b;
			m_flHeld = flHeld;
			m_flBlur = flBlur;
		}

		// Live, gliding. !bPlayed: not measured yet.
		Snapshot Live( const Snapshot &play ) const
		{
			std::scoped_lock lock( m_Mutex );
			return Finish( m_Live.Read( &play ) );
		}
		// The same, calm: changes at most every kSteadyEvery.
		Snapshot Steady() const
		{
			std::scoped_lock lock( m_Mutex );
			return m_Shown;
		}
		// The last seconds, oldest first; returns how many.
		size_t History( Point ( &aOut )[ kHistory ] ) const
		{
			std::scoped_lock lock( m_Mutex );
			const size_t n = std::min( m_uHistory, kHistory );
			for ( size_t i = 0; i < n; i++ )
				aOut[ i ] = m_aHistory[ ( m_uHistory - n + i ) % kHistory ];
			return n;
		}

	private:
		void Reset( const Snapshot &play )
		{
			// Just opened. The wake-up lead play had is the start of its ring.
			m_Live.Restart();
			m_Steady.Restart();
			m_Shown = {};
			m_ulWindow = 0;
			m_nWindows = 0;
			m_flDraw = -1;
			m_uDraws = 0;
			m_Pass = {};
			if ( play.bPlayed && play.flLead > 0 && play.bWakeOn )
			{
				m_aflDraws.fill( 0 );
				m_aflDraws[ 0 ] = std::max( 0.0, play.flLead - 0.75 );
				m_uDraws = 1;
			}
		}
		bool HistoryDue( uint64_t ulNow )
		{
			const bool b = ulNow - m_ulHistoryAt >= kHistoryEvery;
			if ( b )
				m_ulHistoryAt = ulNow;
			return b;
		}
		void Keep( uint64_t ulNow, const Snapshot &s )
		{
			const Breakdown b = Explain( s );
			if ( b.flTotal < 0 )
				return;
			Point &pt = m_aHistory[ m_uHistory++ % kHistory ] = { ulNow };
			for ( size_t i = 0; i < std::size( kCauses ); i++ )
				pt.aflMs[ i ] = std::max( 0.0f, (float)b[ kCauses[ i ] ].flMs );
		}
		Snapshot Finish( Snapshot s ) const
		{
			s.bMenu = true;
			s.bPausedByMenu = m_bPaused;
			s.bFgUnknown = m_bFgUnknown;
			return s;
		}

		// How early the timer would wake for play's drawing (CVBlankTimer::MeasuredLead(), over the
		// last 60 drawings), or with the switch off for upstream's rule in its steady state.
		uint64_t Lead( const Paint &p )
		{
			m_aflDraws[ m_uDraws++ % m_aflDraws.size() ] = m_flDraw;
			const double flMax = *std::max_element( m_aflDraws.begin(), m_aflDraws.begin() + std::min( m_uDraws, m_aflDraws.size() ) );
			const double flRefresh = delaysave::Ms( p.facts.ulRefresh );
			const double fl = p.facts.bWakeOn ? std::max( flMax, 0.75 ) + 0.75
				: std::max( m_flDraw, p.bComposited ? 2.4 : 0.0 ) + 1.65;   // floor while drawing + upstream's red zone
			return uint64_t( std::min( fl, flRefresh > 0 ? flRefresh : fl ) * 1e6 );
		}

		// The picture as it would have been painted in play.
		Paint Project( Paint p, const Snapshot &play, bool &bPaused )
		{
			using namespace delaysave;
			FrameFacts &f = p.facts;
			f.bWasComposited = p.bComposited;
			const uint64_t ulDraw = uint64_t( m_flDraw * 1e6 );
			const uint64_t ulWait = p.ulStart > p.ulReady ? p.ulStart - p.ulReady : 0;
			const auto Move = [ & ]( uint64_t ulStart )
			{
				// The wait for the refresh stays the same with any wake-up: a free game's frame arrives
				// whenever it does, and one that is released by the refresh arrives as much later.
				// Motion blur alone shows the game's newest frame, so that holds for it too; what frame
				// generation shows is a moment that hangs on the refresh.
				const bool bMoment = p.bPaced && ( p.uWhy & kFrameGen );
				p.ulReady = bMoment ? p.ulReady : ulStart - ulWait;
				if ( bMoment && p.flOwnWaitMs >= 0 )
					p.flOwnWaitMs = float( std::max( 0.0, p.flOwnWaitMs + ( double( ulStart ) - double( p.ulStart ) ) / 1e6 ) );
				p.ulStart = ulStart;
			};

			// The menu makes the game's pictures go out on the refresh, also where they would go out as
			// they come: VRR, or tearing with nothing to draw or a desktop that tears.
			const bool bAtOnce = !p.bPaced && !f.bFrameGen && !f.bBlur && ( f.bVrr
				|| ( f.bTearing && f.bAsyncGame && !f.bOverlayUp && ( !p.bComposited || ( f.bOutputOn && f.bNested && f.eTears == Tears::Yes ) ) ) );
			// Frame generation that was at work while playing and is only paused by the menu's cursor.
			bPaused = f.bFrameGen && !p.bPaced && play.flHold >= 0 && m_bFgSame;
			m_bFgUnknown = f.bFrameGen && !p.bPaced && !m_bFgSame;
			if ( bAtOnce )
			{
				f.eCause = Cause::Arrival;
				p.bOnArrival = true;
				const double flWait = play.flArrivalShare > 0.5 ? std::max( 0.0, play.flWait - std::max( 0.0, play.flMissed ) - play.flRest ) : 0.05;
				p.ulReady = p.ulStart - uint64_t( flWait * 1e6 );
				f.ulNextWake = p.ulStart + f.ulRefresh / 2;   // on average
				f.bReadySamePass = false;
				f.bHeld = false;
				f.ulTarget = 0;
			}
			else if ( f.eCause == Cause::Tick && f.ulTarget )
			{
				const uint64_t ulLead = Lead( p );
				p.flLeadMs = float( Ms( ulLead ) );
				// Both leads are known for the menu's drawing only: the other one for play's.
				const uint64_t ulOther = f.ulOtherLead;
				f.ulLead = ulLead;
				f.ulOtherLead = f.bWakeOn ? std::max( ulOther, uint64_t( ( p.bComposited ? 4.05 : 1.65 ) * 1e6 ) )
					: uint64_t( std::min( ( std::max( m_flDraw, 0.75 ) + 0.75 ), Ms( f.ulRefresh ) ) * 1e6 );
				Move( f.ulTarget - ulLead );
			}
			p.ulEnd = p.ulStart + ulDraw;
			if ( ( p.uWhy & kMotionBlur ) && !p.bPaced )
				p.flBlurMs = float( m_bFgSame && play.flBlur >= 0 ? play.flBlur : std::max( 0.0, m_flBlur ) );
			if ( bPaused )
			{
				p.bPaced = f.bGenerating = true;
				if ( play.flExtraShare > 0.5 )   // on its own timer: the wait for the refresh is behind the paint
				{
					f.eCause = Cause::Extra;
					f.ulTarget = 0;
				}
				const double flOwn = std::max( 0.0, play.flWait - std::max( 0.0, play.flMissed ) - play.flRest );
				p.flOwnWaitMs = float( flOwn );
				p.ulReady = p.ulStart - uint64_t( ( flOwn + play.flHold ) * 1e6 );
			}
			else if ( m_bFgUnknown && m_flHeld >= 0 )
			{
				const double flOwn = Ms( p.ulStart - std::min( p.ulReady, p.ulStart ) );
				p.bPaced = f.bGenerating = true;
				p.flOwnWaitMs = float( flOwn );
				p.ulReady = p.ulStart - uint64_t( std::max( flOwn, m_flHeld ) * 1e6 );
			}
			return p;
		}

		mutable std::mutex m_Mutex;
		Profiler m_Live{ Smooth::Glide }, m_Steady{ Smooth::SinceDrop };
		Snapshot m_Shown;
		PlayPass m_Pass;
		double   m_flDraw = -1, m_flHeld = -1, m_flBlur = -1;
		int      m_nWindows = 0;
		bool     m_bDrawnAsComposite = false, m_bPaused = false, m_bFgSame = true, m_bFgUnknown = false;
		std::array<double, 60> m_aflDraws{};
		size_t   m_uDraws = 0;
		uint64_t m_ulLast = 0, m_ulWindow = 0, m_ulHistoryAt = 0;
		std::array<Point, kHistory> m_aHistory{};
		size_t   m_uHistory = 0;
	};

	inline Menu &InMenu()
	{
		static Menu s_Menu;
		return s_Menu;
	}
}
