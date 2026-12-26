// Initialize Vulkan and composite stuff with a compute queue

#pragma once

#include <atomic>
#include <stdint.h>
#include <memory>
#include <map>
#include <unordered_map>
#include <array>
#include <bitset>
#include <mutex>
#include <optional>
#include <thread>

#include "main.hpp"

#include "gamescope_shared.h"
#include "backend.h"

#include "shaders/descriptor_set_constants.h"

class CVulkanCmdBuffer;

// 1: Fade Plane (Fade outs between switching focus)
// 2: Video Underlay (The actual video)
// 3: Video Streaming UI (Game, App)
// 4: External Overlay (Mangoapp, etc)
// 5: Primary Overlay (Steam Overlay)
// 6: Cursor

// or

// 1: Fade Plane (Fade outs between switching focus)
// 2: Base Plane (Game, App)
// 3: Override Plane (Dropdowns, etc)
// 4: External Overlay (Mangoapp, etc)
// 5: Primary Overlay (Steam Overlay)
// 6: Cursor
#define k_nMaxLayers 6

// Layer budget stats (superdoc/planning/requests-2026-09-05-round2.md item 2):
// bumped inside LayerStack_t::push() itself, read by the "layer_budget_stats"
// ConCommand in rendervulkan.cpp. g_nLayerPushDrops counts every push() call
// that returned nullptr because the stack was already at k_nMaxLayers;
// g_nLayerPushMaxCount is the highest layer count any LayerStack_t has ever
// reached, so "how close did we get" is answerable even when nothing dropped.
extern std::atomic<uint64_t> g_nLayerPushDrops;
extern std::atomic<int> g_nLayerPushMaxCount;
// Result of the last composite that carried a PLACED zoom request (FrameInfo_t::Zoom_t::bPlaced,
// True Sens' live half): 0 = built, else why not (1 no usable base (not SDR / YCbCr / none) or
// the texture could not be made, 2 no free layer slot). Written by vulkan_composite(), read by
// the HUD; starts optimistic.
extern std::atomic<int> g_nPlacedZoomFailure;

#define k_nMaxYcbcrMask 16
#define k_nMaxYcbcrMask_ToPreCompile 3

#define k_nMaxBlurLayers 2

#define kMaxBlurRadius (37u / 2 + 1)

enum BlurMode {
    BLUR_MODE_OFF = 0,
    BLUR_MODE_COND = 1,
    BLUR_MODE_ALWAYS = 2,
};

enum EStreamColorspace : int
{
	k_EStreamColorspace_Unknown = 0,
	k_EStreamColorspace_BT601 = 1,
	k_EStreamColorspace_BT601_Full = 2,
	k_EStreamColorspace_BT709 = 3,
	k_EStreamColorspace_BT709_Full = 4
};

#include <memory>
#include <unordered_map>
#include <vector>
#include <atomic>
#include <wayland-server-core.h>

#include "wlr_begin.hpp"
#include <wlr/render/dmabuf.h>
#include <wlr/render/interface.h>
#include "wlr_end.hpp"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <drm_fourcc.h>

struct VulkanRenderer_t
{
	struct wlr_renderer base;
};

struct VulkanWlrTexture_t
{
	struct wlr_texture base;
	struct wlr_buffer *buf;
};

inline VkFormat ToSrgbVulkanFormat( VkFormat format )
{
	switch ( format )
	{
		case VK_FORMAT_B8G8R8A8_UNORM:	return VK_FORMAT_B8G8R8A8_SRGB;
		case VK_FORMAT_R8G8B8A8_UNORM:	return VK_FORMAT_R8G8B8A8_SRGB;
		default:						return format;
	}
}

inline VkFormat ToLinearVulkanFormat( VkFormat format )
{
	switch ( format )
	{
		case VK_FORMAT_B8G8R8A8_SRGB:	return VK_FORMAT_B8G8R8A8_UNORM;
		case VK_FORMAT_R8G8B8A8_SRGB:	return VK_FORMAT_R8G8B8A8_UNORM;
		default:						return format;
	}
}

inline GamescopeAppTextureColorspace VkColorSpaceToGamescopeAppTextureColorSpace(VkFormat format, VkColorSpaceKHR colorspace)
{
	switch (colorspace)
	{
		default:
		case VK_COLOR_SPACE_SRGB_NONLINEAR_KHR:
			// We will use image view conversions for these 8888 formats.
			if (ToSrgbVulkanFormat(format) != ToLinearVulkanFormat(format))
				return GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR;
			return GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

		case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT:
			return GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB;

		case VK_COLOR_SPACE_HDR10_ST2084_EXT:
			return GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ;
	}
}

class CVulkanTexture : public gamescope::RcObject
{
public:
	struct createFlags {

		createFlags( void )
		{
			bFlippable = false;
			bMappable = false;
			bSampled = false;
			bStorage = false;
			bTransferSrc = false;
			bTransferDst = false;
			bLinear = false;
			bExportable = false;
			bOutputImage = false;
			bColorAttachment = false;
			bGeneralQueueShared = false;
			imageType = VK_IMAGE_TYPE_2D;
		}

		bool bFlippable : 1;
		bool bMappable : 1;
		bool bSampled : 1;
		bool bStorage : 1;
		bool bTransferSrc : 1;
		bool bTransferDst : 1;
		bool bLinear : 1;
		bool bExportable : 1;
		bool bOutputImage : 1;
		bool bColorAttachment : 1;
		// Set for images that are WRITTEN on the general/graphics queue
		// (CVulkanDevice::generalCommandBuffer(), ie. the settings overlay and
		// FPS HUD's ImGui render targets) and SAMPLED on the compute queue in
		// vulkan_composite(). On a device where those are two different queue
		// families -- AMD exposes a compute-only family, so this is the normal
		// case, not a corner case -- a VK_SHARING_MODE_EXCLUSIVE image accessed
		// from a second family without an explicit queue family ownership
		// transfer has UNDEFINED contents (Vulkan 1.3 spec 7.7.4). A timeline
		// semaphore does NOT satisfy this: it gives execution + memory
		// dependency, but ownership transfer is a separate, additional
		// requirement. Declaring the image CONCURRENT over both families
		// removes the requirement entirely, which is what we want here: the
		// number of vulkan_composite() reads per frame is variable (one
		// normally, two when commit_t::ShouldPreemptivelyUpscale() fires, zero
		// when the connector is not visible), so hand-matched release/acquire
		// barrier pairs would be fragile in exactly the way that matters.
		// The cost is losing DCC on these two UI textures, which is noise.
		bool bGeneralQueueShared : 1;
		VkImageType imageType;
	};

	bool BInit( uint32_t width, uint32_t height, uint32_t depth, uint32_t drmFormat, createFlags flags, wlr_dmabuf_attributes *pDMA = nullptr, uint32_t contentWidth = 0, uint32_t contentHeight = 0, CVulkanTexture *pExistingImageToReuseMemory = nullptr, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb = nullptr );
	bool BInitFromSwapchain( VkImage image, uint32_t width, uint32_t height, VkFormat format );

	uint32_t IncRef();
	uint32_t DecRef();

	bool IsInUse();

	inline VkImageView view( bool linear ) { return linear ? m_linearView : m_srgbView; }
	inline VkImageView linearView() { return m_linearView; }
	inline VkImageView srgbView() { return m_srgbView; }
	inline VkImageView lumaView() { return m_lumaView; }
	inline VkImageView chromaView() { return m_chromaView; }
	inline uint32_t width() { return m_width; }
	inline uint32_t height() { return m_height; }
	inline uint32_t depth() { return m_depth; }
	inline uint32_t contentWidth() {return m_contentWidth; }
	inline uint32_t contentHeight() {return m_contentHeight; }
	inline uint32_t rowPitch() { return m_unRowPitch; }
	inline gamescope::IBackendFb* GetBackendFb() { return m_pBackendFb.get(); }
	inline uint8_t *mappedData() { return m_pMappedData; }
	inline VkFormat format() const { return m_format; }
	inline const struct wlr_dmabuf_attributes& dmabuf() { return m_dmabuf; }
	inline VkImage vkImage() { return m_vkImage; }
	inline bool outputImage() { return m_bOutputImage; }
	inline bool externalImage() { return m_bExternal; }
	// See createFlags::bGeneralQueueShared. True once the image was actually
	// created CONCURRENT (ie. the flag was asked for AND the two families
	// really differ); insertBarrier() uses it to skip ownership transfers,
	// which are meaningless -- and wrong to emit -- for a concurrent image.
	inline bool generalQueueShared() const { return m_bGeneralQueueShared; }
	inline VkDeviceSize totalSize() const { return m_size; }
	inline uint32_t drmFormat() const { return m_drmFormat; }

	inline uint32_t lumaOffset() const { return m_lumaOffset; }
	inline uint32_t lumaRowPitch() const { return m_lumaPitch; }
	inline uint32_t chromaOffset() const { return m_chromaOffset; }
	inline uint32_t chromaRowPitch() const { return m_chromaPitch; }

	inline EStreamColorspace streamColorspace() const { return m_streamColorspace; }
	inline void setStreamColorspace(EStreamColorspace colorspace) { m_streamColorspace = colorspace; }

	inline bool isYcbcr() const
	{
		return format() == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
	}

	int memoryFence();

	CVulkanTexture( void );
	~CVulkanTexture( void );

	uint32_t queueFamily = VK_QUEUE_FAMILY_IGNORED;

private:
	bool m_bInitialized = false;
	bool m_bExternal = false;
	bool m_bOutputImage = false;
	bool m_bGeneralQueueShared = false;

	uint32_t m_drmFormat = DRM_FORMAT_INVALID;

	VkImage m_vkImage = VK_NULL_HANDLE;
	VkDeviceMemory m_vkImageMemory = VK_NULL_HANDLE;
	
	VkImageView m_srgbView = VK_NULL_HANDLE;
	VkImageView m_linearView = VK_NULL_HANDLE;

	VkImageView m_lumaView = VK_NULL_HANDLE;
	VkImageView m_chromaView = VK_NULL_HANDLE;

	uint32_t m_width = 0;
	uint32_t m_height = 0;
	uint32_t m_depth = 0;

	uint32_t m_contentWidth = 0;
	uint32_t m_contentHeight = 0;

	uint32_t m_unRowPitch = 0;
	VkDeviceSize m_size = 0;

