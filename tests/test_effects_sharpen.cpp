// The Sharpener's scalar maths (src/shaders/effects_sharpen.h), evaluated on the CPU
// from the same text the GPU compiles. superdoc/features/shader-effects-sharpener.md.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "shaders/effects_sharpen.h"

using namespace gamescope::effects_sharpen;
using Catch::Matchers::WithinAbs;

TEST_CASE( "sharpener: a run's coverage is the area under the line it stands for", "[effects_sharpen]" )
{
	// An edge that steps up at one end and down at the other, N pixels long: the far
	// side covers half of the run as a triangle 0.5 high, area N/8, and the pixels on
	// the other side of the boundary (signs swapped) get the other triangle.
	for ( int n = 1; n <= 28; n++ )
	{
		float sum = 0.0f, other = 0.0f;
		for ( int i = 0; i < n; i++ )
		{
			const float dl = float( i ) + 0.5f, dr = float( n - i ) - 0.5f;
			const float w = es_coverage( dl, dr, 1.0f, -1.0f );
			REQUIRE( w >= 0.0f );
			REQUIRE( w <= 0.5f );
			REQUIRE_THAT( w, WithinAbs( es_coverage( dr, dl, -1.0f, 1.0f ), 1e-6f ) );   // mirrored
			sum += w;
			other += es_coverage( dl, dr, -1.0f, 1.0f );
		}
		REQUIRE_THAT( sum, WithinAbs( float( n ) / 8.0f, 1e-4f ) );
		REQUIRE_THAT( other, WithinAbs( sum, 1e-4f ) );
	}
	REQUIRE( es_coverage( 3.5f, 6.5f, 0.0f, 0.0f ) == 0.0f );    // a straight edge
	REQUIRE( es_coverage( 3.5f, 6.5f, -1.0f, -1.0f ) == 0.0f );  // steps away at both ends
}

TEST_CASE( "sharpener: short bumps are left alone, slanted edges are not", "[effects_sharpen]" )
{
	REQUIRE( es_shape_trust( 20.0f, 0.0f, 0.0f ) == 0.0f );
	REQUIRE( es_shape_trust( 4.0f, 1.0f, 1.0f ) == 0.0f );
	REQUIRE( es_shape_trust( 20.0f, 1.0f, 1.0f ) == 1.0f );
	REQUIRE( es_shape_trust( 4.0f, 1.0f, -1.0f ) == 1.0f );
	REQUIRE( es_shape_trust( 1.0f, 1.0f, -1.0f ) > 0.5f );
}

TEST_CASE( "sharpener: the bound keeps an outline free of halos and never clips", "[effects_sharpen]" )
{
	for ( int nY = 0; nY <= 50; nY++ )
		for ( int nD = -40; nD <= 40; nD++ )
		{
			const float y = float( nY ) / 50.0f, d = float( nD ) / 40.0f;
			const float mn = y * 0.7f, mx = y + ( 1.0f - y ) * 0.3f;
			// Halo protection 1, nothing stands out: never past the neighbours.
			const float o = y + es_bound( d, y, mn, mx, mx - mn, 0.0f, 1.0f, 1.0f );
			REQUIRE( o <= mx + 2e-5f );   // the limiter's own floor is 1e-5
			REQUIRE( o >= mn - 2e-5f );
			// Every protection off and a peak: still inside black and white.
			const float p = y + es_bound( d, y, mn, mx, 1.0f, 1.0f, 1.0f, 0.0f );
			REQUIRE( p <= 1.0f + 2e-5f );
			REQUIRE( p >= 0.4f * y - 2e-5f );
		}
	// The foot of an edge does not stand out, a ridge does.
	REQUIRE( es_prominence( 0.2f, 0.2f, 0.8f, -1.0f ) == 0.0f );
	REQUIRE_THAT( es_prominence( 0.6f, 0.5f, 0.4f, 1.0f ), WithinAbs( 0.1f, 1e-6f ) );
}

TEST_CASE( "sharpener: grain is held back, surfaces and jags get what they should", "[effects_sharpen]" )
{
	const float grain = es_grain_gain( 0.0f, 3.0f / 255.0f, 1.0f );
	REQUIRE_THAT( grain, WithinAbs( 0.0f, 1e-6f ) );
	REQUIRE( es_grain_gain( 0.0f, 3.0f / 255.0f, 0.5f ) < 0.5f );
	REQUIRE( es_grain_gain( 0.8f, 3.0f / 255.0f, 1.0f ) == 1.0f );
	REQUIRE( es_grain_gain( 0.0f, 0.2f, 1.0f ) == 1.0f );
	REQUIRE( es_grain_gain( 0.0f, 0.0f, 0.0f ) == 1.0f );

	const auto want = []( float jag, float strength, float detail )
	{ return es_want( 0.55f, 0.5f, 0.48f, 0.12f, 0.8f, 0.03f, jag, strength, detail, 0.5f ); };
	REQUIRE( want( 1.0f, 1.0f, 1.0f ) == 0.0f );      // a smoothed stair-step is not sharpened back
	REQUIRE( want( 0.0f, 0.0f, 1.0f ) == 0.0f );      // Strength 0 is anti-aliasing only
	float prev = 0.0f;
	for ( int i = 1; i <= 20; i++ )                   // every slider step does something
	{
		const float w = want( 0.0f, float( i ) / 20.0f, 0.5f );
		REQUIRE( w > prev );
		prev = w;
	}
	REQUIRE( want( 0.0f, 0.5f, 1.0f ) > want( 0.0f, 0.5f, 0.0f ) );
	// A flat area stays exactly flat.
	REQUIRE( es_want( 0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f ) == 0.0f );
}

TEST_CASE( "sharpener: no change means no change, down to black", "[effects_sharpen]" )
{
	for ( int i = 0; i <= 1023; i++ )   // every 10-bit grey, and the dimmest blues under it
	{
		REQUIRE( es_luma_gain( float( i ) / 1023.0f, 0.0f ) == 1.0f );
		REQUIRE( es_luma_gain( 0.114f * float( i ) / 1023.0f, 0.0f ) == 1.0f );
	}
	REQUIRE_THAT( es_luma_gain( 0.5f, 0.05f ), WithinAbs( 1.1f, 1e-6f ) );
	REQUIRE( es_luma_gain( 0.0f, -1.0f ) == 0.0f );
}
