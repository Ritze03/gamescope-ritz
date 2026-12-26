#include "PaneFx.h"

#include "OverlayRaster.h"
#include "OverlaySurface.h"
#include "steamcompmgr.hpp"

#include <algorithm>

namespace gamescope::panefx
{
	bool Begin( ImDrawList *pDl, Fx eFx )
	{
		bool bNever = false;
		if ( !OverlayEffectsReady( &bNever ) )
		{
			if ( !bNever )
				force_repaint();
			return false;
		}
		pDl->AddCallback( raster::Effect, (void *)(intptr_t)( (int)eFx + 1 ) );
		return true;
	}
	void End( ImDrawList *pDl ) { pDl->AddCallback( raster::Reset, nullptr ); }

	ImU32 FilterParams( float flRawSharpness, bool bHalve, float flTimes )
	{
		return ImGui::ColorConvertFloat4ToU32( ImVec4( std::clamp( flRawSharpness, 0.0f, 1.0f ), bHalve ? 1.0f : 0.0f, std::clamp( ( flTimes - 1.0f ) / 7.0f, 0.0f, 1.0f ), 1.0f ) );
	}
}
