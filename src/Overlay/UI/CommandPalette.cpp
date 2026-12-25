#include "CommandPalette.h"

#include <algorithm>
#include <cctype>
#include <tuple>

namespace gamescope::ui
{
	std::string ToLowerAscii( std::string_view s )
	{
		std::string out;
		out.reserve( s.size() );
		for ( char c : s )
			out.push_back( (char)std::tolower( (unsigned char)c ) );
		return out;
	}

	void AppendUtf8( std::string &sOut, unsigned int cp )
	{
		// The four-range encoder, written out rather than pulled from a
		// library: ImWchar is at most 0x10FFFF and this is the whole of what
		// the query field needs.
		if ( cp < 0x80 )
		{
			sOut.push_back( (char)cp );
		}
		else if ( cp < 0x800 )
		{
			sOut.push_back( (char)( 0xC0 | ( cp >> 6 ) ) );
			sOut.push_back( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
		else if ( cp < 0x10000 )
		{
			sOut.push_back( (char)( 0xE0 | ( cp >> 12 ) ) );
			sOut.push_back( (char)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ) );
			sOut.push_back( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
		else if ( cp <= 0x10FFFF )
		{
			sOut.push_back( (char)( 0xF0 | ( cp >> 18 ) ) );
			sOut.push_back( (char)( 0x80 | ( ( cp >> 12 ) & 0x3F ) ) );
			sOut.push_back( (char)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ) );
			sOut.push_back( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
	}

	void PopUtf8( std::string &s )
	{
		// Walk back over continuation bytes (10xxxxxx) so one Backspace
		// deletes one CHARACTER, not one byte -- otherwise backspacing over a
		// non-ASCII character leaves a partial sequence that renders as a
		// replacement glyph and never matches anything.
		while ( !s.empty() )
		{
			const unsigned char c = (unsigned char)s.back();
			s.pop_back();
			if ( ( c & 0xC0 ) != 0x80 )
				break;
		}
	}

	void PopWord( std::string &s )
	{
		while ( !s.empty() && s.back() == ' ' )
			s.pop_back();
		while ( !s.empty() && s.back() != ' ' )
			PopUtf8( s );
	}

	int Score( std::string_view sTitle, std::string_view sId,
	           std::string_view sHaystack, std::string_view sQueryLower )
	{
		// BROWSING IS SEARCH WITH AN EMPTY QUERY -- see CommandPalette.h.
		// Every item scores the same, the stable sort preserves registration
		// order, and the caller needs no separate "list all" branch.
		if ( sQueryLower.empty() )
			return kScoreExact;

		const size_t nAt = sTitle.find( sQueryLower );
		if ( nAt == 0 )
			return kScoreExact;
		if ( sTitle.find( " " + std::string( sQueryLower ) ) != std::string_view::npos )
			return kScoreWord;
		if ( nAt != std::string_view::npos )
			return kScoreTitle;
		if ( sId.find( sQueryLower ) != std::string_view::npos )       return kScoreId;
		if ( sHaystack.find( sQueryLower ) != std::string_view::npos ) return kScoreKeyword;

		// Subsequence: every query character appears in order in the NAME ("shrp"). Not in the whole
		// blob, and not for one or two letters: that found nearly everything, so the count said
		// nothing and the list never ended.
		if ( sQueryLower.size() < 3 )
			return kScoreNoMatch;
		size_t i = 0;
		for ( char c : sQueryLower )
		{
			i = sTitle.find( c, i );
			if ( i == std::string_view::npos )
				return kScoreNoMatch;
			i++;
		}
		return kScoreFuzzy;
	}

	namespace
	{
		// What a row or a Param is matched on. svParent: the name of the row it belongs to. It is
		// part of the name, so "hdr denoise" finds Denoise under HDR: people remember where a
		// setting lives.
		template <typename T> int ScoreOf( const T &t, std::string_view svParent, const std::string &sQ )
		{
			const std::string sTitle = ToLowerAscii( svParent.empty() ? t.Title() : std::string( svParent ) + " " + t.Title() );
			const std::string sId = ToLowerAscii( t.Id() + " " + Registry::KeyOf( t ) );
			return Score( sTitle, sId, sTitle + " " + sId + " " + ToLowerAscii( t.KeywordText() ), sQ );
		}
	}

	std::vector<PaletteItem> Build( const Registry &reg, std::string_view sQuery )
	{
		const std::string sQ = ToLowerAscii( sQuery );

		std::vector<PaletteItem> out;
		size_t nAreaFrom = 0;   // where this area's hits begin
		std::vector<const Area *> areas = reg.RailAreas();
		// An area the machine cannot offer is not searchable either -- otherwise the palette is a
		// route to a row the rail deliberately hides.
		for ( size_t a = 0; a < reg.AreaCount(); a++ )
			if ( const Area *p = &reg.AreaAt( a ); p->Available() && std::find( areas.begin(), areas.end(), p ) == areas.end() )
				areas.push_back( p );

		for ( const Area *pArea : areas )
		{
			const Area &area = *pArea;
			nAreaFrom = out.size();
			if ( !sQ.empty() )
				if ( const int n = Score( ToLowerAscii( area.Title() ), {}, {}, sQ ); n != kScoreNoMatch )
					out.push_back( PaletteItem{ .sId = area.Id(), .sPath = area.Id(), .sLabel = area.Title(), .bPage = true, .nScore = n } );

			const auto Add = [ & ]( const Entry &e, const Entry *pGate )
			{
				// Prose is not something to look up, and HideFromPalette() covers rows whose setter
				// makes no sense to jump to. A READOUT is found, but only after every setting: see
				// the sort.
				if ( e.GetKind() == Kind::Note || e.ExcludedFromPalette() )
					return;
				const Entry *pParent = e.IsPart() ? reg.FindEntry( e.PartOfId() ) : nullptr;
				const std::string sParent = pParent ? pParent->Title() : std::string();
				const std::string sLabel = pParent ? sParent + ": " + e.Title() : e.Title();
				// A hidden one of the same name as a hit (the HUD's three font sizes) would open the same place.
				if ( pGate && std::any_of( out.begin() + (ptrdiff_t)nAreaFrom, out.end(), [ & ]( const PaletteItem &o ) { return o.sLabel == sLabel; } ) )
					return;
				if ( const int n = ScoreOf( e, sParent, sQ ); n != kScoreNoMatch )
					out.push_back( PaletteItem{ .sId = pGate ? pGate->Id() : e.Id(), .sPath = Registry::KeyOf( e ),
					                            .sLabel = sLabel, .bParam = pParent != nullptr,
					                            .nScore = n, .bReadOnly = e.ReadOnly(), .sHiddenId = pGate ? e.Id() : std::string() } );
			};

			for ( size_t i = 0; i < area.EntryCount(); i++ )
			{
				const Entry &e = area.EntryAt( i );
				Add( e, nullptr );
				if ( e.GetKind() == Kind::Note || e.ExcludedFromPalette() )
					continue;

				// PARAMS ARE SEARCHABLE EXACTLY LIKE ROWS. This loop is the whole of SPEC §5.2's "a
				// setting in the Inspector is one keystroke from anywhere", and it is the reason the
				// anti-junk-drawer law is credible rather than merely strict.
				for ( size_t j = 0; j < e.ParamCount(); j++ )
					if ( const Parameter &p = e.ParamAt( j ); true )
						if ( const int n = ScoreOf( p, e.Title(), sQ ); n != kScoreNoMatch )
							out.push_back( PaletteItem{ .sId = p.Id(), .sPath = Registry::KeyOf( p ), .sLabel = e.Title() + ": " + p.Title(),
							                            .bParam = true, .nScore = n, .bReadOnly = IsReadOnly( p.GetKind() ) } );
			}

			// Hidden rows that a shown one decides about (Entry::LeadsTo()): found by their own name,
			// they open that row. Their Params are not offered, and browsing does not list them.
			if ( !sQ.empty() )
				area.ForEachHidden( [ & ]( const Entry &e )
				{
					if ( const Entry *pTo = reg.FindEntry( e.LeadsToId() ) )
						Add( e, pTo );
				} );
		}

		// STABLE, so an empty query keeps the order above instead of an arbitrary permutation.
		//
		// A READOUT COMES AFTER every setting the text really matches, however
		// well it scores itself. Why: a readout called "Status" must not push a
		// setting down the list. Only settings that match by scattered letters
		// (kScoreFuzzy) follow it, or "profiler" would show twenty of those
		// before the delay profiler.
		std::stable_sort( out.begin(), out.end(),
			[ bAll = sQ.empty() ]( const PaletteItem &l, const PaletteItem &r )
			{
				const auto Rank = [ bAll ]( const PaletteItem &i )
				{
					return std::tuple( ( i.nScore == kScoreFuzzy ? 2 : 0 ) + ( i.bReadOnly ? 1 : 0 ), i.nScore,
					                   bAll || i.bPage ? 0 : i.bParam ? 2 : 1, bAll ? size_t( 0 ) : i.sLabel.size() );
				};
				return Rank( l ) < Rank( r );
			} );
		return out;
	}

	int WorstCharsToReach( const Registry &reg, int nTopN, std::string *psWorst )
	{
		int nWorst = 0;
		if ( psWorst )
			psWorst->clear();

		// Every id the registry holds, with the title a user would type
		// toward. Collected first so the inner loop rebuilds the palette per
		// PREFIX, not per id per prefix.
		struct Target { std::string sId, sTitle; };
		std::vector<Target> targets;
		for ( size_t a = 0; a < reg.AreaCount(); a++ )
		{
			const Area &area = reg.AreaAt( a );
			if ( !area.Available() )
				continue;
			for ( size_t i = 0; i < area.EntryCount(); i++ )
			{
				const Entry &e = area.EntryAt( i );

				// Settings only: this measures how quickly a SETTING is
				// reached, and a readout ranks below all of them on purpose.
				if ( e.ReadOnly() || e.ExcludedFromPalette() )
					continue;

				targets.push_back( { e.Id(), e.Title() } );
				for ( size_t j = 0; j < e.ParamCount(); j++ )
					targets.push_back( { e.ParamAt( j ).Id(), e.ParamAt( j ).Title() } );
			}
		}

		for ( const Target &t : targets )
		{
			int nNeeded = (int)t.sTitle.size();
			for ( int n = 1; n <= (int)t.sTitle.size(); n++ )
			{
				const std::vector<PaletteItem> hits = Build( reg, t.sTitle.substr( 0, (size_t)n ) );
				const int nLimit = std::min( nTopN, (int)hits.size() );
				bool bFound = false;
				for ( int k = 0; k < nLimit; k++ )
				{
					if ( hits[ (size_t)k ].sId == t.sId )
					{
						bFound = true;
						break;
					}
				}
				if ( bFound )
				{
					nNeeded = n;
					break;
				}
			}
			if ( nNeeded > nWorst )
			{
				nWorst = nNeeded;
				if ( psWorst )
					*psWorst = t.sId;
			}
		}
		return nWorst;
	}
}