	uint32_t m_lumaOffset = 0;
	uint32_t m_lumaPitch = 0;
	uint32_t m_chromaOffset = 0;
	uint32_t m_chromaPitch = 0;
	
	// If this texture owns the backend Fb (ie. it's an internal texture)
	gamescope::OwningRc<gamescope::IBackendFb> m_pBackendFb;

	uint8_t *m_pMappedData = nullptr;

	VkFormat m_format = VK_FORMAT_UNDEFINED;

	EStreamColorspace m_streamColorspace = k_EStreamColorspace_Unknown;

	struct wlr_dmabuf_attributes m_dmabuf = {};
};

struct vec2_t
{
	float x, y;
};

static inline bool float_is_integer(float x)
{
	return fabsf(ceilf(x) - x) <= 0.001f;
}

inline bool close_enough(float a, float b, float epsilon = 0.001f)
{
	return fabsf(a - b) <= epsilon;
}

bool DRMFormatHasAlpha( uint32_t nDRMFormat );

enum AlphaBlendingMode_t
{
	ALPHA_BLENDING_MODE_PREMULTIPLIED,
	ALPHA_BLENDING_MODE_COVERAGE,
	ALPHA_BLENDING_MODE_NONE,
	// The FPS HUD's single-sample Inverted colour mode -- colours the whole
	// digit with one sample of layer 0, inverted (src/shaders/alphamode.h's
	// alpha_mode_invert) -- shader-only, not a real DRM plane blend enum,
	// so it must never reach liftoff's "pixel blend mode" property; see
	// DRMBackend.cpp's drm_prepare_liftoff().
	ALPHA_BLENDING_MODE_INVERT,
};

//#define DRM_MODE_BLEND_PREMULTI		0
//#define DRM_MODE_BLEND_COVERAGE		1
//#define DRM_MODE_BLEND_PIXEL_NONE	2

// A blurred game with a window in it that shows the game itself: inside the rounded outline (output
// pixels) flAmount of the blur is gone. The "loaded" animation's; 0 = there is none.
struct BlurWindow_t
{
	float flLeft = 0.0f, flTop = 0.0f, flRight = 0.0f, flBottom = 0.0f, flRound = 0.0f, flAmount = 0.0f;
};

struct FrameInfo_t
{
	bool useFSRLayer0;
	bool useNISLayer0;
	bool bFadingOut;
	BlurMode blurLayer0;
	int blurRadius;   // up to kMaxBlurRadius from the shader's tables, above that blur.h's wide_blur(): sigma about 2/3 of it, px
	// With a full window useFSRLayer0/useNISLayer0 may stay on: the whole picture is then drawn as ever,
	// and the blur is laid around the window. Without one a blur needs them off.
	BlurWindow_t blurWindow;

	// Set whenever a layer this frame uses ALPHA_BLENDING_MODE_INVERT (the
	// FPS HUD's Inverted colour mode). REDESIGNED 2026-09-27
	// (superdoc/features/fps-display.md's Inverted section): this used to
	// mean "reads the real composited colour underneath each glyph pixel",
	// i.e. a true per-pixel invert of the destination. It is now a single
	// sample of layer 0 (see invertSamplePos below), read once and used for
	// every digit pixel -- but a plain compute dispatch over layer 0's own
	// sampler is STILL only reachable through the full compute-composite
	// path, so the flag's job (force that path) is unchanged even though
	// what runs there no longer touches the destination at all. DRM's
	// partial-composition shortcut (DRMBackend.cpp's bWantsPartialComposite)
	// removes the base game layer and composites overlays alone onto a
	// plane ABOVE the game, which would sample transparent black instead of
	// the game's colour. Backends OR this into their own bNeedsFullComposite
	// decision (DRMBackend.cpp/WaylandBackend.cpp/OpenVRBackend.cpp's
	// Present()) so the cost is paid only on the frames that actually need
	// it.
	bool bNeedsDestinationBlend = false;

	// The point (in OUTPUT/screen pixel coordinates -- the same space
	// FrameInfo_t::Layer_t::offset/scale place layer 0 in, and what
	// composite.h's `uv`/`coord` locals already are) that the FPS HUD's
	// Inverted colour mode samples layer 0 at: the centre of the readout's
	// own box. Only meaningful when bNeedsDestinationBlend is set (the HUD
	// is the only producer of either field); FpsDisplay.cpp computes it
	// from the same box the digits are drawn into. Read once per frame by
	// each composite shader (alphamode.h's alpha_mode_invert branch), never
	// per-pixel -- one texel fetch of layer 0's own sampler, not a CPU
	// readback, so there is no extra frame of lag.
	vec2_t invertSamplePos = { 0.0f, 0.0f };

	// Issue #20 fix, generalised for the native effects pre-pass: "layer 0's
	// texture already carries the layer-0 effects". Set by steamcompmgr
	// (paint_window_commit) when layer 0 is the pre-upscaled, output-
	// resolution texture that a prior, separate vulkan_composite() call this
	// same frame produced -- every layer-0 effect (the native
	// cs_effects_layer0 pre-pass and ReShade, if active) already ran on it
	// there, pre-upscale, at source resolution, per the #11 design intent.
	// Without this, vulkan_composite() would run them a *second* time on
	// that same content, now post-upscale: the native pass would visibly
	// double-apply every effect, and ReShade would build a ReshadeEffectKey
	// with different buffer dimensions than the first call used -- since
	// ReshadeEffectManager caches only one pipeline, the two calls' keys
	// never match and every vulkan_composite() call tears down and fully
	// recompiles the FX pipeline inline on this thread.
	//
	// steamcompmgr is the ONLY writer. vulkan_composite() reads it and never
	// sets it: it does not write the caller's struct at all (it works on a
	// private copy once a pass has run), so a second composite of the same
	// frame -- a gamescopectl screenshot, DRM's copy -- starts from the raw
	// layer 0 and applies the passes exactly once, the same as the first.
	// It used to be set here on the struct after the pass ran, as a "skip me
	// next time" marker; that made the screenshot composite depend on the
	// present composite's side effects and was measured live as the effects
	// missing from the screenshot entirely. See rendervulkan.cpp's
	// vulkan_composite(). (Was bBaseLayerReshaded.)
	bool bBaseLayerEffectsApplied;

	// Which game frame layer 0 is (commit_t::commitID) and when it was ready, for the menu's
	// live picture (Overlay/LiveView.h). 0 = no game frame. Set by paint_window_commit().
	uint64_t ulBaseCommitID = 0;
	uint64_t ulBaseCommitNs = 0;

	// THE ZOOM (2026-09-14, Overlay/Zoom.h, superdoc/features/zoom.md). A
	// request, not a layer: paint_all() fills it and vulkan_composite()
	// builds the layer itself, because the picture inside it has to be
	// the base layer AFTER the effects pre-pass -- which exists only inside
	// that function, in its private copy of this struct. It is inserted as
	// layer 1, right above the game and beneath every overlay pushed here.
	// Sizes are fractions of layer 0's on-screen rect, so nothing here
	// depends on the output size; the composite resolves them.
	struct Zoom_t
	{
		bool  bActive = false;
		bool  bCircle = false;
		float flWidth = 0.0f;    // of the on-screen width
		float flHeight = 0.0f;   // of the on-screen height
		float flFactor = 2.0f;   // magnification, already ramped by the fade
		// The shape's opacity (Overlay/Zoom.h's staged fade): the zoom
		// layer's own `opacity`, so the premultiplied blend fades the whole
		// projection -- outline included -- against the untouched frame
		// beneath it. 1.0 is the unfaded picture.
		float flAlpha = 1.0f;
		// Sharpen (2026-09-22, zoom.sharpen; retuned 2026-09-22), a
		// cs_zoom.comp unsharp-mask AMOUNT (shader units, NOT the 0..1
		// slider value) -- Zoom_FillRequest() maps the slider through
		// Zoom_SharpenAmount() (Overlay/Zoom.h, the one place that
		// nonlinear curve lives) before this field is ever written. Also
		// already scaled by Zoom_SharpenRamp() (same file) so it is exactly
		// 0 for as long as flFactor is pinned at 1.0 during the fade's
		// first phase -- sharpening then would break the phase's
		// byte-identical-to-unzoomed guarantee (see zoom.md). Passed
		// straight to ZoomPushData_t's constructor (rendervulkan.cpp) with
		// no further mapping.
		float flSharpen = 0.0f;

		// A SECOND USER of this request (True Sens' live half, 2026-11-25,
		// TrueSensHud.cpp / true-sens.md "Reference picture"): an explicit
		// placement. When bPlaced is set (with bActive) the projection is a
		// rectangle of exactly flPlaceW x flPlaceH output pixels whose
		// top-left is (flPlaceX, flPlaceY) -- instead of being centred on
		// layer 0 -- showing the base around (flSrcCenterX/Y), as FRACTIONS of
		// the base texture, with the projection's height covering
		// flSrcHeightFrac of the base texture's height (no factor, no circle,
		// no outline ring). Not set = the user's Zoom, byte for byte as before.
		bool  bPlaced = false;
		float flPlaceX = 0.0f, flPlaceY = 0.0f, flPlaceW = 0.0f, flPlaceH = 0.0f;
		float flSrcCenterX = 0.5f, flSrcCenterY = 0.5f;
		float flSrcHeightFrac = 0.125f;
	} zoom;

	gamescope::Rc<CVulkanTexture> shaperLut[EOTF_Count];
	gamescope::Rc<CVulkanTexture> lut3D[EOTF_Count];

	// While the menu is open: this picture as it would be without the menu, and whether anything
	// would be drawn for it then. vulkan_composite() draws its last passes beside the real ones now
	// and then and times them (the delay profiler, DelayMenu.h). Layer 0's texture is not used: the
	// processed one of this frame is.
	const FrameInfo_t *pPlay = nullptr;
	bool bPlayDrawn = false;

	bool allowVRR;
	bool applyOutputColorMgmt; // drm only
	EOTF outputEncodingEOTF;

	struct Layer_t
	{
		gamescope::Rc<CVulkanTexture> tex;
		int zpos;

		vec2_t offset;
		vec2_t scale;

		float opacity;

		GamescopeUpscaleFilter filter = GamescopeUpscaleFilter::LINEAR;

		bool blackBorder;
		bool applyColorMgmt; // drm only

		AlphaBlendingMode_t eAlphaBlendingMode = ALPHA_BLENDING_MODE_PREMULTIPLIED;

