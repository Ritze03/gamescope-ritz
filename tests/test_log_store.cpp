// The lines the Log page shows, kept up line by line (Overlay/LogStore.h).
#include <catch2/catch_test_macros.hpp>

#include "Overlay/LogStore.h"

#include <chrono>
#include <ctime>
#include <random>

using namespace gamescope;

namespace
{
	const char *kText[] = { "plain", "\x1b[33mslow\x1b[0m tile", "tile", "a line that is about as long as they are, /usr/lib/something/or/other.so in 12.4 ms" };
	const LogPriority kPriority[] = { LOG_INFO, LOG_ERROR, LOG_WARNING, LOG_DEBUG };

	struct Rings
	{
		LogRing  ring[ 2 ];
		uint64_t ulNext = 1;
		std::vector<LogCapture::Line> all[ 2 ];   // as stored, never dropped
		void Push( int nTab, uint64_t ulSeq, uint32_t r )
		{
			LogCapture::Line l{ kPriority[ r % 4 ], r % 3 ? "xwm" : "", kText[ r / 4 % 4 ], ulSeq, 1000 + ulSeq };
			all[ nTab ].push_back( l );
			ring[ nTab ].Push( std::move( l ) );
		}
		void Take( LogStore &s ) { for ( int n : { 0, 1 } ) s.Take( n, ring[ n ].Since( s.Generation( n ) ) ); }
	};
	double CpuMs()
	{
		timespec ts;
		clock_gettime( CLOCK_THREAD_CPUTIME_ID, &ts );
		return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
	}
}

TEST_CASE( "log store: kept up line by line it is what a new one would be", "[log_store]" )
{
	std::mt19937 rng( 7 );
	Rings r;
	LogStore s;
	LogFilter f;
	uint64_t ulWas = 0;
	for ( int nStep = 0; nStep < 1200; nStep++ )
	{
		// Now and then more than a ring holds, mostly a few, sometimes none.
		const int n = nStep % 300 == 299 ? 9000 : (int)( rng() % 40 );
		const size_t nHeld = s.Held( 0 ) + s.Held( 1 );
		for ( int i = 0; i < n; i++ )
		{
			const int nTab = rng() % 4 != 0;
			if ( n < 9000 && rng() % 8 == 0 )   // two threads: the later number is stored first
			{
				r.Push( nTab, r.ulNext + 1, rng() );
				r.Push( nTab, r.ulNext, rng() );
				r.ulNext += 2;
			}
			else
				r.Push( nTab, r.ulNext++, rng() );
		}
		r.Take( s );
		const LogFilter was = f;
		if ( rng() % 10 == 0 )
			f = { rng() % 4, rng() % 16, std::vector<std::string>{ "", "tile", "slow t", "nothing has this" }[ rng() % 4 ] };
		uint64_t ul = 0;
		const std::vector<ui::ContentLine> &lines = s.Lines( f, &ul );
		if ( !n && f == was )
			REQUIRE( ul == ulWas );
		if ( n && s.Held( 0 ) + s.Held( 1 ) > nHeld && f == LogFilter{} )
			REQUIRE( ul != ulWas );
		ulWas = ul;
		if ( nStep % 7 && n < 9000 )
			continue;

		std::vector<uint64_t> want;
		size_t nErrors = 0;
		for ( int nTab : { 0, 1 } )
		{
			std::vector<LogCapture::Line> v = r.all[ nTab ];
			std::stable_sort( v.begin(), v.end(), []( auto &a, auto &b ) { return a.ulSeq < b.ulSeq; } );
			v.erase( v.begin(), v.end() - (ptrdiff_t)std::min( v.size(), LogRing::kMaxLines ) );
			REQUIRE( s.Held( nTab ) == v.size() );
			nErrors += (size_t)std::count_if( v.begin(), v.end(), []( auto &l ) { return l.ePriority == LOG_ERROR; } );
			if ( !v.empty() )
			{
				REQUIRE( s.Has( v.front().ulSeq ) );   // also one that is hidden
				REQUIRE( s.Has( v.back().ulSeq ) );
			}
			for ( const LogCapture::Line &l : v )
			{
				const int nBit = l.ePriority == LOG_ERROR ? 0 : l.ePriority == LOG_WARNING ? 1 : l.ePriority == LOG_INFO ? 2 : 3;
				if ( ( f.nSources >> nTab & 1 ) && ( f.nSeverity >> nBit & 1 ) && LogPlain( l.sText ).find( f.sText ) != std::string::npos )
					want.push_back( l.ulSeq );
			}
		}
		REQUIRE( s.Count( 0, LOG_ERROR ) + s.Count( 1, LOG_ERROR ) == nErrors );
		std::sort( want.begin(), want.end() );
		std::vector<uint64_t> have;
		bool bPlain = true;
		for ( const ui::ContentLine &l : lines )
		{
			have.push_back( l.ulSeq );
			bPlain = bPlain && l.ulTimeMs == 1000 + l.ulSeq && !l.sText.empty() && l.sText.find( '\x1b' ) == std::string::npos;
		}
		REQUIRE( ( have == want ) );
		REQUIRE( bPlain );
	}
	REQUIRE_FALSE( s.Has( 1 ) );
}

TEST_CASE( "log store: the selection lives as long as its lines", "[log_store]" )
{
	Rings r;
	LogStore s;
	for ( int i = 0; i < 100; i++ )
		r.Push( 1, r.ulNext++, 0 );
	r.Take( s );
	LogSelection sel;
	LogSelection::Seqs shown;
	for ( const ui::ContentLine &l : s.Lines( {} ) )
		shown.push_back( l.ulSeq );
	sel.All( shown );
	for ( size_t i = 0; i < LogRing::kMaxLines - 50; i++ )
		r.Push( 1, r.ulNext++, 0 );
	r.Take( s );
	s.Lines( { .nSources = 0b01 } );   // hidden ones stay selected
	sel.Forget( [ & ]( uint64_t ul ) { return s.Has( ul ); } );
	REQUIRE( ( sel.sel.size() == 50 && sel.sel.front() == 51 ) );
}

TEST_CASE( "log store: 1500 lines a second cost next to nothing", "[log_store]" )
{
	Rings r;
	LogStore s;
	for ( int n : { 0, 1 } )
		for ( size_t i = 0; i < LogRing::kMaxLines; i++ )
			r.Push( n, r.ulNext++, 12 );
	r.Take( s );
	s.Lines( {} );
	double flMs = 0.0;
	const int kSeconds = 4;
	for ( int i = 0; i < 30 * kSeconds; i++ )
	{
		for ( int n = 0; n < 50; n++ )
			r.Push( 1, r.ulNext++, 12 );
		const double t = CpuMs();
		r.Take( s );
		s.Lines( {} );
		flMs += CpuMs() - t;
	}
	WARN( "of one core: " << flMs / ( 10.0 * kSeconds ) << " %" );
	REQUIRE( flMs < 100.0 * kSeconds );   // 10 %; far less on its own, the limit is for a busy machine
}
