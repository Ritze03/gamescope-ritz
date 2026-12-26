// LiveViewRecord.h -- the compositor's side of the live game picture (LiveView.h): what
// steamcompmgr.cpp, rendervulkan.cpp and SettingsOverlay.cpp call. All on the paint thread.
#pragma once

#include <functional>

#include "rendervulkan.hpp"

namespace gamescope::overlay
{
	// One composite, as vulkan_composite() has it before zoom, scaling and blur. pGame null: no
	// picture this time.
	struct LiveViewInput
	{
		Rc<CVulkanTexture> pGame;              // the newest frame as the game drew it
		Rc<CVulkanTexture> pBefore, pAfter;    // what is shown, before and after the Shaders effects (null: none on)
		GamescopeAppTextureColorspace eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
		NativeEffectsState_t effects;          // that made pAfter
		// Another picture with other effects, for a comparison; null: no memory. The next call reuses it.
		// uWhat names what it is: another one starts its adaptive effects afresh.
		std::function<Rc<CVulkanTexture>( const Rc<CVulkanTexture> &pSrc, const NativeEffectsState_t &, uint32_t uWhat )> fnGrade;
		uint64_t ulCommitId = 0, ulCommitNs = 0;
		bool bSubstituted = false;             // pBefore is Frame generation's or Motion blur's output
		bool bMade = false;                    // ... and a frame between two of the game's
	};
	// Somebody is asking for a picture right now. Also gives the memory back once nobody has for
	// ten seconds, so it is called on every composite.
	bool LiveView_Wanted();
	void LiveView_Record( CVulkanCmdBuffer *pCmd, const LiveViewInput &in );

	// The frame builder. WantsFrame: a picture shown is behind what the game shows (ulCommitId:
	// the frame about to be composited), so another paint is needed even in a still game.
	// BeforeRender: into the overlay's own command buffer, outside of rendering.
	bool LiveView_WantsFrame( uint64_t ulCommitId );
	void LiveView_BeforeRender( VkCommandBuffer cmd );
}