		std::shared_ptr<gamescope::BackendBlob> ctm;
		std::shared_ptr<gamescope::BackendBlob> hdr_metadata_blob;

		GamescopeAppTextureColorspace colorspace;

		bool isYcbcr() const
		{
			if ( !tex )
				return false;

			return tex->isYcbcr();
		}

		bool hasAlpha() const
		{
			if ( !tex )
				return false;

			return DRMFormatHasAlpha( tex->drmFormat() );
		}

		bool isScreenSize() const {
			return close_enough(scale.x, 1.0f) &&
			       close_enough(scale.y, 1.0f) &&
				float_is_integer(offset.x) &&
				float_is_integer(offset.y);
		}

		bool viewConvertsToLinearAutomatically() const {
			if (isYcbcr())
				return true;

			return colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR ||
				colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB ||
				colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU;
		}

		uint32_t integerWidth() const { return tex->width() / scale.x; }
		uint32_t integerHeight() const { return tex->height() / scale.y; }
		vec2_t offsetPixelCenter() const
		{
			float x = offset.x + 0.5f / scale.x;
			float y = offset.y + 0.5f / scale.y;
			return { x, y };
		}
	};

	class LayerStack_t
	{
	public:
		// Global, cross-frame budget stats (superdoc/planning/
		// requests-2026-09-05-round2.md item 2): every failed push here --
		// whatever the caller does about it -- counts toward
		// g_nLayerPushDrops, and every successful push updates the
		// high-water mark, so `layer_budget_stats` can answer "has this
		// ever happened" without any caller having to report in.
		Layer_t *push()
		{
			if ( m_nCount >= k_nMaxLayers )
			{
				g_nLayerPushDrops.fetch_add( 1, std::memory_order_relaxed );
				return nullptr;
			}

			Layer_t *pLayer = &m_Layers[ m_nCount++ ];

			int nPrevMax = g_nLayerPushMaxCount.load( std::memory_order_relaxed );
			while ( m_nCount > nPrevMax &&
			        !g_nLayerPushMaxCount.compare_exchange_weak( nPrevMax, m_nCount, std::memory_order_relaxed ) )
				;

			return pLayer;
		}

		void pop()
		{
			assert( m_nCount > 0 );
			m_nCount--;
		}

		void truncate( int nCount )
		{
			assert( nCount >= 0 && nCount <= m_nCount );
			m_nCount = nCount;
		}

		int count() const { return m_nCount; }

		Layer_t &get( int nIndex )
		{
			assert( nIndex >= 0 && nIndex < m_nCount );
			return m_Layers[ nIndex ];
		}

		const Layer_t &get( int nIndex ) const
		{
			assert( nIndex >= 0 && nIndex < m_nCount );
			return m_Layers[ nIndex ];
		}

	private:
		Layer_t m_Layers[ k_nMaxLayers ];
		int m_nCount = 0;
	} layers;

	uint32_t borderMask() const {
		uint32_t result = 0;
		for (int i = 0; i < layers.count(); i++)
		{
			if (layers.get( i ).blackBorder)
				result |= 1 << i;
		}
		return result;
	}
	uint32_t ycbcrMask() const {
		uint32_t result = 0;
		for (int i = 0; i < layers.count(); i++)
		{
			if (layers.get( i ).isYcbcr())
				result |= 1 << i;
		}
		return result;
	}
	uint32_t colorspaceMask() const {
		uint32_t result = 0;
		for (int i = 0; i < layers.count(); i++)
		{
			result |= layers.get( i ).colorspace << (i * GamescopeAppTextureColorspace_Bits);
		}
		return result;
	}
};

extern uint32_t g_uCompositeDebug;
extern gamescope::ConVar<uint32_t> cv_composite_debug;

namespace CompositeDebugFlag
{
	static constexpr uint32_t Markers = 1u << 0;
	static constexpr uint32_t PlaneBorders = 1u << 1;
	static constexpr uint32_t Heatmap = 1u << 2;
	static constexpr uint32_t Heatmap_MSWCG = 1u << 3;
	static constexpr uint32_t Heatmap_Hard = 1u << 4;
	static constexpr uint32_t Markers_Partial = 1u << 5;
	static constexpr uint32_t Tonemap_Reinhard = 1u << 7;
};

VkInstance vulkan_get_instance(void);
bool vulkan_init(VkInstance instance, VkSurfaceKHR surface);
bool vulkan_init_formats(void);
bool vulkan_make_output();

gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_dmabuf( struct wlr_dmabuf_attributes *pDMA, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb );
gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_bits( uint32_t width, uint32_t height, uint32_t contentWidth, uint32_t contentHeight, uint32_t drmFormat, CVulkanTexture::createFlags texCreateFlags, void *bits );
gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_wlr_buffer( struct wlr_buffer *buf, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb );

// The bundled "Shaders" area effects, run natively as a compute pre-pass on
// the base layer inside vulkan_composite() (cs_effects_layer0.comp; see
// superdoc/features/shader-effects.md). Written by Overlay/PanelShaders.cpp
// and read by vulkan_composite() and the backends' full-composite decision,
// all on the steamcompmgr thread -- a plain struct, same discipline as
// g_upscaleFilterSharpness (main.cpp), no atomics needed. Defaults mirror
// Config/ConfigSchema.h's ReshadeSettings so a frame rendered before the
// panel's first config load is neutral.
struct NativeEffectsState_t
{
	bool operator==( const NativeEffectsState_t & ) const = default;

	bool  bShadowLift = false;
	float flShadowLift = 0.0f;           // 0..1, 0 neutral

	// Renamed from bVibrancy/flVibrancy/bVibrancyProtectSkin 2026-09-08 --
	// see ConfigSchema.h's ReshadeSaturationSettings. Maths unchanged.
	bool  bSaturation = false;
	float flSaturation = 1.0f;           // 0..3, 1 neutral
	bool  bSaturationProtectSkin = true;

	// NEW 2026-09-08 (ConfigSchema.h's ReshadeVibrancySettings): boosts a
	// pixel's saturation in proportion to how saturated it already is.
	bool  bVibrancy = false;
	float flVibrancy = 0.0f;             // 0..2, 0 neutral

	// NEW 2026-10-29 (ConfigSchema.h's ReshadeColorBoostSettings): lifts
	// muted colours most, leaves colours at the gamut edge alone.
	bool  bColorBoost = false;
	float flColorBoost = 0.5f;           // 0..3, 0 neutral

	bool  bPreSharpen = false;
	float flPreSharpen = 0.5f;           // 0..2, the panel's slider scale

	// Sharpener (NEW 2026-12-24, ConfigSchema.h's ReshadeSharpenerSettings):
	// anti-aliasing, sharpening and texture detail in one. One extra dispatch
	// (cs_effects_sharp_edges.comp) ahead of the per-pixel pass, recorded only
	// while it is on; replaces Pre-Sharpen when both are asked for. See
	// superdoc/features/shader-effects-sharpener.md. All 0..1.
	bool  bSharpener = false;
	float flShStrength = 0.5f;
	float flShAntiAlias = 1.0f;
	float flShDetail = 0.5f;
	float flShHalo = 0.8f;
	float flShNoise = 0.5f;

	// Adaptive Brightness: consumed by cs_effects_measure.comp (the
	// measure/adapt pass, which runs whenever the pre-pass runs -- but the
	// pre-pass itself stops when AnyEnabled() below is false, so the 1x1
	// history is reset rather than kept warm across a gap; see
	// rendervulkan.cpp's s_bEffectsPassRanLastTime) and by
	// cs_effects_layer0.comp (the visible gain, gated on the switch).
	bool  bAdaptiveBrightness = false;
	bool  bAbDynamic = false;            // Dynamic mode (effects_curve.h) vs Whole image
	float flAbTarget = 0.5f;
	float flAbUpSpeed = 1.0f;
	float flAbDownSpeed = 1.0f;
	float flAbMinGain = 0.5f;
	float flAbMaxGain = 2.0f;
	float flAbStrength = 1.0f;
	// Local adaptation (2026-09-07): 0 = one curve for the whole frame (the
	// original behaviour, bit-for-bit), 1 = each pixel's curve fitted to its
	// own neighbourhood from cs_effects_measure.comp's 16x16 map. Dynamic
	// mode only. See superdoc/features/shader-effects.md.
	float flAbLocal = 0.0f;

	// Adaptive Gamma (NEW 2026-09-08, ConfigSchema.h's
	// ReshadeAdaptiveGammaSettings): the same measured statistics, one
	// exponent, no gain and no shoulder -- src/shaders/effects_curve.h's
	// ag_* block. Mutually exclusive with Adaptive Brightness: the panel's
	// setters make turning either one on turn the other off, and
	// EffectsPushData_t drops this effect if a hand-edited config asks for
	// both. See superdoc/features/shader-effects.md.
	bool  bAdaptiveGamma = false;
	float flAgTarget = 0.5f;
	float flAgMaxLift = 4.0f;
	float flAgMaxDarken = 1.5f;
	float flAgStrength = 1.0f;
	// This effect's OWN adaptation speeds (2026-09-09). The measure pass
	// runs one EMA whose two time constants used to come unconditionally
	// from flAbUpSpeed/flAbDownSpeed above -- so Adaptive Gamma adapted at
	// a rate set by the effect it is mutually exclusive with. Because they
	// cannot both be on, EffectsPushData_t simply hands the shader
	// whichever active effect's pair applies; there is no second EMA.
	float flAgUpSpeed = 1.0f;
	float flAgDownSpeed = 1.0f;
	float flAgLocal = 0.0f;

	// Dark floor (NEW 2026-09-14; split into a per-effect field the SAME
	// day, the user's follow-up: "Make the 'Leave dark scenes alone' part
	// individual settings for both Adaptive Gamma and Adaptive Brightness"
	// -- see ConfigSchema.h's ReshadeAdaptiveBrightnessSettings::dark_floor
	// / ReshadeAdaptiveGammaSettings::dark_floor). Two independent fields
	// here too, so a config edit to one never silently moves the other's;
	// EffectsPushData_t (rendervulkan.cpp) is the one place that resolves
	// "whichever effect is running" into the shader's single shared
	// uniform. 0.0..1.0 each, 0 = off. See src/shaders/effects_curve.h's
	// DARK FLOOR block for the formula and superdoc/features/shader-effects.md
	// for the measured default.
	float flAbDarkFloor = 0.03f;
	float flAgDarkFloor = 0.03f;

