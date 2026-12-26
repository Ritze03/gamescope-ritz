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

#include "OverlayRaster.h"
#include "cs_overlay.h"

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

	// A new image into the layout all of them have here, to be written by a copy or a clear first.
	static void MakeGeneral( VkCommandBuffer cmd, VkImage image )
	{
		const VkImageMemoryBarrier barrier = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
			.newLayout = VK_IMAGE_LAYOUT_GENERAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = image,
			.subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
		};
		g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier );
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

	bool OverlaySurface::Ensure( uint32_t uWidth, uint32_t uHeight, VkFormat eFormat, bool *pbNew )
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
		flags.bStorage = true;
		flags.bTransferDst = true;   // the clear, and the crosshair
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

	// ---- drawing ---------------------------------------------------------------------------------

	namespace
	{
		struct Shader
		{
			VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
			VkPipelineLayout layout = VK_NULL_HANDLE;
			VkDescriptorPool pool = VK_NULL_HANDLE;
			VkPipeline plain = VK_NULL_HANDLE;
			std::atomic<VkPipeline> effects = VK_NULL_HANDLE;   // plain and the menu's effects; OverlayEffectsReady()
			bool bOk = false;
		} s_Shader;
		constexpr uint32_t kSurfaces = 8;     // more than there are
		struct Push { uint32_t uFirstGroup; float flLevels; uint32_t bKeep; };   // cs_overlay.comp

		VkPipeline MakePipeline( bool bEffects )
		{
			const VkShaderModuleCreateInfo code = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof( cs_overlay ), .pCode = cs_overlay };
			VkShaderModule module = VK_NULL_HANDLE;
			if ( g_device.vk.CreateShaderModule( g_device.device(), &code, nullptr, &module ) != VK_SUCCESS )
				return VK_NULL_HANDLE;
			const VkBool32 effects = bEffects;
			const VkSpecializationMapEntry entry = { .constantID = 0, .offset = 0, .size = sizeof( effects ) };
			const VkSpecializationInfo special = { .mapEntryCount = 1, .pMapEntries = &entry, .dataSize = sizeof( effects ), .pData = &effects };
			const VkComputePipelineCreateInfo info = {
				.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
				.stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main", .pSpecializationInfo = &special },
				.layout = s_Shader.layout,
			};
			VkPipeline pipeline = VK_NULL_HANDLE;
			if ( const VkResult res = g_device.vk.CreateComputePipelines( g_device.device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline ); res != VK_SUCCESS )
				s_SurfaceLog.errorf( "no pipeline for the overlays (effects %d): VkResult %d", (int)bEffects, (int)res );
			g_device.vk.DestroyShaderModule( g_device.device(), module, nullptr );
			return pipeline;
		}

		bool MakeShader()
		{
			if ( !g_device.supportsOverlayShader() )
			{
				s_SurfaceLog.errorf( "this device cannot draw the overlays (images without a format, or many textures at once)" );
				return false;
			}
			VkSampler samplers[ 2 ];
			for ( int i = 0; i < 2; i++ )     // linear, nearest: as ImGui's backend has them
			{
				const VkSamplerCreateInfo info = {
					.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
					.magFilter = i ? VK_FILTER_NEAREST : VK_FILTER_LINEAR, .minFilter = i ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
					.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				};
				if ( g_device.vk.CreateSampler( g_device.device(), &info, nullptr, &samplers[ i ] ) != VK_SUCCESS )
					return false;
			}
			constexpr VkShaderStageFlags stage = VK_SHADER_STAGE_COMPUTE_BIT;
			const VkDescriptorSetLayoutBinding bindings[] = {
				{ 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr },
				{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr },
				{ 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage, nullptr },
				{ 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr },
				{ 4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stage, nullptr },
				{ 5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, raster::kMaxTextures, stage, nullptr },
				{ 6, VK_DESCRIPTOR_TYPE_SAMPLER, 2, stage, samplers },
			};
			const VkDescriptorSetLayoutCreateInfo set = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = std::size( bindings ), .pBindings = bindings };
			const VkDescriptorPoolSize sizes[] = {
				{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * kSurfaces }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSurfaces },
				{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, ( 1 + raster::kMaxTextures ) * kSurfaces }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 * kSurfaces },
			};
			const VkDescriptorPoolCreateInfo pool = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = kSurfaces, .poolSizeCount = std::size( sizes ), .pPoolSizes = sizes };
			const VkPushConstantRange push = { stage, 0, sizeof( Push ) };
			if ( g_device.vk.CreateDescriptorSetLayout( g_device.device(), &set, nullptr, &s_Shader.setLayout ) != VK_SUCCESS
				|| g_device.vk.CreateDescriptorPool( g_device.device(), &pool, nullptr, &s_Shader.pool ) != VK_SUCCESS )
				return false;
			const VkPipelineLayoutCreateInfo layout = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &s_Shader.setLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push };
			if ( g_device.vk.CreatePipelineLayout( g_device.device(), &layout, nullptr, &s_Shader.layout ) != VK_SUCCESS )
				return false;
			s_Shader.plain = MakePipeline( false );
			return s_Shader.plain != VK_NULL_HANDLE;
		}
	}

	bool OverlayEffectsReady( bool *pbNever )
	{
		static std::atomic<bool> s_bNever = false;
		static bool s_bAsked = false;
		if ( s_Shader.bOk && !std::exchange( s_bAsked, true ) )
			std::thread( []
			{
				const VkPipeline p = MakePipeline( true );
				s_bNever = p == VK_NULL_HANDLE;
				s_Shader.effects.store( p, std::memory_order_release );
				vulkan_free_compiler_memory();
			} ).detach();
		*pbNever = s_bNever || !s_Shader.bOk;
		return s_Shader.effects.load( std::memory_order_acquire ) != VK_NULL_HANDLE;
	}

	bool OverlaySurface::Buffer( VkDeviceSize ulBytes )
	{
		// A whole font needs megabytes, once.
		constexpr VkDeviceSize kKeep = 4 << 20;
		if ( m_ulBuffer >= ulBytes && ( m_ulBuffer <= kKeep || ulBytes > kKeep ) )
			return true;
		if ( m_Buffer )
			g_device.vk.DestroyBuffer( g_device.device(), m_Buffer, nullptr );
		if ( m_BufferMemory )
			g_device.vk.FreeMemory( g_device.device(), m_BufferMemory, nullptr );   // unmaps it too
		m_Buffer = VK_NULL_HANDLE;
		m_BufferMemory = VK_NULL_HANDLE;
		m_ulBuffer = 0;

		VkDeviceSize ulSize = 256 * 1024;
		while ( ulSize < ulBytes )
			ulSize *= 2;
		const VkBufferCreateInfo buffer = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = ulSize, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
		if ( g_device.vk.CreateBuffer( g_device.device(), &buffer, nullptr, &m_Buffer ) != VK_SUCCESS )
			return false;
		VkMemoryRequirements need;
		g_device.vk.GetBufferMemoryRequirements( g_device.device(), m_Buffer, &need );
		constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		for ( const VkMemoryPropertyFlags flags : { host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host } )
		{
			const int32_t nType = g_device.findMemoryType( flags, need.memoryTypeBits );
			const VkMemoryAllocateInfo memory = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size, .memoryTypeIndex = (uint32_t)nType };
			if ( nType >= 0 && g_device.vk.AllocateMemory( g_device.device(), &memory, nullptr, &m_BufferMemory ) == VK_SUCCESS )
				break;
			m_BufferMemory = VK_NULL_HANDLE;
		}
		void *pMapped = nullptr;
		if ( !m_BufferMemory
			|| g_device.vk.BindBufferMemory( g_device.device(), m_Buffer, m_BufferMemory, 0 ) != VK_SUCCESS
			|| g_device.vk.MapMemory( g_device.device(), m_BufferMemory, 0, VK_WHOLE_SIZE, 0, &pMapped ) != VK_SUCCESS )
			return false;
		m_ulBuffer = ulSize;
		m_pBuffer = static_cast<uint8_t *>( pMapped );
		return true;
	}

	static OwningRc<CVulkanTexture> *TextureOf( ImTextureData *p ) { return static_cast<OwningRc<CVulkanTexture> *>( p->BackendUserData ); }

	// ImGui's own textures (the font): makes and drops them, and says how much there is to upload. They
	// have to exist before the frame is read, their address is what it calls them by.
	static constexpr VkDeviceSize kNoTexture = ~0ull;
	VkDeviceSize OverlaySurface::TextureBytes()
	{
		VkDeviceSize ulBytes = 0;
		for ( ImTextureData *p : ImGui::GetPlatformIO().Textures )
		{
			if ( p->Status == ImTextureStatus_WantDestroy && p->UnusedFrames > 0 )
			{
				delete TextureOf( p );
				p->BackendUserData = nullptr;
				p->SetTexID( ImTextureID_Invalid );
				p->SetStatus( ImTextureStatus_Destroyed );
			}
			else if ( p->Status == ImTextureStatus_WantCreate && !p->BackendUserData )
			{
				CVulkanTexture::createFlags flags;
				flags.bSampled = flags.bTransferDst = true;
				OwningRc<CVulkanTexture> pNew = new CVulkanTexture();
				if ( !pNew->BInit( p->Width, p->Height, 1u, DRM_FORMAT_ABGR8888, flags ) )
				{
					s_SurfaceLog.errorf( "no font texture at %dx%d", p->Width, p->Height );
					return kNoTexture;
				}
				p->SetTexID( (ImTextureID)OverlayTextureID( pNew.get() ) );
				p->BackendUserData = new OwningRc<CVulkanTexture>( std::move( pNew ) );
			}
			if ( p->Status == ImTextureStatus_WantCreate )
				ulBytes += VkDeviceSize( p->Width ) * p->Height * p->BytesPerPixel;
			else if ( p->Status == ImTextureStatus_WantUpdates )
				ulBytes += VkDeviceSize( p->UpdateRect.w ) * p->UpdateRect.h * p->BytesPerPixel;
		}
		return ulBytes;
	}

	void OverlaySurface::UploadTextures( VkCommandBuffer cmd, VkDeviceSize ulAt )
	{
		for ( ImTextureData *p : ImGui::GetPlatformIO().Textures )
		{
			const bool bNew = p->Status == ImTextureStatus_WantCreate;
			if ( ( !bNew && p->Status != ImTextureStatus_WantUpdates ) || !p->BackendUserData )
				continue;
			const ImTextureRect r = bNew ? ImTextureRect{ 0, 0, (unsigned short)p->Width, (unsigned short)p->Height } : p->UpdateRect;
			const size_t cbRow = size_t( r.w ) * p->BytesPerPixel;
			for ( int y = 0; y < r.h; y++ )
				memcpy( m_pBuffer + ulAt + y * cbRow, p->GetPixelsAt( r.x, r.y + y ), cbRow );
			const VkImage image = ( *TextureOf( p ) )->vkImage();
			if ( bNew )
				MakeGeneral( cmd, image );
			const VkBufferImageCopy copy = {
				.bufferOffset = ulAt,
				.imageSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1 },
				.imageOffset = { r.x, r.y, 0 },
				.imageExtent = { r.w, r.h, 1 },
			};
			g_device.vk.CmdCopyBufferToImage( cmd, m_Buffer, image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy );
			p->SetStatus( ImTextureStatus_OK );
			ulAt += cbRow * r.h;
		}
	}

	bool OverlaySurface::Draw( int nSlot, const Before &before )
	{
		Drain();   // returns at once: it frees the finished command buffer
		m_pSampled.clear();

		if ( !m_Set )
			return false;
		const VkDeviceSize ulTextures = TextureBytes();
		if ( ulTextures == kNoTexture )
			return false;
		static raster::Frame s_Frame;   // of all overlays, for its memory
		s_Frame.Build( ImGui::GetDrawData() );
		if ( s_Frame.bTooManyTextures )
			s_SurfaceLog.errorf( "more than %d pictures in one overlay, some are missing", raster::kMaxTextures );

		// One buffer: textures, triangles, references, tiles.
		const auto Up = []( VkDeviceSize ul ) { return ( ul + 255 ) & ~VkDeviceSize( 255 ); };   // the most a device may ask for
		const VkDeviceSize ulSize[ 3 ] = { s_Frame.triangles.size() * sizeof( raster::Triangle ), s_Frame.refs.size() * sizeof( uint32_t ), s_Frame.tiles.size() * sizeof( raster::Tile ) };
		const VkDeviceSize ulAt[ 3 ] = { Up( ulTextures ), Up( ulTextures ) + Up( ulSize[ 0 ] ), Up( ulTextures ) + Up( ulSize[ 0 ] ) + Up( ulSize[ 1 ] ) };
		if ( !Buffer( ulAt[ 2 ] + ulSize[ 2 ] ) )
		{
			s_SurfaceLog.errorf( "no memory for an overlay's picture" );
			return false;
		}
		auto pCmd = g_device.commandBuffer();
		if ( !pCmd )
			return false;

		// After the newest composite: it is over for this texture (OverlayRotation::Target() asks), and
		// the wait makes what the composite wrote for us visible here (the menu's pictures).
		if ( m_ulReadSubmitted )
			pCmd->AddDependency( m_pRead, m_ulReadSubmitted );

		CVulkanTexture *pTexture = m_pTextures[ nSlot ].get();
		const VkCommandBuffer cmd = pCmd->rawBuffer();
		if ( std::exchange( m_bNew[ nSlot ], false ) )
			MakeGeneral( cmd, pTexture->vkImage() );
		UploadTextures( cmd, 0 );
		const bool bKeep = before && before( pCmd.get(), pTexture );
		if ( !bKeep )
		{
			const VkClearColorValue clear = {};
			const VkImageSubresourceRange range = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 };
			g_device.vk.CmdClearColorImage( cmd, pTexture->vkImage(), VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range );
		}

		const uint32_t uGroups = uint32_t( s_Frame.tiles.size() ) * ( raster::kTile / raster::kGroup ) * ( raster::kTile / raster::kGroup );
		if ( uGroups )
		{
			const VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
			g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr );

			memcpy( m_pBuffer + ulAt[ 0 ], s_Frame.triangles.data(), ulSize[ 0 ] );
			memcpy( m_pBuffer + ulAt[ 1 ], s_Frame.refs.data(), ulSize[ 1 ] );
			memcpy( m_pBuffer + ulAt[ 2 ], s_Frame.tiles.data(), ulSize[ 2 ] );

			// The raw view: ImGui writes encoded values, the composite decodes them (the layer is tagged sRGB).
			const VkDescriptorImageInfo target = { .imageView = pTexture->srgbView(), .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
			std::array<VkDescriptorImageInfo, raster::kMaxTextures> textures;
			for ( size_t i = 0; i < textures.size(); i++ )
			{
				CVulkanTexture *p = reinterpret_cast<CVulkanTexture *>( (uintptr_t)s_Frame.textures[ i < s_Frame.textures.size() ? i : 0 ] );
				textures[ i ] = { .imageView = p->srgbView(), .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
				if ( i < s_Frame.textures.size() )
					m_pSampled.emplace_back( p );
			}
			VkDescriptorBufferInfo buffers[ 3 ];
			VkWriteDescriptorSet writes[ 6 ];
			for ( uint32_t i = 0; i < 6; i++ )
				writes[ i ] = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = m_Set, .dstBinding = i, .descriptorCount = 1 };
			for ( int i = 0; i < 3; i++ )
			{
				buffers[ i ] = { m_Buffer, ulAt[ i ], ulSize[ i ] };
				writes[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[ i ].pBufferInfo = &buffers[ i ];
			}
			writes[ 3 ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[ 4 ].descriptorType = writes[ 5 ].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			writes[ 3 ].pImageInfo = writes[ 4 ].pImageInfo = &target;
			writes[ 5 ].pImageInfo = textures.data();
			writes[ 5 ].descriptorCount = textures.size();
			g_device.vk.UpdateDescriptorSets( g_device.device(), std::size( writes ), writes, 0, nullptr );

			g_device.vk.CmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s_Frame.bEffects ? s_Shader.effects.load( std::memory_order_acquire ) : s_Shader.plain );
			g_device.vk.CmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s_Shader.layout, 0, 1, &m_Set, 0, nullptr );
			constexpr uint32_t kAtOnce = 65532;   // every device takes 65535, a tile is four
			for ( uint32_t uFirst = 0; uFirst < uGroups; uFirst += kAtOnce )
			{
				const Push push = { uFirst, m_eFormat == VK_FORMAT_R16G16B16A16_UNORM ? 65535.0f : 255.0f, bKeep };
				g_device.vk.CmdPushConstants( cmd, s_Shader.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
				g_device.vk.CmdDispatch( cmd, std::min( uGroups - uFirst, kAtOnce ), 1, 1 );
			}
		}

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
		// The picture is complete, so this holds nothing up: it makes the draw's writes visible. Once is
		// enough.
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

	bool OverlaySurface::Init()
	{
		static const bool s_bShader = s_Shader.bOk = MakeShader();
		const VkDescriptorSetAllocateInfo set = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = s_Shader.pool, .descriptorSetCount = 1, .pSetLayouts = &s_Shader.setLayout };
		if ( !s_bShader || g_device.vk.AllocateDescriptorSets( g_device.device(), &set, &m_Set ) != VK_SUCCESS )
			return false;

		VkPhysicalDeviceProperties props;
		g_device.vk.GetPhysicalDeviceProperties( g_device.physDev(), &props );
		ImGuiIO &io = ImGui::GetIO();
		io.BackendRendererName = "gamescope-ritz";
		io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
		ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
		platform.Renderer_TextureMaxWidth = platform.Renderer_TextureMaxHeight = (int)props.limits.maxImageDimension2D;
		platform.DrawCallback_ResetRenderState = raster::Reset;
		platform.DrawCallback_SetSamplerLinear = raster::Linear;
		platform.DrawCallback_SetSamplerNearest = raster::Nearest;

		m_pDrawn = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );
		m_pRead = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );
		m_pAsker = new Asker();
		return true;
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
