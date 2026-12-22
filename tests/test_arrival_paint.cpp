// src/ArrivalPaint.h: when a composited frame is painted on arrival on a tearing host.
#include <catch2/catch_test_macros.hpp>

#include "ArrivalPaint.h"

using arrivalpaint::PaintOnArrival;
using arrivalpaint::TearProof;
using arrivalpaint::TooSoon;

namespace
{
	void Feed( TearProof &P, bool bTorn, uint32_t n )
	{
		for ( uint32_t i = 0; i < n; i++ )
			P.Note( bTorn );
	}
}

TEST_CASE( "arrival paint: a passthrough paint goes on arrival, a composited one only on a tearing host", "[arrival_paint]" )
{
	CHECK( PaintOnArrival( false, false, false ) );
	CHECK_FALSE( PaintOnArrival( false, true, false ) );
	CHECK( PaintOnArrival( false, true, true ) );
	// An overlay window up: never.
	CHECK_FALSE( PaintOnArrival( true, false, false ) );
	CHECK_FALSE( PaintOnArrival( true, true, true ) );
}

TEST_CASE( "arrival paint: composited arrivals are bounded per refresh", "[arrival_paint]" )
{
	constexpr uint64_t T = 3'571'428;
	CHECK_FALSE( TooSoon( 1'000'000'000, 0, T, 2 ) );                  // nothing painted yet
	CHECK( TooSoon( 1'000'000'000 + T / 2 - 1, 1'000'000'000, T, 2 ) );
	CHECK_FALSE( TooSoon( 1'000'000'000 + T / 2, 1'000'000'000, T, 2 ) );
	CHECK_FALSE( TooSoon( 1'000'000'001, 1'000'000'000, T, 0 ) );      // no bound
}

TEST_CASE( "arrival paint: tearing is not proven at the start and needs a run of torn pictures", "[arrival_paint]" )
{
	TearProof P;
	CHECK_FALSE( P.Proven() );
	Feed( P, true, TearProof::kEngage - 1 );
	CHECK_FALSE( P.Proven() );
	CHECK( P.Note( true ) );

	// A host that waits for its vblank never proves it, however often it is asked.
	TearProof V;
	Feed( V, false, 1000 );
	CHECK_FALSE( V.Proven() );
}

TEST_CASE( "arrival paint: one picture on the vblank is tolerated, two close together end the proof", "[arrival_paint]" )
{
	TearProof P;
	Feed( P, true, TearProof::kEngage );
	CHECK( P.Note( false ) );
	Feed( P, true, 20 );
	CHECK( P.Note( false ) );
	Feed( P, true, 3 );
	CHECK_FALSE( P.Note( false ) );
}

TEST_CASE( "arrival paint: each loss doubles the run needed, a long torn run resets it", "[arrival_paint]" )
{
	TearProof P;
	Feed( P, true, TearProof::kEngage );
	Feed( P, false, 2 );
	REQUIRE_FALSE( P.Proven() );
	Feed( P, true, 2 * TearProof::kEngage - 1 );
	CHECK_FALSE( P.Proven() );
	CHECK( P.Note( true ) );
	// Without the reset this loss would ask for 4 x kEngage.
	Feed( P, true, TearProof::kForget );
	Feed( P, false, 2 );
	Feed( P, true, 2 * TearProof::kEngage );
	CHECK( P.Proven() );

	// Never more than kEngageMax.
	TearProof Q;
	for ( int i = 0; i < 20; i++ )
	{
		Feed( Q, true, TearProof::kEngageMax );
		Feed( Q, false, 2 );
	}
	Feed( Q, true, TearProof::kEngageMax );
	CHECK( Q.Proven() );
}
