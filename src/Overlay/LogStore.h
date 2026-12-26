// LogStore.h -- the lines the Log page shows: what the two rings have added since the last look is taken
// over, the rest stays where it is. No drawing and no ImGui: superdoc/features/log.md, tests/test_log_store.cpp.
#pragma once

#include "LogCapture.h"
#include "LogSelection.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gamescope
{
	// One stream, the newest nMax lines. Written by the threads that log, read by the menu.
	class LogRing
	{
	public:
		// 4000: a full start and a session's worth of scrollback, under 1 MB at 200 bytes a line.
		static constexpr size_t kMaxLines = 4000;

		void Push( LogCapture::Line line )
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			m_Lines.push_back( std::move( line ) );
			if ( m_Lines.size() > kMaxLines )
				m_Lines.pop_front();
			m_ulGeneration++;
		}
		// What came after that generation, as far as it is still there; 0: everything.
		LogCapture::Snapshot Since( uint64_t ulGeneration )
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			LogCapture::Snapshot snap;
			const size_t n = (size_t)std::min<uint64_t>( m_ulGeneration - ulGeneration, m_Lines.size() );
			snap.vecLines.assign( m_Lines.end() - (ptrdiff_t)n, m_Lines.end() );
			snap.ulGeneration = m_ulGeneration;
			return snap;
		}
		uint64_t Generation()
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			return m_ulGeneration;
		}

	private:
		std::mutex m_Mutex;
		std::deque<LogCapture::Line> m_Lines;
		uint64_t m_ulGeneration = 0;
	};

	struct LogFilter
	{
		uint32_t    nSources = 0b11;     // bit 0 gamescope, bit 1 game
		uint32_t    nSeverity = 0b1111;  // bit 0 error, bit 1 warn, bit 2 info, bit 3 debug
		std::string sText;
		bool operator==( const LogFilter & ) const = default;
	};

	// Both streams and the one list made of them, in the order the lines arrived (Line::ulSeq counts both).
	class LogStore
	{
	public:
		enum { kGamescope, kGame, kTabs };

		uint64_t Generation( int nTab ) const { return m_Tabs[ nTab ].ulGeneration; }
		size_t   Held( int nTab ) const { return m_Tabs[ nTab ].lines.size(); }
		size_t   Count( int nTab, LogPriority e ) const { return m_Tabs[ nTab ].nOf[ SeverityBit( e ) ]; }

		// snap: LogRing::Since( Generation( nTab ) ).
		void Take( int nTab, LogCapture::Snapshot snap )
		{
			Tab &t = m_Tabs[ nTab ];
			t.ulGeneration = snap.ulGeneration;
			for ( LogCapture::Line &l : snap.vecLines )
			{
				l.sText = LogPlain( l.sText );
				t.nOf[ SeverityBit( l.ePriority ) ]++;
				if ( Passes( l, nTab ) )
					m_New.push_back( Shown( l, nTab ) );
				// Two threads can take a number and store their lines the other way round.
				auto it = t.lines.end();
				while ( it != t.lines.begin() && std::prev( it )->ulSeq > l.ulSeq )
					--it;
				t.lines.insert( it, std::move( l ) );
			}
			while ( t.lines.size() > LogRing::kMaxLines )
			{
				t.nOf[ SeverityBit( t.lines.front().ePriority ) ]--;
				if ( Passes( t.lines.front(), nTab ) )
					m_Gone.push_back( t.lines.front().ulSeq );
				t.lines.pop_front();
			}
		}

		// What the filters show. pulVersion changes whenever a line came or went.
		const std::vector<ui::ContentLine> &Lines( const LogFilter &filter, uint64_t *pulVersion = nullptr )
		{
			if ( filter != m_Filter )
			{
				m_Filter = filter;
				m_Lines.clear();
				m_New.clear();
				m_Gone.clear();
				for ( int n = 0; n < kTabs; n++ )
					for ( const LogCapture::Line &l : m_Tabs[ n ].lines )
						if ( Passes( l, n ) )
							m_New.push_back( Shown( l, n ) );
				m_ulVersion++;
			}
			if ( !m_New.empty() || !m_Gone.empty() )
			{
				Merge();
				m_ulVersion++;
			}
			if ( pulVersion )
				*pulVersion = m_ulVersion;
			return m_Lines;
		}

		// Also one that the filters hide.
		bool Has( uint64_t ulSeq ) const
		{
			for ( const Tab &t : m_Tabs )
			{
				const auto it = std::lower_bound( t.lines.begin(), t.lines.end(), ulSeq, []( const LogCapture::Line &l, uint64_t ul ) { return l.ulSeq < ul; } );
				if ( it != t.lines.end() && it->ulSeq == ulSeq )
					return true;
			}
			return false;
		}

	private:
		struct Tab
		{
			std::deque<LogCapture::Line> lines;   // by number; sText without colour codes
			uint64_t ulGeneration = 0;
			size_t   nOf[ 4 ] = {};
		};

		static int SeverityBit( LogPriority e ) { return e == LOG_ERROR ? 0 : e == LOG_WARNING ? 1 : e == LOG_DEBUG ? 3 : 2; }

		bool Passes( const LogCapture::Line &l, int nTab ) const
		{
			return ( m_Filter.nSources & ( 1u << nTab ) ) && ( m_Filter.nSeverity & ( 1u << SeverityBit( l.ePriority ) ) ) &&
			       ( m_Filter.sText.empty() || l.sText.find( m_Filter.sText ) != std::string::npos );
		}
		static ui::ContentLine Shown( const LogCapture::Line &l, int nTab )
		{
			constexpr int kSeverity[ 4 ] = { 3, 2, 0, 1 };   // ContentLine: 0 info, 1 debug, 2 warn, 3 error
			return ui::ContentLine{
				.nSeverity = kSeverity[ SeverityBit( l.ePriority ) ],
				.sScope    = nTab == kGame ? "game" : l.sScope.empty() ? "gamescope" : l.sScope,
				.sText     = l.sText,
				.ulSeq     = l.ulSeq,
				.ulTimeMs  = l.ulRealtimeMs };
		}
		void Merge()
		{
			const auto Before = []( const ui::ContentLine &a, const ui::ContentLine &b ) { return a.ulSeq < b.ulSeq; };
			// First in, then out: in a flood a line can be gone before it was ever shown.
			std::sort( m_New.begin(), m_New.end(), Before );
			const auto nOld = (ptrdiff_t)m_Lines.size();
			m_Lines.insert( m_Lines.end(), std::make_move_iterator( m_New.begin() ), std::make_move_iterator( m_New.end() ) );
			if ( nOld && !m_New.empty() )
			{
				const auto mid = m_Lines.begin() + nOld;
				if ( Before( *mid, *std::prev( mid ) ) )
					std::inplace_merge( std::upper_bound( m_Lines.begin(), mid, *mid, Before ), mid, m_Lines.end(), Before );
			}
			m_New.clear();
			if ( m_Gone.empty() )
				return;
			std::sort( m_Gone.begin(), m_Gone.end() );
			auto to = m_Lines.begin(), from = to;
			for ( size_t n = 0; n < m_Gone.size() && from != m_Lines.end(); ++from )
				if ( from->ulSeq == m_Gone[ n ] )
					n++;
				else
				{
					if ( to != from )
						*to = std::move( *from );
					++to;
				}
			m_Lines.erase( to, from );
			m_Gone.clear();
		}

		Tab         m_Tabs[ kTabs ];
		LogFilter   m_Filter;
		std::vector<ui::ContentLine> m_Lines, m_New;   // m_New: not in m_Lines yet
		std::vector<uint64_t>        m_Gone;           // still in m_Lines, or in m_New
		uint64_t    m_ulVersion = 1;
	};
}
