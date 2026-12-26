#include "LiveView.h"
#include "LiveViewRecord.h"

#include <array>

#include "backends/imgui_impl_vulkan.h"

#include "UI/Colors.h"
#include "UI/Controls.h"
#include "UI/Tokens.h"
#include "convar.h"
#include "log.hpp"
#include "steamcompmgr.hpp"   // get_time_in_nanos(), force_repaint()

// HOW A PICTURE GETS FROM THE GAME INTO THE MENU WITHOUT ANYBODY WAITING
//
// Each picture has two images. The overlay draws the front one on the general queue; the
// composite that follows, on the compute queue, copies the newest frame into the other; the next
// overlay frame turns them round. An overlay frame is only made when the one before it is finished,
// and its draw waits for the newest composite (OverlaySurface.h), so there is no semaphore, no fence
// and no readback here. Hence the one rule: an image is turned to the front only when an overlay
// frame is made, and only the one at the back is written, resized or given a new descriptor.
namespace gamescope::overlay
{
	using namespace gamescope::ui;

	static LogScope s_LiveLog( "liveview" );
	static ConVar<bool> cv_ritz_live_view_log( "ritz_live_view_log", false,
		"Log once a second what the menu's live game picture costs: copies, GPU and CPU time, memory." );

	namespace
	{
		struct Image
		{
			OwningRc<CVulkanTexture> tex;
			VkDescriptorSet set = VK_NULL_HANDLE;   // the settings overlay's ImGui context
			bool bNewView = false;                  // the set still names the image before this one
		};
		struct Content
		{
			live::Size size;       // of the picture
			live::Rect game;       // game pixels in it
			uint32_t uGameW = 0, uGameH = 0;
			uint64_t ulId = 0, ulNs = 0;
			bool bAfter = false;
			NativeEffectsState_t effects;   // that made the "after" half
			LiveEffect eWithout = LiveEffect::Nothing;
		};
		struct Slot
		{
			ImGuiID id = 0;        // 0: free, or the whole picture
			// What is asked for. The box: the largest of this ImGui frame and the one before.
			uint64_t ulAskedNs = 0, ulSinceNs = 0;
			int nFrame = -1;
			ImVec2 vBox, vBoxBefore, vCenter = ImVec2( 0.5f, 0.5f ), vGame;
			// What there is.
			Image img[ 2 ][ 2 ];   // [ image ][ before, after ]
			Content content[ 2 ];
			int nFront = 0;
			bool bHave = false;    // the front one has a picture
			bool bNewer = false;   // the back one has a newer picture
			bool bFailed = false;  // no memory
			uint64_t ulRecordedNs = 0, ulConfirmedNs = 0, ulShownNs = 0;
			LivePicture pic;
		};
		constexpr int kRegions = 4;
		Slot s_Whole, s_Region[ kRegions ];

		// More than are shown: composites go on writing while the menu's draw waits behind the game's work.
		constexpr int kStripImages = kLiveFramesMax + 8;
		constexpr float kStripMaxW = 480.0f, kStripMaxH = 300.0f;
		struct Strip
		{
			uint64_t ulAskedNs = 0;
			int nWanted = 0;
			ImVec2 vBox;
			uint64_t ulEveryNs = 0;
			bool bFailed = false;
			Image img[ kStripImages ];
			LiveFrame frame[ kStripImages ];
			live::Size size[ kStripImages ];
			uint64_t ulWritten = 0;   // ever; the newest is in [ ( ulWritten - 1 ) % kStripImages ]
			uint64_t ulInUse = 0;     // the menu's newest frame draws the images from this one on
			uint64_t ulLastId = 0, ulLastNs = 0;
			std::array<LiveFrame, kLiveFramesMax> out;
		};
		Strip s_Strip[ 2 ];

		ImGuiContext *s_pCtx = nullptr;
		uint64_t s_ulAskedNs = 0;       // by anybody
		LiveEffect s_eWithout = LiveEffect::Nothing;
		uint64_t s_ulWithoutNs = 0;     // asked for

