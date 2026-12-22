#pragma once

#include <cmath>
#include <cstdint>

#include "gamescope_shared.h"

// The FSR/NIS decisions for a base layer, from its per-axis scale (texture size
// / destination size -- <1 is an upscale, ==1 is exact native resolution, >1 is
// a downscale; see FrameInfo_t::Layer_t::scale in rendervulkan.hpp).
//
// The passes run at native resolution too, as a sharpen-only filter
// (2026-09-22), and when downscaling (2026-12-22): neither EASU nor NIS can
// scale down, so the downscaled axes are first area-averaged to the output size
// (cs_downscale.comp) and the filter runs on that. See
// superdoc/features/scaling-filters.md.

inline constexpr float kFilterScaleEpsilon = 0.001f;

inline bool FilterAxisDownscales( float flScale ) { return flScale > 1.0f + kFilterScaleEpsilon; }
inline bool FilterAxisUpscales( float flScale ) { return flScale < 1.0f - kFilterScaleEpsilon; }

// Whether the FSR/NIS flags should be set. A downscale needs the shrink pass,
// which averages SDR RGB only: the scaling scratch images are 8-bit, so HDR,
// passthrough and YCbCr layers keep the plain blit when downscaling.
inline bool FilterPassApplies( float flScaleX, float flScaleY, GamescopeAppTextureColorspace eColorspace, bool bYcbcr )
{
	if ( !FilterAxisDownscales( flScaleX ) && !FilterAxisDownscales( flScaleY ) )
		return true;

	return !bYcbcr && !ColorspaceIsHDR( eColorspace ) && eColorspace != GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU;
}

// Size of one axis after the shrink pass: the output size the layer covers if
// that axis is downscaled, else the texture's own. Rounded, not truncated:
// 2560 / (2560.f / 1920) is a hair under 1920.
inline uint32_t FilterShrunkSize( uint32_t uSize, float flScale )
{
	if ( !FilterAxisDownscales( flScale ) )
		return uSize;

	const long nSize = std::lround( uSize / flScale );
	return nSize < 1 ? 1u : uint32_t( nSize );
}

// FSR only: EASU is skipped when the shrink pass alone already reached the
// output size (some axis downscaled, none upscaled). Native keeps EASU.
inline bool FilterNeedsEasu( float flScaleX, float flScaleY )
{
	if ( FilterAxisUpscales( flScaleX ) || FilterAxisUpscales( flScaleY ) )
		return true;

	return !FilterAxisDownscales( flScaleX ) && !FilterAxisDownscales( flScaleY );
}