	// Bloom (NEW 2026-09-08, ConfigSchema.h's ReshadeBloomSettings): a glow
	// around bright areas, for the look rather than for clarity. The only
	// SPATIAL effect in the pre-pass -- when it is on, vulkan_composite()
	// records three extra dispatches (bright pass + downsample, then a
	// separable Gaussian) over a pair of eighth-resolution scratch textures
	// before the per-pixel pass screens the result back on. It reads none of
	// the measure pass's statistics, so it moves AnyEnabled() and NOT
	// NeedsStatistics() below. See superdoc/features/shader-effects.md.
	bool  bBloom = false;
	float flBloomThreshold = 0.75f;   // 0..1, where a pixel starts to glow
	float flBloomIntensity = 0.8f;    // 0..2, how bright the glow is
	float flBloomRadius = 0.5f;       // 0..1 -> effects_curve.h's bloom_sigma()

	// Adaptive Brightness V2 (NEW 2026-09-14, ConfigSchema.h's
	// ReshadeAdaptiveBrightnessV2Settings): a NEW, ADDITIVE effect -- the
	// user, verbatim: "Call it 'Adaptive brightness V2' in the GUI.
	// Implement it fully ... DO NOT REMOVE THE ORIGINAL!". Mutually
	// exclusive with BOTH bAdaptiveBrightness and bAdaptiveGamma above
	// (PanelShaders.cpp's three-way exclusion); see
	// src/shaders/effects_curve.h's "ADAPTIVE BRIGHTNESS V2" block for the
	// whole operator and superdoc/planning/adaptive-brightness-v2-plan.md
	// for the design.
	bool  bAdaptiveV2 = false;
	bool  bV2Scene = true;       // Adaptation: Off (static only) vs Scene (adapts)
	bool  bV2Knee = false;       // Shape: toe (default) vs knee
	float flV2Lift = 0.5f;       // 0..1 -> the static floor, g_static
	float flV2Target = 0.35f;    // 0.1..0.9, the content anchor's target
	float flV2MaxLift = 4.0f;    // 1..8, the toe/knee's slope cap S
	float flV2Detail = 1.0f;     // 0..2 (Stage 2), scales the Weber-preserving secant
	float flV2Scale = 1.5f;      // 0.5..4 (Stage 2), % of frame height -> the guided filter's radius
	float flV2AdaptSpeed = 0.5f; // 0.1..5.0 seconds; this row's own single time constant
	// 0..1 (Stage 3, NEW 2026-09-14) -- the silhouette band's gain. 0 skips
	// the fine guided-filter pair outright (update_effects_v2_fine_images(),
	// rendervulkan.cpp), so "off" costs nothing extra.
	float flV2Clarity = 0.0f;
	// DARKENING (NEW 2026-09-14, ConfigSchema.h's max_darken/darken): the
	// mirror of flV2MaxLift/flV2Lift above. 1.0 / 0.0 are each independently
	// "off" -- effects_curve.h's abv2_toe_dark() and abv2_curve2() both
	// degenerate to an exact identity/no-op at either default, which is
	// what makes the lift half byte-identical to before this feature.
	float flV2MaxDarken = 1.0f;  // 1..4, the darkening mirror of Max lift's slope cap S
	float flV2Darken = 0.0f;     // 0..1, the darkening mirror of the static Lift floor

	// Preview (split screen) (NEW 2026-09-14, ConfigSchema.h's
	// ReshadeSettings::preview_split): the user's own testing aid -- "It
	// should only apply the shader to the right half of the screen ... so
	// you can judge what an effect really does". A display-only override:
	// cs_effects_layer0.comp's final store overwrites the left half with
	// the raw input texel after every effect above has already run on the
	// WHOLE frame, so turning this on never changes what any adaptive
	// effect measures or adapts to. Deliberately NOT in AnyEnabled() below
	// -- this switch must never be what makes the pre-pass run: with every
	// other effect off there is nothing to preview, and the split must show
	// raw|raw at zero cost rather than force a dispatch on its own.
	bool bPreviewSplit = false;

	// True when some effect needs the measure pass's statistics, i.e. when
	// the history texture has to be kept alive and the measure dispatch
	// recorded. The three adaptive effects read it (V2 only in Scene mode --
	// Off is a purely static curve with nothing to measure); the other five
	// do not -- Bloom included, deliberately: its bright pass gates on the
	// pixel's own luma against a fixed threshold, never on the frame's
	// statistics, so it neither needs the history warm nor has any reason to
	// keep the measure dispatch alive.
	bool NeedsStatistics() const
	{
		return bAdaptiveBrightness || bAdaptiveGamma || ( bAdaptiveV2 && bV2Scene );
	}

	// "Shaders" is off (2026-12-25): nothing of the page runs, the user's own ReShade file
	// included. The panel clears every flag above with it, so only that file has to ask.
	bool bAllOff = false;

	bool AnyEnabled() const
	{
		return bShadowLift || bSaturation || bVibrancy || bColorBoost || bPreSharpen || bSharpener || bBloom
			|| bAdaptiveBrightness || bAdaptiveGamma || bAdaptiveV2;
	}
	// How many (the delay profiler's "for 2 effects").
	uint32_t CountEnabled() const { return (uint32_t)std::popcount( Bits() ); }
	// Which are on, in delayprofile::Fx's order.
	uint32_t Bits() const
	{
		uint32_t u = 0, i = 0;
		for ( bool b : { bSaturation, bVibrancy, bColorBoost, bShadowLift, bPreSharpen, bSharpener, bBloom, bAdaptiveBrightness, bAdaptiveGamma, bAdaptiveV2 } )
			u |= uint32_t( b ) << i++;
		return u;
	}
};
extern NativeEffectsState_t g_nativeEffects;

// True when the native pre-pass would run this frame (some bundled effect is
// on). The backends OR this into their bNeedsFullComposite alongside
// vulkan_user_effect_active(), or direct scanout would silently skip it.
bool vulkan_native_effects_active();
// The same for the user's own ReShade file: one is loaded and "Shaders" is on.
bool vulkan_user_effect_active();

// ---- The Inspector's Adaptive Brightness before/after preview -----------
//
// One downscaled, GRADED copy of the base layer -- exactly the image
// cs_effects_layer0.comp's Adaptive Brightness block receives -- captured on
// demand together with the statistics cs_effects_measure.comp measured for
// that same frame. The settings overlay re-runs effects_curve.h over it on
// the CPU to paint the strip's "after" half, so dragging a slider re-grades a
// frozen frame instead of waiting for the game to show the difference. See
// superdoc/features/shader-effects.md and src/Overlay/EffectPreview.cpp.
//
// NOTHING HERE WRITES INTO THE COMPOSITING PATH: the capture is one extra
// dispatch into a private texture plus two copies out of it. Layer 0, the
// history and the effects output are read, never modified.
static constexpr uint32_t kAbPreviewWidth  = 256;   // == effects_common.h's AB_PREVIEW_W
static constexpr uint32_t kAbPreviewHeight = 144;   // == effects_common.h's AB_PREVIEW_H
static constexpr uint32_t kAbPreviewLocalGrid = 16; // == effects_common.h's AB_LOCAL_GRID

struct AbPreviewFrame_t
{
	// 0 while nothing has ever been captured; bumped once per completed
	// capture, so a consumer can tell "the same frame again" from "a new one".
	uint64_t ulGeneration = 0;
	// AB_PREVIEW_W x AB_PREVIEW_H, tightly packed, 3 bytes per pixel, top
	// row first -- ENCODED (gamma) values, the space the pre-pass works in.
	uint8_t  rgb[ kAbPreviewWidth * kAbPreviewHeight * 3 ] = {};
	// The SMOOTHED statistics the frame was actually graded with, straight
	// out of the history texture (effects_common.h's HISTORY_* row 0).
	float    flMean = 0.0f, flP2 = 0.0f, flP50 = 0.0f, flP98 = 0.0f;
	// Local adaptation's smoothed 16x16 map, row-major.
	float    flLocal[ kAbPreviewLocalGrid * kAbPreviewLocalGrid ] = {};
};

// Ask the next eligible composite to capture. Cheap and idempotent: an
// already-armed request is not duplicated, and a request that can never be
// served (no effect on, HDR/YCbCr content) simply never produces a frame,
// which the overlay renders as its placeholder. Callable from any thread.
void vulkan_effects_preview_request();
// Copy the newest capture out, if it is newer than ulHaveGeneration. Returns
// false (leaving *pOut alone) when there is nothing newer. Any thread.
bool vulkan_effects_preview_fetch( AbPreviewFrame_t *pOut, uint64_t ulHaveGeneration );

// ---- The running game as a picture in the menu (Overlay/LiveView.h) ---------
// One copy of a part of the game's frame as 8-bit sRGB into pDst (storage, at least uW x uH),
// each output pixel the mean of the flStepX x flStepY game pixels under it. HDR and video
// formats are converted to SDR. Recorded into the composite that is running anyway.
struct LiveCopy_t
{
	float    flX = 0.0f, flY = 0.0f;            // the part's top-left corner, game pixels
	float    flStepX = 1.0f, flStepY = 1.0f;    // game pixels per output pixel
	uint32_t uW = 0, uH = 0;                    // the output
};
bool vulkan_live_copy( CVulkanCmdBuffer *pCmd, const gamescope::Rc<CVulkanTexture> &pSrc, GamescopeAppTextureColorspace eColorspace,
	const gamescope::Rc<CVulkanTexture> &pDst, const LiveCopy_t &copy );

std::optional<uint64_t> vulkan_composite( const struct FrameInfo_t *frameInfo, gamescope::Rc<CVulkanTexture> pScreenshotTexture, bool partial, gamescope::Rc<CVulkanTexture> pOutputOverride = nullptr, bool increment = true, std::unique_ptr<CVulkanCmdBuffer> pInCommandBuffer = nullptr );
void vulkan_wait( uint64_t ulSeqNo, bool bReset );

