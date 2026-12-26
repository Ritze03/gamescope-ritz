// Which lines of the Log are selected, what is copied, and how the list follows (Overlay/LogSelection.h).
#include <catch2/catch_test_macros.hpp>

#include "Clipboard/ClipboardSync.h"
#include "Overlay/LogSelection.h"

#include <chrono>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

using namespace gamescope;
using Seqs = LogSelection::Seqs;

TEST_CASE( "log selection: click, Ctrl, Shift, both", "[log_selection]" )
{
	const Seqs shown{ 2, 3, 5, 7, 11, 13, 17 };   // some lines are hidden
	LogSelection s;
	s.Press( shown, 5, false, true );             // Shift without an anchor is a click
	REQUIRE( s.sel == Seqs{ 5 } );
	s.Press( shown, 11, false, true );
	REQUIRE( s.sel == Seqs{ 5, 7, 11 } );
	s.Press( shown, 2, false, true );             // the anchor stays
	REQUIRE( s.sel == Seqs{ 2, 3, 5 } );
	s.Press( shown, 13, true, false );
	REQUIRE( s.sel == Seqs{ 2, 3, 5, 13 } );
	s.Press( shown, 17, true, true );
	REQUIRE( s.sel == Seqs{ 2, 3, 5, 13, 17 } );
	s.Press( shown, 3, true, false );
	REQUIRE( s.sel == Seqs{ 2, 5, 13, 17 } );
	s.Press( shown, 7, false, false );
	REQUIRE( s.sel == Seqs{ 7 } );
	s.Press( shown, 7, false, false );            // a second click leaves it
	REQUIRE( s.sel == Seqs{ 7 } );
	s.All( shown );
	REQUIRE( s.sel == shown );
	s.Clear();
	REQUIRE_FALSE( s.Any() );
}

TEST_CASE( "log selection: a drag goes out and back", "[log_selection]" )
{
	const Seqs shown{ 1, 2, 3, 4, 5, 6, 7, 8 };
	LogSelection s;
	s.Press( shown, 4, false, false );
	s.RangeTo( shown, 7 );
	REQUIRE( s.sel == Seqs{ 4, 5, 6, 7 } );
	s.RangeTo( shown, 5 );
	REQUIRE( s.sel == Seqs{ 4, 5 } );
	s.RangeTo( shown, 2 );
	REQUIRE( s.sel == Seqs{ 2, 3, 4 } );
	s.Press( shown, 7, true, false );             // with Ctrl it adds ...
	s.RangeTo( shown, 8 );
	REQUIRE( s.sel == Seqs{ 2, 3, 4, 7, 8 } );
	s.Press( shown, 3, true, false );             // ... or takes away, whatever it started on
	s.RangeTo( shown, 7 );
	REQUIRE( s.sel == Seqs{ 2, 8 } );
	s.RangeTo( shown, 3 );
	REQUIRE( s.sel == Seqs{ 2, 4, 7, 8 } );
}

TEST_CASE( "log selection: it sticks to the lines, not to their places", "[log_selection]" )
{
	Seqs shown{ 1, 2, 3, 4, 5, 6 };
	LogSelection s;
	s.Press( shown, 2, false, false );
	s.RangeTo( shown, 5 );
	const Seqs filtered{ 3, 6 };
	REQUIRE( s.sel == Seqs{ 2, 3, 4, 5 } );
	REQUIRE( s.Hidden( filtered ) == 3 );
	REQUIRE( s.Hidden( shown ) == 0 );
	s.Forget( []( uint64_t ul ) { return ul >= 4; } );   // the buffer dropped 1 to 3, the anchor with them
	REQUIRE( s.sel == Seqs{ 4, 5 } );
	shown = { 4, 5, 6, 7, 8 };
	s.Press( shown, 7, false, true );
	REQUIRE( s.sel == Seqs{ 4, 5, 6, 7 } );
}

TEST_CASE( "log selection: Shift and the keys", "[log_selection]" )
{
	const Seqs shown{ 10, 20, 30, 40, 50 };
	LogSelection s;
	REQUIRE( s.Extend( shown, -1, 40 ) == 3 );
	REQUIRE( s.sel == Seqs{ 40 } );
	REQUIRE( s.Extend( shown, -1, 0 ) == 2 );
	REQUIRE( s.Extend( shown, 1, 0 ) == 3 );
	REQUIRE( s.Extend( shown, 1, 0 ) == 4 );
	REQUIRE( s.sel == Seqs{ 40, 50 } );
	REQUIRE( s.Extend( shown, 100, 0 ) == 4 );
	REQUIRE( s.Extend( shown, -100, 0 ) == 0 );
	REQUIRE( s.sel == Seqs{ 10, 20, 30, 40 } );
	REQUIRE( s.Extend( { 30, 40 }, 0, 0 ) == 0 );   // its end is hidden now
	REQUIRE( s.Extend( {}, 1, 0 ) == 0 );
}