		bool *Flag( NativeEffectsState_t &s, LiveEffect e )
		{
			switch ( e )
			{
				case LiveEffect::Saturation:           return &s.bSaturation;
				case LiveEffect::Vibrancy:             return &s.bVibrancy;
				case LiveEffect::ColorBoost:           return &s.bColorBoost;
				case LiveEffect::PreSharpen:           return &s.bPreSharpen;
				case LiveEffect::Sharpener:            return &s.bSharpener;
				case LiveEffect::Bloom:                return &s.bBloom;
				case LiveEffect::ShadowControl:        return &s.bShadowLift;
				case LiveEffect::AdaptiveBrightness:   return &s.bAdaptiveBrightness;
				case LiveEffect::AdaptiveGamma:        return &s.bAdaptiveGamma;
				case LiveEffect::AdaptiveBrightnessV2: return &s.bAdaptiveV2;
				default:                               return nullptr;
			}
		}
		uint64_t s_ulCompositeNs = 0;   // the newest composite
		bool s_bAllocated = false;

		// Every ulAskedNs is in this clock's time.
		live::PaintClock s_Clock;
		uint64_t PaintNs() { return s_Clock.At( get_time_in_nanos() ); }

		bool Asked( uint64_t ulAskedNs, uint64_t ulPaintNs, uint64_t ulFor = live::kLapseNs ) { return ulAskedNs && ulPaintNs - ulAskedNs <= ulFor; }

		void Ask( uint64_t ulPaintNs )
		{
			s_ulAskedNs = ulPaintNs;
			if ( s_pCtx == ImGui::GetCurrentContext() )
				return;
			// Sets belong to a context's own pool.
			const auto Drop = []( Image &i ) { i.set = VK_NULL_HANDLE; };
			for ( Image ( &a )[ 2 ] : s_Whole.img ) for ( Image &i : a ) Drop( i );
			for ( Slot &s : s_Region ) for ( Image ( &a )[ 2 ] : s.img ) for ( Image &i : a ) Drop( i );
			for ( Strip &s : s_Strip ) for ( Image &i : s.img ) Drop( i );
			s_pCtx = ImGui::GetCurrentContext();
		}

