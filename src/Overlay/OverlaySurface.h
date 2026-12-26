// The picture an ImGui overlay (HUD, messages, menu) draws into and the composite samples: two
// output-sized textures drawn in turn by a compute shader on the composites' own queue, without a
// paint ever waiting for a draw (OverlayRotation.h, OverlayRaster.h; superdoc/features/
// overlay-drawing.md). Paint thread only, except AskForPaint's own thread.
#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "OverlayRotation.h"
#include "rendervulkan.hpp"

namespace gamescope
{
	// Whether the game delivers frames now (one in the last 100 ms): only then a paint has a game
	// frame it could hold up.
	bool OverlayGameRuns( uint64_t ulNow );
	// A paint begins, before any overlay adds its layer.
	void OverlayPaintBegins();

	// A texture for ImGui to draw: ImTextureRef( OverlayTextureID( p ) ). In the GENERAL layout, and it has
	// to live until the frame that names it is drawn; the draw itself holds it from there on.
	inline uint64_t OverlayTextureID( CVulkanTexture *p ) { return (uint64_t)(uintptr_t)p; }
	// Whether the menu's effects (PaneFx.h) can be drawn. The first time it is asked their shader is made,
	// on a thread. *pbNever: it cannot be made here.
	bool OverlayEffectsReady( bool *pbNever );

	class OverlaySurface
	{
	public:
		static constexpr int kSlots = OverlayRotation<>::kSlots;
		// Records into the texture before the overlay is drawn; true = the texture then has content
		// that stays, false = it is cleared.
		using Before = std::function<bool( CVulkanCmdBuffer *, CVulkanTexture * )>;

		bool Init();   // once, with the ImGui context, whose renderer this is; false: not on this device

		// Textures of this size and format. Anything else than before waits for the draw in flight and
		// drops the pictures; *pbNew says so. false: no memory, the old ones stay.
		bool Ensure( uint32_t uWidth, uint32_t uHeight, VkFormat eFormat = VK_FORMAT_B8G8R8A8_UNORM, bool *pbNew = nullptr );
		uint32_t Width() const  { return m_uWidth; }
		uint32_t Height() const { return m_uHeight; }
		const OwningRc<CVulkanTexture> &Texture( int nSlot ) const { return m_pTextures[ nSlot ]; }

		// One paint: OverlayStep(). fnDraw( nSlot ) draws a new picture with Draw().
		int Step( bool bGameRuns, bool bDraw, const std::function<void( int )> &fnDraw );
		// The current ImGui frame into nSlot. No draw is in flight (Free(), Step()).
		bool Draw( int nSlot, const Before &before = {} );
		int  Free();                          // OverlayRotation::Target() now
		bool Pending();                       // a newer picture than the shown one is being drawn
		bool Finishes( uint64_t ulTimeout );  // the draw in flight, within ulTimeout ns
		void Drain();                         // waits for it, however long
		void Forget() { m_Rotation.Invalidate(); }   // the pictures are not to be shown any more
		bool Empty() const { return m_Rotation.Empty(); }   // there is none: never drawn, forgotten, or a new size

		// This paint's composite samples nSlot (-1: nothing of ours).
		void Show( int nSlot ) { m_nShown = nSlot; }
		bool Shown() const { return m_nShown >= 0; }
		// bWrites: the composite writes what our next draw samples, also while it shows nothing of ours.
		void WaitForRender( CVulkanCmdBuffer *pCompositeCmd, bool bWrites = false );
		void CommitReads();   // once the composite is on its queue

		// Asks for a paint of our own: at ulWhen, or when the draw in flight is finished. Every paint has to
		// ask again for what it still needs (PaintAskedFor()). AskAt() from any thread.
		void AskAt( uint64_t ulWhen );
		void AskWhenDrawn();

	private:
		struct Gpu;
		VkDeviceSize TextureBytes();
		void UploadTextures( VkCommandBuffer cmd, VkDeviceSize ulAt );
		bool Buffer( VkDeviceSize ulBytes );

		std::array<OwningRc<CVulkanTexture>, kSlots> m_pTextures;
		std::array<bool, kSlots> m_bNew{};   // still in the UNDEFINED layout
		std::array<bool, kSlots> m_bSeen{};  // a composite has waited for this picture already
		uint32_t m_uWidth = 0, m_uHeight = 0;
		VkFormat m_eFormat = VK_FORMAT_UNDEFINED;

		OverlayRotation<> m_Rotation;
		std::shared_ptr<VulkanTimelineSemaphore_t> m_pDrawn, m_pRead;
		uint64_t m_ulDrawn = 0, m_ulRead = 0;                 // last points handed out
		uint64_t m_ulReadPending = 0, m_ulReadSubmitted = 0;
		std::unique_ptr<CVulkanCmdBuffer> m_pInFlight;
		int m_nShown = -1, m_nReading = -1;

		// What one draw reads: new glyphs, triangles, tiles. Rewritten only once that draw is over.
		VkBuffer m_Buffer = VK_NULL_HANDLE;
		VkDeviceMemory m_BufferMemory = VK_NULL_HANDLE;
		uint8_t *m_pBuffer = nullptr;
		VkDeviceSize m_ulBuffer = 0;
		VkDescriptorSet m_Set = VK_NULL_HANDLE;
		std::vector<Rc<CVulkanTexture>> m_pSampled;   // by the draw in flight

		class Asker;
		Asker *m_pAsker = nullptr;   // never destroyed: its thread outlives everything
	};
}
