#include "OverlaySurface.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

#include "FpsDisplay.h"        // fpsmath
#include "FrameGen/FrameGenHost.h"
#include "convar.h"
#include "log.hpp"
#include "steamcompmgr.hpp"    // force_repaint(), get_time_in_nanos()

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

extern std::atomic<uint64_t> g_ulAppCommitCount;   // commit.cpp: frames of the game

namespace gamescope
{
	static LogScope s_SurfaceLog( "overlay_surface" );

	bool OverlayGameRuns( uint64_t ulNow )
	{
		static uint64_t s_ulCommits = 0, s_ulSeen = 0;
		if ( const uint64_t ul = g_ulAppCommitCount.load( std::memory_order_relaxed ); ul != s_ulCommits )
		{
			s_ulCommits = ul;
			s_ulSeen = ulNow;
		}
		return s_ulSeen && ulNow < s_ulSeen + fpsmath::kGameRunningNs;
	}

	static std::atomic<uint64_t> s_ulPaintBegan{ 0 };
	void OverlayPaintBegins() { s_ulPaintBegan.store( get_time_in_nanos(), std::memory_order_relaxed ); }

	static uint64_t Completed( const std::shared_ptr<VulkanTimelineSemaphore_t> &p )
	{
		uint64_t ul = 0;
		g_device.vk.GetSemaphoreCounterValue( g_device.device(), p->pVkSemaphore, &ul );
		return ul;
	}

	static bool WaitFor( const std::shared_ptr<VulkanTimelineSemaphore_t> &p, uint64_t ulPoint, uint64_t ulTimeout )
	{
		const VkSemaphoreWaitInfo info = {
			.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
			.semaphoreCount = 1,
			.pSemaphores = &p->pVkSemaphore,
			.pValues = &ulPoint,
		};
		return g_device.vk.WaitSemaphores( g_device.device(), &info, ulTimeout ) == VK_SUCCESS;
	}

	bool OverlaySurface::Finishes( uint64_t ulTimeout )
	{
		return !m_ulDrawn || WaitFor( m_pDrawn, m_ulDrawn, ulTimeout );
	}

	void OverlaySurface::Drain()
	{
		if ( !m_pInFlight )
			return;
		Finishes( UINT64_MAX );
		m_pInFlight.reset();
	}

	bool OverlaySurface::Ensure( uint32_t uWidth, uint32_t uHeight, VkFormat eFormat, bool bTransferDst, bool *pbNew )
	{
		if ( pbNew )
			*pbNew = false;
		if ( m_pTextures[ 0 ] && m_uWidth == uWidth && m_uHeight == uHeight && m_eFormat == eFormat )
			return true;

		// The draw in flight names its texture only as a raw image view and keeps nothing alive. (A
		// composite that still samples one holds its own reference.) Rare: a resize.
		Drain();
		m_Rotation.Invalidate();
		m_nShown = -1;

		CVulkanTexture::createFlags flags;
		flags.bSampled = true;
		flags.bColorAttachment = true;
		flags.bTransferDst = bTransferDst;
		flags.bGeneralQueueShared = true;   // drawn on the general, sampled on the compute queue
		std::array<OwningRc<CVulkanTexture>, kSlots> pNew;
		for ( OwningRc<CVulkanTexture> &p : pNew )
		{
			p = new CVulkanTexture();
			if ( !p->BInit( uWidth, uHeight, 1u, VulkanFormatToDRM( eFormat ), flags ) )
			{
				s_SurfaceLog.errorf( "no overlay texture at %ux%u (format %d)", uWidth, uHeight, (int)eFormat );
				return false;
			}
		}
		m_pTextures = std::move( pNew );
		m_bNew.fill( true );
		m_uWidth = uWidth;
		m_uHeight = uHeight;
		m_eFormat = eFormat;
		if ( pbNew )
			*pbNew = true;
		return true;
	}