		// Only for an image no overlay draw under way uses.
		ImTextureRef Texture( Image &i )
		{
			if ( !i.tex )
				return ImTextureRef();
			if ( i.set == VK_NULL_HANDLE )
				i.set = ImGui_ImplVulkan_AddTexture( i.tex->srgbView(), VK_IMAGE_LAYOUT_GENERAL );   // "srgb" = the raw view
			else if ( i.bNewView )
			{
				const VkDescriptorImageInfo info = { .imageView = i.tex->srgbView(), .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
				const VkWriteDescriptorSet write = {
					.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = i.set, .descriptorCount = 1,
					.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &info };
				g_device.vk.UpdateDescriptorSets( g_device.device(), 1, &write, 0, nullptr );
			}
			i.bNewView = false;
			return ImTextureRef( (ImTextureID)i.set );
		}

		live::Size SizeOf( const Image &i ) { return i.tex ? live::Size{ i.tex->width(), i.tex->height() } : live::Size{}; }

		// i as large as need, and the same size as its partner (one uvMax counts for both).
		bool Room( Image &i, live::Size need, const Image *pPartner = nullptr )
		{
			live::Size have = SizeOf( i );
			if ( pPartner && pPartner->tex )
				have = SizeOf( *pPartner );
			const live::Size cap = live::Capacity( have, need );
			if ( i.tex && cap == SizeOf( i ) )
				return true;
			CVulkanTexture::createFlags flags;
			flags.bStorage = flags.bSampled = true;
			flags.bGeneralQueueShared = true;   // written by the composite, sampled by the overlay's draw
			OwningRc<CVulkanTexture> pNew = new CVulkanTexture();
			if ( !pNew->BInit( cap.w, cap.h, 1u, DRM_FORMAT_ABGR8888, flags ) )
				return false;
			i.tex = std::move( pNew );
			i.bNewView = true;
			return s_bAllocated = true;
		}

		template <typename F> void EachImage( F f )
		{
			for ( Image ( &a )[ 2 ] : s_Whole.img ) for ( Image &i : a ) f( i );
			for ( Slot &s : s_Region ) for ( Image ( &a )[ 2 ] : s.img ) for ( Image &i : a ) f( i );
			for ( Strip &s : s_Strip ) for ( Image &i : s.img ) f( i );
		}

		void Release()
		{
			EachImage( []( Image &i ) { i.tex = nullptr; } );
			for ( Strip &s : s_Strip )
				s.ulWritten = s.ulInUse = s.ulLastId = s.ulLastNs = 0;
			for ( Slot *s : { &s_Whole, &s_Region[ 0 ], &s_Region[ 1 ], &s_Region[ 2 ], &s_Region[ 3 ] } )
				s->bHave = s->bNewer = s->bFailed = false;
			for ( Strip &s : s_Strip )
				s.bFailed = false;
			s_bAllocated = false;
		}

		// ---- the cost, for ritz_live_view_log --------------------------------------------
		constexpr uint32_t kTimerPairs = 16;
		struct Cost
		{
			VkQueryPool pool = VK_NULL_HANDLE;
			uint32_t uPair = 0;
			bool bWritten[ kTimerPairs ] = {};
			uint64_t ulFromNs = 0, ulGpuNs = 0, ulGpuMaxNs = 0, ulCpuNs = 0;
			uint32_t uGpu = 0, uCopies = 0, uComposites = 0;
		} s_Cost;

		bool CostBegin( CVulkanCmdBuffer *pCmd )
		{
			if ( !g_device.supportsTimestamps() )
				return false;
			if ( !s_Cost.pool )
			{
				const VkQueryPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = kTimerPairs * 2 };
				if ( g_device.vk.CreateQueryPool( g_device.device(), &info, nullptr, &s_Cost.pool ) != VK_SUCCESS )
					return false;
			}
			const uint32_t q = s_Cost.uPair * 2;
			uint64_t t[ 2 ];
			if ( s_Cost.bWritten[ s_Cost.uPair ] && g_device.vk.GetQueryPoolResults( g_device.device(), s_Cost.pool, q, 2, sizeof( t ), t, 8, VK_QUERY_RESULT_64_BIT ) == VK_SUCCESS )
			{
				const uint64_t ns = uint64_t( double( t[ 1 ] - t[ 0 ] ) * g_device.timestampPeriodNs() );
				s_Cost.ulGpuNs += ns;
				s_Cost.ulGpuMaxNs = std::max( s_Cost.ulGpuMaxNs, ns );
				s_Cost.uGpu++;
			}
			g_device.vk.CmdResetQueryPool( pCmd->rawBuffer(), s_Cost.pool, q, 2 );
			g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_Cost.pool, q );
			return true;
		}