// DIAGNOSTIC (Frame generation status line, "paint split"): where a paint's time goes.
// Per paint: cpu = wake to the composite's submit; exec = GPU execution of the
// frame generation command buffer plus the composite's (timestamp pairs); wait =
// first submit to GPU-finished minus exec, i.e. queue delay. Two buckets: paints that
// consumed a new real frame ("pair") and the rest. See rendervulkan.cpp.
struct PaintSplitAgg_t
{
	uint32_t n = 0, miss = 0;
	double cpuSum = 0, execSum = 0, waitSum = 0;   // ms
	float cpuMax = 0, execMax = 0, waitMax = 0;    // ms
};
struct PaintSplitStats_t { PaintSplitAgg_t pair, other; };
void vulkan_paint_split_begin( CVulkanCmdBuffer *pCmd );   // frame generation's command buffer, first
void vulkan_paint_split_end( CVulkanCmdBuffer *pCmd );     // ... and just before its submit
void vulkan_paint_split_mark_pair();                       // this paint consumed a new real frame
void vulkan_paint_split_take( PaintSplitStats_t *pOut );   // copy and reset the aggregate
// After Present(): the paint the last timed composite was made in, for the delay profiler. bMenu: the
// menu is in it, which took flMenuCpu ms before the composite; bPlayDrawn: FrameInfo_t's.
void vulkan_paint_split_painted( uint64_t ulStart, uint64_t ulEnd, bool bMenu, double flMenuCpu, bool bPlayDrawn );
// Launch-time warm-up for the overlay layers -- called once from
// SettingsOverlay.cpp's launch block. Synchronously compiles the final-pass
// composite pipeline vulkan_composite() would select for *pFrameInfo with
// 1..nExtraLayers extra screen-size sRGB layers pushed on top: exactly the key
// the first toast (Notifications::AddLayer()), the Shell, or both add when they
// first appear over the running game. Pushes onto a copy; *pFrameInfo is not
// modified. See the definition for why compileAllPipelines()' background pass
// never covers these keys.
void vulkan_warm_overlay_composite_pipelines( const struct FrameInfo_t *pFrameInfo, uint32_t nExtraLayers );

// Whether this frame could be blurred without compiling anything first. If not, that starts in the background.
bool vulkan_blur_ready( const struct FrameInfo_t *pFrameInfo );

// At the end of a thread that compiled pipelines: the compiler works in tens of MB, which the C
// library would keep for that thread's arena for ever.
void vulkan_free_compiler_memory();
bool vulkan_select_free_output_image();
gamescope::Rc<CVulkanTexture> vulkan_get_last_output_image( bool partial, bool defer );
gamescope::Rc<CVulkanTexture> vulkan_acquire_screenshot_texture(uint32_t width, uint32_t height, bool exportable, uint32_t drmFormat, EStreamColorspace colorspace = k_EStreamColorspace_Unknown);
gamescope::Rc<CVulkanTexture> vulkan_acquire_capture_texture(uint32_t width, uint32_t height, bool exportable, uint32_t drmFormat, EStreamColorspace colorspace = k_EStreamColorspace_Unknown);
uint32_t vulkan_get_rgb10_capture_format( void );

void vulkan_present_to_window( void );

void vulkan_garbage_collect( void );
bool vulkan_remake_swapchain( void );
bool vulkan_remake_output_images( void );
bool acquire_next_image( void );

bool vulkan_primary_dev_id(dev_t *id);
bool vulkan_supports_modifiers(void);

gamescope::Rc<CVulkanTexture> vulkan_create_1d_lut(uint32_t size);
gamescope::Rc<CVulkanTexture> vulkan_create_3d_lut(uint32_t width, uint32_t height, uint32_t depth);
void vulkan_update_luts(const gamescope::Rc<CVulkanTexture>& lut1d, const gamescope::Rc<CVulkanTexture>& lut3d, void* lut1d_data, void* lut3d_data);

gamescope::Rc<CVulkanTexture> vulkan_get_hacky_blank_texture();

std::optional<uint64_t> vulkan_screenshot( const struct FrameInfo_t *frameInfo, gamescope::Rc<CVulkanTexture> pScreenshotTexture, gamescope::Rc<CVulkanTexture> pYUVOutTexture );

struct wlr_renderer *vulkan_renderer_create( void );

using mat3x4 = std::array<std::array<float, 4>, 3>;

#include "color_helpers_impl.h"

struct gamescope_color_mgmt_t
{
	bool enabled;
	uint32_t externalDirtyCtr;
	nightmode_t nightmode;
	float sdrGamutWideness = -1; // user property to widen gamut
	float flInternalDisplayBrightness = 500.f;
	float flSDROnHDRBrightness = 203.f;
	float flHDRInputGain = 1.f;
	float flSDRInputGain = 1.f;

	// HDR Display Metadata Override & Tonemapping
	ETonemapOperator hdrTonemapOperator = ETonemapOperator_None;
	tonemap_info_t hdrTonemapDisplayMetadata = { 0 };
	tonemap_info_t hdrTonemapSourceMetadata = { 0 };

	// the native colorimetry capabilities of the display
	displaycolorimetry_t displayColorimetry;
	EOTF displayEOTF;

	// the output encoding colorimetry
	// ie. for HDR displays we send an explicit 2020 colorimetry packet.
	// on SDR displays this is the same as displayColorimetry.
	displaycolorimetry_t outputEncodingColorimetry;
	EOTF outputEncodingEOTF;

	// If non-zero, use this as the emulated "virtual" white point for the output
	glm::vec2 outputVirtualWhite = { 0.f, 0.f };
	EChromaticAdaptationMethod chromaticAdaptationMode = k_EChromaticAdapatationMethod_Bradford;

	std::shared_ptr<gamescope::BackendBlob> appHDRMetadata;

	bool operator == (const gamescope_color_mgmt_t&) const = default;
	bool operator != (const gamescope_color_mgmt_t&) const = default;
};

//namespace members from "color_helpers_impl.h":
using rendervulkan::s_nLutEdgeSize3d;
using rendervulkan::s_nLutSize1d;

struct gamescope_color_mgmt_luts
{
	bool bHasLut3D = false;
	bool bHasLut1D = false;
	uint16_t lut3d[s_nLutEdgeSize3d*s_nLutEdgeSize3d*s_nLutEdgeSize3d*4];
	uint16_t lut1d[s_nLutSize1d*4];

	gamescope::Rc<CVulkanTexture> vk_lut3d;
	gamescope::Rc<CVulkanTexture> vk_lut1d;

	bool HasLuts() const
	{
		return bHasLut3D && bHasLut1D;
	}

	void shutdown()
	{
		bHasLut1D = false;
		bHasLut3D = false;
		vk_lut1d = nullptr;
		vk_lut3d = nullptr;
	}

	void reset()
	{
		bHasLut1D = false;
		bHasLut3D = false;
	}
};

struct gamescope_color_mgmt_tracker_t
{
	gamescope_color_mgmt_t pending{};
	gamescope_color_mgmt_t current{};
	uint32_t serial{};
};

extern gamescope_color_mgmt_tracker_t g_ColorMgmt;
extern gamescope_color_mgmt_luts g_ColorMgmtLuts[ EOTF_Count ];

struct VulkanOutput_t
{
	VkSurfaceKHR surface;
	VkSurfaceCapabilitiesKHR surfaceCaps;
	std::vector< VkSurfaceFormatKHR > surfaceFormats;
	std::vector< VkPresentModeKHR > presentModes;


	std::shared_ptr<gamescope::BackendBlob> swapchainHDRMetadata;
	VkSwapchainKHR swapChain;
	VkFence acquireFence;

	uint32_t nOutImage; // swapchain index in nested mode, or ping/pong between two RTs
	std::vector<gamescope::OwningRc<CVulkanTexture>> outputImages;
	std::vector<gamescope::OwningRc<CVulkanTexture>> outputImagesPartialOverlay;
	gamescope::OwningRc<CVulkanTexture> temporaryHackyBlankImage;

	uint32_t uOutputFormat = DRM_FORMAT_INVALID;
	uint32_t uOutputFormatOverlay = DRM_FORMAT_INVALID;

	std::array<gamescope::OwningRc<CVulkanTexture>, 2> pScreenshotTextures;
	std::array<gamescope::OwningRc<CVulkanTexture>, 2> pCaptureTextures;

	// NIS and FSR
	gamescope::OwningRc<CVulkanTexture> tmpOutput;
	// The wide blur's pair, a quarter of the output's width and height (blur.h). Only while the menu is open.
	gamescope::OwningRc<CVulkanTexture> blurA;
	gamescope::OwningRc<CVulkanTexture> blurB;
	// cs_downscale.comp's output: layer 0 area-averaged down to the output
	// size ahead of FSR/NIS. Only allocated once a downscale happens.
	gamescope::OwningRc<CVulkanTexture> downscaleOutput;

	// Native layer-0 effects pre-pass output (cs_effects_layer0.comp), pooled
	// at the base layer's source size like tmpOutput -- see
	// update_effects_image() in rendervulkan.cpp.
	gamescope::OwningRc<CVulkanTexture> effectsOutput;

	// Adaptive Brightness's persistent adapted-luminance history
	// (cs_effects_measure.comp writes it, cs_effects_layer0.comp reads it).
	// kEffectsHistoryWidth x kEffectsHistoryHeight texels: ROW 0 is the eight
	// statistics -- mean, p2, p50, p98, then the same four unsmoothed for the
	// effects_ab_log readback -- and rows 1..16 are Local adaptation's 16x16
	// map of smoothed local mean luminances. Each texel is one float packed
	// into RGBA8, see effects_common.h's history_pack().
	// Created once by update_effects_history() and kept for
	// the life of the output; its contents are the effect's cross-frame
	// state, so it is never re-created on a resolution change.
	gamescope::OwningRc<CVulkanTexture> effectsHistory;
	// The same two for the menu's picture without one effect (record_menu_effects()); the output only
	// lives while such a picture is asked for.
	gamescope::OwningRc<CVulkanTexture> effectsMenuOutput, effectsMenuHistory;
	// The last passes as they would be without the menu, drawn to be timed; only while it is open.
	gamescope::OwningRc<CVulkanTexture> playScaled, playOutput;
	// Host-mappable staging for the `effects_ab_log` debug readback: a copy
	// of the history, and one probe pixel of effectsOutput. Created on the
	// first logged frame, kept; only touched while a log is armed.
	gamescope::OwningRc<CVulkanTexture> effectsDebugHistory;
	gamescope::OwningRc<CVulkanTexture> effectsDebugPixel;

	// Bloom's glow buffers (2026-09-08): a ping-pong pair at 1/8 of the base
	// layer's size in each axis. cs_effects_bloom_down.comp writes A, the
	// horizontal blur A -> B, the vertical blur B -> A, and
	// cs_effects_layer0.comp samples A. Pure scratch -- every texel is
	// rewritten each frame Bloom runs, so nothing here is cross-frame state
	// and neither needs the discard-safety contract effectsHistory does.
	// Created by update_effects_bloom_images() and re-created only when the
	// base layer's source size changes; freed by nothing, exactly like
	// tmpOutput and effectsOutput.
	gamescope::OwningRc<CVulkanTexture> effectsBloomA;
	gamescope::OwningRc<CVulkanTexture> effectsBloomB;

