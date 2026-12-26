// Unit tests for FrameGen/ProfileSplit.h: what of the library's timestamp chain is work of the
// graphics card and what is the wait between two command buffers. The chains have the stamps the
// library records (subprojects/FrameGen/gpu/framegen.cpp), in ticks of 0.01 ms.
#include <catch2/catch_test_macros.hpp>

#include "FrameGen/ProfileSplit.h"

#include <utility>
#include <vector>

using fghost::profile::Split;

namespace
{
	using Chain = std::vector<std::pair<const char *, uint64_t>>;
	constexpr uint64_t kWait = 1600;   // a stamp behind a wait of one refresh

	Split Of( const Chain &c, int nSamples = 0, bool bContig = false )
	{
		std::vector<const char *> names;
		std::vector<uint64_t> ticks;
		for ( const auto &[ psz, n ] : c )
		{
			names.push_back( psz );
			ticks.push_back( n );
		}
		return fghost::profile::SplitChain( names.data(), ticks.data(), names.size(), nSamples, bContig );
	}
	Chain operator+( Chain a, const Chain &b )
	{
		a.insert( a.end(), b.begin(), b.end() );
		return a;
	}

	const Chain kObserve = { { "ui_detect", 2 }, { "ui_inpaint", 1 } };
	Chain EstV1( uint64_t ulLuma ) { return { { "luma", ulLuma }, { "pyramid", 3 }, { "level 0", 10 }, { "subpixel", 4 }, { "pixel field", 6 } }; }
	Chain SynV1( uint64_t ulFirst ) { return { { "lookup", ulFirst }, { "mismatch", 3 }, { "resolve", 2 }, { "fallback", 0 }, { "ui_patch", 1 } }; }
	Chain EstV2( uint64_t ulLuma ) { return { { "luma", ulLuma }, { "static", 1 }, { "pyramid", 3 }, { "level 0", 20 }, { "field clean", 2 }, { "pixel field", 2 }, { "splat", 3 }, { "coverage", 1 } }; }
	Chain SynV2( uint64_t ulFirst ) { return { { "morph", ulFirst }, { "fallback", 0 }, { "ui_patch", 1 } }; }
}

TEST_CASE( "gpu time: a V1 pair, its waits left out", "[framegen_profile]" )
{
	const Split s = Of( EstV1( 2 ) + SynV1( 2 ) + SynV1( kWait ) + SynV1( kWait ) );
	CHECK( s.flEstimate == 25.0 );
	CHECK( s.flSynth == 8.0 );
	CHECK( s.nSynth == 3 );
	CHECK( s.Synths( 0 ) == 24.0 );
	CHECK( s.flPatch == 1.0 );
	CHECK( s.flObserve < 0.0 );
}

TEST_CASE( "gpu time: a V2 pair is not the wait for its second frame", "[framegen_profile]" )
{
	// The fault: `morph` was not known, so the second one's wait was estimate time (29.8 ms per pair).
	const Split s = Of( EstV2( 2 ) + SynV2( 7 ) + SynV2( 2900 ) );
	CHECK( s.flEstimate == 34.0 );
	CHECK( s.flSynth == 8.0 );
	CHECK( s.nSynth == 2 );
	CHECK( s.Synths( 0 ) == 16.0 );

	// Quality after a Performance estimate: the frame makes up for what the estimate lacks.
	const Chain perf = { { "luma", 2 }, { "level 0", 20 }, { "field clean", 2 } };
	const Split t = Of( perf + SynV2( 7 ) + Chain{ { "pixel field", kWait }, { "splat", 3 }, { "coverage", 1 } } + SynV2( 7 ) + SynV2( kWait ) );
	CHECK( t.flEstimate == 24.0 );
	CHECK( t.nSynth == 3 );
	CHECK( t.flSynth == 8.0 );
}

TEST_CASE( "gpu time: an estimate behind an older pair's frames", "[framegen_profile]" )
{
	// Low latency: the new frame is observed, the old pair plays on, then the estimate comes. All of it
	// counted as generated frames, the wait before `luma` too.
	const Split s = Of( kObserve + SynV1( kWait ) + SynV1( kWait ) + EstV1( kWait ) + SynV1( 2 ) );
	CHECK( s.flObserve == 3.0 );
	CHECK( s.flEstimate == 23.0 );   // without `luma`: it is behind the wait
	CHECK( s.nSynth == 3 );
	CHECK( s.flSynth == 8.0 );

	// Only the older pair's: no estimate, and with V2 their work cannot be told from the wait.
	const Split o = Of( kObserve + SynV2( kWait ) );
	CHECK( o.flEstimate < 0.0 );
	CHECK( o.flSynth < 0.0 );
	CHECK( o.nSynth == 1 );
}

TEST_CASE( "gpu time: the observe with its estimate and without", "[framegen_profile]" )
{
	CHECK( Of( kObserve + EstV1( 2 ) + SynV1( 2 ), 0, true ).flEstimate == 25.0 );
	CHECK( Of( kObserve + EstV1( kWait ) + SynV1( 2 ), 0, false ).flEstimate == 23.0 );
	// A second observed frame: its first stamp is a wait.
	const Split s = Of( kObserve + Chain{ { "ui_detect", kWait }, { "ui_inpaint", 1 } } + EstV1( 2 ), 0, true );
	CHECK( s.flObserve == 3.0 );
	CHECK( s.flEstimate == 25.0 );
	CHECK( Of( kObserve ).flEstimate < 0.0 );
}

TEST_CASE( "gpu time: V3, V4 and blurred frames", "[framegen_profile]" )
{
	const Chain est = { { "luma", 2 }, { "planes", 3 }, { "dense", 9 }, { "occlusion", 1 }, { "fill", 1 }, { "decide", 1 }, { "hold", 1 } };
	const Chain syn = { { "project", 2 }, { "synth", 9 }, { "turn", 1 } }, later = { { "project", kWait }, { "synth", 9 }, { "turn", 1 } };
	const Split s = Of( est + syn + later );
	CHECK( s.flEstimate == 18.0 );
	CHECK( s.flSynth == 12.0 );
	CHECK( s.nSynth == 2 );
	CHECK( Of( est + Chain{ { "synth", 9 } } + Chain{ { "synth", kWait } } ).Synths( 0 ) == 18.0 );

	// A blurred frame of 4 samples counts as 4.
	for ( const Chain &b : { Chain{ { "project", 4 }, { "blur synth", 36 } }, Chain{ { "blur morph", 39 }, { "fallback", 1 } },
	                         Chain{ { "blur lookup", 5 }, { "blur mismatch", 25 }, { "blur resolve", 10 }, { "blur fixup", 0 } } } )
	{
		Chain wait = b;
		wait[ 0 ].second = kWait;
		const Split t = Of( est + b + wait, 4 );
		CHECK( t.nSynth == 2 );
		CHECK( t.nBlurred == 2 );
		CHECK( t.flSynth == 10.0 );
		CHECK( t.Synths( 4 ) == 80.0 );
	}
}
