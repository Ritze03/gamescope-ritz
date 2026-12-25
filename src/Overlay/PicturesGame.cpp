// Where the scaler puts the game on the screen right now: the measure of several pictures.
#include "PicturesKit.h"

#include "PointerMapping.h"
#include "main.hpp"
#include "steamcompmgr.hpp"

extern float g_flMaxWindowScale;

namespace gamescope::overlay::pic
{
	GameOnScreen OnScreen()
	{
		GameOnScreen g;
		g.flOutW = (float)std::max( 1, (int)g_nOutputWidth );
		g.flOutH = (float)std::max( 1, (int)g_nOutputHeight );
		g.uW = g_uBaseLayerSourceWidth ? g_uBaseLayerSourceWidth : (uint32_t)std::max( 1, (int)g_nNestedWidth );
		g.uH = g_uBaseLayerSourceHeight ? g_uBaseLayerSourceHeight : (uint32_t)std::max( 1, (int)g_nNestedHeight );
		const ScalerRatios r = ComputeScalerRatios( g_wantedUpscaleScaler, g.flOutW, g.flOutH, (float)std::max( 1, (int)g_nNestedWidth ),
			(float)std::max( 1, (int)g_nNestedHeight ), (float)g.uW, (float)g.uH, g_flMaxWindowScale );
		g.flScaleX = std::max( 0.01f, r.x );
		g.flScaleY = std::max( 0.01f, r.y );
		return g;
	}
}