	// The Sharpener's edge buffer (2026-12-24), at the base layer's size:
	// anti-aliased luma plus how to blend the pixel (cs_effects_sharp_edges.comp
	// writes it, cs_effects_layer0.comp reads it). Scratch, pooled as above.
	gamescope::OwningRc<CVulkanTexture> effectsSharp;

	// Adaptive Brightness V2's guided-filter ping-pong pair (NEW
	// 2026-09-14), at 1/4 of the base layer's size in each axis: the down
	// pass writes A (Y4, its R lane), box1 writes B (a, b), box2 writes A
	// again (a-bar, b-bar) -- cs_effects_layer0.comp's v2_coef_sample()
	// then reads A. Pure scratch, same pooling and discard-safety story as
	// effectsBloomA/B just above.
	gamescope::OwningRc<CVulkanTexture> effectsV2A;
	gamescope::OwningRc<CVulkanTexture> effectsV2B;

	// Adaptive Brightness V2's Stage 3 Clarity (NEW 2026-09-14): a SECOND
	// ping-pong pair, same size as effectsV2A/B above, holding the FINER
	// guided-filter coefficients (radius r2 = r/4) -- plan section 4.9's
	// "second guided coefficient pair". Allocated only while Clarity > 0
	// (update_effects_v2_fine_images()); v2_coef_sample_fine() then reads
	// FineA bilinearly, exactly as v2_coef_sample() reads A.
	gamescope::OwningRc<CVulkanTexture> effectsV2FineA;
	gamescope::OwningRc<CVulkanTexture> effectsV2FineB;

	// The zoom's own texture (FrameInfo_t::Zoom_t): the projection at its
	// on-screen size, ABGR8888, rewritten every zoomed frame by cs_zoom.comp
	// and pushed as layer 1. Pooled like the effects buffers: re-created
	// only when the projection's size changes.
	gamescope::OwningRc<CVulkanTexture> zoomOutput;

	// The settings Inspector's Adaptive Brightness before/after strip
	// (cs_effects_preview.comp, src/Overlay/EffectPreview.cpp). The storage
	// target the preview pass writes, plus host-mappable staging for it and
	// for the history it was captured alongside. All three are created on
	// the first armed capture and kept -- they are 147 KB and 1 KB, and the
	// alternative is re-creating them every time the Inspector is opened.
	gamescope::OwningRc<CVulkanTexture> effectsPreview;
	gamescope::OwningRc<CVulkanTexture> effectsPreviewStaging;
	gamescope::OwningRc<CVulkanTexture> effectsPreviewHistory;

	// NIS
	gamescope::OwningRc<CVulkanTexture> nisScalerImage;
	gamescope::OwningRc<CVulkanTexture> nisUsmImage;

	// GPU timestamp pair around the whole effects pre-pass (NEW 2026-09-14,
	// adaptive-brightness-v2-plan.md Stage 0). FOUR queries, not two: a
	// double-buffered pair of pairs, so the query pair the CPU reads back
	// (last frame's) is never the one the GPU is concurrently resetting and
	// rewriting (this frame's) -- see effects_gpu_timer_collect() in
	// rendervulkan.cpp for why that matters without VK_EXT_host_query_reset.
	// VK_NULL_HANDLE when unsupported (no timestampComputeAndGraphics, no
	// valid bits on the compute queue family, or creation failed) or not yet
	// created; nothing here is destroyed early -- same "freed by nothing"
	// pooling story as effectsOutput/effectsBloomA above.
	VkQueryPool effectsTimerPool = VK_NULL_HANDLE;
};


enum ShaderType {
	SHADER_TYPE_BLIT = 0,
	SHADER_TYPE_BLUR,
	SHADER_TYPE_BLUR_COND,
	SHADER_TYPE_BLUR_FIRST_PASS,
	SHADER_TYPE_BLUR_SMALL, // cs_blur_small.comp: the wide blur's two passes at a quarter of the size
	SHADER_TYPE_EASU,
	SHADER_TYPE_RCAS,
	SHADER_TYPE_NIS,
	SHADER_TYPE_DOWNSCALE, // cs_downscale.comp: the area average ahead of FSR/NIS when downscaling
	SHADER_TYPE_RGB_TO_NV12,
	SHADER_TYPE_EFFECTS_LAYER0, // cs_effects_layer0.comp: the bundled Shaders-area effects, pre-scale, on layer 0
	SHADER_TYPE_EFFECTS_MEASURE, // cs_effects_measure.comp: Adaptive Brightness's one-workgroup measure/adapt pass
	SHADER_TYPE_EFFECTS_PREVIEW, // cs_effects_preview.comp: one downscaled graded copy for the Inspector's before/after strip
	SHADER_TYPE_EFFECTS_BLOOM_DOWN,  // cs_effects_bloom_down.comp: Bloom's bright pass + 8x downsample
	SHADER_TYPE_EFFECTS_BLOOM_BLURH, // cs_effects_bloom_blurh.comp: Bloom's separable Gaussian, horizontal
	SHADER_TYPE_EFFECTS_BLOOM_BLURV, // cs_effects_bloom_blurv.comp: ... and vertical
	SHADER_TYPE_EFFECTS_SHARP_EDGES, // cs_effects_sharp_edges.comp: the Sharpener's stair-step search
	SHADER_TYPE_ZOOM,                // cs_zoom.comp: the zoom's magnified, shaped, outlined copy of the base layer
	SHADER_TYPE_EFFECTS_V2_DOWN, // cs_effects_v2_down.comp: Adaptive Brightness V2's quarter-res luma down pass
	SHADER_TYPE_EFFECTS_V2_BOX1, // cs_effects_v2_box1.comp: ... the guided filter's first box (mean/corr -> a, b)
	SHADER_TYPE_EFFECTS_V2_BOX2, // cs_effects_v2_box2.comp: ... and its second (smoothing a, b)
	// Stage 3 Clarity (NEW 2026-09-14): the SAME two passes, at u_v2RadiusFine
	// instead of u_v2Radius, into the effectsV2Fine* pair -- see
	// cs_effects_v2_box1_fine.comp / cs_effects_v2_box2_fine.comp.
	SHADER_TYPE_EFFECTS_V2_BOX1_FINE,
	SHADER_TYPE_EFFECTS_V2_BOX2_FINE,
	SHADER_TYPE_FG_COPY, // cs_fg_copy.comp: the frame generation host's ring copy of the game's frame (src/FrameGen/FrameGenHost.cpp)
	SHADER_TYPE_FG_COPY_RGB10, // ... the same source compiled with a rgb10_a2 `dst` (10-bit games)
	SHADER_TYPE_FG_COPY_F16,   // ... and with an rgba16f `dst` (fp16 / scRGB games)
	SHADER_TYPE_FG_CROP, // cs_fg_crop.comp: a small 8-bit copy of a part of the game's frame, for the menu's live picture
	SHADER_TYPE_FG_STALE_PROBE, // cs_fg_stale_probe.comp: frame generation's stale real-frame probe (FrameGen/StaleFrame.h)

	SHADER_TYPE_COUNT
};

extern VulkanOutput_t g_output;

struct SamplerState
{
	bool bNearest : 1;
	bool bUnnormalized : 1;

	SamplerState( void )
	{
		bNearest = false;
		bUnnormalized = false;
	}

	bool operator==( const SamplerState& other ) const
	{
		return this->bNearest == other.bNearest
			&& this->bUnnormalized == other.bUnnormalized;
	}
};

namespace std
{
	template <>
	struct hash<SamplerState>
	{
		size_t operator()( const SamplerState& k ) const
		{
			return k.bNearest | (k.bUnnormalized << 1);
		}
	};
}

struct PipelineInfo_t
{
	ShaderType shaderType;

	uint32_t layerCount;
	uint32_t ycbcrMask;
	uint32_t blurLayerCount;

	uint32_t compositeDebug;

	uint32_t colorspaceMask;
	uint32_t outputEOTF;
	bool itmEnable;

	bool operator==(const PipelineInfo_t& o) const {
		return
		shaderType == o.shaderType &&
		layerCount == o.layerCount &&
		ycbcrMask == o.ycbcrMask &&
		blurLayerCount == o.blurLayerCount &&
		compositeDebug == o.compositeDebug &&
		colorspaceMask == o.colorspaceMask &&
		outputEOTF == o.outputEOTF &&
		itmEnable == o.itmEnable;
	}
};


static inline uint32_t hash_combine(uint32_t old_hash, uint32_t new_hash) {
    return old_hash ^ (new_hash + 0x9e3779b9 + (old_hash << 6) + (old_hash >> 2));
}

namespace std
{
	template <>
	struct hash<PipelineInfo_t>
	{
		size_t operator()( const PipelineInfo_t& k ) const
		{
			uint32_t hash = k.shaderType;
			hash = hash_combine(hash, k.layerCount);
			hash = hash_combine(hash, k.ycbcrMask);
			hash = hash_combine(hash, k.blurLayerCount);
			hash = hash_combine(hash, k.compositeDebug);
			hash = hash_combine(hash, k.colorspaceMask);
			hash = hash_combine(hash, k.outputEOTF);
			hash = hash_combine(hash, k.itmEnable);
			return hash;
		}
	};
}

static inline uint32_t div_roundup(uint32_t x, uint32_t y)
{
	return (x + (y - 1)) / y;
}

#define VULKAN_INSTANCE_FUNCTIONS \
	VK_FUNC(CreateDevice) \
	VK_FUNC(EnumerateDeviceExtensionProperties) \
	VK_FUNC(EnumeratePhysicalDevices) \
	VK_FUNC(GetDeviceProcAddr) \
	VK_FUNC(GetPhysicalDeviceFeatures2) \
	VK_FUNC(GetPhysicalDeviceFormatProperties) \
	VK_FUNC(GetPhysicalDeviceFormatProperties2) \
	VK_FUNC(GetPhysicalDeviceImageFormatProperties2) \
	VK_FUNC(GetPhysicalDeviceMemoryProperties) \
	VK_FUNC(GetPhysicalDeviceQueueFamilyProperties) \
	VK_FUNC(GetPhysicalDeviceProperties) \
	VK_FUNC(GetPhysicalDeviceProperties2) \
	VK_FUNC(GetPhysicalDeviceSurfaceCapabilitiesKHR) \
	VK_FUNC(GetPhysicalDeviceSurfaceFormatsKHR) \
	VK_FUNC(GetPhysicalDeviceSurfacePresentModesKHR) \
	VK_FUNC(GetPhysicalDeviceSurfaceSupportKHR)

