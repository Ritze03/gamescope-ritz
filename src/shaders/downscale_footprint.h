// Which source texels one destination pixel of an area-average downscale covers,
// per axis, and their weights. Shared by cs_downscale.comp and the unit tests
// (GLSL and C++ both compile it), so plain integer code only.
//
// Lengths are counted in units of 1/dst of a source texel: destination pixel i
// covers [ i*src, (i+1)*src ), source texel t covers [ t*dst, (t+1)*dst ). The
// weights are therefore exact integers that add up to `src`, and no texel index
// can fall outside [0, src). int is enough for sizes up to 32767.
//
// Cost bound: at most DOWNSCALE_MAX_TAPS texels per axis (so 64 fetches per
// destination pixel). The average is exact up to a 7:1 ratio; beyond that,
// DOWNSCALE_MAX_TAPS evenly spaced texels of the footprint stand in for it.

#define DOWNSCALE_MAX_TAPS 8

int downscale_first( int i, int src, int dst ) { return ( i * src ) / dst; }

// Texels touched by the footprint (not capped).
int downscale_span( int i, int src, int dst )
{
	return ( ( i + 1 ) * src - 1 ) / dst - downscale_first( i, src, dst ) + 1;
}

int downscale_taps( int i, int src, int dst )
{
	int span = downscale_span( i, src, dst );
	return span < DOWNSCALE_MAX_TAPS ? span : DOWNSCALE_MAX_TAPS;
}

// The k-th tap's source texel, k in [0, downscale_taps()).
int downscale_texel( int i, int k, int src, int dst )
{
	int span = downscale_span( i, src, dst );
	if ( span <= DOWNSCALE_MAX_TAPS )
		return downscale_first( i, src, dst ) + k;
	return downscale_first( i, src, dst ) + ( ( 2 * k + 1 ) * span ) / ( 2 * DOWNSCALE_MAX_TAPS );
}

int downscale_weight( int i, int k, int src, int dst )
{
	if ( downscale_span( i, src, dst ) > DOWNSCALE_MAX_TAPS )
		return 1;
	int t = downscale_texel( i, k, src, dst );
	int lo = i * src > t * dst ? i * src : t * dst;
	int hi = ( i + 1 ) * src < ( t + 1 ) * dst ? ( i + 1 ) * src : ( t + 1 ) * dst;
	return hi - lo;
}