		void CostEnd( CVulkanCmdBuffer *pCmd )
		{
			g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_Cost.pool, s_Cost.uPair * 2 + 1 );
			s_Cost.bWritten[ s_Cost.uPair ] = true;
			s_Cost.uPair = ( s_Cost.uPair + 1 ) % kTimerPairs;
		}

		void CostLog( uint64_t ulNow )
		{
			if ( s_Cost.ulFromNs && ulNow - s_Cost.ulFromNs < 1'000'000'000ull )
				return;
			if ( s_Cost.ulFromNs )
			{
				size_t cb = 0;
				int n = 0;
				EachImage( [ & ]( Image &i ) { if ( i.tex ) { cb += i.tex->totalSize(); n++; } } );
				const Content &c = s_Whole.content[ s_Whole.nFront ];
				s_LiveLog.infof( "%.2f s: %u composites, %u copies; GPU %.1f us mean, %.1f us max; CPU %.1f us mean; %d images, %.1f MiB; whole %ux%u of %ux%u, status %d",
					double( ulNow - s_Cost.ulFromNs ) * 1e-9, s_Cost.uComposites, s_Cost.uCopies,
					s_Cost.uGpu ? double( s_Cost.ulGpuNs ) * 1e-3 / s_Cost.uGpu : 0.0, double( s_Cost.ulGpuMaxNs ) * 1e-3,
					s_Cost.uComposites ? double( s_Cost.ulCpuNs ) * 1e-3 / s_Cost.uComposites : 0.0,
					n, double( cb ) / 1048576.0, c.size.w, c.size.h, c.uGameW, c.uGameH, int( s_Whole.pic.eStatus ) );
			}
			s_Cost.ulFromNs = ulNow;
			s_Cost.ulGpuNs = s_Cost.ulGpuMaxNs = s_Cost.ulCpuNs = 0;
			s_Cost.uGpu = s_Cost.uCopies = s_Cost.uComposites = 0;
		}

		// ---- recording -------------------------------------------------------------------
		live::Rect GameRect( const Slot &s, uint32_t w, uint32_t h )
		{
			return s.id ? live::Region( s.vCenter.x, s.vCenter.y, s.vGame.x, s.vGame.y, w, h ) : live::Rect{ 0.0f, 0.0f, float( w ), float( h ) };
		}

		live::Size PictureSize( const Slot &s, const live::Rect &r )
		{
			const ImVec2 v( std::max( s.vBox.x, s.vBoxBefore.x ), std::max( s.vBox.y, s.vBoxBefore.y ) );
			return live::CopySize( r.W(), r.H(), v.x > 0.0f ? v.x : r.W(), v.y > 0.0f ? v.y : r.H() );
		}

		bool Copy( CVulkanCmdBuffer *pCmd, const Rc<CVulkanTexture> &pSrc, GamescopeAppTextureColorspace eColorspace, Image &to, const live::Rect &r, live::Size size, const Image *pPartner = nullptr )
		{
			if ( !Room( to, size, pPartner ) )
				return false;
			s_Cost.uCopies++;
			return vulkan_live_copy( pCmd, pSrc, eColorspace, to.tex, { r.x0, r.y0, r.W() / float( size.w ), r.H() / float( size.h ), size.w, size.h } );
		}

		// pBefore: the picture to compare with, null while it is not made because nothing is due.
		void Record( CVulkanCmdBuffer *pCmd, Slot &s, const LiveViewInput &in, const Rc<CVulkanTexture> &pBefore, LiveEffect eWithout, uint64_t ulNow )
		{
			const uint32_t w = in.pBefore->width(), h = in.pBefore->height();
			Content c;
			c.game = GameRect( s, w, h );
			c.size = PictureSize( s, c.game );
			c.uGameW = w;
			c.uGameH = h;
			c.ulId = in.ulCommitId;
			c.ulNs = in.ulCommitNs;
			c.bAfter = bool( in.pAfter );
			c.effects = g_nativeEffects;
			c.eWithout = eWithout;

			// The newest picture there is already shows this frame (an effect may change on a still one).
			const Content &have = s.content[ s.bNewer ? !s.nFront : s.nFront ];
			const bool bSame = ( s.bHave || s.bNewer ) && c.ulId && !in.bSubstituted && !c.bAfter && !have.bAfter
				&& have.ulId == c.ulId && have.game == c.game && have.size == c.size && have.uGameW == w && have.uGameH == h;
			if ( bSame )
			{
				s.ulConfirmedNs = ulNow;
				return;
			}
			// Changed effects are seen one paint after they are copied, and a still game brings none. Only
			// a change asks: with "an effect is on" a still game would be painted without end.
			if ( c.bAfter != have.bAfter || ( c.bAfter && ( !( c.effects == have.effects ) || c.eWithout != have.eWithout ) ) )
				force_repaint();
			if ( !live::Due( ulNow, s.ulRecordedNs ) || !pBefore )
				return;

			const int nBack = !s.nFront;
			if ( !Copy( pCmd, pBefore, in.eColorspace, s.img[ nBack ][ 0 ], c.game, c.size )
				|| ( c.bAfter && !Copy( pCmd, in.pAfter, in.eColorspace, s.img[ nBack ][ 1 ], c.game, c.size, &s.img[ nBack ][ 0 ] ) ) )
			{
				s.bFailed = true;
				return;
			}
			s.content[ nBack ] = c;
			s.bNewer = true;
			s.ulRecordedNs = s.ulConfirmedNs = ulNow;
		}

		void Record( CVulkanCmdBuffer *pCmd, Strip &s, bool bGame, const LiveViewInput &in, uint64_t ulNow )
		{
			// Game: every new commit. Shown: every new commit too, and each paint of Frame generation.
			if ( s.ulWritten - s.ulInUse >= kStripImages )
				return;   // its draw may still read that image: the next menu frame sets it free
			const uint64_t ulNs = bGame && in.ulCommitNs ? in.ulCommitNs : ulNow;
			if ( ( in.ulCommitId == s.ulLastId && ( bGame || !in.bSubstituted ) ) || ulNs - s.ulLastNs + 500'000 < s.ulEveryNs )
				return;
			// Both rows with the effects: they compare frames, nothing else.
			Rc<CVulkanTexture> pSrc = in.pAfter ? in.pAfter : bGame ? in.pGame : in.pBefore;
			if ( bGame && in.pAfter && in.bSubstituted )
				if ( pSrc = in.fnGrade( in.pGame, in.effects, UINT32_MAX ); !pSrc )
					pSrc = in.pGame;
			const live::Rect r{ 0.0f, 0.0f, float( pSrc->width() ), float( pSrc->height() ) };
			const live::Size size = live::CopySize( r.W(), r.H(), std::min( s.vBox.x, kStripMaxW ), std::min( s.vBox.y, kStripMaxH ) );
			const int n = int( s.ulWritten % kStripImages );
			if ( !Copy( pCmd, pSrc, in.eColorspace, s.img[ n ], r, size ) )
			{
				s.bFailed = true;
				return;
			}
			s.size[ n ] = size;
			s.frame[ n ].ulNs = ulNs;
			s.frame[ n ].bMade = !bGame && in.bMade;
			s.ulWritten++;
			s.ulLastId = in.ulCommitId;
			s.ulLastNs = ulNs;
		}
	}

	bool LiveView_Wanted()
	{
		if ( !s_ulAskedNs )
			return false;
		const uint64_t ulPaint = PaintNs();
		if ( Asked( s_ulAskedNs, ulPaint ) )
			return true;
		if ( s_bAllocated && ulPaint - s_ulAskedNs > live::kReleaseNs )
			Release();
		return false;
	}

	void LiveView_Record( CVulkanCmdBuffer *pCmd, const LiveViewInput &in )
	{
		const uint64_t ulNow = get_time_in_nanos(), ulPaint = PaintNs();
		s_ulCompositeNs = ulNow;
		if ( !in.pGame || !in.pBefore )
			return;
		const bool bLog = cv_ritz_live_view_log;
		const bool bTimed = bLog && CostBegin( pCmd );

		// What "before" is: without any effect, or without the one that is compared.
		Rc<CVulkanTexture> pBefore = in.pBefore;
		LiveEffect eWithout = LiveEffect::Nothing;
		NativeEffectsState_t others = in.effects;
		if ( bool *pb = in.pAfter && Asked( s_ulWithoutNs, ulPaint ) ? Flag( others, s_eWithout ) : nullptr; pb && *pb )
		{
			eWithout = s_eWithout;
			*pb = others.bPreviewSplit = false;
			if ( others.AnyEnabled() )
			{
				pBefore = nullptr;
				for ( const Slot *s : { &s_Whole, &s_Region[ 0 ], &s_Region[ 1 ], &s_Region[ 2 ], &s_Region[ 3 ] } )
					if ( !pBefore && !s->bFailed && Asked( s->ulAskedNs, ulPaint ) && live::Due( ulNow, s->ulRecordedNs ) )
						pBefore = in.fnGrade( in.pBefore, others, uint32_t( eWithout ) );
			}
		}

		for ( Slot *s : { &s_Whole, &s_Region[ 0 ], &s_Region[ 1 ], &s_Region[ 2 ], &s_Region[ 3 ] } )
			if ( !s->bFailed && Asked( s->ulAskedNs, ulPaint ) )
				Record( pCmd, *s, in, pBefore, eWithout, ulNow );
		for ( int i = 0; i < 2; i++ )
			if ( !s_Strip[ i ].bFailed && Asked( s_Strip[ i ].ulAskedNs, ulPaint ) )
				Record( pCmd, s_Strip[ i ], i == int( LiveFrames::Game ), in, ulNow );

		if ( bTimed )
			CostEnd( pCmd );
		if ( bLog )
		{
			s_Cost.uComposites++;
			s_Cost.ulCpuNs += get_time_in_nanos() - ulNow;
			CostLog( ulNow );
		}
	}

	bool LiveView_WantsFrame( uint64_t ulCommitId )
	{
		constexpr uint64_t kNow = 100'000'000ull;
		const uint64_t ulPaint = PaintNs();
		if ( !Asked( s_ulAskedNs, ulPaint, kNow ) )
			return false;
		for ( const Slot *s : { &s_Whole, &s_Region[ 0 ], &s_Region[ 1 ], &s_Region[ 2 ], &s_Region[ 3 ] } )
		{
			if ( s->bFailed || !Asked( s->ulAskedNs, ulPaint, kNow ) )
				continue;
			const Content &c = s->content[ s->nFront ];
			if ( !s->bHave || s->bNewer || c.ulId != ulCommitId || s->pic.flShown < 0.5f )
				return true;
			const live::Rect r = GameRect( *s, c.uGameW, c.uGameH );
			if ( !( c.game == r ) || !( c.size == PictureSize( *s, r ) ) )
				return true;
		}
		for ( const Strip &s : s_Strip )
			if ( !s.bFailed && Asked( s.ulAskedNs, ulPaint, kNow ) && ( !s.ulWritten || s.ulLastId != ulCommitId ) )
				return true;
		return false;
	}

	void LiveView_BeforeRender( VkCommandBuffer cmd )
	{
		if ( !Asked( s_ulAskedNs, PaintNs() ) )
			return;
		// The semaphore wait on the last composite reaches the compute stage of this queue; carry it
		// on to where ImGui samples. (Images are always in the GENERAL layout.)
		const VkMemoryBarrier barrier = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		};
		g_device.vk.CmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr );
	}

	// ---- the menu's side -------------------------------------------------------------------
	static const LivePicture &Get( Slot &s, ImVec2 vBox )
	{
		const uint64_t ulNow = get_time_in_nanos(), ulPaint = PaintNs();
		Ask( ulPaint );
		if ( !Asked( s.ulAskedNs, ulPaint ) )
			s.ulSinceNs = ulNow;
		s.ulAskedNs = ulPaint;
		if ( const int nFrame = ImGui::GetFrameCount(); s.nFrame != nFrame )
		{
			s.nFrame = nFrame;
			s.vBoxBefore = s.vBox;
			s.vBox = vBox;
			// Once per frame: the draw list of this one may name the front image already.
			if ( s.bNewer )
			{
				s.nFront = !s.nFront;
				s.bNewer = false;
				s.bHave = true;
			}
		}
		else
			s.vBox = ImVec2( std::max( s.vBox.x, vBox.x ), std::max( s.vBox.y, vBox.y ) );

		LivePicture &p = s.pic;
		const Content &c = s.content[ s.nFront ];
		p.eStatus = live::StatusOf( s.bHave, s.bFailed, s_ulCompositeNs, s.ulConfirmedNs, ulNow, s.ulSinceNs );
		p.bReady = p.eStatus == LiveStatus::Live;
		p.pszReason = p.bReady ? "" : p.eStatus == LiveStatus::Nothing ? "The game's picture cannot be read here." : "Waiting for a game frame.";
		// The fade in counts from the first picture of this showing.
		if ( s.ulShownNs < s.ulSinceNs )
			s.ulShownNs = 0;
		if ( !s.ulShownNs && ( p.eStatus == LiveStatus::Live || p.eStatus == LiveStatus::Still ) )
			s.ulShownNs = ulNow;
		p.flShown = s.ulShownNs ? float( double( ulNow - s.ulShownNs ) * 1e-9 ) : 0.0f;
		if ( !s.bHave )
		{
			p.nWidth = p.nHeight = p.nGameWidth = p.nGameHeight = 0;
			p.texBefore = p.texAfter = ImTextureRef();
			p.bEffects = false;
			return p;
		}
		Image ( &img )[ 2 ] = s.img[ s.nFront ];
		p.texBefore = Texture( img[ 0 ] );
		p.texAfter = c.bAfter ? Texture( img[ 1 ] ) : p.texBefore;
		p.uvMax = ImVec2( float( c.size.w ) / float( img[ 0 ].tex->width() ), float( c.size.h ) / float( img[ 0 ].tex->height() ) );
		p.nWidth = int( c.size.w );
		p.nHeight = int( c.size.h );
		p.nGameWidth = int( c.uGameW );
		p.nGameHeight = int( c.uGameH );
		p.bEffects = c.bAfter;
		p.rcGame = ImRect( c.game.x0, c.game.y0, c.game.x1, c.game.y1 );
		p.ulFrame = c.ulId;
		p.ulFrameNs = c.ulNs;
		return p;
	}

	void LiveView_Compare( LiveEffect e )
	{
		s_eWithout = e;
		s_ulWithoutNs = PaintNs();
	}

	const LivePicture &LiveView_GetWhole( ImVec2 vDrawn ) { return Get( s_Whole, vDrawn ); }

	const LivePicture &LiveView_GetRegion( const char *pszId, ImVec2 vCenter, ImVec2 vGame, ImVec2 vDrawn )
	{
		const ImGuiID id = std::max<ImGuiID>( 1, ImHashStr( pszId, 0, ImGui::GetCurrentWindowRead() ? ImGui::GetCurrentWindowRead()->ID : 0 ) );
		const uint64_t ulPaint = PaintNs();
		Slot *p = nullptr;
		for ( Slot &s : s_Region )
			if ( s.id == id )
				p = &s;
		for ( Slot &s : s_Region )
			if ( !p && !Asked( s.ulAskedNs, ulPaint ) )
				p = &s;
		if ( !p )
			return LiveView_GetWhole( ImVec2( 960.0f, 600.0f ) );
		if ( p->id != id )
		{
			// Somebody else's old picture is not this one's still. Its images are kept.
			p->id = id;
			p->bHave = p->bNewer = false;
			p->ulAskedNs = p->ulShownNs = 0;
		}
		p->vCenter = vCenter;
		p->vGame = vGame;
		return Get( *p, vDrawn );
	}

	const LivePicture &LiveView_Get( LiveSource eSource, float flCenterX, float flCenterY )
	{
		if ( eSource == LiveSource::Whole )
			return LiveView_GetWhole( ImVec2( 960.0f, 600.0f ) );
		return LiveView_GetRegion( "crop", ImVec2( flCenterX, flCenterY ), ImVec2( 640.0f, 400.0f ) );
	}

	LiveDrawn LiveView_Draw( ImDrawList *pDl, const ImRect &rc, const LiveDraw &how )
	{
		LiveDrawn d;
		d.rc = rc;
		const LivePicture *p = nullptr;
		if ( how.flZoom > 0.0f )
		{
			// A little more than is seen, so a zoom that is still moving has no missing edge.
			const ImVec2 v( rc.GetWidth() / how.flZoom, rc.GetHeight() / how.flZoom );
			const ImVec2 vMore( std::ceil( v.x * 1.125f ) + 4.0f, std::ceil( v.y * 1.125f ) + 4.0f );
			const float k = std::min( how.flZoom, 1.0f );
			p = &LiveView_GetRegion( how.pszId, how.vCenter, vMore, ImVec2( vMore.x * k, vMore.y * k ) );
			if ( p->Has() )
			{
				// On whole game pixels, so that with a whole zoom every one is a hard square.
				const live::Rect r = live::Region( how.vCenter.x, how.vCenter.y, v.x, v.y, uint32_t( p->nGameWidth ), uint32_t( p->nGameHeight ) );
				d.rcGame = ImRect( r.x0, r.y0, r.x0 + v.x, r.y0 + v.y );
				d.flZoom = how.flZoom;
			}
		}
		else
		{
			// How large the whole game is drawn: known from the last picture's shape.
			const auto Whole = [ & ]( float w, float h )
			{
				return live::Place( { rc.Min.x, rc.Min.y, rc.Max.x, rc.Max.y }, { 0.0f, 0.0f, w, h }, how.bCover );
			};
			const float w = float( s_Whole.pic.nGameWidth ), h = float( s_Whole.pic.nGameHeight );
			ImVec2 vBox = rc.GetSize();
			if ( w > 0.0f && h > 0.0f )
			{
				const live::Placement a = Whole( w, h );
				const float k = a.box.W() / a.game.W();
				vBox = ImVec2( w * k + 0.5f, h * a.box.H() / a.game.H() + 0.5f );
			}
			p = &LiveView_GetWhole( vBox );
			if ( p->Has() )
			{
				const live::Placement a = Whole( float( p->nGameWidth ), float( p->nGameHeight ) );
				d.rc = ImRect( a.box.x0, a.box.y0, a.box.x1, a.box.y1 );
				d.rcGame = ImRect( a.game.x0, a.game.y0, a.game.x1, a.game.y1 );
				d.flZoom = a.box.W() / a.game.W();
			}
		}
		d.pPicture = p;
		d.eStatus = p->eStatus;
		if ( !p->Has() || d.eStatus == LiveStatus::Starting || d.eStatus == LiveStatus::Nothing || rc.GetWidth() < 1.0f || rc.GetHeight() < 1.0f )
			return d;

		const float flFade = MotionDuration( 0.16f, Motion::Fade );
		const float a = flFade > 0.0f ? std::min( 1.0f, p->flShown / flFade ) : 1.0f;
		const ImU32 col = ( how.col & ~IM_COL32_A_MASK ) | ( ImU32( float( how.col >> IM_COL32_A_SHIFT ) * a + 0.5f ) << IM_COL32_A_SHIFT );
		const ImVec2 uv0 = p->Uv( d.rcGame.Min ), uv1 = p->Uv( d.rcGame.Max );

		const ImGuiPlatformIO &io = ImGui::GetPlatformIO();
		const bool bHard = d.flZoom > 1.0f && how.flZoom > 0.0f && !how.bSmooth && io.DrawCallback_SetSamplerNearest && io.DrawCallback_SetSamplerLinear;
		if ( bHard )
			pDl->AddCallback( io.DrawCallback_SetSamplerNearest, nullptr );
		const float x = std::floor( d.rc.Min.x + d.rc.GetWidth() * std::clamp( how.flSplit, 0.0f, 1.0f ) );
		const auto Half = [ & ]( ImTextureRef tex, float x0, float x1 )
		{
			if ( x1 <= x0 )
				return;
			pDl->PushClipRect( ImVec2( x0, d.rc.Min.y ), ImVec2( x1, d.rc.Max.y ), true );
			pDl->AddImageRounded( tex, d.rc.Min, d.rc.Max, uv0, uv1, col, how.flRounding, how.nRounding );
			pDl->PopClipRect();
		};
		if ( p->bEffects )
		{
			Half( p->texBefore, d.rc.Min.x, x );
			Half( p->texAfter, x, d.rc.Max.x );
		}
		else
			Half( p->texAfter, d.rc.Min.x, d.rc.Max.x );
		if ( bHard )
			pDl->AddCallback( io.DrawCallback_SetSamplerLinear, nullptr );
		d.bDrawn = true;
		return d;
	}

	std::span<const LiveFrame> LiveView_Frames( LiveFrames eWhat, int nFrames, ImVec2 vDrawn, float flEveryMs )
	{
		Strip &s = s_Strip[ int( eWhat ) ];
		const uint64_t ulPaint = PaintNs();
		Ask( ulPaint );
		// Frames from before the menu was closed are not successive to the ones that come now.
		if ( !Asked( s.ulAskedNs, ulPaint ) )
			s.ulWritten = s.ulInUse = s.ulLastId = s.ulLastNs = 0;
		s.ulAskedNs = ulPaint;
		s.nWanted = std::clamp( nFrames, 1, kLiveFramesMax );
		s.vBox = vDrawn;
		s.ulEveryNs = uint64_t( std::max( flEveryMs, 0.0f ) * 1e6f );

		const int n = int( std::min<uint64_t>( s.ulWritten, uint64_t( s.nWanted ) ) );
		s.ulInUse = s.ulWritten - uint64_t( n );
		for ( int i = 0; i < n; i++ )
		{
			const int j = int( ( s.ulWritten - uint64_t( n ) + uint64_t( i ) ) % kStripImages );
			LiveFrame &f = s.out[ i ] = s.frame[ j ];
			f.tex = Texture( s.img[ j ] );
			f.nWidth = int( s.size[ j ].w );
			f.nHeight = int( s.size[ j ].h );
			f.uvMax = ImVec2( float( f.nWidth ) / float( s.img[ j ].tex->width() ), float( f.nHeight ) / float( s.img[ j ].tex->height() ) );
		}
		return { s.out.data(), size_t( n ) };
	}

}