	struct OverlaySurface::Gpu
	{
		OverlaySurface &s;
		const std::function<void( int )> &fnDraw;
		// A still game on an idle card is far inside this. A screenshot has to be of now.
		void Drain()
		{
			if ( s.Finishes( CScreenshotManager::Get().Pending() ? UINT64_MAX : 4'000'000ull ) )
				s.m_pInFlight.reset();
		}
		uint64_t DrawDone() { return Completed( s.m_pDrawn ); }
		uint64_t ReadDone() { return Completed( s.m_pRead ); }
		void Draw( int nSlot ) { fnDraw( nSlot ); }
	};

	int OverlaySurface::Step( bool bGameRuns, bool bDraw, const std::function<void( int )> &fnDraw )
	{
		const int nShown = OverlayStep( m_Rotation, Gpu{ *this, fnDraw }, bGameRuns, bDraw );
		if ( !bGameRuns && Pending() )
			AskWhenDrawn();   // the wait ended before the draw did
		return nShown;
	}

	int OverlaySurface::Free() { return m_Rotation.Target( Completed( m_pDrawn ), Completed( m_pRead ) ); }
	bool OverlaySurface::Pending() { return m_pDrawn && m_Rotation.InFlight( Completed( m_pDrawn ) ); }

	uint8_t *OverlaySurface::Staging( VkDeviceSize ulBytes )
	{
		if ( m_ulStaging >= ulBytes )
			return m_pStaging;
		if ( m_Staging )
			g_device.vk.DestroyBuffer( g_device.device(), m_Staging, nullptr );
		if ( m_StagingMemory )
			g_device.vk.FreeMemory( g_device.device(), m_StagingMemory, nullptr );   // unmaps it too
		m_Staging = VK_NULL_HANDLE;
		m_StagingMemory = VK_NULL_HANDLE;
		m_ulStaging = 0;

		VkDeviceSize ulSize = 256 * 1024;
		while ( ulSize < ulBytes )
			ulSize *= 2;
		const VkBufferCreateInfo buffer = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = ulSize, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
		if ( g_device.vk.CreateBuffer( g_device.device(), &buffer, nullptr, &m_Staging ) != VK_SUCCESS )
			return nullptr;
		VkMemoryRequirements need;
		g_device.vk.GetBufferMemoryRequirements( g_device.device(), m_Staging, &need );
		const int32_t nType = g_device.findMemoryType( VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, need.memoryTypeBits );
		const VkMemoryAllocateInfo memory = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size, .memoryTypeIndex = (uint32_t)nType };
		void *pMapped = nullptr;
		if ( nType < 0
			|| g_device.vk.AllocateMemory( g_device.device(), &memory, nullptr, &m_StagingMemory ) != VK_SUCCESS
			|| g_device.vk.BindBufferMemory( g_device.device(), m_Staging, m_StagingMemory, 0 ) != VK_SUCCESS
			|| g_device.vk.MapMemory( g_device.device(), m_StagingMemory, 0, VK_WHOLE_SIZE, 0, &pMapped ) != VK_SUCCESS )
			return nullptr;
		m_ulStaging = ulSize;
		return m_pStaging = static_cast<uint8_t *>( pMapped );
	}

	// ImGui's backend uploads a glyph that is drawn for the first time in a command buffer of its own
	// and waits until the queue is idle: behind the game's frame. Recorded into the overlay's own
	// draw it waits for nothing. Whole new textures (first use, another scale, a full atlas) stay
	// the backend's. false: nothing recorded, the backend does it.
	bool OverlaySurface::UploadGlyphs( VkCommandBuffer cmd )
	{
		// The backend's private ImGui_ImplVulkan_Texture; its set is the texture's id, which proves it.
		struct BackendTexture { VkDeviceMemory memory; VkImage image; VkImageView view; VkDescriptorSet set; };

		ImVector<ImTextureData *> *pTextures = ImGui::GetDrawData()->Textures;
		if ( !pTextures )
			return false;
		const auto Ours = []( const ImTextureData *p )
		{
			const auto *pBackend = static_cast<const BackendTexture *>( p->BackendUserData );
			return p->Status == ImTextureStatus_WantUpdates && p->UpdateRect.w && p->UpdateRect.h && pBackend && (ImTextureID)pBackend->set == p->TexID;
		};
		VkDeviceSize ulBytes = 0;
		for ( const ImTextureData *p : *pTextures )
			if ( Ours( p ) )
				ulBytes += VkDeviceSize( p->UpdateRect.w ) * p->UpdateRect.h * p->BytesPerPixel;
		uint8_t *const pTo = ulBytes ? Staging( ulBytes ) : nullptr;
		if ( !pTo )
			return false;

		VkDeviceSize ulAt = 0;
		for ( ImTextureData *p : *pTextures )
		{
			if ( !Ours( p ) )
				continue;
			const ImTextureRect &r = p->UpdateRect;
			const size_t cbRow = size_t( r.w ) * p->BytesPerPixel;
			for ( int y = 0; y < r.h; y++ )
				memcpy( pTo + ulAt + y * cbRow, p->GetPixelsAt( r.x, r.y + y ), cbRow );

			VkImageMemoryBarrier barrier = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				.srcAccessMask = 0,
				.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
				.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.image = static_cast<BackendTexture *>( p->BackendUserData )->image,
				.subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
			};
			g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier );
			const VkBufferImageCopy copy = {
				.bufferOffset = ulAt,
				.imageSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1 },
				.imageOffset = { r.x, r.y, 0 },
				.imageExtent = { r.w, r.h, 1 },
			};
			g_device.vk.CmdCopyBufferToImage( cmd, m_Staging, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy );
			std::swap( barrier.oldLayout, barrier.newLayout );
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier );
			p->SetStatus( ImTextureStatus_OK );
			ulAt += cbRow * r.h;
		}
		return true;
	}

	bool OverlaySurface::Draw( int nSlot, const Before &before )
	{
		Drain();   // returns at once: it frees the finished command buffer

		if ( !g_device.vk.CmdBeginRendering || !g_device.vk.CmdEndRendering )
		{
			// Device selection asks only for Vulkan 1.2.
			s_SurfaceLog.errorf( "vkCmdBeginRendering/vkCmdEndRendering not available on this device" );
			return false;
		}
		auto pCmd = g_device.generalCommandBuffer();
		if ( !pCmd )
			return false;

		// After the newest composite: it is over for this texture (OverlayRotation::Target() asks), and
		// the wait makes what the composite wrote for us visible here (the menu's pictures).
		if ( m_ulReadSubmitted )
			pCmd->AddDependency( m_pRead, m_ulReadSubmitted );

		CVulkanTexture *pTexture = m_pTextures[ nSlot ].get();
		const VkCommandBuffer cmd = pCmd->rawBuffer();
		if ( std::exchange( m_bNew[ nSlot ], false ) )
		{
			const VkImageMemoryBarrier barrier = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				.srcAccessMask = 0,
				.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
				.newLayout = VK_IMAGE_LAYOUT_GENERAL,
				.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.image = pTexture->vkImage(),
				.subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
			};
			g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier );
		}
		UploadGlyphs( cmd );
		const bool bKeep = before && before( pCmd.get(), pTexture );

		// The raw view: ImGui writes encoded values, the composite decodes them (the layer is tagged sRGB).
		const VkRenderingAttachmentInfo attachment = {
			.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
			.imageView = pTexture->srgbView(),
			.imageLayout = VK_IMAGE_LAYOUT_GENERAL,
			.loadOp = bKeep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
			.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		};
		const VkRenderingInfo rendering = {
			.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
			.renderArea = { { 0, 0 }, { m_uWidth, m_uHeight } },
			.layerCount = 1,
			.colorAttachmentCount = 1,
			.pColorAttachments = &attachment,
		};
		g_device.vk.CmdBeginRendering( cmd, &rendering );
		ImGui_ImplVulkan_RenderDrawData( ImGui::GetDrawData(), cmd );
		g_device.vk.CmdEndRendering( cmd );

		pCmd->AddSignal( m_pDrawn, ++m_ulDrawn );
		g_device.submitBeside( pCmd.get() );
		m_pInFlight = std::move( pCmd );
		m_Rotation.Drawn( nSlot, m_ulDrawn );
		m_bSeen[ nSlot ] = false;
		return true;
	}

	void OverlaySurface::WaitForRender( CVulkanCmdBuffer *pCompositeCmd, bool bWrites )
	{
		if ( m_nShown < 0 && !bWrites )
			return;
		// The picture is complete, so this holds nothing up: it makes the draw's writes visible to this
		// queue. Once is enough, the next composites have nothing to do with the general queue at all.
		if ( m_nShown >= 0 && !m_bSeen[ m_nShown ] )
			pCompositeCmd->AddDependency( m_pDrawn, m_Rotation.DrawPoint( m_nShown ) );
		// Signalled by any composite that got here, even one without our layer: independent of which
		// layers ended up in it.
		m_nReading = m_nShown;
		m_ulReadPending = ++m_ulRead;
		pCompositeCmd->AddSignal( m_pRead, m_ulReadPending );
	}

	// Only once the composite is on its queue: a draw that waited for the point of one that was
	// dropped would wait for ever.
	void OverlaySurface::CommitReads()
	{
		if ( !m_ulReadPending )
			return;
		if ( m_nReading >= 0 )
		{
			m_Rotation.Read( m_nReading, m_ulReadPending );
			m_bSeen[ m_nReading ] = true;
		}
		m_ulReadSubmitted = std::exchange( m_ulReadPending, 0 );
	}

	// ---- asking for a paint --------------------------------------------------------------------

	// Said by the paints themselves, so it stays true for up to a second after the last one.
	static bool PaintsComeAnyway()
	{
		const uint64_t ulNow = get_time_in_nanos();
		const fghost::PacingStatus st = fghost::GetPacingStatus();
		return st.presentedFps >= 100.0f && fpsmath::GeneratingSignal( fghost::Active(), st.valid, st.generating, st.publishedNs, ulNow );
	}

	class OverlaySurface::Asker
	{
	public:
		Asker() { std::thread( [ this ] { Run(); } ).detach(); }
		void At( uint64_t ulWhen )
		{
			std::scoped_lock lock( m_Mutex );
			m_ulMade = get_time_in_nanos();
			if ( m_ulAt && m_ulAt <= ulWhen )
				return;
			m_ulAt = std::max<uint64_t>( ulWhen, 1 );
			m_Cv.notify_one();
		}
		void When( std::shared_ptr<VulkanTimelineSemaphore_t> p, uint64_t ulPoint )
		{
			std::scoped_lock lock( m_Mutex );
			m_pSemaphore = std::move( p );
			m_ulPoint = ulPoint;
			m_Cv.notify_one();
		}
	private:
		void Run()
		{
			std::unique_lock lock( m_Mutex );
			for ( ;; )
			{
				if ( const uint64_t ulPoint = std::exchange( m_ulPoint, 0 ) )
				{
					const auto p = m_pSemaphore;
					lock.unlock();
					WaitFor( p, ulPoint, 1'000'000'000ull );
					lock.lock();
					m_ulAt = m_ulMade = get_time_in_nanos();   // now, and as any other from here on
				}
				else if ( !m_ulAt )
					m_Cv.wait( lock );
				else if ( const uint64_t ulNow = get_time_in_nanos(); ulNow < m_ulAt )
					m_Cv.wait_for( lock, std::chrono::nanoseconds( m_ulAt - ulNow ) );
				else if ( m_ulAt = PaintAskedFor( ulNow, m_ulMade, s_ulPaintBegan.load( std::memory_order_relaxed ), PaintsComeAnyway() ); m_ulAt == kPaintServed )
					m_ulAt = 0;
				else if ( !m_ulAt )
				{
					lock.unlock();
					force_repaint();
					lock.lock();
				}
			}
		}
		std::mutex m_Mutex;
		std::condition_variable m_Cv;
		std::shared_ptr<VulkanTimelineSemaphore_t> m_pSemaphore;
		uint64_t m_ulPoint = 0, m_ulAt = 0, m_ulMade = 0;
	};

	void OverlaySurface::Init()
	{
		m_pDrawn = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );
		m_pRead = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );
		m_pAsker = new Asker();
	}
	void OverlaySurface::AskAt( uint64_t ulWhen )
	{
		m_pAsker->At( ulWhen );
	}
	void OverlaySurface::AskWhenDrawn()
	{
		m_pAsker->When( m_pDrawn, m_ulDrawn );
	}
}