TEST_CASE( "log copy: time and level, in order, no colour codes", "[log_selection]" )
{
	std::vector<ui::ContentLine> lines{
		{ .nSeverity = 2, .sScope = "xwm", .sText = "\x1b[0;33mhead\x1b[0m\tof it\r", .ulSeq = 1, .ulTimeMs = 3723004 },
		{ .nSeverity = 3, .sScope = "game", .sText = std::string( 5000, 'x' ), .ulSeq = 2, .ulTimeMs = 3723005 },
		{ .nSeverity = 0, .sScope = "", .sText = "cut \x1b[", .ulSeq = 3 } };
	const std::string a = LogClock( 3723004 ), b = LogClock( 3723005 );   // local time, whatever that is here
	REQUIRE( ( a.size() == 12 && a.substr( 5 ) == ":03.004" ) );
	REQUIRE( LogCopyText( lines ) == a + " warn xwm: head\tof it\n" + b + " error game: " + std::string( 5000, 'x' ) + "\ninfo cut \n" );
	LogSelection sel;
	sel.sel = { 1, 3 };
	REQUIRE( LogCopyText( lines, &sel ) == a + " warn xwm: head\tof it\ninfo cut \n" );
	REQUIRE( LogPlain( "\x1b[33m[5] slow\x1b[0m" ) == "[5] slow" );
	REQUIRE( LogPlain( "plain" ) == "plain" );
}

TEST_CASE( "log: 20000 lines, dragged over and copied through a pipe", "[log_selection]" )
{
	std::vector<ui::ContentLine> lines( 20000 );
	Seqs shown;
	for ( size_t i = 0; i < lines.size(); i++ )
	{
		lines[ i ].ulSeq = i + 1;
		lines[ i ].ulTimeMs = 1000 + i;
		lines[ i ].sScope = "game";
		lines[ i ].sText = "a line that is about as long as they are, with a path /usr/lib/something/or/other.so in it " + std::to_string( i );
		shown.push_back( i + 1 );
	}
	LogSelection s;
	const auto t0 = std::chrono::steady_clock::now();
	s.Press( shown, 20000, false, false );
	for ( uint64_t ul = 20000; ul >= 100; ul -= 100 )   // 200 frames of a drag
		s.RangeTo( shown, ul );
	const auto t1 = std::chrono::steady_clock::now();
	s.All( shown );
	const std::string sText = LogCopyText( lines, &s );
	const auto t2 = std::chrono::steady_clock::now();
	const auto Ms = []( auto d ) { return std::chrono::duration<double, std::milli>( d ).count(); };
	INFO( "200 steps of a drag " << Ms( t1 - t0 ) << " ms, the copy " << Ms( t2 - t1 ) << " ms" );
	REQUIRE( Ms( t2 - t0 ) < 1000.0 );   // a few ms; the limit is for a busy machine
	REQUIRE( (size_t)std::count( sText.begin(), sText.end(), '\n' ) == lines.size() );
	REQUIRE( sText.size() > 2000000 );

	int fd[ 2 ];
	REQUIRE( pipe2( fd, O_CLOEXEC ) == 0 );
	std::thread writer( [ & ] { WriteClipboardPipe( fd[ 1 ], sText, 5000 ); } );
	const auto osRead = ReadClipboardPipe( fd[ 0 ], 5000 );
	writer.join();
	REQUIRE( osRead );
	REQUIRE( ( *osRead == sText ) );
}

TEST_CASE( "log: it glides to new lines and is never left behind", "[log_selection]" )
{
	const float V = 700.0f, dt = 1.0f / 60.0f;
	REQUIRE( LogFollow( 100.0f, 200.0f, V, dt, false ) == 200.0f );      // Reduced, Off
	float at = 0.0f, last = 0.0f;
	int n = 0;
	for ( ; at < 29.0f; n++, last = at )                                 // one line
	{
		at = LogFollow( at, 29.0f, V, dt, true );
		REQUIRE( ( at > last && at <= 29.0f ) );
	}
	REQUIRE( ( n > 5 && n < 30 ) );
	REQUIRE( LogFollow( 0.0f, 100000.0f, V, dt, true ) > 100000.0f - V );   // a flood: at most one view
	float end = 0.0f, worst = 0.0f;
	at = 0.0f;
	for ( int i = 0; i < 600; i++ )                                      // 60 lines a second, for ten
	{
		end += 29.0f;
		const float to = LogFollow( at, end, V, dt, true );
		REQUIRE( ( to >= at && to <= end ) );
		at = to;
		worst = std::max( worst, end - at );
	}
	REQUIRE( worst < 29.0f * 5.0f );
	for ( int i = 0; i < 40; i++ )
		at = LogFollow( at, end, V, dt, true );
	REQUIRE( at == end );
	REQUIRE( LogFollow( 50.0f, 20.0f, V, dt, true ) == 20.0f );           // fewer lines than before
}

TEST_CASE( "log: a drag beyond the list is faster the further out", "[log_selection]" )
{
	REQUIRE( LogDragSpeed( 0.0f ) == 0.0f );
	REQUIRE( LogDragSpeed( 5.0f ) < LogDragSpeed( 40.0f ) );
	REQUIRE( LogDragSpeed( 40.0f ) < LogDragSpeed( 120.0f ) );
	REQUIRE( LogDragSpeed( 5000.0f ) == 600.0f );
}
