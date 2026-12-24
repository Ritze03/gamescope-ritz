// effects_sharpen.h -- the scalar half of the Sharpener (image.shaders.sharpener):
// plain float maths, no textures, so the GLSL passes and the unit tests
// (tests/test_effects_sharpen.cpp) compile the same text. The texture half is
// cs_effects_sharp_edges.comp (find and measure stair-steps) and
// cs_effects_layer0.comp's sharpener_pixel() (resolve, sharpen).
// superdoc/features/shader-effects-sharpener.md has the whole algorithm and why.
#ifndef EFFECTS_SHARPEN_H_
#define EFFECTS_SHARPEN_H_

#ifdef __cplusplus
#include <algorithm>
#include <cmath>
namespace gamescope::effects_sharpen {
using std::min;
using std::max;
using std::sqrt;
using std::abs;
inline float clamp( float x, float a, float b ) { return min( max( x, a ), b ); }
#define ES_FUNC inline
#else
#define ES_FUNC
#endif

ES_FUNC float es_smooth( float a, float b, float x )
{
	float t = clamp( ( x - a ) / ( b - a ), 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

// ---- Part 1: stair-steps -------------------------------------------------
//
// A run is a straight piece of a hard edge, one row (or column) long before the
// edge steps to the next row. The line it stands for passes half a pixel up or
// down where the edge steps and crosses the pixel boundary in the middle.
//
// dl, dr: distance in pixels from this pixel's centre to the run's two ends
//         (always half-integers, >= 0.5).
// sl, sr: at that end, does the far side's colour step INTO this pixel's row?
//         +1 yes, -1 it steps away, 0 unknown or a real corner.
// Returns the exact area of this pixel the far side covers, 0..0.5.
ES_FUNC float es_piece( float h0, float slope, float x0, float x1 )
{
	// Mean of h0 + slope * x over [x0, x1]; the sign never changes inside one half.
	if ( x1 <= x0 )
		return 0.0f;
	return max( ( h0 + slope * 0.5f * ( x0 + x1 ) ) * ( x1 - x0 ), 0.0f );
}

ES_FUNC float es_coverage( float dl, float dr, float sl, float sr )
{
	float halfLen = 0.5f * ( dl + dr );
	float mid = 0.5f * ( dr - dl );         // the run's middle, this pixel is 0
	float k = 0.5f / halfLen;
	float a = es_piece( sl * k * mid, -sl * k, -0.5f, clamp( mid, -0.5f, 0.5f ) );
	float b = es_piece( -sr * k * mid, sr * k, clamp( mid, -0.5f, 0.5f ), 0.5f );
	return a + b;
}

// How much a run's shape can be trusted. A slanted edge steps UP at one end and
// DOWN at the other; that is trusted at any length, a little less for the very short
// runs of a near-45-degree edge, which show least and which small text is made of. A run that steps the same way
// at both ends, or at one end only, is either a gentle curve (long) or a detail
// such as a serif or a pixel-art bump (short), so short ones are left alone.
ES_FUNC float es_shape_trust( float len, float sl, float sr )
{
	if ( sl == 0.0f && sr == 0.0f )
		return 0.0f;
	if ( sl * sr < 0.0f )
		return 0.55f + 0.45f * es_smooth( 1.0f, 4.0f, len );
	return es_smooth( 6.0f, 14.0f, len );
}

// ---- Parts 2 and 3: sharpening and detail --------------------------------

// Smooth limiter: ~d while small, never beyond +-lim.
ES_FUNC float es_limit( float d, float lim )
{
	lim = max( lim, 1e-5f );
	return d * lim / sqrt( d * d + lim * lim );
}

// Values under about one 8-bit step are rounding, not picture.
ES_FUNC float es_core( float x, float t )
{
	return x * ( x * x ) / ( x * x + t * t );
}

// Film grain test. Grain has no neighbour correlation, a surface has some. rho is
// the lag-1 autocorrelation of the 5x5 patch, amp its standard deviation. Loud
// patches are never grain. Returns the gain factor, 1 = leave the sharpening alone.
ES_FUNC float es_grain_gain( float rho, float amp, float protection )
{
	float p = clamp( protection, 0.0f, 1.0f );
	float quiet = 1.0f - es_smooth( 0.010f + 0.040f * p, 0.030f + 0.080f * p, amp );
	float loose = 1.0f - es_smooth( 0.10f + 0.15f * p, 0.35f + 0.25f * p, rho );
	return 1.0f - p * ( 2.0f - p ) * quiet * loose;
}

// How far a pixel stands out from BOTH of two opposite neighbours, in the direction
// it is about to be pushed (s = +1 brighter, -1 darker). A peak or a ridge of a
// texture does; the foot of an edge does not, its outer neighbour is level with it.
// That is the whole difference between lifting detail and drawing a halo.
ES_FUNC float es_prominence( float y, float a, float b, float s )
{
	return max( min( s * ( y - a ), s * ( y - b ) ), 0.0f );
}

// The wanted luma change for one pixel, before es_bound().
//   y            its own (already anti-aliased) luma
//   blur3, blur5 the 3x3 and 5x5 binomial means
//   range5       5x5 maximum - minimum
//   rho, amp     see es_grain_gain
//   jag          0..1, this place is a stair-step part 1 has smoothed
//   strength, detail, noise   the user's sliders, 0..1
ES_FUNC float es_want( float y, float blur3, float blur5, float range5,
                       float rho, float amp, float jag,
                       float strength, float detail, float noise )
{
	float core = ( 0.6f + 1.4f * noise ) / 255.0f;
	float fine = es_core( y - blur3, core );
	float mid  = es_core( blur3 - blur5, 0.5f * core );

	// Texture is what stays well under the contrast of an outline.
	float surface = 1.0f - es_smooth( 0.18f, 0.55f, range5 );
	float edge = 2.4f * fine;
	float tex  = detail * ( 2.0f * fine + 6.0f * mid ) * surface;
	return strength * ( edge + tex ) * ( 1.0f - jag ) * es_grain_gain( rho, amp, noise );
}

// Bound the change: free inside the 3x3 range, past it only as far as the pixel
// already stands out by itself, plus what Halo protection leaves open. A dark pixel
// keeps 40 % of its value, so gaps between leaves do not turn into black specks.
//   mn, mx       3x3 minimum / maximum
//   prominence   the largest es_prominence() around the pixel, in d's direction
ES_FUNC float es_bound( float d, float y, float mn, float mx, float range5, float prominence,
                        float detail, float halo )
{
	float surface = 1.0f - es_smooth( 0.18f, 0.55f, range5 );
	float past = prominence * ( 0.3f + 0.8f * detail ) * ( 0.05f + 0.95f * surface )
	           + ( 1.0f - halo ) * ( 1.0f - halo ) * ( 1.0f - halo ) * 0.6f * range5;
	float room = d > 0.0f ? min( mx - y + past, 1.0f - y ) : min( y - mn + past, 0.6f * y );
	return es_limit( d, room );
}

// The luma change d as one factor for all three channels. Below one code of luma
// the divisor is held, so a near-black pixel is not amplified; 1 + d / luma keeps
// d = 0 an exact identity there.
ES_FUNC float es_luma_gain( float luma, float d )
{
	return max( 1.0f + d / max( luma, 1.0f / 255.0f ), 0.0f );
}

#ifdef __cplusplus
}
#endif
#endif // EFFECTS_SHARPEN_H_