#define VULKAN_DEVICE_FUNCTIONS \
	VK_FUNC(AcquireNextImageKHR) \
	VK_FUNC(AllocateCommandBuffers) \
	VK_FUNC(AllocateDescriptorSets) \
	VK_FUNC(AllocateMemory) \
	VK_FUNC(BeginCommandBuffer) \
	VK_FUNC(BindBufferMemory) \
	VK_FUNC(BindImageMemory) \
	VK_FUNC(CmdBeginRendering) \
	VK_FUNC(CmdBindDescriptorSets) \
	VK_FUNC(CmdBindPipeline) \
	VK_FUNC(CmdClearColorImage) \
	VK_FUNC(CmdCopyBufferToImage) \
	VK_FUNC(CmdCopyImage) \
	VK_FUNC(CmdDispatch) \
	VK_FUNC(CmdDraw) \
	VK_FUNC(CmdEndRendering) \
	VK_FUNC(CmdPipelineBarrier) \
	VK_FUNC(CmdPushConstants) \
	VK_FUNC(CreateBuffer) \
	VK_FUNC(CreateCommandPool) \
	VK_FUNC(CreateComputePipelines) \
	VK_FUNC(CreateDescriptorPool) \
	VK_FUNC(CreateDescriptorSetLayout) \
	VK_FUNC(CreateFence) \
	VK_FUNC(CreateGraphicsPipelines) \
	VK_FUNC(CreateImage) \
	VK_FUNC(CreateImageView) \
	VK_FUNC(CreatePipelineLayout) \
	VK_FUNC(CreateSampler) \
	VK_FUNC(CreateSamplerYcbcrConversion) \
	VK_FUNC(CreateSemaphore) \
	VK_FUNC(GetSemaphoreFdKHR) \
	VK_FUNC(ImportSemaphoreFdKHR) \
	VK_FUNC(CreateShaderModule) \
	VK_FUNC(DestroyShaderModule) \
	VK_FUNC(CreateSwapchainKHR) \
	VK_FUNC(DestroyBuffer) \
	VK_FUNC(DestroyDescriptorPool) \
	VK_FUNC(DestroyDescriptorSetLayout) \
	VK_FUNC(DestroyImage) \
	VK_FUNC(DestroyImageView) \
	VK_FUNC(DestroyPipeline) \
	VK_FUNC(DestroySemaphore) \
	VK_FUNC(DestroyPipelineLayout) \
	VK_FUNC(DestroySampler) \
	VK_FUNC(DestroySwapchainKHR) \
	VK_FUNC(EndCommandBuffer) \
	VK_FUNC(CreateQueryPool) \
	VK_FUNC(DestroyQueryPool) \
	VK_FUNC(CmdResetQueryPool) \
	VK_FUNC(CmdWriteTimestamp) \
	VK_FUNC(GetQueryPoolResults) \
	VK_FUNC(FreeCommandBuffers) \
	VK_FUNC(FreeDescriptorSets) \
	VK_FUNC(FreeMemory) \
	VK_FUNC(GetBufferMemoryRequirements) \
	VK_FUNC(GetDeviceQueue) \
	VK_FUNC(GetImageDrmFormatModifierPropertiesEXT) \
	VK_FUNC(GetImageMemoryRequirements) \
	VK_FUNC(GetImageSubresourceLayout) \
	VK_FUNC(GetMemoryFdKHR) \
	VK_FUNC(GetSemaphoreCounterValue) \
	VK_FUNC(GetSwapchainImagesKHR) \
	VK_FUNC(MapMemory) \
	VK_FUNC(QueuePresentKHR) \
	VK_FUNC(QueueSubmit) \
	VK_FUNC(QueueWaitIdle) \
	VK_FUNC(ResetCommandBuffer) \
	VK_FUNC(ResetFences) \
	VK_FUNC(UnmapMemory) \
	VK_FUNC(UpdateDescriptorSets) \
	VK_FUNC(WaitForFences) \
	VK_FUNC(WaitForPresentKHR) \
	VK_FUNC(WaitSemaphores) \
	VK_FUNC(SetHdrMetadataEXT)

template<typename T, typename U = T>
constexpr T align(T what, U to) {
return (what + to - 1) & ~(to - 1);
}

class CVulkanDevice;

struct VulkanTimelineSemaphore_t
{
	~VulkanTimelineSemaphore_t();

	CVulkanDevice *pDevice = nullptr;
	VkSemaphore pVkSemaphore = VK_NULL_HANDLE;

	int GetFd() const;
};

struct VulkanTimelinePoint_t
{
	std::shared_ptr<VulkanTimelineSemaphore_t> pTimelineSemaphore;
	uint64_t ulPoint;
};

class CVulkanDevice
{
public:
	bool BInit(VkInstance instance, VkSurfaceKHR surface);

	VkSampler sampler(SamplerState key);
	VkPipeline pipeline(ShaderType type, uint32_t layerCount = 1, uint32_t ycbcrMask = 0, uint32_t blur_layers = 0, uint32_t colorspace_mask = 0, uint32_t output_eotf = EOTF_Gamma22, bool itm_enable = false);
	int32_t findMemoryType( VkMemoryPropertyFlags properties, uint32_t requiredTypeBits );
	std::unique_ptr<CVulkanCmdBuffer> commandBuffer();
	// A command buffer allocated against the general (graphics+compute) queue/pool
	// instead of the compute-only queue commandBuffer() above uses. Callers own the
	// buffer directly (submitBeside(), not submit()) rather than handing it into
	// the compute-queue-only m_unusedCmdBufs/m_pendingCmdBufs freelist below, which
	// assumes every entry came from the same VkCommandPool/queue family.
	std::unique_ptr<CVulkanCmdBuffer> generalCommandBuffer();
	uint64_t submit( std::unique_ptr<CVulkanCmdBuffer> cmdBuf);
	uint64_t submitInternal( CVulkanCmdBuffer* cmdBuf );
	// Without a sequence number: nobody can wait() for it, it has signals of its own. For what is drawn
	// on the general queue beside the composites. `Why:` the numbers are the points of ONE timeline, and
	// the kernel counts a point as reached only when all that were submitted before it are. With a
	// number, every wait() for a composite also waited for the overlay's draw behind the game's work.
	void submitBeside( CVulkanCmdBuffer *pCmd ) { SubmitToQueue( pCmd, 0 ); }
	void wait(uint64_t sequence, bool reset = true);
	void waitIdle(bool reset = true);
	void garbageCollect();
	inline VkDescriptorSet descriptorSet()
	{
		VkDescriptorSet ret = m_descriptorSets[m_currentDescriptorSet];
		m_currentDescriptorSet = (m_currentDescriptorSet + 1) % m_descriptorSets.size();
		return ret;
	}

	std::shared_ptr<VulkanTimelineSemaphore_t> CreateTimelineSemaphore( uint64_t ulStartingPoint, bool bShared = false );
	std::shared_ptr<VulkanTimelineSemaphore_t> ImportTimelineSemaphore( gamescope::CTimeline *pTimeline );

	static const uint32_t upload_buffer_size = 1920 * 1080 * 4;

	inline VkDevice device() { return m_device; }
	inline VkPhysicalDevice physDev() {return m_physDev; }
	inline VkInstance instance() { return m_instance; }
	inline VkQueue queue() {return m_queue;}
	inline VkQueue generalQueue() {return m_generalQueue;}
	inline VkCommandPool commandPool() {return m_commandPool;}
	inline VkCommandPool generalCommandPool() {return m_generalCommandPool;}
	inline uint32_t queueFamily() {return m_queueFamily;}
	inline uint32_t generalQueueFamily() {return m_generalQueueFamily;}
	inline VkBuffer uploadBuffer() {return m_uploadBuffer;}
	inline VkPipelineLayout pipelineLayout() {return m_pipelineLayout;}
	inline int drmRenderFd() {return m_drmRendererFd;}
	inline bool supportsModifiers() {return m_bSupportsModifiers;}
	inline bool hasDrmPrimaryDevId() {return m_bHasDrmPrimaryDevId;}
	inline dev_t primaryDevId() {return m_drmPrimaryDevId;}
	inline bool supportsFp16() {return m_bSupportsFp16;}
	// shaderStorageImageExtendedFormats, enabled at device creation when the physical
	// device offers it: storage images of rgb10_a2 / r8 / rg8 / r16 / rg16 (frame
	// generation's 10-bit ring and copy shader; src/FrameGen/FrameGenHost.cpp).
	inline bool supportsStorageImageExtendedFormats() {return m_bSupportsStorageImageExtendedFormats;}
	inline std::vector<VkExtensionProperties>& supportedExtensions() {return m_supportedExts;}
	// GPU timestamps (NEW 2026-09-14, adaptive-brightness-v2-plan.md Stage
	// 0): true only when the device advertises timestampComputeAndGraphics
	// AND the queue family this device actually dispatches compute on has
	// nonzero timestampValidBits -- see selectPhysDev(). No-op everywhere
	// else in the codebase when false, per the plan's own "no-op if
	// unsupported" instruction.
	inline bool supportsTimestamps() {return m_bTimestampsSupported;}
	inline bool supportsGeneralTimestamps() {return m_bGeneralTimestamps;}   // on the general queue
	inline float timestampPeriodNs() {return m_flTimestampPeriodNs;}
	// The highest submission sequence number the GPU has finished (the timeline
	// semaphore's counter), read without waiting. A submission whose sequence
	// is <= this has retired. Used by the frame generation host to read GPU
	// timestamps only after they exist (src/FrameGen/FrameGenHost.cpp).
	uint64_t completedSeqNo();

	inline std::pair<void *, uint32_t> uploadBufferData(uint32_t size)
	{
		assert(size <= upload_buffer_size);

		m_uploadBufferOffset = align(m_uploadBufferOffset, 16);
		if (m_uploadBufferOffset + size > upload_buffer_size)
		{
			fprintf(stderr, "Exceeded uploadBufferData\n");
			waitIdle(false);
		}

		uint32_t uOffset = m_uploadBufferOffset;

		uint8_t *ptr = ((uint8_t*)m_uploadBufferData) + uOffset;
		m_uploadBufferOffset += size;
		return std::make_pair( ptr, uOffset );
	}

