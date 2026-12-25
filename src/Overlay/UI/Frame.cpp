#include "Frame.h"

#include <initializer_list>

#include <algorithm>
#include <cmath>

namespace gamescope::ui
{
	Frame Frame::For( float flScreenW, float flScreenH, float flScale, float flUserScale,
	                  float flMarginPct, SideHost eHost, bool bSelected )
	{
		Frame f;
		flScale     = std::max( flScale, 0.01f );
		flUserScale = std::max( flUserScale, 0.01f );
		const float mg   = std::clamp( flMarginPct, 0.0f, kMarginMaxPct ) / 100.0f;
		const float full = flScreenW * ( 1.0f - 2.0f * mg ) / flScale;
		f.h = flScreenH * ( 1.0f - 2.0f * mg ) / flScale;
		// Only a screen wider than 16:9 gets a limit.
		const float w1 = std::min( full, std::max( 1960.0f / flUserScale, f.h * 16.0f / 9.0f ) );

		f.bCompact  = w1 < 1200.0f || f.h < 720.0f;
		f.bIconRail = w1 < 616.0f;
		const auto Set = [ & ]( float *p, std::initializer_list<float> v ) { std::copy( v.begin(), v.end(), p ); return (int)v.size(); };
		if ( f.bCompact )
		{
			f.rail = f.bIconRail ? 56.0f : 208.0f;
			f.top = 48.0f; f.gut = 10.0f; f.gap = 10.0f; f.head = 60.0f;
			f.area = 33.0f; f.group = 36.0f; f.cap = 40.0f; f.px = 14.0f; f.small = 32.0f;
			f.nRoomy = Set( f.roomy, { 56, 54, 52, 50 } );
			f.nTight = Set( f.tight, { 40, 38, 36 } );
		}
		else
		{
			f.rail = 272.0f;
			f.top = 60.0f; f.gut = 14.0f; f.gap = 14.0f; f.head = 80.0f;
			f.area = 38.0f; f.group = 42.0f; f.cap = 48.0f; f.px = 18.0f; f.small = 36.0f;
			f.nRoomy = Set( f.roomy, { 64, 62, 60, 58, 56 } );
			f.nTight = Set( f.tight, { 44, 42, 40 } );
		}

		f.side = 2.0f * std::round( std::clamp( w1 * 0.294f, 320.0f, 560.0f ) * 0.5f );
		f.pane = std::round( f.side * 9.0f / 16.0f );
		const float flRoom = w1 - f.rail - f.side - 2.0f * f.gut;
		const bool  bFits  = flRoom >= 420.0f;
		f.bSide   = eHost == SideHost::Always ? bFits || bSelected : eHost == SideHost::Selection && bSelected;
		f.bDrawer = f.bSide && !bFits;
		f.bInline = eHost == SideHost::Never;
		f.list    = bFits ? flRoom : w1 - f.rail - f.gut;
		f.w       = f.bInline && bFits ? f.rail + f.list + f.gut : w1;
		f.view    = f.h - f.top - f.head - f.gut;
		f.bTwo    = f.ColumnW() >= 380.0f;
		f.pane    = std::min( f.pane, std::max( 0.0f, f.SideH() ) );
		f.x       = std::round( ( flScreenW - f.w * flScale ) * 0.5f );
		f.y       = std::round( flScreenH * mg );
		return f;
	}
}
