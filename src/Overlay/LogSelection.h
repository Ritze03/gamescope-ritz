// LogSelection.h -- which lines of the Log are selected, what is copied, and how the list follows new
// lines. No drawing and no ImGui: superdoc/features/log.md, tests/test_log_selection.cpp.
#pragma once

#include "UI/Registry.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

namespace gamescope
{
	// Lines are known by their number (ContentLine::ulSeq), never by their place: new lines, a full buffer
	// or another filter do not move the selection. `shown` is always the numbers of the lines the
	// filters show, ascending.
	struct LogSelection
	{
		using Seqs = std::vector<uint64_t>;

		Seqs     sel;                       // ascending
		Seqs     base;                      // what a range is added to or taken from
		bool     bRemove = false;           // Ctrl on a selected line: the range takes away
		uint64_t ulAnchor = 0, ulCursor = 0;

		bool Any() const { return !sel.empty(); }
		bool Has( uint64_t ul ) const { return std::binary_search( sel.begin(), sel.end(), ul ); }
		void Clear() { *this = LogSelection{}; }

		void Press( const Seqs &shown, uint64_t ul, bool bCtrl, bool bShift )
		{
			if ( bShift && ulAnchor )
			{
				base = bCtrl ? sel : Seqs{};
				bRemove = false;
			}
			else
			{
				bRemove = bCtrl && Has( ul );
				base = bCtrl ? sel : Seqs{};
				ulAnchor = ul;
			}
			RangeTo( shown, ul );
		}
		// From the anchor to this line. Also what a drag does, forwards and back.
		void RangeTo( const Seqs &shown, uint64_t ul )
		{
			ulCursor = ul;
			const auto [ lo, hi ] = std::minmax( ulAnchor, ulCursor );
			const auto a = std::lower_bound( shown.begin(), shown.end(), lo ), b = std::upper_bound( shown.begin(), shown.end(), hi );
			sel.clear();
			if ( bRemove )
				std::set_difference( base.begin(), base.end(), a, b, std::back_inserter( sel ) );
			else
				std::set_union( base.begin(), base.end(), a, b, std::back_inserter( sel ) );
		}
		void All( const Seqs &shown )
		{
			Clear();
			sel = shown;
			if ( !shown.empty() )
			{
				ulAnchor = shown.front();
				ulCursor = shown.back();
			}
		}
		// Shift and the arrows: the end that moves goes nBy lines on. With nothing selected it starts at
		// ulFrom, and a single step only selects that one. Returns the new end's place in `shown`.
		size_t Extend( const Seqs &shown, long nBy, uint64_t ulFrom )
		{
			if ( shown.empty() )
				return 0;
			if ( !Any() )
			{
				ulAnchor = ulCursor = ulFrom;
				if ( nBy == 1 || nBy == -1 )
					nBy = 0;
			}
			base.clear();
			bRemove = false;
			// Its own line may be hidden or gone by now: then from the next one.
			const long nLast = (long)shown.size() - 1;
			const long nAt = std::min( nLast, (long)( std::lower_bound( shown.begin(), shown.end(), ulCursor ) - shown.begin() ) );
			const long nTo = std::clamp( nAt + std::clamp( nBy, -nLast - 1, nLast + 1 ), 0l, nLast );
			RangeTo( shown, shown[ (size_t)nTo ] );
			return (size_t)nTo;
		}
		// Lines the buffer has dropped are not selected any more. Hidden ones are.
		void Forget( const std::function<bool( uint64_t )> &fnHas )
		{
			const auto Gone = [ & ]( uint64_t ul ) { return !fnHas( ul ); };
			std::erase_if( sel, Gone );
			std::erase_if( base, Gone );
		}
		size_t Hidden( const Seqs &shown ) const
		{
			size_t n = 0;
			auto it = shown.begin();
			for ( uint64_t ul : sel )
			{
				it = std::lower_bound( it, shown.end(), ul );
				n += it == shown.end() || *it != ul;
			}
			return n;
		}
	};

	inline const char *LogSeverityName( int n )
	{
		constexpr const char *k[] = { "info", "debug", "warn", "error" };
		return k[ std::clamp( n, 0, 3 ) ];
	}
	inline std::string LogClock( uint64_t ulTimeMs )
	{
		const time_t t = (time_t)( ulTimeMs / 1000 );
		tm tmAt{};
		localtime_r( &t, &tmAt );
		char sz[ 48 ];
		snprintf( sz, sizeof( sz ), "%02d:%02d:%02d.%03d", tmAt.tm_hour, tmAt.tm_min, tmAt.tm_sec, (int)( ulTimeMs % 1000 ) );
		return sz;
	}

	// Without the colour codes and other control characters a program writes for a terminal.
	inline void AppendPlain( std::string &sOut, const std::string &s )
	{
		for ( size_t i = 0; i < s.size(); i++ )
		{
			const unsigned char c = (unsigned char)s[ i ];
			if ( c == 0x1b && i + 1 < s.size() && s[ i + 1 ] == '[' )
			{
				for ( i += 2; i < s.size() && ( (unsigned char)s[ i ] < 0x40 || (unsigned char)s[ i ] > 0x7e ); )
					i++;
			}
			else if ( c == '\t' || ( c >= 0x20 && c != 0x7f ) )
				sOut += (char)c;
		}
	}

	// A line as it is read: a game's colour codes are for a terminal.
	inline std::string LogPlain( const std::string &s )
	{
		if ( s.find( '\x1b' ) == std::string::npos )
			return s;
		std::string sOut;
		AppendPlain( sOut, s );
		return sOut;
	}

	// "12:34:56.789 warn xwm: text", one line each, in order. pSel: only those of it; null: all.
	inline std::string LogCopyText( const std::vector<ui::ContentLine> &lines, const LogSelection *pSel = nullptr )
	{
		std::string s;
		for ( const ui::ContentLine &l : lines )
		{
			if ( pSel && !pSel->Has( l.ulSeq ) )
				continue;
			if ( l.ulTimeMs )
				s += LogClock( l.ulTimeMs ) + " ";
			( s += LogSeverityName( l.nSeverity ) ) += " ";
			if ( !l.sScope.empty() )
			{
				AppendPlain( s, l.sScope );
				s += ": ";
			}
			AppendPlain( s, l.sText );
			s += '\n';
		}
		return s;
	}

	// How far a list scrolls by itself while a drag stands flOutside (base units) beyond its edge, in
	// lines per second: slow at first, a long log in a few seconds far out.
	inline float LogDragSpeed( float flOutside )
	{
		return flOutside <= 0.0f ? 0.0f : std::min( 600.0f, 6.0f + std::pow( flOutside / 6.0f, 1.8f ) );
	}

	// The list glides to its newest line: like every scrolling, but faster the further behind, and never
	// more than one view behind, so a flood of lines cannot leave it back. bGlide false: at once.
	inline float LogFollow( float flPos, float flEnd, float flView, float flDeltaTime, bool bGlide )
	{
		flPos = std::max( flPos, flEnd - flView );
		const float d = flEnd - flPos;
		if ( !bGlide || d < 0.1f || flView <= 0.0f )
			return flEnd;
		return flEnd - d * std::pow( 0.5f, std::min( flDeltaTime, 0.05f ) * ( 1.0f + 4.0f * d / flView ) / 0.045f );
	}
}
