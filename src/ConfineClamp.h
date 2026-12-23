// Bringing a pointer position back into a confine region.
//
// wlr_region_confine() refuses every movement whose START point is outside the
// region, so a position left outside (a warp, a focus change, the game's lock
// hint) would never move again. A pixman box holds x1/y1 and excludes x2/y2:
// the last position inside is x2 - 1 / y2 - 1, as in wlroots' own confine.
#pragma once

#include <algorithm>
#include <cmath>

#include <pixman.h>

namespace gamescope
{
	// Whether the region has any room at all. pixman_region32_empty() is not enough:
	// a 0x0 surface's input region is one zero-size box, which it calls non-empty.
	inline bool RegionHasArea( const pixman_region32_t *pRegion )
	{
		int nBoxes = 0;
		const pixman_box32_t *pBoxes = pixman_region32_rectangles( pRegion, &nBoxes );
		return std::any_of( pBoxes, pBoxes + nBoxes, []( const pixman_box32_t &b ) { return b.x2 > b.x1 && b.y2 > b.y1; } );
	}

	// Moves (*px, *py) to the nearest point of the nearest box. A point already
	// inside, and any point with a region without area, is left alone. Returns
	// whether it moved.
	inline bool MoveIntoRegion( const pixman_region32_t *pRegion, double *px, double *py )
	{
		if ( !RegionHasArea( pRegion ) || pixman_region32_contains_point( pRegion, (int)std::floor( *px ), (int)std::floor( *py ), nullptr ) )
			return false;

		int nBoxes = 0;
		const pixman_box32_t *pBoxes = pixman_region32_rectangles( pRegion, &nBoxes );

		const double flX = *px, flY = *py;
		double flBest = HUGE_VAL;
		for ( int i = 0; i < nBoxes; i++ )
		{
			if ( pBoxes[i].x2 <= pBoxes[i].x1 || pBoxes[i].y2 <= pBoxes[i].y1 )
				continue;
			const double x = std::clamp<double>( flX, pBoxes[i].x1, pBoxes[i].x2 - 1 );
			const double y = std::clamp<double>( flY, pBoxes[i].y1, pBoxes[i].y2 - 1 );
			const double flDist = ( x - flX ) * ( x - flX ) + ( y - flY ) * ( y - flY );
			if ( flDist < flBest )
			{
				flBest = flDist;
				*px = x;
				*py = y;
			}
		}

		return true;
	}
}