	#define VK_FUNC(x) PFN_vk##x x = nullptr;
	struct
	{
		VULKAN_INSTANCE_FUNCTIONS
		VULKAN_DEVICE_FUNCTIONS
	} vk;
	#undef VK_FUNC

	void resetCmdBuffers(uint64_t sequence);

protected:
	friend class CVulkanCmdBuffer;

	bool selectPhysDev(VkSurfaceKHR surface);
	bool createDevice();
	bool createLayouts();
	bool createPools();
	bool createShaders();
	bool createScratchResources();
	VkPipeline compilePipeline(uint32_t layerCount, uint32_t ycbcrMask, ShaderType type, uint32_t blur_layer_count, uint32_t composite_debug, uint32_t colorspace_mask, uint32_t output_eotf, bool itm_enable);
	void compileAllPipelines(std::stop_token st);
public:
	void compileLater( std::vector<PipelineInfo_t> keys );   // on a thread of its own; waits for the one before
	bool compiled( std::vector<PipelineInfo_t> keys );
	bool compilesLater() const { return m_bWarmRuns; }
protected:

	VkDevice m_device = nullptr;
	VkPhysicalDevice m_physDev = nullptr;
	VkInstance m_instance = nullptr;
	VkQueue m_queue = nullptr;
	VkQueue m_generalQueue = nullptr;
	VkSamplerYcbcrConversion m_ycbcrConversion = VK_NULL_HANDLE;
	VkSampler m_ycbcrSampler = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
	VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
	VkCommandPool m_commandPool = VK_NULL_HANDLE;
	VkCommandPool m_generalCommandPool = VK_NULL_HANDLE;

	uint32_t m_queueFamily = -1;
	uint32_t m_generalQueueFamily = -1;

	int m_drmRendererFd = -1;
	dev_t m_drmPrimaryDevId = 0;

	bool m_bSupportsFp16 = false;
	bool m_bSupportsStorageImageExtendedFormats = false;
	bool m_bHasDrmPrimaryDevId = false;
	bool m_bSupportsModifiers = false;
	bool m_bInitialized = false;

	// GPU timestamps (NEW 2026-09-14) -- see supportsTimestamps() above.
	bool  m_bTimestampsSupported = false, m_bGeneralTimestamps = false;
	float m_flTimestampPeriodNs = 0.0f;


	VkPhysicalDeviceMemoryProperties m_memoryProperties;

	std::unordered_map< SamplerState, VkSampler > m_samplerCache;
	std::array<VkShaderModule, SHADER_TYPE_COUNT> m_shaderModules;
	std::unordered_map<PipelineInfo_t, VkPipeline> m_pipelineMap;
	std::mutex m_pipelineMutex;

	static constexpr uint32_t k_uMaxConcurrentSubmits = 8;

	// currently just one set, no need to double buffer because we
	// vkQueueWaitIdle after each submit.
	// should be moved to the output if we are going to support multiple outputs
	// One per dispatch, reused in turn. One composite with effects, zoom and the menu's live
	// pictures can take more than 20, and several composites are under way at once.
	std::array<VkDescriptorSet, k_uMaxConcurrentSubmits * 8> m_descriptorSets;
	uint32_t m_currentDescriptorSet = 0;

	VkBuffer m_uploadBuffer;
	VkDeviceMemory m_uploadBufferMemory;
	void *m_uploadBufferData;
	uint32_t m_uploadBufferOffset = 0;

	void SubmitToQueue( CVulkanCmdBuffer *pCmd, uint64_t ulSeqNo );   // 0: none
	VkSemaphore m_scratchTimelineSemaphore;
	std::atomic<uint64_t> m_submissionSeqNo = { 0 };
	std::vector<std::unique_ptr<CVulkanCmdBuffer>> m_unusedCmdBufs;
	std::map<uint64_t, std::unique_ptr<CVulkanCmdBuffer>> m_pendingCmdBufs;

private:
	std::vector<VkExtensionProperties> m_supportedExts;
	std::jthread m_pipelineThread;
	std::atomic<bool> m_bWarmRuns{ false };
	std::jthread m_warmThread;   // compileLater()
};

struct TextureState
{
	bool discarded : 1;
	bool dirty : 1;
	bool needsPresentLayout : 1;
	bool needsExport : 1;
	bool needsImport : 1;

	TextureState()
	{
		discarded = false;
		dirty = false;
		needsPresentLayout = false;
		needsExport = false;
		needsImport = false;
	}
};

class CVulkanCmdBuffer
{
public:
	CVulkanCmdBuffer(CVulkanDevice *parent, VkCommandBuffer cmdBuffer, VkCommandPool cmdPool, VkQueue queue, uint32_t queueFamily);
	~CVulkanCmdBuffer();
	CVulkanCmdBuffer(const CVulkanCmdBuffer& other) = delete;
	CVulkanCmdBuffer(CVulkanCmdBuffer&& other) = delete;
	CVulkanCmdBuffer& operator=(const CVulkanCmdBuffer& other) = delete;
	CVulkanCmdBuffer& operator=(CVulkanCmdBuffer&& other) = delete;

	inline VkCommandBuffer rawBuffer() {return m_cmdBuffer;}
	void reset();
	void begin();
	void end();
	void bindTexture(uint32_t slot, gamescope::Rc<CVulkanTexture> texture);
	void bindColorMgmtLuts(uint32_t slot, gamescope::Rc<CVulkanTexture> lut1d, gamescope::Rc<CVulkanTexture> lut3d);
	void setTextureStorage(bool storage);
	void setTextureSrgb(uint32_t slot, bool srgb);
	void setSamplerNearest(uint32_t slot, bool nearest);
	void setSamplerUnnormalized(uint32_t slot, bool unnormalized);
	void bindTarget(gamescope::Rc<CVulkanTexture> target);
	void clearState();
	template<class PushData, class... Args>
	void uploadConstants(Args&&... args);
	void bindPipeline(VkPipeline pipeline);
	void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1);
	void copyImage(gamescope::Rc<CVulkanTexture> src, gamescope::Rc<CVulkanTexture> dst);
	// A dst-sized window of src, taken at (srcX, srcY), into dst -- the
	// effects_ab_log readback's one-pixel probe (rendervulkan.cpp).
	void copyImageRegion(gamescope::Rc<CVulkanTexture> src, uint32_t srcX, uint32_t srcY, gamescope::Rc<CVulkanTexture> dst);
	void copyBufferToImage(VkBuffer buffer, VkDeviceSize offset, uint32_t stride, gamescope::Rc<CVulkanTexture> dst);


	void prepareSrcImage(CVulkanTexture *image);
	void prepareDestImage(CVulkanTexture *image);
	void discardImage(CVulkanTexture *image);
	void markDirty(CVulkanTexture *image);
	void insertBarrier(bool flush = false);

	VkQueue queue() { return m_queue; }
	uint32_t queueFamily() { return m_queueFamily; }

	void AddDependency( std::shared_ptr<VulkanTimelineSemaphore_t> pTimelineSemaphore, uint64_t ulPoint );
	void AddSignal( std::shared_ptr<VulkanTimelineSemaphore_t> pTimelineSemaphore, uint64_t ulPoint );

	const std::vector<VulkanTimelinePoint_t> &GetExternalDependencies() const { return m_ExternalDependencies; }
	const std::vector<VulkanTimelinePoint_t> &GetExternalSignals() const { return m_ExternalSignals; }

private:
	VkCommandBuffer m_cmdBuffer;
	CVulkanDevice *m_device;

	// The pool this buffer was allocated from -- freed from here on destruction,
	// not unconditionally from the device's default (compute) commandPool(). A
	// buffer allocated from generalCommandPool() must be freed from that same
	// pool, per VUID-vkFreeCommandBuffers-pCommandBuffers-parent.
	VkCommandPool m_cmdPool;

	VkQueue m_queue;
	uint32_t m_queueFamily;

	// Per Use State
	std::vector<gamescope::Rc<CVulkanTexture>> m_textureRefs;
	std::unordered_map<CVulkanTexture *, TextureState> m_textureState;

	// Draw State
	std::array<CVulkanTexture *, VKR_SAMPLER_SLOTS> m_boundTextures = {};
	std::bitset<VKR_SAMPLER_SLOTS> m_useSrgb;
	std::array<SamplerState, VKR_SAMPLER_SLOTS> m_samplerState = {};
	CVulkanTexture *m_target = nullptr;

	// Non-owning; zeroed by clearState() so recycled buffers never hold stale pointers.
	std::array<CVulkanTexture *, VKR_LUT3D_COUNT> m_shaperLut = {};
	std::array<CVulkanTexture *, VKR_LUT3D_COUNT> m_lut3D = {};

	std::vector<VulkanTimelinePoint_t> m_ExternalDependencies;
	std::vector<VulkanTimelinePoint_t> m_ExternalSignals;

	uint32_t m_renderBufferOffset = 0;
};

uint32_t VulkanFormatToDRM( VkFormat vkFormat, std::optional<bool> obHasAlphaOverride = std::nullopt );
VkFormat DRMFormatToVulkan( uint32_t nDRMFormat, bool bSrgb );
bool DRMFormatHasAlpha( uint32_t nDRMFormat );
uint32_t DRMFormatGetBPP( uint32_t nDRMFormat );

gamescope::OwningRc<CVulkanTexture> vulkan_create_flat_texture( uint32_t width, uint32_t height, uint8_t r, uint8_t g, uint8_t b, uint8_t a );

bool vulkan_supports_hdr10();

// The effects pre-pass's last measured GPU time in microseconds (NEW
// 2026-09-14, adaptive-brightness-v2-plan.md Stage 0) -- see
// rendervulkan.cpp's effects_gpu_timer_* functions. -1.0 means "no
// measurement yet, or GPU timestamps are unsupported on this device";
// PanelShaders.cpp's Diagnostics fact and the `effects_timing` ConCommand
// are the two readers.
float vulkan_effects_gpu_us();

void vulkan_wait_idle();

// Whether the driver implements VK_EXT_physical_device_drm
bool vulkan_has_drm_props();

bool vulkan_has_drm_modifiers_for_features(VkFormat format, VkFormatFeatureFlags features);

extern CVulkanDevice g_device;
