// Initialize Vulkan and composite stuff with a compute queue

#include <cassert>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <array>
#include <bitset>
#include <cmath>
#include <mutex>
#include <dlfcn.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include "vulkan_include.h"
#include "Utils/Algorithm.h"

#if defined(__linux__)
#include <sys/sysmacros.h>
#endif

// Used to remove the config struct alignment specified by the NIS header
#define NIS_ALIGNED(x)
// NIS_Config needs to be included before the X11 headers because of conflicting defines introduced by X11
#include "shaders/NVIDIAImageScaling/NIS/NIS_Config.h"

#include <drm_fourcc.h>
#include "hdmi.h"
#if HAVE_DRM
#include "drm_include.h"
#endif
#include "wlr_begin.hpp"
#include <wlr/render/drm_format_set.h>
#include "wlr_end.hpp"

#include "rendervulkan.hpp"
#include "DelayMenu.h"
#include "UpscaleFilterGate.h"
#include "main.hpp"
#include "steamcompmgr.hpp"
#include "log.hpp"
#include "Utils/Process.h"
#include "SettingsOverlay.h"
#include "Overlay/FpsDisplay.h"
#include "Overlay/LiveViewRecord.h"
#include "Overlay/Notifications.h"
#include "Overlay/Diagnostics.h"
#include "FrameGen/FrameGenHost.h"
#include "convar.h"
#include "vblankmanager.hpp"

#include "cs_composite_blit.h"
#include "cs_composite_blur.h"
#include "cs_composite_blur_cond.h"
#include "cs_composite_rcas.h"
#include "cs_downscale.h"
#include "cs_easu.h"
#include "cs_easu_fp16.h"
#include "cs_effects_bloom_blurh.h"
#include "cs_effects_bloom_blurv.h"
#include "cs_effects_bloom_down.h"
#include "cs_effects_sharp_edges.h"
#include "cs_zoom.h"
#include "cs_fg_copy.h"
#include "cs_fg_copy_rgb10.h"
#include "cs_fg_copy_f16.h"
#include "cs_fg_crop.h"
#include "cs_fg_stale_probe.h"
#include "cs_effects_layer0.h"
#include "cs_effects_measure.h"
#include "cs_effects_preview.h"
#include "cs_effects_v2_down.h"
#include "cs_effects_v2_box1.h"
#include "cs_effects_v2_box2.h"
#include "cs_effects_v2_box1_fine.h"
#include "cs_effects_v2_box2_fine.h"
#include "shaders/effects_curve.h"
#include "cs_gaussian_blur_horizontal.h"
#include "cs_blur_small.h"
#include "cs_nis.h"
#include "cs_nis_fp16.h"
#include "cs_rgb_to_nv12.h"

#define A_CPU
#include "shaders/ffx_a.h"
#include "shaders/ffx_fsr1.h"

#include "reshade_effect_manager.hpp"

extern bool g_bWasPartialComposite;
extern bool g_bAllowDeferredBackend;

static constexpr mat3x4 g_rgb2yuv_srgb_to_bt601_limited = {{
  { 0.257f, 0.504f, 0.098f, 0.0625f },
  { -0.148f, -0.291f, 0.439f, 0.5f },
  { 0.439f, -0.368f, -0.071f, 0.5f },
}};

static constexpr mat3x4 g_rgb2yuv_srgb_to_bt601 = {{
  { 0.299f, 0.587f, 0.114f, 0.0f },
  { -0.169f, -0.331f, 0.500f, 0.5f },
  { 0.500f, -0.419f, -0.081f, 0.5f },
}};

static constexpr mat3x4 g_rgb2yuv_srgb_to_bt709_limited = {{
  { 0.1826f, 0.6142f, 0.0620f, 0.0625f },
  { -0.1006f, -0.3386f, 0.4392f, 0.5f },
  { 0.4392f, -0.3989f, -0.0403f, 0.5f },
}};

static constexpr mat3x4 g_rgb2yuv_srgb_to_bt709_full = {{
  { 0.2126f, 0.7152f, 0.0722f, 0.0f },
  { -0.1146f, -0.3854f, 0.5000f, 0.5f },
  { 0.5000f, -0.4542f, -0.0458f, 0.5f },
}};

static const mat3x4& colorspace_to_conversion_from_srgb_matrix(EStreamColorspace colorspace) {
	switch (colorspace) {
		default:
		case k_EStreamColorspace_BT601:			return g_rgb2yuv_srgb_to_bt601_limited;
		case k_EStreamColorspace_BT601_Full:	return g_rgb2yuv_srgb_to_bt601;
		case k_EStreamColorspace_BT709:			return g_rgb2yuv_srgb_to_bt709_limited;
		case k_EStreamColorspace_BT709_Full:	return g_rgb2yuv_srgb_to_bt709_full;
	}
}

PFN_vkGetInstanceProcAddr g_pfn_vkGetInstanceProcAddr;
PFN_vkCreateInstance g_pfn_vkCreateInstance;

static VkResult vulkan_load_module()
{
	static VkResult s_result = []()
	{
		void* pModule = dlopen( "libvulkan.so.1", RTLD_NOW | RTLD_LOCAL );
		if ( !pModule )
			pModule = dlopen( "libvulkan.so", RTLD_NOW | RTLD_LOCAL );
		if ( !pModule )
			return VK_ERROR_INITIALIZATION_FAILED;

		g_pfn_vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym( pModule, "vkGetInstanceProcAddr" );
		if ( !g_pfn_vkGetInstanceProcAddr )
			return VK_ERROR_INITIALIZATION_FAILED;

		g_pfn_vkCreateInstance = (PFN_vkCreateInstance) g_pfn_vkGetInstanceProcAddr( nullptr, "vkCreateInstance" );
		if ( !g_pfn_vkCreateInstance )
			return VK_ERROR_INITIALIZATION_FAILED;

		return VK_SUCCESS;
	}();

	return s_result;
}

VulkanOutput_t g_output;

uint32_t g_uCompositeDebug = 0u;
gamescope::ConVar<uint32_t> cv_composite_debug{ "composite_debug", 0, "Debug composition flags" };

static std::map< VkFormat, std::map< uint64_t, VkDrmFormatModifierPropertiesEXT > > DRMModifierProps = {};
static std::unordered_map<uint32_t, std::vector<uint64_t>> s_SampledModifierFormats = {};
static struct wlr_drm_format_set sampledShmFormats = {};
static struct wlr_drm_format_set sampledDRMFormats = {};

std::span<const uint64_t> GetSupportedSampleModifiers( uint32_t uDrmFormat )
{
	auto iter = s_SampledModifierFormats.find( uDrmFormat );
	if ( iter == s_SampledModifierFormats.end() )
		return std::span<const uint64_t>{};

	return std::span<const uint64_t>{ iter->second.begin(), iter->second.end() };
}

static LogScope vk_log("vulkan");

// "Compress output images" (Compatibility, global): read once, at the first output
// image, so every later remake agrees with the images the host already holds. config is
// loaded long before Vulkan starts (main.cpp), so global.json is readable here.
static bool vulkan_compress_output_images()
{
	static const bool s_bCompress = gamescope::Diagnostics_CompressOutputImages();
	return s_bCompress;
}

// Definitions for the layer budget stats declared in rendervulkan.hpp;
// bumped inside LayerStack_t::push(), read by "layer_budget_stats" below.
std::atomic<uint64_t> g_nLayerPushDrops{ 0 };
std::atomic<int> g_nLayerPushMaxCount{ 0 };
std::atomic<int> g_nPlacedZoomFailure{ 0 };

static void vk_errorf(VkResult result, const char *fmt, ...) {
	static char buf[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);

	vk_log.errorf("%s (VkResult: %d)", buf, result);
}

// For when device is up and it would be totally fatal to fail
#define vk_check( x ) \
	do \
	{ \
		VkResult check_res = VK_SUCCESS; \
		if ( ( check_res = ( x ) ) != VK_SUCCESS ) \
		{ \
			vk_errorf( check_res, #x " failed!" ); \
			abort(); \
		} \
	} while ( 0 )

template<typename Target, typename Base>
Target *pNextFind(const Base *base, VkStructureType sType)
{
	for ( ; base; base = (const Base *)base->pNext )
	{
		if (base->sType == sType)
			return (Target *) base;
	}
	return nullptr;
}

#define VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA (VkStructureType)1000001002
#define VK_STRUCTURE_TYPE_WSI_MEMORY_ALLOCATE_INFO_MESA (VkStructureType)1000001003

struct wsi_image_create_info {
	VkStructureType sType;
	const void *pNext;
	bool scanout;

	uint32_t modifier_count;
	const uint64_t *modifiers;
};

struct wsi_memory_allocate_info {
    VkStructureType sType;
    const void *pNext;
    bool implicit_sync;
};

// DRM doesn't always have 32bit floating point formats, so add our own if necessary

#ifndef DRM_FORMAT_ABGR32323232F
#define DRM_FORMAT_ABGR32323232F fourcc_code('A', 'B', '8', 'F')
#endif

#ifndef DRM_FORMAT_R16F
#define DRM_FORMAT_R16F fourcc_code('R', '1', '6', 'F')
#endif

#ifndef DRM_FORMAT_R32F
#define DRM_FORMAT_R32F fourcc_code('R', '3', '2', 'F')
#endif

struct {
	uint32_t DRMFormat;
	VkFormat vkFormat;
	VkFormat vkFormatSrgb;
	uint32_t bpp;
	bool bHasAlpha;
	bool internal;
} s_DRMVKFormatTable[] = {
	{ DRM_FORMAT_ARGB8888, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, 4, true, false },
	{ DRM_FORMAT_XRGB8888, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, 4, false, false },
	{ DRM_FORMAT_ABGR8888, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, 4, true, false },
	{ DRM_FORMAT_XBGR8888, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, 4, false, false },
	{ DRM_FORMAT_RGB565, VK_FORMAT_R5G6B5_UNORM_PACK16, VK_FORMAT_R5G6B5_UNORM_PACK16, 1, false, false },
	{ DRM_FORMAT_NV12, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, 0, false, false },
	{ DRM_FORMAT_ABGR16161616F, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, 8, true, false },
	{ DRM_FORMAT_XBGR16161616F, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, 8, false, false },
	{ DRM_FORMAT_ABGR16161616, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_UNORM, 8, true, false },
	{ DRM_FORMAT_XBGR16161616, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_UNORM, 8, false, false },
	{ DRM_FORMAT_ABGR2101010, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, true, false },
	{ DRM_FORMAT_XBGR2101010, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, false, false },
	{ DRM_FORMAT_ARGB2101010, VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32, 4, true, false },
	{ DRM_FORMAT_XRGB2101010, VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32, 4, false, false },

	{ DRM_FORMAT_R8, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UNORM, 1, false, true },
	{ DRM_FORMAT_R16, VK_FORMAT_R16_UNORM, VK_FORMAT_R16_UNORM, 2, false, true },
	{ DRM_FORMAT_GR88, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8_UNORM, 2, false, true },
	{ DRM_FORMAT_GR1616, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_UNORM, 4, false, true },
	{ DRM_FORMAT_ABGR32323232F, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT, 16,true, true },
	{ DRM_FORMAT_R16F, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16_SFLOAT, 2, false, true },
	{ DRM_FORMAT_R32F, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_SFLOAT, 4, false, true },
	{ DRM_FORMAT_INVALID, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, false, true },
};

uint32_t VulkanFormatToDRM( VkFormat vkFormat, std::optional<bool> obHasAlphaOverride )
{
	for ( int i = 0; s_DRMVKFormatTable[i].vkFormat != VK_FORMAT_UNDEFINED; i++ )
	{
		if ( ( s_DRMVKFormatTable[i].vkFormat == vkFormat || s_DRMVKFormatTable[i].vkFormatSrgb == vkFormat ) && ( !obHasAlphaOverride || s_DRMVKFormatTable[i].bHasAlpha == *obHasAlphaOverride ) )
		{
			return s_DRMVKFormatTable[i].DRMFormat;
		}
	}
	
	return DRM_FORMAT_INVALID;
}

VkFormat DRMFormatToVulkan( uint32_t nDRMFormat, bool bSrgb )
{
	for ( int i = 0; s_DRMVKFormatTable[i].vkFormat != VK_FORMAT_UNDEFINED; i++ )
	{
		if ( s_DRMVKFormatTable[i].DRMFormat == nDRMFormat )
		{
			return bSrgb ? s_DRMVKFormatTable[i].vkFormatSrgb : s_DRMVKFormatTable[i].vkFormat;
		}
	}
	
	return VK_FORMAT_UNDEFINED;
}

bool DRMFormatHasAlpha( uint32_t nDRMFormat )
{
	for ( int i = 0; s_DRMVKFormatTable[i].vkFormat != VK_FORMAT_UNDEFINED; i++ )
	{
		if ( s_DRMVKFormatTable[i].DRMFormat == nDRMFormat )
		{
			return s_DRMVKFormatTable[i].bHasAlpha;
		}
	}
	
	return false;
}

uint32_t DRMFormatGetBPP( uint32_t nDRMFormat )
{
	for ( int i = 0; s_DRMVKFormatTable[i].vkFormat != VK_FORMAT_UNDEFINED; i++ )
	{
		if ( s_DRMVKFormatTable[i].DRMFormat == nDRMFormat )
		{
			return s_DRMVKFormatTable[i].bpp;
		}
	}

	return false;
}

bool CVulkanDevice::BInit(VkInstance instance, VkSurfaceKHR surface)
{
	assert(instance);
	assert(!m_bInitialized);

	g_output.surface = surface;

	m_instance = instance;
	#define VK_FUNC(x) vk.x = (PFN_vk##x) g_pfn_vkGetInstanceProcAddr(instance, "vk"#x);
	VULKAN_INSTANCE_FUNCTIONS
	#undef VK_FUNC

	if (!selectPhysDev(surface))
		return false;
	if (!createDevice())
		return false;
	if (!createLayouts())
		return false;
	if (!createPools())
		return false;
	if (!createShaders())
		return false;
	if (!createScratchResources())
		return false;

	m_bInitialized = true;

	m_pipelineThread = std::jthread([this](std::stop_token st){compileAllPipelines(st);});

	g_reshadeManager.init(this);

	return true;
}

extern bool env_to_bool(const char *env);

bool CVulkanDevice::selectPhysDev(VkSurfaceKHR surface)
{
	uint32_t deviceCount = 0;
	vk.EnumeratePhysicalDevices(instance(), &deviceCount, nullptr);
	std::vector<VkPhysicalDevice> physDevs(deviceCount);
	vk.EnumeratePhysicalDevices(instance(), &deviceCount, physDevs.data());
	if (deviceCount < physDevs.size())
		physDevs.resize(deviceCount);

	bool bTryComputeOnly = true;

	// In theory vkBasalt might want to filter out compute-only queue families to force our hand here
	const char *pchEnableVkBasalt = getenv( "ENABLE_VKBASALT" );
	if ( pchEnableVkBasalt != nullptr && pchEnableVkBasalt[0] == '1' )
	{
		bTryComputeOnly = false;
	}

	for (auto cphysDev : physDevs)
	{
		VkPhysicalDeviceProperties deviceProperties;
		vk.GetPhysicalDeviceProperties(cphysDev, &deviceProperties);

		if (deviceProperties.apiVersion < VK_API_VERSION_1_2)
			continue;

		uint32_t queueFamilyCount = 0;
		vk.GetPhysicalDeviceQueueFamilyProperties(cphysDev, &queueFamilyCount, nullptr);
		std::vector<VkQueueFamilyProperties> queueFamilyProperties(queueFamilyCount);
		vk.GetPhysicalDeviceQueueFamilyProperties(cphysDev, &queueFamilyCount, queueFamilyProperties.data());

		uint32_t generalIndex = ~0u;
		uint32_t computeOnlyIndex = ~0u;
		for (uint32_t i = 0; i < queueFamilyCount; ++i) {
			const VkQueueFlags generalBits = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT;
			if ((queueFamilyProperties[i].queueFlags & generalBits) == generalBits )
				generalIndex = std::min(generalIndex, i);
			else if (bTryComputeOnly && queueFamilyProperties[i].queueFlags & VK_QUEUE_COMPUTE_BIT)
				computeOnlyIndex = std::min(computeOnlyIndex, i);
		}

		if (generalIndex != ~0u || computeOnlyIndex != ~0u)
		{
			// Select the device if it's the first one or the preferred one
			if (!m_physDev ||
			    (g_preferVendorID == deviceProperties.vendorID && g_preferDeviceID == deviceProperties.deviceID))
			{
				// if we have a surface, check that the queue family can actually present on it
				if (surface) {
					VkBool32 canPresent = false;
					vk.GetPhysicalDeviceSurfaceSupportKHR( cphysDev, generalIndex, surface, &canPresent );
					if ( !canPresent )
					{
						vk_log.infof( "physical device %04x:%04x queue doesn't support presenting on our surface, testing next one..", deviceProperties.vendorID, deviceProperties.deviceID );
						continue;
					}
					if (computeOnlyIndex != ~0u)
					{
						vk.GetPhysicalDeviceSurfaceSupportKHR( cphysDev, computeOnlyIndex, surface, &canPresent );
						if ( !canPresent )
						{
							vk_log.infof( "physical device %04x:%04x compute queue doesn't support presenting on our surface, using graphics queue", deviceProperties.vendorID, deviceProperties.deviceID );
							computeOnlyIndex = ~0u;
						}
					}
				}

				m_queueFamily = computeOnlyIndex == ~0u ? generalIndex : computeOnlyIndex;
				m_generalQueueFamily = generalIndex;
				m_physDev = cphysDev;

				/* When Intel uses compute-only queue for Gamescope composition, some games
				 * experience performance loss. Using the general queue alleviates the issue
				 * for now.
				 * See: https://gitlab.freedesktop.org/drm/xe/kernel/-/issues/4452
				 *
				 * TODO: Remove vendorID check for Intel once issue is resolved.
				 */
				if (deviceProperties.vendorID == 0x8086) /* Intel */
				{
					vk_log.infof("Intel device detected, forcing general queue family instead of compute-only queue");
					m_queueFamily = generalIndex;
				}
				else if ( env_to_bool( getenv( "GAMESCOPE_FORCE_GENERAL_QUEUE" ) ) )
					m_queueFamily = generalIndex;
			}
		}
	}

	if (!m_physDev)
	{
		vk_log.errorf("failed to find physical device");
		return false;
	}

	VkPhysicalDeviceProperties props;
	vk.GetPhysicalDeviceProperties( m_physDev, &props );
	vk_log.infof( "selecting physical device '%s': queue family %x (general queue family %x)", props.deviceName, m_queueFamily, m_generalQueueFamily );
	gamescope::Diagnostics_SetGpuName( props.deviceName );

	// GPU TIMESTAMPS (NEW 2026-09-14, adaptive-brightness-v2-plan.md Stage
	// 0): both halves of the guard the plan asks for -- the device-wide
	// timestampComputeAndGraphics bit AND the CHOSEN queue family's own
	// timestampValidBits (a compute-only queue family is not guaranteed the
	// same validBits a graphics-capable one gets) -- re-queried here rather
	// than reused from the selection loop above because that loop's
	// queueFamilyProperties vector is local to each candidate device and
	// the loop may keep iterating after finding one that matches.
	m_flTimestampPeriodNs = props.limits.timestampPeriod;
	m_bTimestampsSupported = false;
	if ( props.limits.timestampComputeAndGraphics && m_flTimestampPeriodNs > 0.0f )
	{
		uint32_t uQueueFamilyCount = 0;
		vk.GetPhysicalDeviceQueueFamilyProperties( m_physDev, &uQueueFamilyCount, nullptr );
		std::vector<VkQueueFamilyProperties> queueFamilyProperties( uQueueFamilyCount );
		vk.GetPhysicalDeviceQueueFamilyProperties( m_physDev, &uQueueFamilyCount, queueFamilyProperties.data() );
		if ( m_queueFamily < uQueueFamilyCount && queueFamilyProperties[ m_queueFamily ].timestampValidBits > 0 )
			m_bTimestampsSupported = true;
		m_bGeneralTimestamps = m_bTimestampsSupported && m_generalQueueFamily < uQueueFamilyCount
			&& queueFamilyProperties[ m_generalQueueFamily ].timestampValidBits > 0;
	}
	vk_log.infof( "GPU timestamps: %s (period %.3f ns)", m_bTimestampsSupported ? "supported" : "unsupported", m_flTimestampPeriodNs );

	return true;
}

bool CVulkanDevice::createDevice()
{
	uint32_t supportedExtensionCount;
	vk.EnumerateDeviceExtensionProperties( physDev(), NULL, &supportedExtensionCount, NULL );

	m_supportedExts.resize(supportedExtensionCount);
	vk.EnumerateDeviceExtensionProperties( physDev(), NULL, &supportedExtensionCount, m_supportedExts.data() );

	if ( !GetBackend()->ValidPhysicalDevice( physDev() ) ) {
		vk_log.errorf( "not a valid physical device" );
		return false;
	}

	vk.GetPhysicalDeviceMemoryProperties( physDev(), &m_memoryProperties );

	bool hasDrmProps = vulkan_has_drm_props();
	bool supportsForeignQueue = false;
	bool supportsHDRMetadata = false;
	for (const auto& ext : m_supportedExts) {
		if ( strcmp(ext.extensionName, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME) == 0 )
			m_bSupportsModifiers = true;

		if ( strcmp(ext.extensionName, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME) == 0 )
			supportsForeignQueue = true;

		if ( strcmp(ext.extensionName, VK_EXT_HDR_METADATA_EXTENSION_NAME) == 0 )
			supportsHDRMetadata = true;
	}

	vk_log.infof( "physical device %s DRM format modifiers", m_bSupportsModifiers ? "supports" : "does not support" );

	if ( !hasDrmProps ) {
		// This could happen when e.g. running the lavapipe driver
		// (without an actual physical device)
		vk_log.warnf( "physical device doesn't support VK_EXT_physical_device_drm" );
	} else {
#if HAVE_DRM
		VkPhysicalDeviceDrmPropertiesEXT drmProps = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
		};
		VkPhysicalDeviceProperties2 props2 = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
			.pNext = &drmProps,
		};
		vk.GetPhysicalDeviceProperties2( physDev(), &props2 );

		if ( !GetBackend()->UsesVulkanSwapchain() && !drmProps.hasPrimary ) {
			vk_log.errorf( "physical device has no primary node" );
			return false;
		}
		if ( !drmProps.hasRender ) {
			vk_log.errorf( "physical device has no render node" );
			return false;
		}

		dev_t renderDevId = makedev( drmProps.renderMajor, drmProps.renderMinor );
		drmDevice *drmDev = nullptr;
		if (drmGetDeviceFromDevId(renderDevId, 0, &drmDev) != 0) {
			vk_log.errorf( "drmGetDeviceFromDevId() failed" );
			return false;
		}
		assert(drmDev->available_nodes & (1 << DRM_NODE_RENDER));
		const char *drmRenderName = drmDev->nodes[DRM_NODE_RENDER];

		m_drmRendererFd = open( drmRenderName, O_RDWR | O_CLOEXEC );
		drmFreeDevice(&drmDev);
		if ( m_drmRendererFd < 0 ) {
			vk_log.errorf_errno( "failed to open DRM render node" );
			return false;
		}

		if ( drmProps.hasPrimary ) {
			m_bHasDrmPrimaryDevId = true;
			m_drmPrimaryDevId = makedev( drmProps.primaryMajor, drmProps.primaryMinor );
		}
#else
		vk_log.warnf( "built without DRM support" );
#endif
	}

	if ( m_bSupportsModifiers && !supportsForeignQueue ) {
		vk_log.infof( "The vulkan driver does not support foreign queues,"
		              " disabling modifier support.");
		m_bSupportsModifiers = false;
	}

	{
		VkPhysicalDeviceVulkan12Features vulkan12Features = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
		};
		VkPhysicalDeviceFeatures2 features2 = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
			.pNext = &vulkan12Features,
		};
		vk.GetPhysicalDeviceFeatures2( physDev(), &features2 );

		m_bSupportsFp16 = vulkan12Features.shaderFloat16 && features2.features.shaderInt16;
		// Frame generation's 10-bit ring is written through an rgb10_a2 storage image
		// (a shader format outside the base set). Enabled only where offered; without
		// it 10-bit games simply stay pass-through (FrameGenHost.cpp's FormatCaps).
		m_bSupportsStorageImageExtendedFormats = features2.features.shaderStorageImageExtendedFormats;
	}

	float queuePriorities = 1.0f;

	VkDeviceQueueGlobalPriorityCreateInfoEXT queueCreateInfoEXT = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_EXT,
		.pNext = nullptr,
		.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_REALTIME_EXT
	};

	VkDeviceQueueCreateInfo queueCreateInfos[2] = 
	{
		{
			.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
			.pNext = gamescope::Process::HasCapSysNice() ? &queueCreateInfoEXT : nullptr,
			.queueFamilyIndex = m_queueFamily,
			.queueCount = 1,
			.pQueuePriorities = &queuePriorities
		},
		{
			.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
			.pNext = gamescope::Process::HasCapSysNice() ? &queueCreateInfoEXT : nullptr,
			.queueFamilyIndex = m_generalQueueFamily,
			.queueCount = 1,
			.pQueuePriorities = &queuePriorities
		},
	};

	std::vector< const char * > enabledExtensions;

	if ( GetBackend()->UsesVulkanSwapchain() )
	{
		enabledExtensions.push_back( VK_KHR_SWAPCHAIN_EXTENSION_NAME );
		enabledExtensions.push_back( VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME );

		enabledExtensions.push_back( VK_KHR_PRESENT_ID_EXTENSION_NAME );
		enabledExtensions.push_back( VK_KHR_PRESENT_WAIT_EXTENSION_NAME );

		if ( supportsHDRMetadata )
			enabledExtensions.push_back( VK_EXT_HDR_METADATA_EXTENSION_NAME );
	}

	if ( m_bSupportsModifiers )
	{
		enabledExtensions.push_back( VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME );
		enabledExtensions.push_back( VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME );
	}

	enabledExtensions.push_back( VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME );
	enabledExtensions.push_back( VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME );

	enabledExtensions.push_back( VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME );

	enabledExtensions.push_back( VK_EXT_ROBUSTNESS_2_EXTENSION_NAME );

	// We chain VkPhysicalDeviceVulkan13Features::dynamicRendering = VK_TRUE below,
	// but never actually enabled the extension string -- ImGui's Vulkan backend
	// (imgui_impl_vulkan.h) documents needing VK_KHR_dynamic_rendering enabled
	// explicitly "even for Vulkan 1.3", and conformant 1.3 implementations still
	// enumerate promoted-to-core extensions, so this is safe to always request.
	//
	// A/B flicker test kit (superdoc/planning/flicker-ab-test-plan.md): this is
	// one of the few device-creation changes that touches every frame, not just
	// the overlay's, so GAMESCOPE_RITZ_AB_NO_DYNAMIC_RENDERING_EXT=1 lets a
	// variant run skip requesting the string while leaving the 1.3 feature bit
	// (already core, above) untouched -- isolating "did enabling this string
	// specifically change anything" from the overlay entirely.
	const char *pszNoDynamicRenderingExt = getenv( "GAMESCOPE_RITZ_AB_NO_DYNAMIC_RENDERING_EXT" );
	if ( !pszNoDynamicRenderingExt || pszNoDynamicRenderingExt[0] != '1' )
		enabledExtensions.push_back( VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME );
#if 0
	enabledExtensions.push_back( VK_KHR_MAINTENANCE_5_EXTENSION_NAME );
#endif

	for ( auto& extension : GetBackend()->GetDeviceExtensions( physDev() ) )
		enabledExtensions.push_back( extension );

	uint32_t devExtPropCount = 0;
	vk.EnumerateDeviceExtensionProperties( physDev(), nullptr, &devExtPropCount, nullptr );
	std::vector<VkExtensionProperties> devExtProp( devExtPropCount );
	vk.EnumerateDeviceExtensionProperties( physDev(), nullptr, &devExtPropCount, devExtProp.data() );
	bool anyMissing = false;
	for ( auto& requiredExt : enabledExtensions ) {
		bool extFound = false;
		for ( auto & availableExt : devExtProp ) {
			if ( strcmp( requiredExt, availableExt.extensionName ) == 0 ) {
				extFound = true;
				break;
			}
		}
		if ( !extFound ) {
			vk_log.errorf( "Missing required extension: %s", requiredExt );
			anyMissing = true;
		}
	}
	if ( anyMissing )
		return false;

#if 0
	VkPhysicalDeviceMaintenance5FeaturesKHR maintenance5 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,
		.maintenance5 = VK_TRUE,
	};
#endif

	VkPhysicalDeviceVulkan13Features features13 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
#if 0
		.pNext = &maintenance5,
#endif
		.dynamicRendering = VK_TRUE,
	};

	VkPhysicalDevicePresentWaitFeaturesKHR presentWaitFeatures = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR,
		.pNext = &features13,
		.presentWait = VK_TRUE,
	};

	VkPhysicalDevicePresentIdFeaturesKHR presentIdFeatures = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR,
		.pNext = &presentWaitFeatures,
		.presentId = VK_TRUE,
	};

	VkPhysicalDeviceFeatures2 features2 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
		.pNext = &presentIdFeatures,
		.features = {
			.shaderStorageImageExtendedFormats = m_bSupportsStorageImageExtendedFormats,
			.shaderInt16 = m_bSupportsFp16,
		},
	};

	VkDeviceCreateInfo deviceCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &features2,
		.queueCreateInfoCount = m_queueFamily == m_generalQueueFamily ? 1u : 2u,
		.pQueueCreateInfos = queueCreateInfos,
		.enabledExtensionCount = (uint32_t)enabledExtensions.size(),
		.ppEnabledExtensionNames = enabledExtensions.data(),
	};

	VkPhysicalDeviceVulkan12Features vulkan12Features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
		.pNext = std::exchange(features2.pNext, &vulkan12Features),
		.shaderFloat16 = m_bSupportsFp16,
		.scalarBlockLayout = VK_TRUE,
		.timelineSemaphore = VK_TRUE,
	};

	VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcrFeatures = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
		.pNext = std::exchange(features2.pNext, &ycbcrFeatures),
		.samplerYcbcrConversion = VK_TRUE,
	};

	VkPhysicalDeviceRobustness2FeaturesEXT robustness2Features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,
		.pNext = std::exchange(features2.pNext, &robustness2Features),
		.nullDescriptor = VK_TRUE,
	};

	VkResult res = vk.CreateDevice(physDev(), &deviceCreateInfo, nullptr, &m_device);
	if ( res == VK_ERROR_NOT_PERMITTED_KHR && gamescope::Process::HasCapSysNice() )
	{
		fprintf(stderr, "vkCreateDevice failed with a high-priority queue (general + compute). Falling back to regular priority (general).\n");
		queueCreateInfos[1].pNext = nullptr;
		res = vk.CreateDevice(physDev(), &deviceCreateInfo, nullptr, &m_device);


		if ( res == VK_ERROR_NOT_PERMITTED_KHR && gamescope::Process::HasCapSysNice() )
		{
			fprintf(stderr, "vkCreateDevice failed with a high-priority queue (compute). Falling back to regular priority (all).\n");
			queueCreateInfos[0].pNext = nullptr;
			res = vk.CreateDevice(physDev(), &deviceCreateInfo, nullptr, &m_device);
		}
	}

	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateDevice failed" );
		return false;
	}

	#define VK_FUNC(x) vk.x = (PFN_vk##x) vk.GetDeviceProcAddr(device(), "vk"#x);
	VULKAN_DEVICE_FUNCTIONS
	#undef VK_FUNC

	vk.GetDeviceQueue(device(), m_queueFamily, 0, &m_queue);
	if ( m_queueFamily == m_generalQueueFamily )
		m_generalQueue = m_queue;
	else
		vk.GetDeviceQueue(device(), m_generalQueueFamily, 0, &m_generalQueue);

	return true;
}

static VkSamplerYcbcrModelConversion colorspaceToYCBCRModel( EStreamColorspace colorspace )
{
	switch (colorspace)
	{
		default:
		case k_EStreamColorspace_Unknown:
			return VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709;

		case k_EStreamColorspace_BT601:
		case k_EStreamColorspace_BT601_Full:
			return VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601;

		case k_EStreamColorspace_BT709:
		case k_EStreamColorspace_BT709_Full:
			return VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709;
	}
}

static VkSamplerYcbcrRange colorspaceToYCBCRRange( EStreamColorspace colorspace )
{
	switch (colorspace)
	{
		default:
		case k_EStreamColorspace_Unknown:
			return VK_SAMPLER_YCBCR_RANGE_ITU_FULL;

		case k_EStreamColorspace_BT709:
		case k_EStreamColorspace_BT601:
			return VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;

		case k_EStreamColorspace_BT601_Full:
		case k_EStreamColorspace_BT709_Full:
			return VK_SAMPLER_YCBCR_RANGE_ITU_FULL;
	}
}

bool CVulkanDevice::createLayouts()
{
	VkFormatProperties nv12Properties;
	vk.GetPhysicalDeviceFormatProperties(physDev(), VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, &nv12Properties);
	bool cosited = nv12Properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT;

	VkSamplerYcbcrConversionCreateInfo ycbcrSamplerConversionCreateInfo = 
	{
		.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
		.format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
		.ycbcrModel = colorspaceToYCBCRModel( g_ForcedNV12ColorSpace ),
		.ycbcrRange = colorspaceToYCBCRRange( g_ForcedNV12ColorSpace ),
		.xChromaOffset = cosited ? VK_CHROMA_LOCATION_COSITED_EVEN : VK_CHROMA_LOCATION_MIDPOINT,
		.yChromaOffset = cosited ? VK_CHROMA_LOCATION_COSITED_EVEN : VK_CHROMA_LOCATION_MIDPOINT,
		.chromaFilter = VK_FILTER_LINEAR,
		.forceExplicitReconstruction = VK_FALSE,
	};

	vk.CreateSamplerYcbcrConversion( device(), &ycbcrSamplerConversionCreateInfo, nullptr, &m_ycbcrConversion );

	VkSamplerYcbcrConversionInfo ycbcrSamplerConversionInfo = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
		.conversion = m_ycbcrConversion,
	};

	VkSamplerCreateInfo ycbcrSamplerInfo = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.pNext = &ycbcrSamplerConversionInfo,
		.magFilter = VK_FILTER_LINEAR,
		.minFilter = VK_FILTER_LINEAR,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
	};
	
	vk.CreateSampler( device(), &ycbcrSamplerInfo, nullptr, &m_ycbcrSampler );

	// Create an array of our ycbcrSampler to fill up
	std::array<VkSampler, VKR_SAMPLER_SLOTS> ycbcrSamplers;
	for (auto& sampler : ycbcrSamplers)
		sampler = m_ycbcrSampler;

	std::array<VkDescriptorSetLayoutBinding, 7 > layoutBindings = {
		VkDescriptorSetLayoutBinding {
			.binding = 0,
			.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			.descriptorCount = 1,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
		VkDescriptorSetLayoutBinding {
			.binding = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			.descriptorCount = 1,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
		VkDescriptorSetLayoutBinding {
			.binding = 2,
			.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			.descriptorCount = 1,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
		VkDescriptorSetLayoutBinding {
			.binding = 3,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.descriptorCount = VKR_SAMPLER_SLOTS,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
		VkDescriptorSetLayoutBinding {
			.binding = 4,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.descriptorCount = VKR_SAMPLER_SLOTS,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
			.pImmutableSamplers = ycbcrSamplers.data(),
		},
		VkDescriptorSetLayoutBinding {
			.binding = 5,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.descriptorCount = VKR_LUT3D_COUNT,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
		VkDescriptorSetLayoutBinding {
			.binding = 6,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.descriptorCount = VKR_LUT3D_COUNT,
			.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
		},
	};

	VkDescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo =
	{
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = (uint32_t)layoutBindings.size(),
		.pBindings = layoutBindings.data()
	};

	VkResult res = vk.CreateDescriptorSetLayout(device(), &descriptorSetLayoutCreateInfo, 0, &m_descriptorSetLayout);
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateDescriptorSetLayout failed" );
		return false;
	}

	VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1,
		.pSetLayouts = &m_descriptorSetLayout,
	};
	
	res = vk.CreatePipelineLayout(device(), &pipelineLayoutCreateInfo, nullptr, &m_pipelineLayout);
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreatePipelineLayout failed" );
		return false;
	}

	return true;
}

bool CVulkanDevice::createPools()
{
	VkCommandPoolCreateInfo commandPoolCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = m_queueFamily,
	};

	VkResult res = vk.CreateCommandPool(device(), &commandPoolCreateInfo, nullptr, &m_commandPool);
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateCommandPool failed" );
		return false;
	}

	VkCommandPoolCreateInfo generalCommandPoolCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = m_generalQueueFamily,
	};

	res = vk.CreateCommandPool(device(), &generalCommandPoolCreateInfo, nullptr, &m_generalCommandPool);
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateCommandPool failed" );
		return false;
	}

	VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
		.format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
		.type = VK_IMAGE_TYPE_2D,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT,
	};

	VkSamplerYcbcrConversionImageFormatProperties ycbcrProps = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES,
	};

	VkImageFormatProperties2 imageFormatProps = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
		.pNext = &ycbcrProps,
	};

	res = vk.GetPhysicalDeviceImageFormatProperties2( physDev(), &imageFormatInfo, &imageFormatProps );

	VkDescriptorPoolSize poolSizes[3] {
		{
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
			uint32_t(m_descriptorSets.size()),
		},
		{
			VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			uint32_t(m_descriptorSets.size()) * 2,
		},
		{
			VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			uint32_t(m_descriptorSets.size()) * (((ycbcrProps.combinedImageSamplerDescriptorCount + 1) * VKR_SAMPLER_SLOTS) + (2 * VKR_LUT3D_COUNT)),
		},
	};
	
	VkDescriptorPoolCreateInfo descriptorPoolCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = uint32_t(m_descriptorSets.size()),
		.poolSizeCount = sizeof(poolSizes) / sizeof(poolSizes[0]),
		.pPoolSizes = poolSizes,
	};
	
	res = vk.CreateDescriptorPool(device(), &descriptorPoolCreateInfo, nullptr, &m_descriptorPool);
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateDescriptorPool failed" );
		return false;
	}

	return true;
}

bool CVulkanDevice::createShaders()
{
	struct ShaderInfo_t
	{
		const uint32_t* spirv;
		uint32_t size;
	};

	std::array<ShaderInfo_t, SHADER_TYPE_COUNT> shaderInfos{};
#define SHADER(type, array) shaderInfos[SHADER_TYPE_##type] = {array , sizeof(array)}
	SHADER(BLIT, cs_composite_blit);
	SHADER(BLUR, cs_composite_blur);
	SHADER(BLUR_COND, cs_composite_blur_cond);
	SHADER(BLUR_FIRST_PASS, cs_gaussian_blur_horizontal);
	SHADER(BLUR_SMALL, cs_blur_small);
	SHADER(RCAS, cs_composite_rcas);
	SHADER(DOWNSCALE, cs_downscale);
	if (m_bSupportsFp16)
	{
		SHADER(EASU, cs_easu_fp16);
		SHADER(NIS, cs_nis_fp16);
	}
	else
	{
		SHADER(EASU, cs_easu);
		SHADER(NIS, cs_nis);
	}
	SHADER(RGB_TO_NV12, cs_rgb_to_nv12);
	SHADER(EFFECTS_LAYER0, cs_effects_layer0);
	SHADER(EFFECTS_MEASURE, cs_effects_measure);
	SHADER(EFFECTS_PREVIEW, cs_effects_preview);
	SHADER(EFFECTS_BLOOM_DOWN, cs_effects_bloom_down);
	SHADER(EFFECTS_BLOOM_BLURH, cs_effects_bloom_blurh);
	SHADER(EFFECTS_BLOOM_BLURV, cs_effects_bloom_blurv);
	SHADER(EFFECTS_SHARP_EDGES, cs_effects_sharp_edges);
	SHADER(ZOOM, cs_zoom);
	SHADER(EFFECTS_V2_DOWN, cs_effects_v2_down);
	SHADER(EFFECTS_V2_BOX1, cs_effects_v2_box1);
	SHADER(EFFECTS_V2_BOX2, cs_effects_v2_box2);
	SHADER(EFFECTS_V2_BOX1_FINE, cs_effects_v2_box1_fine);
	SHADER(EFFECTS_V2_BOX2_FINE, cs_effects_v2_box2_fine);
	SHADER(FG_COPY, cs_fg_copy);
	// rgb10_a2 stores need shaderStorageImageExtendedFormats: a module that declares
	// the capability on a device without the feature is invalid, so it is not created.
	if ( m_bSupportsStorageImageExtendedFormats )
		SHADER(FG_COPY_RGB10, cs_fg_copy_rgb10);
	SHADER(FG_COPY_F16, cs_fg_copy_f16);
	SHADER(FG_CROP, cs_fg_crop);
	SHADER(FG_STALE_PROBE, cs_fg_stale_probe);
#undef SHADER

	for (uint32_t i = 0; i < shaderInfos.size(); i++)
	{
		if ( !shaderInfos[i].spirv )
		{
			m_shaderModules[i] = VK_NULL_HANDLE;
			continue;
		}

		VkShaderModuleCreateInfo shaderCreateInfo = {
			.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
			.codeSize = shaderInfos[i].size,
			.pCode = shaderInfos[i].spirv,
		};

		VkResult res = vk.CreateShaderModule(device(), &shaderCreateInfo, nullptr, &m_shaderModules[i]);
		if ( res != VK_SUCCESS )
		{
			vk_errorf( res, "vkCreateShaderModule failed" );
			return false;
		}
	}

	return true;
}

bool CVulkanDevice::createScratchResources()
{
	std::vector<VkDescriptorSetLayout> descriptorSetLayouts(m_descriptorSets.size(), m_descriptorSetLayout);
	
	VkDescriptorSetAllocateInfo descriptorSetAllocateInfo = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = m_descriptorPool,
		.descriptorSetCount = (uint32_t)descriptorSetLayouts.size(),
		.pSetLayouts = descriptorSetLayouts.data(),
	};
	
	VkResult res = vk.AllocateDescriptorSets(device(), &descriptorSetAllocateInfo, m_descriptorSets.data());
	if ( res != VK_SUCCESS )
	{
		vk_log.errorf( "vkAllocateDescriptorSets failed" );
		return false;
	}

	// Make and map upload buffer
	
	VkBufferCreateInfo bufferCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = upload_buffer_size,
		.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
	};

	res = vk.CreateBuffer( device(), &bufferCreateInfo, nullptr, &m_uploadBuffer );
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateBuffer failed" );
		return false;
	}
	
	VkMemoryRequirements memRequirements;
	vk.GetBufferMemoryRequirements(device(), m_uploadBuffer, &memRequirements);
	
	uint32_t memTypeIndex =  findMemoryType(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, memRequirements.memoryTypeBits );
	if ( memTypeIndex == ~0u )
	{
		vk_log.errorf( "findMemoryType failed" );
		return false;
	}
	
	VkMemoryAllocateInfo allocInfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = memRequirements.size,
		.memoryTypeIndex = memTypeIndex,
	};
	
	vk.AllocateMemory( device(), &allocInfo, nullptr, &m_uploadBufferMemory);
	
	vk.BindBufferMemory( device(), m_uploadBuffer, m_uploadBufferMemory, 0 );

	res = vk.MapMemory( device(), m_uploadBufferMemory, 0, VK_WHOLE_SIZE, 0, (void**)&m_uploadBufferData );
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkMapMemory failed" );
		return false;
	}

	VkSemaphoreTypeCreateInfo timelineCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
	};

	VkSemaphoreCreateInfo semCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		.pNext = &timelineCreateInfo,
	};

	res = vk.CreateSemaphore( device(), &semCreateInfo, NULL, &m_scratchTimelineSemaphore );
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateSemaphore failed" );
		return false;
	}

	return true;
}

VkSampler CVulkanDevice::sampler( SamplerState key )
{
	if ( m_samplerCache.count(key) != 0 )
		return m_samplerCache[key];

	VkSampler ret = VK_NULL_HANDLE;

	VkSamplerCreateInfo samplerCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = key.bNearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
		.minFilter = key.bNearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
		.unnormalizedCoordinates = key.bUnnormalized,
	};

	vk.CreateSampler( device(), &samplerCreateInfo, nullptr, &ret );

	m_samplerCache[key] = ret;

	return ret;
}

VkPipeline CVulkanDevice::compilePipeline(uint32_t layerCount, uint32_t ycbcrMask, ShaderType type, uint32_t blur_layer_count, uint32_t composite_debug, uint32_t colorspace_mask, uint32_t output_eotf, bool itm_enable)
{
	const std::array<VkSpecializationMapEntry, 7> specializationEntries = {{
		{
			.constantID = 0,
			.offset     = sizeof(uint32_t) * 0,
			.size       = sizeof(uint32_t)
		},
		{
			.constantID = 1,
			.offset     = sizeof(uint32_t) * 1,
			.size       = sizeof(uint32_t)
		},
		{
			.constantID = 2,
			.offset     = sizeof(uint32_t) * 2,
			.size       = sizeof(uint32_t)
		},
		{
			.constantID = 3,
			.offset     = sizeof(uint32_t) * 3,
			.size       = sizeof(uint32_t)
		},
		{
			.constantID = 4,
			.offset     = sizeof(uint32_t) * 4,
			.size       = sizeof(uint32_t)
		},

		{
			.constantID = 5,
			.offset     = sizeof(uint32_t) * 5,
			.size       = sizeof(uint32_t)
		},

		{
			.constantID = 6,
			.offset     = sizeof(uint32_t) * 6,
			.size       = sizeof(uint32_t)
		},
	}};

	struct {
		uint32_t layerCount;
		uint32_t ycbcrMask;
		uint32_t debug;
		uint32_t blur_layer_count;
		uint32_t colorspace_mask;
		uint32_t output_eotf;
		uint32_t itm_enable;
	} specializationData = {
		.layerCount   = layerCount,
		.ycbcrMask    = ycbcrMask,
		.debug        = composite_debug,
		.blur_layer_count = blur_layer_count,
		.colorspace_mask = colorspace_mask,
		.output_eotf = output_eotf,
		.itm_enable = itm_enable,
	};

	VkSpecializationInfo specializationInfo = {
		.mapEntryCount = uint32_t(specializationEntries.size()),
		.pMapEntries   = specializationEntries.data(),
		.dataSize      = sizeof(specializationData),
		.pData		   = &specializationData,
	};

	VkComputePipelineCreateInfo computePipelineCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = {
			.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			.stage = VK_SHADER_STAGE_COMPUTE_BIT,
			.module = m_shaderModules[type],
			.pName = "main",
			.pSpecializationInfo = &specializationInfo
		},
		.layout = m_pipelineLayout,
	};

	VkPipeline result;

	VkResult res = vk.CreateComputePipelines(device(), VK_NULL_HANDLE, 1, &computePipelineCreateInfo, nullptr, &result);
	if (res != VK_SUCCESS) {
		vk_errorf( res, "vkCreateComputePipelines failed" );
		return VK_NULL_HANDLE;
	}

	return result;
}

void vulkan_free_compiler_memory()
{
#ifdef __GLIBC__
	malloc_trim( 0 );
#endif
}

void CVulkanDevice::compileAllPipelines(std::stop_token st)
{
	pthread_setname_np( pthread_self(), "gamescope-shdr" );

	// VALUE-initialised, not default-initialised, and that braced pair is
	// load-bearing: PipelineInfo_t is a plain aggregate with no member
	// initialisers, so `std::array<PipelineInfo_t, N> x;` leaves every field
	// indeterminate and the entries the SHADER() lines below do NOT set are
	// then read as a shader type and three loop bounds. SHADER_TYPE_EFFECTS_
	// PREVIEW has been such an entry since 2026-09-07 and got away with it
	// (whatever its layerCount happened to be was usually 0, so the loops
	// never ran); adding Bloom's three shader types made one of them come up
	// non-zero and the run aborted inside compilePipeline() on
	// m_shaderModules[garbage]. With `{}` an unlisted entry is all zeroes,
	// its `layerCount <= 0` loop body never executes, and the pipeline is
	// simply compiled on first use like any other -- which is what "not
	// listed here" was always meant to mean.
	std::array<PipelineInfo_t, SHADER_TYPE_COUNT> pipelineInfos{};
#define SHADER(type, layer_count, max_ycbcr, blur_layers) pipelineInfos[SHADER_TYPE_##type] = {SHADER_TYPE_##type, layer_count, max_ycbcr, blur_layers}
	SHADER(BLIT, k_nMaxLayers, k_nMaxYcbcrMask_ToPreCompile, 1);
	SHADER(BLUR, k_nMaxLayers, k_nMaxYcbcrMask_ToPreCompile, k_nMaxBlurLayers);
	SHADER(BLUR_COND, k_nMaxLayers, k_nMaxYcbcrMask_ToPreCompile, k_nMaxBlurLayers);
	SHADER(BLUR_FIRST_PASS, 1, 2, 1);
	SHADER(RCAS, k_nMaxLayers, k_nMaxYcbcrMask_ToPreCompile, 1);
	SHADER(EASU, 1, 1, 1);
	SHADER(NIS, 1, 1, 1);
	SHADER(DOWNSCALE, 1, 1, 1);
	SHADER(RGB_TO_NV12, 1, 1, 1);
	SHADER(EFFECTS_LAYER0, 1, 1, 1);
	SHADER(EFFECTS_MEASURE, 1, 1, 1);
	// Bloom's three (2026-09-08). Precompiled like the other two per-frame
	// effect passes so that switching Bloom on mid-game does not compile
	// three pipelines on the render thread; the Inspector's preview pass is
	// deliberately still absent, since it runs once when a settings page is
	// opened rather than per frame.
	SHADER(EFFECTS_BLOOM_DOWN, 1, 1, 1);
	SHADER(EFFECTS_BLOOM_BLURH, 1, 1, 1);
	SHADER(EFFECTS_BLOOM_BLURV, 1, 1, 1);
	SHADER(EFFECTS_SHARP_EDGES, 1, 1, 1);
	// The zoom's one (2026-09-14): precompiled because it is switched on
	// by a keypress mid-game, the one moment a pipeline compile must not
	// happen on the render thread.
	SHADER(ZOOM, 1, 1, 1);
	// Adaptive Brightness V2's three (2026-09-14), precompiled for the same
	// reason Bloom's are: switching it on mid-game must not compile
	// pipelines on the render thread.
	SHADER(EFFECTS_V2_DOWN, 1, 1, 1);
	SHADER(EFFECTS_V2_BOX1, 1, 1, 1);
	SHADER(EFFECTS_V2_BOX2, 1, 1, 1);
	// Stage 3 Clarity's two (2026-09-14), same reason.
	SHADER(EFFECTS_V2_BOX1_FINE, 1, 1, 1);
	SHADER(EFFECTS_V2_BOX2_FINE, 1, 1, 1);
	// Frame generation's ring copy (cs_fg_copy.comp): one tiny pipeline,
	// precompiled so switching frame generation on mid-game does not compile
	// on the render thread. (The FrameGen library builds its own pipelines
	// at init, which is a one-off on that same switch.)
	SHADER(FG_COPY, 1, 1, 1);
	// The 10-bit / fp16 variants: only a 10-bit / fp16 game ever uses them, but a
	// pipeline compile must not happen on the render thread mid-game. (The rgb10 one
	// has no module without the device feature, so it is not listed then.)
	if ( m_bSupportsStorageImageExtendedFormats )
		SHADER(FG_COPY_RGB10, 1, 1, 1);
	SHADER(FG_COPY_F16, 1, 1, 1);
	// The menu's live picture: switched on by opening the menu mid-game, so precompiled
	// for the same reason. The second is for a video-format game.
	SHADER(FG_CROP, 1, 2, 1);
	// Frame generation's stale real-frame probe: runs once per new game frame while generating.
	SHADER(FG_STALE_PROBE, 1, 1, 1);
#undef SHADER

	for (auto& info : pipelineInfos) {
		for (uint32_t layerCount = 1; layerCount <= info.layerCount; layerCount++) {
			for (uint32_t ycbcrMask = 0; ycbcrMask < info.ycbcrMask; ycbcrMask++) {
				for (uint32_t blur_layers = 1; blur_layers <= info.blurLayerCount; blur_layers++) {
					if (ycbcrMask >= (1u << (layerCount + 1)))
						continue;
					if (blur_layers > layerCount)
						continue;

					VkPipeline newPipeline = compilePipeline(layerCount, ycbcrMask, info.shaderType, blur_layers, info.compositeDebug, info.colorspaceMask, info.outputEOTF, info.itmEnable);
					{
						std::lock_guard<std::mutex> lock(m_pipelineMutex);
						PipelineInfo_t key = {info.shaderType, layerCount, ycbcrMask, blur_layers, info.compositeDebug};
						if (st.stop_requested()) return;
						auto result = m_pipelineMap.emplace(std::make_pair(key, newPipeline));
						if (!result.second)
							vk.DestroyPipeline(device(), newPipeline, nullptr);
					}
				}
			}
		}
	}
	vulkan_free_compiler_memory();
}

extern bool g_bSteamIsActiveWindow;

void CVulkanDevice::compileLater( std::vector<PipelineInfo_t> keys )
{
	for ( PipelineInfo_t &key : keys )
		key.compositeDebug = g_uCompositeDebug;
	m_bWarmRuns = false;
	m_warmThread = {};   // the last one ends first
	m_bWarmRuns = true;
	m_warmThread = std::jthread( [ this, keys = std::move( keys ) ]( std::stop_token st )
	{
		pthread_setname_np( pthread_self(), "gamescope-shdr" );
		for ( const PipelineInfo_t &key : keys )
		{
			if ( st.stop_requested() )
				return;
			{
				std::lock_guard<std::mutex> lock( m_pipelineMutex );
				if ( m_pipelineMap.contains( key ) )
					continue;
			}
			// Not under the lock: a frame may need another pipeline meanwhile.
			VkPipeline newPipeline = compilePipeline( key.layerCount, key.ycbcrMask, key.shaderType, key.blurLayerCount, key.compositeDebug, key.colorspaceMask, key.outputEOTF, key.itmEnable );
			std::lock_guard<std::mutex> lock( m_pipelineMutex );
			if ( !m_pipelineMap.emplace( key, newPipeline ).second )
				vk.DestroyPipeline( device(), newPipeline, nullptr );
		}
		vulkan_free_compiler_memory();
		m_bWarmRuns = false;
	} );
}

bool CVulkanDevice::compiled( std::vector<PipelineInfo_t> keys )
{
	std::lock_guard<std::mutex> lock( m_pipelineMutex );
	return std::ranges::all_of( keys, [ this ]( PipelineInfo_t key ) { key.compositeDebug = g_uCompositeDebug; return m_pipelineMap.contains( key ); } );
}

VkPipeline CVulkanDevice::pipeline(ShaderType type, uint32_t layerCount, uint32_t ycbcrMask, uint32_t blur_layers, uint32_t colorspace_mask, uint32_t output_eotf, bool itm_enable)
{
	uint32_t effective_debug = g_uCompositeDebug;
	if ( g_bSteamIsActiveWindow )
		effective_debug &= ~(CompositeDebugFlag::Heatmap | CompositeDebugFlag::Heatmap_MSWCG | CompositeDebugFlag::Heatmap_Hard);

	std::lock_guard<std::mutex> lock(m_pipelineMutex);
	PipelineInfo_t key = {type, layerCount, ycbcrMask, blur_layers, effective_debug, colorspace_mask, output_eotf, itm_enable};
	auto search = m_pipelineMap.find(key);
	if (search == m_pipelineMap.end())
	{
		VkPipeline result = compilePipeline(layerCount, ycbcrMask, type, blur_layers, effective_debug, colorspace_mask, output_eotf, itm_enable);
		m_pipelineMap[key] = result;
		return result;
	}
	else
	{
		return search->second;
	}
}


int32_t CVulkanDevice::findMemoryType( VkMemoryPropertyFlags properties, uint32_t requiredTypeBits )
{
	for ( uint32_t i = 0; i < m_memoryProperties.memoryTypeCount; i++ )
	{
		if ( ( ( 1 << i ) & requiredTypeBits ) == 0 )
			continue;
		
		if ( ( properties & m_memoryProperties.memoryTypes[ i ].propertyFlags ) != properties )
			continue;
		
		return i;
	}
	
	return -1;
}

std::unique_ptr<CVulkanCmdBuffer> CVulkanDevice::commandBuffer()
{
	std::unique_ptr<CVulkanCmdBuffer> cmdBuffer;
	if (m_unusedCmdBufs.empty())
	{
		VkCommandBuffer rawCmdBuffer;
		VkCommandBufferAllocateInfo commandBufferAllocateInfo = {
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			.commandPool = m_commandPool,
			.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			.commandBufferCount = 1
		};

		VkResult res = vk.AllocateCommandBuffers( device(), &commandBufferAllocateInfo, &rawCmdBuffer );
		if ( res != VK_SUCCESS )
		{
			vk_errorf( res, "vkAllocateCommandBuffers failed" );
			return nullptr;
		}

		cmdBuffer = std::make_unique<CVulkanCmdBuffer>(this, rawCmdBuffer, m_commandPool, queue(), queueFamily());
	}
	else
	{
		cmdBuffer = std::move(m_unusedCmdBufs.back());
		m_unusedCmdBufs.pop_back();
	}

	cmdBuffer->begin();
	return cmdBuffer;
}

std::unique_ptr<CVulkanCmdBuffer> CVulkanDevice::generalCommandBuffer()
{
	VkCommandBuffer rawCmdBuffer;
	VkCommandBufferAllocateInfo commandBufferAllocateInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = m_generalCommandPool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1
	};

	VkResult res = vk.AllocateCommandBuffers( device(), &commandBufferAllocateInfo, &rawCmdBuffer );
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkAllocateCommandBuffers failed" );
		return nullptr;
	}

	// ponytail: unlike commandBuffer() above, this always allocates fresh rather
	// than reusing m_unusedCmdBufs -- that freelist assumes every entry came from
	// the same VkCommandPool/queue family (m_commandPool/queue()), and mixing in
	// general-queue buffers would hand them back out through the compute-only
	// commandBuffer() factory. This path is only exercised once per frame while
	// the settings overlay is visible/fading, so a fresh alloc+free per frame is
	// cheap. If this ever needs to be hot, give it its own dedicated freelist
	// mirroring m_unusedCmdBufs/m_pendingCmdBufs instead.
	auto cmdBuffer = std::make_unique<CVulkanCmdBuffer>(this, rawCmdBuffer, m_generalCommandPool, generalQueue(), generalQueueFamily());
	cmdBuffer->begin();
	return cmdBuffer;
}

uint64_t CVulkanDevice::submitInternal( CVulkanCmdBuffer* cmdBuffer )
{
	cmdBuffer->end();

	// The seq no of the last submission.
	const uint64_t lastSubmissionSeqNo = m_submissionSeqNo++;

	// This is the seq no of the command buffer we are going to submit.
	const uint64_t nextSeqNo = lastSubmissionSeqNo + 1;

	std::vector<VkSemaphore> pSignalSemaphores;
	std::vector<uint64_t> ulSignalPoints;

	std::vector<VkPipelineStageFlags> uWaitStageFlags;
	std::vector<VkSemaphore> pWaitSemaphores;
	std::vector<uint64_t> ulWaitPoints;

	pSignalSemaphores.push_back( m_scratchTimelineSemaphore );
	ulSignalPoints.push_back( nextSeqNo );

	for ( auto &dep : cmdBuffer->GetExternalSignals() )
	{
		pSignalSemaphores.push_back( dep.pTimelineSemaphore->pVkSemaphore );
		ulSignalPoints.push_back( dep.ulPoint );
	}

	// Wait stages must be supported by the queue family this buffer is submitted
	// to (VUID-vkQueueSubmit-pWaitDstStageMask-00066). COLOR_ATTACHMENT_OUTPUT is
	// a graphics-only stage, so naming it unconditionally is invalid usage on the
	// compute-only queue that vulkan_composite() submits to -- which on this GPU
	// (RADV/Navi31: compute family 1, general family 0) is every composite.
	//
	// Upstream carries the unconditional form; it is latent there because upstream
	// rarely attaches external dependencies to a composite submission. Our overlay
	// attaches one EVERY frame (SettingsOverlay_WaitForRender /
	// FpsDisplay_WaitForRender), so the violation fires continuously. Caught by
	// VK_LAYER_KHRONOS_validation, not by inspection.
	const bool bGeneralQueue = cmdBuffer->queueFamily() == generalQueueFamily();
	const VkPipelineStageFlags uWaitStages = bGeneralQueue
		? ( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT )
		: ( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT );

	for ( auto &dep : cmdBuffer->GetExternalDependencies() )
	{
		pWaitSemaphores.push_back( dep.pTimelineSemaphore->pVkSemaphore );
		ulWaitPoints.push_back( dep.ulPoint );
		uWaitStageFlags.push_back( uWaitStages );
	}

	VkTimelineSemaphoreSubmitInfo timelineInfo = {
		.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
		// no need to ensure order of cmd buffer submission, we only have one queue
		.waitSemaphoreValueCount = static_cast<uint32_t>( ulWaitPoints.size() ),
		.pWaitSemaphoreValues = ulWaitPoints.data(),
		.signalSemaphoreValueCount = static_cast<uint32_t>( ulSignalPoints.size() ),
		.pSignalSemaphoreValues = ulSignalPoints.data(),
	};

	VkCommandBuffer rawCmdBuffer = cmdBuffer->rawBuffer();

	VkSubmitInfo submitInfo = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pNext = &timelineInfo,
		.waitSemaphoreCount = static_cast<uint32_t>( pWaitSemaphores.size() ),
		.pWaitSemaphores = pWaitSemaphores.data(),
		.pWaitDstStageMask = uWaitStageFlags.data(),
		.commandBufferCount = 1,
		.pCommandBuffers = &rawCmdBuffer,
		.signalSemaphoreCount = static_cast<uint32_t>( pSignalSemaphores.size() ),
		.pSignalSemaphores = pSignalSemaphores.data(),
	};

	vk_check( vk.QueueSubmit( cmdBuffer->queue(), 1, &submitInfo, VK_NULL_HANDLE ) );

	return nextSeqNo;
}

uint64_t CVulkanDevice::submit( std::unique_ptr<CVulkanCmdBuffer> cmdBuffer)
{
	uint64_t nextSeqNo = submitInternal(cmdBuffer.get());
	m_pendingCmdBufs.emplace(nextSeqNo, std::move(cmdBuffer));
	return nextSeqNo;
}

uint64_t CVulkanDevice::completedSeqNo()
{
	uint64_t currentSeqNo = 0;
	vk_check( vk.GetSemaphoreCounterValue(device(), m_scratchTimelineSemaphore, &currentSeqNo) );
	return currentSeqNo;
}

void CVulkanDevice::garbageCollect( void )
{
	uint64_t currentSeqNo;
	vk_check( vk.GetSemaphoreCounterValue(device(), m_scratchTimelineSemaphore, &currentSeqNo) );

	resetCmdBuffers(currentSeqNo);
}

VulkanTimelineSemaphore_t::~VulkanTimelineSemaphore_t()
{
	if ( pVkSemaphore != VK_NULL_HANDLE )
	{
		pDevice->vk.DestroySemaphore( pDevice->device(), pVkSemaphore, nullptr );
		pVkSemaphore = VK_NULL_HANDLE;
	}
}

int VulkanTimelineSemaphore_t::GetFd() const
{
	const VkSemaphoreGetFdInfoKHR semaphoreGetInfo =
	{
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
		.semaphore = pVkSemaphore,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
	};

	int32_t nFd = -1;
	VkResult res = VK_SUCCESS;
	if ( ( res = pDevice->vk.GetSemaphoreFdKHR( pDevice->device(), &semaphoreGetInfo, &nFd ) ) != VK_SUCCESS )
	{
		vk_errorf( res, "vkGetSemaphoreFdKHR failed" );
		return -1;
	}

	return nFd;
}

std::shared_ptr<VulkanTimelineSemaphore_t> CVulkanDevice::CreateTimelineSemaphore( uint64_t ulStartPoint, bool bShared )
{
	std::shared_ptr<VulkanTimelineSemaphore_t> pSemaphore = std::make_unique<VulkanTimelineSemaphore_t>();
	pSemaphore->pDevice = this;

	VkSemaphoreCreateInfo createInfo =
	{
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
	};

	VkSemaphoreTypeCreateInfo typeInfo =
	{
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.pNext = std::exchange( createInfo.pNext, &typeInfo ),
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
		.initialValue = ulStartPoint,
	};

	VkExportSemaphoreCreateInfo exportInfo =
	{
		.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
		.pNext = bShared ? std::exchange( createInfo.pNext, &exportInfo ) : nullptr,
		// This is a syncobj fd for any drivers using syncobj.
		.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
	};

	VkResult res;
	if ( ( res = vk.CreateSemaphore( m_device, &createInfo, nullptr, &pSemaphore->pVkSemaphore ) ) != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateSemaphore failed" );
		return nullptr;
	}

	return pSemaphore;
}

std::shared_ptr<VulkanTimelineSemaphore_t> CVulkanDevice::ImportTimelineSemaphore( gamescope::CTimeline *pTimeline )
{
	std::shared_ptr<VulkanTimelineSemaphore_t> pSemaphore = std::make_unique<VulkanTimelineSemaphore_t>();
	pSemaphore->pDevice = this;

	const VkSemaphoreTypeCreateInfo typeInfo =
	{
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
	};

	const VkSemaphoreCreateInfo createInfo =
	{
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		.pNext = &typeInfo,
	};

	VkResult res;
	if ( ( res = vk.CreateSemaphore( m_device, &createInfo, nullptr, &pSemaphore->pVkSemaphore ) ) != VK_SUCCESS )
	{
		vk_errorf( res, "vkCreateSemaphore failed" );
		return nullptr;
	}

    // "Importing a semaphore payload from a file descriptor transfers
    // ownership of the file descriptor from the application to the Vulkan
    // implementation. The application must not perform any operations on
    // the file descriptor after a successful import."
	//
	// Thus, we must dup.

	VkImportSemaphoreFdInfoKHR importFdInfo =
	{
		.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
		.pNext = nullptr,
		.semaphore = pSemaphore->pVkSemaphore,
		.flags = 0, // not temporary
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
		.fd = dup( pTimeline->GetSyncobjFd() ),
	};
	if ( ( res = vk.ImportSemaphoreFdKHR( m_device, &importFdInfo ) ) != VK_SUCCESS )
	{
		vk_errorf( res, "vkImportSemaphoreFdKHR failed" );
		return nullptr;
	}

	return pSemaphore;
}

void CVulkanCmdBuffer::AddDependency( std::shared_ptr<VulkanTimelineSemaphore_t> pTimelineSemaphore, uint64_t ulPoint )
{
	m_ExternalDependencies.emplace_back( std::move( pTimelineSemaphore ), ulPoint );
}

void CVulkanCmdBuffer::AddSignal( std::shared_ptr<VulkanTimelineSemaphore_t> pTimelineSemaphore, uint64_t ulPoint )
{
	m_ExternalSignals.emplace_back( std::move( pTimelineSemaphore ), ulPoint );
}

void CVulkanDevice::wait(uint64_t sequence, bool reset)
{
	if (m_submissionSeqNo == sequence)
		m_uploadBufferOffset = 0;

	VkSemaphoreWaitInfo waitInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
		.semaphoreCount = 1,
		.pSemaphores = &m_scratchTimelineSemaphore,
		.pValues = &sequence,
	} ;

	vk_check( vk.WaitSemaphores( device(), &waitInfo, ~0ull ) );

	if (reset)
		resetCmdBuffers(sequence);
}

void CVulkanDevice::waitIdle(bool reset)
{
	wait(m_submissionSeqNo, reset);
}

void CVulkanDevice::resetCmdBuffers(uint64_t sequence)
{
	auto last = m_pendingCmdBufs.find(sequence);
	if (last == m_pendingCmdBufs.end())
		return;

	for (auto it = m_pendingCmdBufs.begin(); ; it++)
	{
		it->second->reset();
		m_unusedCmdBufs.push_back(std::move(it->second));
		if (it == last)
			break;
	}

	m_pendingCmdBufs.erase(m_pendingCmdBufs.begin(), ++last);
}

CVulkanCmdBuffer::CVulkanCmdBuffer(CVulkanDevice *parent, VkCommandBuffer cmdBuffer, VkCommandPool cmdPool, VkQueue queue, uint32_t queueFamily)
	: m_cmdBuffer(cmdBuffer), m_device(parent), m_cmdPool(cmdPool), m_queue(queue), m_queueFamily(queueFamily)
{
}

CVulkanCmdBuffer::~CVulkanCmdBuffer()
{
	// Must free from the pool this buffer was actually allocated from -- was
	// unconditionally m_device->commandPool() (the compute pool) before, which
	// only happened to be correct because nothing but commandBuffer() ever
	// constructed one of these. generalCommandBuffer() breaks that assumption.
	m_device->vk.FreeCommandBuffers(m_device->device(), m_cmdPool, 1, &m_cmdBuffer);
}

void CVulkanCmdBuffer::reset()
{
	vk_check( m_device->vk.ResetCommandBuffer(m_cmdBuffer, 0) );
	m_textureRefs.clear();
	m_textureState.clear();

	m_ExternalDependencies.clear();
	m_ExternalSignals.clear();
}

void CVulkanCmdBuffer::begin()
{
	VkCommandBufferBeginInfo commandBufferBeginInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
	};

	vk_check( m_device->vk.BeginCommandBuffer(m_cmdBuffer, &commandBufferBeginInfo) );

	clearState();
}

void CVulkanCmdBuffer::end()
{
	insertBarrier(true);
	vk_check( m_device->vk.EndCommandBuffer(m_cmdBuffer) );
}

void CVulkanCmdBuffer::bindTexture(uint32_t slot, gamescope::Rc<CVulkanTexture> texture)
{
	m_boundTextures[slot] = texture.get();
	if (texture)
		m_textureRefs.emplace_back(std::move(texture));
}

void CVulkanCmdBuffer::bindColorMgmtLuts(uint32_t slot, gamescope::Rc<CVulkanTexture> lut1d, gamescope::Rc<CVulkanTexture> lut3d)
{
	m_shaperLut[slot] = lut1d.get();
	m_lut3D[slot] = lut3d.get();

	if (lut1d != nullptr)
		m_textureRefs.emplace_back(std::move(lut1d));
	if (lut3d != nullptr)
		m_textureRefs.emplace_back(std::move(lut3d));
}

void CVulkanCmdBuffer::setTextureSrgb(uint32_t slot, bool srgb)
{
	m_useSrgb[slot] = srgb;
}

void CVulkanCmdBuffer::setSamplerNearest(uint32_t slot, bool nearest)
{
	m_samplerState[slot].bNearest = nearest;
}

void CVulkanCmdBuffer::setSamplerUnnormalized(uint32_t slot, bool unnormalized)
{
	m_samplerState[slot].bUnnormalized = unnormalized;
}

void CVulkanCmdBuffer::bindTarget(gamescope::Rc<CVulkanTexture> target)
{
	m_target = target.get();
	if (target)
		m_textureRefs.emplace_back(std::move(target));
}

void CVulkanCmdBuffer::clearState()
{
	for (auto& texture : m_boundTextures)
		texture = nullptr;

	for (auto& sampler : m_samplerState)
		sampler = {};

	m_target = nullptr;
	m_useSrgb.reset();

	// The LUT pointers are raw and non-owning. A recycled command buffer must not
	// carry a previous composite's pointers: that texture may be freed by now, and
	// dispatch() writes m_lut3D[i]->srgbView() into the descriptor. Frame
	// generation's compute passes never call bindColorMgmtLuts(), so they would
	// hand the driver a garbage view. Composites re-bind their LUTs after begin().
	m_shaperLut.fill(nullptr);
	m_lut3D.fill(nullptr);
}

template<class PushData, class... Args>
void CVulkanCmdBuffer::uploadConstants(Args&&... args)
{
	PushData data(std::forward<Args>(args)...);

	auto [ptr, offset] = m_device->uploadBufferData(sizeof(data));
	m_renderBufferOffset = offset;
	memcpy(ptr, &data, sizeof(data));
}

void CVulkanCmdBuffer::bindPipeline(VkPipeline pipeline)
{
	m_device->vk.CmdBindPipeline(m_cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
}

void CVulkanCmdBuffer::dispatch(uint32_t x, uint32_t y, uint32_t z)
{
	for (auto src : m_boundTextures)
	{
		if (src)
			prepareSrcImage(src);
	}
	assert(m_target != nullptr);
	prepareDestImage(m_target);
	insertBarrier();

	VkDescriptorSet descriptorSet = m_device->descriptorSet();

	std::array<VkWriteDescriptorSet, 7> writeDescriptorSets;
	std::array<VkDescriptorImageInfo, VKR_SAMPLER_SLOTS> imageDescriptors = {};
	std::array<VkDescriptorImageInfo, VKR_SAMPLER_SLOTS> ycbcrImageDescriptors = {};
	std::array<VkDescriptorImageInfo, VKR_TARGET_SLOTS> targetDescriptors = {};
	std::array<VkDescriptorImageInfo, VKR_LUT3D_COUNT> shaperLutDescriptor = {};
	std::array<VkDescriptorImageInfo, VKR_LUT3D_COUNT> lut3DDescriptor = {};
	VkDescriptorBufferInfo scratchDescriptor = {};

	writeDescriptorSets[0] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 0,
		.dstArrayElement = 0,
		.descriptorCount = 1,
		.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
		.pBufferInfo = &scratchDescriptor,
	};

	writeDescriptorSets[1] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 1,
		.dstArrayElement = 0,
		.descriptorCount = 1,
		.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		.pImageInfo = &targetDescriptors[0],
	};

	writeDescriptorSets[2] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 2,
		.dstArrayElement = 0,
		.descriptorCount = 1,
		.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
		.pImageInfo = &targetDescriptors[1],
	};

	writeDescriptorSets[3] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 3,
		.dstArrayElement = 0,
		.descriptorCount = imageDescriptors.size(),
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.pImageInfo = imageDescriptors.data(),
	};

	writeDescriptorSets[4] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 4,
		.dstArrayElement = 0,
		.descriptorCount = ycbcrImageDescriptors.size(),
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.pImageInfo = ycbcrImageDescriptors.data(),
	};

	writeDescriptorSets[5] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 5,
		.dstArrayElement = 0,
		.descriptorCount = shaperLutDescriptor.size(),
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.pImageInfo = shaperLutDescriptor.data(),
	};

	writeDescriptorSets[6] = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = descriptorSet,
		.dstBinding = 6,
		.dstArrayElement = 0,
		.descriptorCount = lut3DDescriptor.size(),
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.pImageInfo = lut3DDescriptor.data(),
	};

	scratchDescriptor.buffer = m_device->m_uploadBuffer;
	scratchDescriptor.offset = m_renderBufferOffset;
	scratchDescriptor.range = VK_WHOLE_SIZE;

	for (uint32_t i = 0; i < VKR_SAMPLER_SLOTS; i++)
	{
		imageDescriptors[i].sampler = m_device->sampler(m_samplerState[i]);
		imageDescriptors[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		ycbcrImageDescriptors[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		if (m_boundTextures[i] == nullptr)
			continue;

		VkImageView view = m_useSrgb[i] ? m_boundTextures[i]->srgbView() : m_boundTextures[i]->linearView();

		if (m_boundTextures[i]->format() == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM)
			ycbcrImageDescriptors[i].imageView = view;
		else
			imageDescriptors[i].imageView = view;
	}

	for (uint32_t i = 0; i < VKR_LUT3D_COUNT; i++)
	{
		SamplerState linearState;
		linearState.bNearest = false;
		linearState.bUnnormalized = false;
		SamplerState nearestState; // TODO(Josh): Probably want to do this when I bring in tetrahedral interpolation.
		nearestState.bNearest = true;
		nearestState.bUnnormalized = false;

		shaperLutDescriptor[i].sampler = m_device->sampler(linearState);
		shaperLutDescriptor[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		// TODO(Josh): I hate the fact that srgbView = view *as* raw srgb and treat as linear.
		// I need to change this, it's so utterly stupid and confusing.
		shaperLutDescriptor[i].imageView = m_shaperLut[i] ? m_shaperLut[i]->srgbView() : VK_NULL_HANDLE;

		lut3DDescriptor[i].sampler = m_device->sampler(nearestState);
		lut3DDescriptor[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		lut3DDescriptor[i].imageView = m_lut3D[i] ? m_lut3D[i]->srgbView() : VK_NULL_HANDLE;
	}

	if (!m_target->isYcbcr())
	{
		targetDescriptors[0].imageView = m_target->srgbView();
		targetDescriptors[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	}
	else
	{
		targetDescriptors[0].imageView = m_target->lumaView();
		targetDescriptors[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		targetDescriptors[1].imageView = m_target->chromaView();
		targetDescriptors[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	}

	m_device->vk.UpdateDescriptorSets(m_device->device(), writeDescriptorSets.size(), writeDescriptorSets.data(), 0, nullptr);

	m_device->vk.CmdBindDescriptorSets(m_cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, m_device->pipelineLayout(), 0, 1, &descriptorSet, 0, nullptr);

	m_device->vk.CmdDispatch(m_cmdBuffer, x, y, z);

	markDirty(m_target);
}

void CVulkanCmdBuffer::copyImage(gamescope::Rc<CVulkanTexture> src, gamescope::Rc<CVulkanTexture> dst)
{
	assert(src->width() == dst->width());
	assert(src->height() == dst->height());
	prepareSrcImage(src.get());
	prepareDestImage(dst.get());
	insertBarrier();

	VkImageCopy region = {
		.srcSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.layerCount = 1
		},
		.dstSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.layerCount = 1
		},
		.extent = {
			.width = src->width(),
			.height = src->height(),
			.depth = 1
		},
	};

	m_device->vk.CmdCopyImage(m_cmdBuffer, src->vkImage(), VK_IMAGE_LAYOUT_GENERAL, dst->vkImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &region);

	markDirty(dst.get());
	m_textureRefs.emplace_back(std::move(src));
	m_textureRefs.emplace_back(std::move(dst));
}

void CVulkanCmdBuffer::copyImageRegion(gamescope::Rc<CVulkanTexture> src, uint32_t srcX, uint32_t srcY, gamescope::Rc<CVulkanTexture> dst)
{
	assert(srcX + dst->width() <= src->width());
	assert(srcY + dst->height() <= src->height());
	prepareSrcImage(src.get());
	prepareDestImage(dst.get());
	insertBarrier();

	VkImageCopy region = {
		.srcSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.layerCount = 1
		},
		.srcOffset = { (int32_t)srcX, (int32_t)srcY, 0 },
		.dstSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.layerCount = 1
		},
		.extent = {
			.width = dst->width(),
			.height = dst->height(),
			.depth = 1
		},
	};

	m_device->vk.CmdCopyImage(m_cmdBuffer, src->vkImage(), VK_IMAGE_LAYOUT_GENERAL, dst->vkImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &region);

	markDirty(dst.get());
	m_textureRefs.emplace_back(std::move(src));
	m_textureRefs.emplace_back(std::move(dst));
}

void CVulkanCmdBuffer::copyBufferToImage(VkBuffer buffer, VkDeviceSize offset, uint32_t stride, gamescope::Rc<CVulkanTexture> dst)
{
	prepareDestImage(dst.get());
	insertBarrier();
	VkBufferImageCopy region = {
		.bufferOffset = offset,
		.bufferRowLength = stride,
		.imageSubresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.layerCount = 1,
		},
		.imageExtent = {
			.width = dst->width(),
			.height = dst->height(),
			.depth = dst->depth(),
		},
	};

	m_device->vk.CmdCopyBufferToImage(m_cmdBuffer, buffer, dst->vkImage(), VK_IMAGE_LAYOUT_GENERAL, 1, &region);

	markDirty(dst.get());

	m_textureRefs.emplace_back(std::move(dst));
}

void CVulkanCmdBuffer::prepareSrcImage(CVulkanTexture *image)
{
	auto result = m_textureState.emplace(image, TextureState());
	// no need to reimport if the image didn't change
	if (!result.second)
		return;
	// using the swapchain image as a source without writing to it doesn't make any sense
	assert(image->outputImage() == false);
	result.first->second.needsImport = image->externalImage();
	result.first->second.needsExport = image->externalImage();
}

void CVulkanCmdBuffer::prepareDestImage(CVulkanTexture *image)
{
	auto result = m_textureState.emplace(image, TextureState());
	// no need to discard if the image is already image/in the correct layout
	if (!result.second)
		return;
	result.first->second.discarded = true;
	result.first->second.needsExport = image->externalImage();
	result.first->second.needsPresentLayout = image->outputImage();
}

void CVulkanCmdBuffer::discardImage(CVulkanTexture *image)
{
	auto result = m_textureState.emplace(image, TextureState());
	if (!result.second)
		return;
	result.first->second.discarded = true;
}

void CVulkanCmdBuffer::markDirty(CVulkanTexture *image)
{
	auto result = m_textureState.find(image);
	// image should have been prepared already
	assert(result !=  m_textureState.end());
	result->second.dirty = true;
}

void CVulkanCmdBuffer::insertBarrier(bool flush)
{
	std::vector<VkImageMemoryBarrier> barriers;

	uint32_t externalQueue = m_device->supportsModifiers() ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL_KHR;

	VkImageSubresourceRange subResRange =
	{
		.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
		.levelCount = 1,
		.layerCount = 1
	};

	for (auto& pair : m_textureState)
	{
		CVulkanTexture *image = pair.first;
		TextureState& state = pair.second;
		assert(!flush || !state.needsImport);

		bool isExport = flush && state.needsExport;
		bool isPresent = flush && state.needsPresentLayout;

		if (!state.discarded && !state.dirty && !state.needsImport && !isExport && !isPresent)
			continue;

		const VkAccessFlags write_bits = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		const VkAccessFlags read_bits = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

		if (image->queueFamily == VK_QUEUE_FAMILY_IGNORED)
			image->queueFamily = m_queueFamily;

		// A CONCURRENT image (createFlags::bGeneralQueueShared) is usable from
		// every family it was created with, so it has no owner to transfer.
		// Emitting a transfer for one is invalid usage, and the tracked
		// image->queueFamily would be a lie anyway: these images are written
		// from the general queue behind insertBarrier()'s back.
		const bool bConcurrent = image->generalQueueShared();

		VkImageMemoryBarrier memoryBarrier =
		{
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.srcAccessMask = state.dirty ? write_bits : 0u,
			.dstAccessMask = flush ? 0u : read_bits | write_bits,
			.oldLayout = state.discarded ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
			.newLayout = isPresent ? GetBackend()->GetPresentLayout() : VK_IMAGE_LAYOUT_GENERAL,
			.srcQueueFamilyIndex = bConcurrent ? VK_QUEUE_FAMILY_IGNORED : isExport ? image->queueFamily : state.needsImport ? externalQueue : image->queueFamily,
			.dstQueueFamilyIndex = bConcurrent ? VK_QUEUE_FAMILY_IGNORED : isExport ? externalQueue : state.needsImport ? m_queueFamily : m_queueFamily,
			.image = image->vkImage(),
			.subresourceRange = subResRange
		};

		barriers.push_back(memoryBarrier);

		state.discarded = false;
		state.dirty = false;
		state.needsImport = false;
	}

	// TODO replace VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
	m_device->vk.CmdPipelineBarrier(m_cmdBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
									0, 0, nullptr, 0, nullptr, barriers.size(), barriers.data());
}

CVulkanDevice g_device;

static bool allDMABUFsEqual( wlr_dmabuf_attributes *pDMA )
{
	if ( pDMA->n_planes == 1 )
		return true;

	struct stat first_stat;
	if ( fstat( pDMA->fd[0], &first_stat ) != 0 )
	{
		vk_log.errorf_errno( "fstat failed" );
		return false;
	}

	for ( int i = 1; i < pDMA->n_planes; ++i )
	{
		struct stat plane_stat;
		if ( fstat( pDMA->fd[i], &plane_stat ) != 0 )
		{
			vk_log.errorf_errno( "fstat failed" );
			return false;
		}
		if ( plane_stat.st_ino != first_stat.st_ino )
			return false;
	}

	return true;
}

static VkResult getModifierProps( const VkImageCreateInfo *imageInfo, uint64_t modifier, VkExternalImageFormatProperties *externalFormatProps)
{
	VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifierFormatInfo = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
		.drmFormatModifier = modifier,
		.sharingMode = imageInfo->sharingMode,
	};

	VkPhysicalDeviceExternalImageFormatInfo externalImageFormatInfo = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
		.pNext = &modifierFormatInfo,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
	};

	VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
		.pNext = &externalImageFormatInfo,
		.format = imageInfo->format,
		.type = imageInfo->imageType,
		.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
		.usage = imageInfo->usage,
		.flags = imageInfo->flags,
	};

	const VkImageFormatListCreateInfo *readonlyList = pNextFind<VkImageFormatListCreateInfo>(imageInfo, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
	VkImageFormatListCreateInfo formatList = {};
	if ( readonlyList != nullptr )
	{
		formatList = *readonlyList;
		formatList.pNext = std::exchange(imageFormatInfo.pNext, &formatList);
	}

	VkImageFormatProperties2 imageProps = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
		.pNext = externalFormatProps,
	};

	return g_device.vk.GetPhysicalDeviceImageFormatProperties2(g_device.physDev(), &imageFormatInfo, &imageProps);
}

static VkImageViewType VulkanImageTypeToViewType(VkImageType type)
{
	switch (type)
	{
		case VK_IMAGE_TYPE_1D: return VK_IMAGE_VIEW_TYPE_1D;
		case VK_IMAGE_TYPE_2D: return VK_IMAGE_VIEW_TYPE_2D;
		case VK_IMAGE_TYPE_3D: return VK_IMAGE_VIEW_TYPE_3D;
		default: abort();
	}
}

bool CVulkanTexture::BInit( uint32_t width, uint32_t height, uint32_t depth, uint32_t drmFormat, createFlags flags, wlr_dmabuf_attributes *pDMA /* = nullptr */,  uint32_t contentWidth /* = 0 */, uint32_t contentHeight /* =  0 */, CVulkanTexture *pExistingImageToReuseMemory, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb )
{
	m_pBackendFb = std::move( pBackendFb );
	m_drmFormat = drmFormat;
	VkResult res = VK_ERROR_INITIALIZATION_FAILED;

	VkImageTiling tiling = (flags.bMappable || flags.bLinear) ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;
	VkImageUsageFlags usage = 0;
	VkMemoryPropertyFlags properties;

	if ( flags.bSampled == true )
	{
		usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
	}

	if ( flags.bStorage == true )
	{
		usage |= VK_IMAGE_USAGE_STORAGE_BIT;
	}

	if ( flags.bColorAttachment == true )
	{
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}

	if ( flags.bFlippable == true )
	{
		flags.bExportable = true;
	}

	if ( flags.bTransferSrc == true )
	{
		usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	}

	if ( flags.bTransferDst == true )
	{
		usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	}

	if ( flags.bMappable == true )
	{
		properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
	}
	else
	{
		properties = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	}

	if ( flags.bOutputImage == true )
	{
		m_bOutputImage = true;	
	}

	m_bExternal = pDMA || flags.bExportable == true;

	// See createFlags::bGeneralQueueShared. Only actually go CONCURRENT when
	// the two families really are distinct -- when they are the same family
	// (some Intel/NVIDIA setups) EXCLUSIVE is already correct, and CONCURRENT
	// with duplicate indices is invalid usage.
	const uint32_t uSharedQueueFamilies[2] = { g_device.queueFamily(), g_device.generalQueueFamily() };
	m_bGeneralQueueShared = flags.bGeneralQueueShared && uSharedQueueFamilies[0] != uSharedQueueFamilies[1];

	// Possible extensions for below
	wsi_image_create_info wsiImageCreateInfo = {};
	VkExternalMemoryImageCreateInfo externalImageCreateInfo = {};
	VkImageDrmFormatModifierExplicitCreateInfoEXT modifierInfo = {};
	VkSubresourceLayout modifierPlaneLayouts[4] = {};
	VkImageDrmFormatModifierListCreateInfoEXT modifierListInfo = {};
	
	VkImageCreateInfo imageInfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = flags.imageType,
		.format = DRMFormatToVulkan(drmFormat, false),
		.extent = {
			.width = width,
			.height = height,
			.depth = depth,
		},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = tiling,
		.usage = usage,
		.sharingMode = m_bGeneralQueueShared ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
		.queueFamilyIndexCount = m_bGeneralQueueShared ? 2u : 0u,
		.pQueueFamilyIndices = m_bGeneralQueueShared ? uSharedQueueFamilies : nullptr,
	};

	assert( imageInfo.format != VK_FORMAT_UNDEFINED );

	std::array<VkFormat, 2> formats = {
		DRMFormatToVulkan(drmFormat, false),
		DRMFormatToVulkan(drmFormat, true),
	};

	VkImageFormatListCreateInfo formatList = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
		.viewFormatCount = (uint32_t)formats.size(),
		.pViewFormats = formats.data(),
	};

	if ( formats[0] != formats[1] )
	{
		formatList.pNext = std::exchange(imageInfo.pNext, &formatList);
		imageInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	}

	if ( pDMA != nullptr )
	{
		assert( drmFormat == pDMA->format );
	}

	if ( g_device.supportsModifiers() && pDMA && pDMA->modifier != DRM_FORMAT_MOD_INVALID )
	{
		VkExternalImageFormatProperties externalImageProperties = {
			.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
		};

		res = getModifierProps( &imageInfo, pDMA->modifier, &externalImageProperties );
		if ( res != VK_SUCCESS && res != VK_ERROR_FORMAT_NOT_SUPPORTED ) {
			vk_errorf( res, "getModifierProps failed" );
			return false;
		}

		if ( res == VK_SUCCESS &&
		     ( externalImageProperties.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT ) )
		{
			modifierInfo = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
				.pNext = std::exchange(imageInfo.pNext, &modifierInfo),
				.drmFormatModifier = pDMA->modifier,
				.drmFormatModifierPlaneCount = uint32_t(pDMA->n_planes),
				.pPlaneLayouts = modifierPlaneLayouts,
			};

			for ( int i = 0; i < pDMA->n_planes; ++i )
			{
				modifierPlaneLayouts[i].offset = pDMA->offset[i];
				modifierPlaneLayouts[i].rowPitch = pDMA->stride[i];
			}

			imageInfo.tiling = tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
		}
	}

	std::vector<uint64_t> modifiers = {};
	// TODO(JoshA): Move this code to backend for making flippable image.
	if ( GetBackend()->UsesModifiers() && flags.bFlippable && g_device.supportsModifiers() && !pDMA )
	{
		assert( drmFormat != DRM_FORMAT_INVALID );

		uint64_t linear = DRM_FORMAT_MOD_LINEAR;

		const uint64_t *possibleModifiers;
		size_t numPossibleModifiers;
		if ( flags.bLinear )
		{
			possibleModifiers = &linear;
			numPossibleModifiers = 1;
		}
		else
		{
			std::span<const uint64_t> modifiers = GetBackend()->GetSupportedModifiers( drmFormat );
			assert( !modifiers.empty() );
			possibleModifiers = modifiers.data();
			numPossibleModifiers = modifiers.size();
		}

		for ( size_t i = 0; i < numPossibleModifiers; i++ )
		{
			uint64_t modifier = possibleModifiers[i];

			// A nested host offers every modifier it can sample, not only what its display
			// planes take. Left alone, the driver picks a pipe-aligned DCC modifier here that
			// KMS refuses, so the host cannot scan the image out, and Hyprland retries with a
			// modeset on every frame (superdoc/features/backend-wayland.md). Uncompressed
			// images have no such limit and no metadata that a plane could read stale.
			// This is the Off case of "Compress output images" (default On, which skips the
			// filter: the driver's own pick, as in upstream gamescope).
			if ( flags.bOutputImage && !vulkan_compress_output_images() &&
			     GetBackend()->HostMayScanOutOutputImages() &&
			     IS_AMD_FMT_MOD( modifier ) && AMD_FMT_MOD_GET( DCC, modifier ) )
				continue;

			VkExternalImageFormatProperties externalFormatProps = {
				.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
			};
			res = getModifierProps( &imageInfo, modifier, &externalFormatProps );
			if ( res == VK_ERROR_FORMAT_NOT_SUPPORTED )
				continue;
			else if ( res != VK_SUCCESS ) {
				vk_errorf( res, "getModifierProps failed" );
				return false;
			}

			if ( !( externalFormatProps.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT ) )
				continue;

			modifiers.push_back( modifier );
		}

		assert( modifiers.size() > 0 );

		modifierListInfo = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
			.pNext = std::exchange(imageInfo.pNext, &modifierListInfo),
			.drmFormatModifierCount = uint32_t(modifiers.size()),
			.pDrmFormatModifiers = modifiers.data(),
		};

		externalImageCreateInfo = {
			.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
			.pNext = std::exchange(imageInfo.pNext, &externalImageCreateInfo),
			.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
		};

		imageInfo.tiling = tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
	}

	if ( flags.bFlippable == true && tiling != VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT )
	{
		// We want to scan-out the image
		wsiImageCreateInfo = {
			.sType = VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA,
			.pNext = std::exchange(imageInfo.pNext, &wsiImageCreateInfo),
			.scanout = VK_TRUE,
		};
	}
	
	if ( pDMA != nullptr )
	{
		externalImageCreateInfo = {
			.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
			.pNext = std::exchange(imageInfo.pNext, &externalImageCreateInfo),
			.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
		};
	}

	m_width = width;
	m_height = height;
	m_depth = depth;

	if (contentWidth && contentHeight)
	{
		m_contentWidth = contentWidth;
		m_contentHeight = contentHeight;
	}
	else
	{
		m_contentWidth = width;
		m_contentHeight = height;
	}

	m_format = imageInfo.format;

	res = g_device.vk.CreateImage(g_device.device(), &imageInfo, nullptr, &m_vkImage);
	if (res != VK_SUCCESS) {
		vk_errorf( res, "vkCreateImage failed" );
		return false;
	}
	
	VkMemoryRequirements memRequirements;
	g_device.vk.GetImageMemoryRequirements(g_device.device(), m_vkImage, &memRequirements);

	VkMemoryAllocateInfo allocInfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = memRequirements.size,
		.memoryTypeIndex = uint32_t(g_device.findMemoryType(properties, memRequirements.memoryTypeBits)),
	};

	m_size = allocInfo.allocationSize;

	VkDeviceMemory memoryHandle = VK_NULL_HANDLE;

	if ( pExistingImageToReuseMemory == nullptr )
	{
		// Possible pNexts
		VkImportMemoryFdInfoKHR importMemoryInfo = {};
		VkExportMemoryAllocateInfo memory_export_info = {};
		VkMemoryDedicatedAllocateInfo memory_dedicated_info = {};
		struct wsi_memory_allocate_info memory_wsi_info = {};

		// Why: RADV keeps WSI-flagged memory out of its global BO list, so an output
		// image is only listed in submissions that use it. When the host's scanout pins
		// and moves the exported image, a submission that does not list it can make the
		// kernel clear its mapping (amdgpu_vm_handle_moved, reservation held by the
		// display side), and a queued write then faults. Without the flag the image
		// stays in the global list. Only done where a host may scan it out.
		if ( flags.bFlippable == true && !GetBackend()->HostMayScanOutOutputImages() )
		{
			memory_wsi_info = {
				.sType = VK_STRUCTURE_TYPE_WSI_MEMORY_ALLOCATE_INFO_MESA,
				.pNext = std::exchange(allocInfo.pNext, &memory_wsi_info),
			};
		}

		if ( flags.bExportable == true || pDMA != nullptr )
		{
			memory_dedicated_info = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
				.pNext = std::exchange(allocInfo.pNext, &memory_dedicated_info),
				.image = m_vkImage,
			};
		}
		
		if ( flags.bExportable == true && pDMA == nullptr )
		{
			// We'll export it to DRM
			memory_export_info = {
				.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
				.pNext = std::exchange(allocInfo.pNext, &memory_export_info),
				.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
			};
		}
		
		if ( pDMA != nullptr )
		{
			// TODO: multi-planar DISTINCT DMA-BUFs support (see vkBindImageMemory2
			// and VkBindImagePlaneMemoryInfo)
			assert( allDMABUFsEqual( pDMA ) );

			// Importing memory from a FD transfers ownership of the FD
			int fd = dup( pDMA->fd[0] );
			if ( fd < 0 )
			{
				vk_log.errorf_errno( "dup failed" );
				return false;
			}

			// Memory already provided by pDMA
			importMemoryInfo = {
					.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
					.pNext = std::exchange(allocInfo.pNext, &importMemoryInfo),
					.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
					.fd = fd,
			};
		}
		
		res = g_device.vk.AllocateMemory( g_device.device(), &allocInfo, nullptr, &memoryHandle );
		if ( res != VK_SUCCESS )
		{
			vk_errorf( res, "vkAllocateMemory failed" );
			if ( pDMA != nullptr )
			{
				// When import doesn't succeed, the driver hasn't taken ownership of the FD
				// Close it so it doesn't become an FD leak
				close( importMemoryInfo.fd );
			}
			return false;
		}

		m_vkImageMemory = memoryHandle;
	}
	else
	{
		vk_log.infof("%d vs %d!", (int)pExistingImageToReuseMemory->m_size, (int)m_size);
		assert(pExistingImageToReuseMemory->m_size >= m_size);

		memoryHandle = pExistingImageToReuseMemory->m_vkImageMemory;
		m_vkImageMemory = VK_NULL_HANDLE;
	}
	
	res = g_device.vk.BindImageMemory( g_device.device(), m_vkImage, memoryHandle, 0 );
	if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkBindImageMemory failed" );
		return false;
	}

	if ( flags.bMappable == true )
	{
		assert( tiling != VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT );
		const VkImageSubresource image_subresource = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
		};
		VkSubresourceLayout image_layout;
		g_device.vk.GetImageSubresourceLayout(g_device.device(), m_vkImage, &image_subresource, &image_layout);

		m_unRowPitch = image_layout.rowPitch;

		if (isYcbcr())
		{
			const VkImageSubresource lumaSubresource = {
				.aspectMask = VK_IMAGE_ASPECT_PLANE_0_BIT,
			};
			VkSubresourceLayout lumaLayout;
			g_device.vk.GetImageSubresourceLayout(g_device.device(), m_vkImage, &lumaSubresource, &lumaLayout);

			m_lumaOffset = lumaLayout.offset;
			m_lumaPitch = lumaLayout.rowPitch;

			const VkImageSubresource chromaSubresource = {
				.aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT,
			};
			VkSubresourceLayout chromaLayout;
			g_device.vk.GetImageSubresourceLayout(g_device.device(), m_vkImage, &chromaSubresource, &chromaLayout);

			m_chromaOffset = chromaLayout.offset;
			m_chromaPitch = chromaLayout.rowPitch;
		}
	}
	
	if ( flags.bExportable == true )
	{
		// We assume we own the memory when doing this right now.
		// We could support the import scenario as well if needed (but we
		// already have a DMA-BUF in that case).
		assert( pDMA == nullptr );

		struct wlr_dmabuf_attributes dmabuf = {
			.width = int(width),
			.height = int(height),
			.format = drmFormat,
		};
		assert( dmabuf.format != DRM_FORMAT_INVALID );

		// TODO: disjoint planes support
		const VkMemoryGetFdInfoKHR memory_get_fd_info = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
			.memory = memoryHandle,
			.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
		};
		res = g_device.vk.GetMemoryFdKHR(g_device.device(), &memory_get_fd_info, &dmabuf.fd[0]);
		if ( res != VK_SUCCESS ) {
			vk_errorf( res, "vkGetMemoryFdKHR failed" );
			return false;
		}

		if ( tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT )
		{
			assert( g_device.vk.GetImageDrmFormatModifierPropertiesEXT != nullptr );

			VkImageDrmFormatModifierPropertiesEXT imgModifierProps = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT,
			};

			res = g_device.vk.GetImageDrmFormatModifierPropertiesEXT( g_device.device(), m_vkImage, &imgModifierProps );
			if ( res != VK_SUCCESS ) {
				vk_errorf( res, "vkGetImageDrmFormatModifierPropertiesEXT failed" );
				return false;
			}
			dmabuf.modifier = imgModifierProps.drmFormatModifier;

			assert( DRMModifierProps.count( m_format ) > 0);
			assert( DRMModifierProps[ m_format ].count( dmabuf.modifier ) > 0);

			dmabuf.n_planes = DRMModifierProps[ m_format ][ dmabuf.modifier ].drmFormatModifierPlaneCount;

			const VkImageAspectFlagBits planeAspects[] = {
				VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
				VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT,
				VK_IMAGE_ASPECT_MEMORY_PLANE_2_BIT_EXT,
				VK_IMAGE_ASPECT_MEMORY_PLANE_3_BIT_EXT,
			};
			assert( dmabuf.n_planes <= 4 );

			for ( int i = 0; i < dmabuf.n_planes; i++ )
			{
				const VkImageSubresource subresource = {
					.aspectMask = planeAspects[i],
				};
				VkSubresourceLayout subresourceLayout = {};
				g_device.vk.GetImageSubresourceLayout( g_device.device(), m_vkImage, &subresource, &subresourceLayout );
				dmabuf.offset[i] = subresourceLayout.offset;
				dmabuf.stride[i] = subresourceLayout.rowPitch;
			}

			// Copy the first FD to all other planes
			for ( int i = 1; i < dmabuf.n_planes; i++ )
			{
				dmabuf.fd[i] = dup( dmabuf.fd[0] );
				if ( dmabuf.fd[i] < 0 ) {
					vk_log.errorf_errno( "dup failed" );
					return false;
				}
			}
		}
		else
		{
			const VkImageSubresource subresource = {
				.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			};
			VkSubresourceLayout subresourceLayout = {};
			g_device.vk.GetImageSubresourceLayout( g_device.device(), m_vkImage, &subresource, &subresourceLayout );

			dmabuf.n_planes = 1;
			dmabuf.modifier = DRM_FORMAT_MOD_INVALID;
			dmabuf.offset[0] = 0;
			dmabuf.stride[0] = subresourceLayout.rowPitch;
		}

		m_dmabuf = dmabuf;

		// The chosen modifier is the number to report when a host shows the picture
		// wrong. Logged when it changes (the first output image, and after a remake).
		if ( flags.bOutputImage )
		{
			static std::atomic<uint64_t> s_uLoggedModifier{ UINT64_MAX - 1 };
			if ( s_uLoggedModifier.exchange( dmabuf.modifier ) != dmabuf.modifier )
				vk_log.infof( "output image: format 0x%08x modifier 0x%016llx, compress output images %s",
					drmFormat, (unsigned long long) dmabuf.modifier,
					vulkan_compress_output_images() ? "on" : "off" );
		}
	}

	if ( flags.bFlippable == true )
	{
		m_pBackendFb = GetBackend()->ImportDmabufToBackend( &m_dmabuf );
	}

	bool bHasAlpha = pDMA ? DRMFormatHasAlpha( pDMA->format ) : true;

	if (!bHasAlpha )
	{
		// not compatible with with swizzles
		assert ( flags.bStorage == false );
	}

	if ( flags.bStorage || flags.bSampled || flags.bColorAttachment )
	{
		VkImageViewCreateInfo createInfo = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
			.image = m_vkImage,
			.viewType = VulkanImageTypeToViewType(flags.imageType),
			.format = DRMFormatToVulkan(drmFormat, false),
			.components = {
				.r = VK_COMPONENT_SWIZZLE_IDENTITY,
				.g = VK_COMPONENT_SWIZZLE_IDENTITY,
				.b = VK_COMPONENT_SWIZZLE_IDENTITY,
				.a = bHasAlpha ? VK_COMPONENT_SWIZZLE_IDENTITY : VK_COMPONENT_SWIZZLE_ONE,
			},
			.subresourceRange = {
				.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
				.levelCount = 1,
				.layerCount = 1,
			},
		};

		res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_srgbView);
		if ( res != VK_SUCCESS ) {
			vk_errorf( res, "vkCreateImageView failed" );
			return false;
		}

		if ( flags.bSampled )
		{
			VkImageViewUsageCreateInfo viewUsageInfo = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
				.usage = usage & ~VK_IMAGE_USAGE_STORAGE_BIT,
			};
			createInfo.pNext = &viewUsageInfo;
			createInfo.format = DRMFormatToVulkan(drmFormat, true);
			res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_linearView);
			if ( res != VK_SUCCESS ) {
				vk_errorf( res, "vkCreateImageView failed" );
				return false;
			}
		}


		if ( isYcbcr() )
		{
			createInfo.pNext = NULL;
			createInfo.format = VK_FORMAT_R8_UNORM;

			createInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_PLANE_0_BIT;
			res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_lumaView);
			if ( res != VK_SUCCESS ) {
				vk_errorf( res, "vkCreateImageView failed" );
				return false;
			}

			createInfo.pNext = NULL;
			createInfo.format = VK_FORMAT_R8G8_UNORM;
			createInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT;
			res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_chromaView);
			if ( res != VK_SUCCESS ) {
				vk_errorf( res, "vkCreateImageView failed" );
				return false;
			}

			createInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		}
	}

	if ( flags.bMappable )
	{
		if (pExistingImageToReuseMemory)
		{
			m_pMappedData = pExistingImageToReuseMemory->m_pMappedData;
		}
		else
		{
			void *pData = nullptr;
			res = g_device.vk.MapMemory( g_device.device(), memoryHandle, 0, VK_WHOLE_SIZE, 0, &pData );
			if ( res != VK_SUCCESS )
			{
				vk_errorf( res, "vkMapMemory failed" );
				return false;
			}
			m_pMappedData = (uint8_t*)pData;
		}
	}
	
	m_bInitialized = true;
	
	return true;
}

bool CVulkanTexture::BInitFromSwapchain( VkImage image, uint32_t width, uint32_t height, VkFormat format )
{
	m_drmFormat = VulkanFormatToDRM( format );
	m_vkImage = image;
	m_vkImageMemory = VK_NULL_HANDLE;
	m_width = width;
	m_height = height;
	m_depth = 1;
	m_format = format;
	m_contentWidth = width;
	m_contentHeight = height;
	m_bOutputImage = true;

	VkImageViewCreateInfo createInfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = ToLinearVulkanFormat( format ),
		.components = {
			.r = VK_COMPONENT_SWIZZLE_IDENTITY,
			.g = VK_COMPONENT_SWIZZLE_IDENTITY,
			.b = VK_COMPONENT_SWIZZLE_IDENTITY,
			.a = VK_COMPONENT_SWIZZLE_IDENTITY,
		},
		.subresourceRange = {
			.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
			.levelCount = 1,
			.layerCount = 1,
		},
	};

	VkResult res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_srgbView);
	if ( res != VK_SUCCESS ) {
		vk_errorf( res, "vkCreateImageView failed" );
		return false;
	}

	VkImageViewUsageCreateInfo viewUsageInfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT,
	};

	createInfo.pNext = &viewUsageInfo;
	createInfo.format = ToSrgbVulkanFormat( format );

	res = g_device.vk.CreateImageView(g_device.device(), &createInfo, nullptr, &m_linearView);
	if ( res != VK_SUCCESS ) {
		vk_errorf( res, "vkCreateImageView failed" );
		return false;
	}

	m_bInitialized = true;

	return true;
}

uint32_t CVulkanTexture::IncRef()
{
	uint32_t uRefCount = gamescope::RcObject::IncRef();
	if ( m_pBackendFb && !uRefCount )
	{
		m_pBackendFb->IncRef();
	}
	return uRefCount;
}
uint32_t CVulkanTexture::DecRef()
{
	// Need to pull it out as we could be destroyed in DecRef.
	gamescope::IBackendFb *pBackendFb = m_pBackendFb.get();

	uint32_t uRefCount = gamescope::RcObject::DecRef();
	if ( pBackendFb && !uRefCount )
	{
		pBackendFb->DecRef();
	}
	return uRefCount;
}

bool CVulkanTexture::IsInUse()
{
	if ( m_pBackendFb && m_pBackendFb->GetRefCount() != 0 )
		return true;

	return GetRefCount() != 0;
}

CVulkanTexture::CVulkanTexture( void )
{
}

CVulkanTexture::~CVulkanTexture( void )
{
	wlr_dmabuf_attributes_finish( &m_dmabuf );

	if ( m_pMappedData != nullptr && m_vkImageMemory )
	{
		g_device.vk.UnmapMemory( g_device.device(), m_vkImageMemory );
		m_pMappedData = nullptr;
	}

	if ( m_srgbView != VK_NULL_HANDLE )
	{
		g_device.vk.DestroyImageView( g_device.device(), m_srgbView, nullptr );
		m_srgbView = VK_NULL_HANDLE;
	}

	if ( m_linearView != VK_NULL_HANDLE )
	{
		g_device.vk.DestroyImageView( g_device.device(), m_linearView, nullptr );
		m_linearView = VK_NULL_HANDLE;
	}

	if ( m_pBackendFb != nullptr )
		m_pBackendFb = nullptr;

	if ( m_vkImageMemory != VK_NULL_HANDLE )
	{
		if ( m_vkImage != VK_NULL_HANDLE )
		{
			g_device.vk.DestroyImage( g_device.device(), m_vkImage, nullptr );
			m_vkImage = VK_NULL_HANDLE;
		}

		g_device.vk.FreeMemory( g_device.device(), m_vkImageMemory, nullptr );
		m_vkImageMemory = VK_NULL_HANDLE;
	}

	m_bInitialized = false;
}

int CVulkanTexture::memoryFence()
{
	const VkMemoryGetFdInfoKHR memory_get_fd_info = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
		.memory = m_vkImageMemory,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
	};
	int fence = -1;
	VkResult res = g_device.vk.GetMemoryFdKHR(g_device.device(), &memory_get_fd_info, &fence);
	if ( res != VK_SUCCESS ) {
		fprintf( stderr, "vkGetMemoryFdKHR failed\n" );
	}

	return fence;
}

static bool is_image_format_modifier_supported(VkFormat format, uint32_t drmFormat, uint64_t modifier)
{
  VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
    .format = format,
    .type = VK_IMAGE_TYPE_2D,
    .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
    .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
  };

  std::array<VkFormat, 2> formats = {
    DRMFormatToVulkan(drmFormat, false),
    DRMFormatToVulkan(drmFormat, true),
  };

  VkImageFormatListCreateInfo formatList = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
    .viewFormatCount = (uint32_t)formats.size(),
    .pViewFormats = formats.data(),
  };

  if ( formats[0] != formats[1] )
    {
      formatList.pNext = std::exchange(imageFormatInfo.pNext,
				       &formatList);
      imageFormatInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    }

  VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifierInfo = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
    .pNext = nullptr,
    .drmFormatModifier = modifier,
  };

  modifierInfo.pNext = std::exchange(imageFormatInfo.pNext, &modifierInfo);

  VkImageFormatProperties2 imageFormatProps = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
  };

  VkResult res = g_device.vk.GetPhysicalDeviceImageFormatProperties2( g_device.physDev(), &imageFormatInfo, &imageFormatProps );
  return res == VK_SUCCESS;
}

bool vulkan_init_format(VkFormat format, uint32_t drmFormat)
{
	// First, check whether the Vulkan format is supported
	VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
		.format = format,
		.type = VK_IMAGE_TYPE_2D,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT,
	};

	std::array<VkFormat, 2> formats = {
		DRMFormatToVulkan(drmFormat, false),
		DRMFormatToVulkan(drmFormat, true),
	};

	VkImageFormatListCreateInfo formatList = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
		.viewFormatCount = (uint32_t)formats.size(),
		.pViewFormats = formats.data(),
	};

	if ( formats[0] != formats[1] )
	{
		formatList.pNext = std::exchange(imageFormatInfo.pNext,
						 &formatList);
		imageFormatInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	}


	VkImageFormatProperties2 imageFormatProps = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
	};

	VkResult res = g_device.vk.GetPhysicalDeviceImageFormatProperties2( g_device.physDev(), &imageFormatInfo, &imageFormatProps );
	if ( res == VK_ERROR_FORMAT_NOT_SUPPORTED )
	{
		return false;
	}
	else if ( res != VK_SUCCESS )
	{
		vk_errorf( res, "vkGetPhysicalDeviceImageFormatProperties2 failed for DRM format 0x%" PRIX32, drmFormat );
		return false;
	}

	wlr_drm_format_set_add( &sampledShmFormats, drmFormat, DRM_FORMAT_MOD_LINEAR );

	if ( g_device.supportsModifiers() )
	{
		// Then, collect the list of modifiers supported for sampled usage
		VkDrmFormatModifierPropertiesListEXT modifierPropList = {
			.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
		};
		VkFormatProperties2 formatProps = {
			.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
			.pNext = &modifierPropList,
		};

		g_device.vk.GetPhysicalDeviceFormatProperties2( g_device.physDev(), format, &formatProps );

		if ( modifierPropList.drmFormatModifierCount == 0 )
		{
			vk_errorf( res, "vkGetPhysicalDeviceFormatProperties2 returned zero modifiers for DRM format 0x%" PRIX32, drmFormat );
			return false;
		}

		std::vector<VkDrmFormatModifierPropertiesEXT> modifierProps(modifierPropList.drmFormatModifierCount);
		modifierPropList.pDrmFormatModifierProperties = modifierProps.data();
		g_device.vk.GetPhysicalDeviceFormatProperties2( g_device.physDev(), format, &formatProps );

		std::map< uint64_t, VkDrmFormatModifierPropertiesEXT > map = {};

		for ( size_t j = 0; j < modifierProps.size(); j++ )
		{
			map[ modifierProps[j].drmFormatModifier ] = modifierProps[j];

			uint64_t modifier = modifierProps[j].drmFormatModifier;

			if ( !is_image_format_modifier_supported( format, drmFormat, modifier ) )
				continue;

			if ( ( modifierProps[j].drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT ) == 0 )
			{
				continue;
			}

			// The deferred backend exposes all sample-able formats as supported modifiers.
			if ( !g_bAllowDeferredBackend )
			{
				if ( GetBackend()->UsesModifiers() && !gamescope::Algorithm::Contains( GetBackend()->GetSupportedModifiers( drmFormat ), modifier ) )
					continue;
			}

			wlr_drm_format_set_add( &sampledDRMFormats, drmFormat, modifier );
			s_SampledModifierFormats[ drmFormat ].emplace_back( modifier );
		}

		DRMModifierProps[ format ] = map;
		return true;
	}
	else
	{
		if ( GetBackend()->UsesModifiers() && !GetBackend()->SupportsInvalidModifier( drmFormat ) )
			return false;

		wlr_drm_format_set_add( &sampledDRMFormats, drmFormat, DRM_FORMAT_MOD_INVALID );
		return false;
	}
}

bool vulkan_init_formats()
{
	for ( size_t i = 0; s_DRMVKFormatTable[i].DRMFormat != DRM_FORMAT_INVALID; i++ )
	{
		if (s_DRMVKFormatTable[i].internal)
			continue;

		VkFormat format = s_DRMVKFormatTable[i].vkFormat;
		VkFormat srgbFormat = s_DRMVKFormatTable[i].vkFormatSrgb;
		uint32_t drmFormat = s_DRMVKFormatTable[i].DRMFormat;

		vulkan_init_format(format, drmFormat);
		if (format != srgbFormat)
			vulkan_init_format(srgbFormat, drmFormat);
	}

	vk_log.infof( "supported DRM formats for sampling usage:" );
	for ( size_t i = 0; i < sampledDRMFormats.len; i++ )
	{
		uint32_t fmt = sampledDRMFormats.formats[ i ].format;
#if HAVE_DRM
		char *name = drmGetFormatName(fmt);
		vk_log.infof( "  %s (0x%" PRIX32 ")", name, fmt );
		free(name);
#endif
	}

	return true;
}

bool acquire_next_image( void )
{
	VkResult res = g_device.vk.AcquireNextImageKHR( g_device.device(), g_output.swapChain, UINT64_MAX, VK_NULL_HANDLE, g_output.acquireFence, &g_output.nOutImage );
	if ( res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR )
		return false;
	if ( g_device.vk.WaitForFences( g_device.device(), 1, &g_output.acquireFence, false, UINT64_MAX ) != VK_SUCCESS )
		return false;
	return g_device.vk.ResetFences( g_device.device(), 1, &g_output.acquireFence ) == VK_SUCCESS;
}


static std::atomic<uint64_t> g_currentPresentWaitId = {0u};
static std::mutex present_wait_lock;

extern void mangoapp_output_update( uint64_t vblanktime );
static void present_wait_thread_func( void )
{
	uint64_t present_wait_id = 0;

	while (true)
	{
		g_currentPresentWaitId.wait(present_wait_id);

		// Lock to make sure swapchain destruction is waited on and that
		// it's for this swapchain.
		{
			std::unique_lock lock(present_wait_lock);
			present_wait_id = g_currentPresentWaitId.load();

			if (present_wait_id != 0)
			{
				g_device.vk.WaitForPresentKHR( g_device.device(), g_output.swapChain, present_wait_id, 1'000'000'000lu );
				uint64_t vblanktime = get_time_in_nanos();
				GetVBlankTimer().MarkVBlank( vblanktime, true );
				mangoapp_output_update( vblanktime );
			}
		}
	}
}

void vulkan_update_swapchain_hdr_metadata( VulkanOutput_t *pOutput )
{
	if (!g_output.swapchainHDRMetadata)
		return;

	if ( !g_device.vk.SetHdrMetadataEXT )
	{
		static bool s_bWarned = false;
		if (!s_bWarned)
		{
			vk_log.errorf("Unable to forward HDR metadata with Vulkan as vkSetMetadataEXT is not supported.");
			s_bWarned = true;
		}
		return;
	}

	const hdr_metadata_infoframe &infoframe = g_output.swapchainHDRMetadata->View<hdr_output_metadata>().hdmi_metadata_type1;
	VkHdrMetadataEXT metadata =
	{
		.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
		.displayPrimaryRed = VkXYColorEXT { color_xy_from_u16(infoframe.display_primaries[0].x), color_xy_from_u16(infoframe.display_primaries[0].y) },
		.displayPrimaryGreen = VkXYColorEXT { color_xy_from_u16(infoframe.display_primaries[1].x), color_xy_from_u16(infoframe.display_primaries[1].y), },
		.displayPrimaryBlue = VkXYColorEXT { color_xy_from_u16(infoframe.display_primaries[2].x), color_xy_from_u16(infoframe.display_primaries[2].y), },
		.whitePoint = VkXYColorEXT { color_xy_from_u16(infoframe.white_point.x), color_xy_from_u16(infoframe.white_point.y), },
		.maxLuminance = nits_from_u16(infoframe.max_display_mastering_luminance),
		.minLuminance = nits_from_u16_dark(infoframe.min_display_mastering_luminance),
		.maxContentLightLevel = nits_from_u16(infoframe.max_cll),
		.maxFrameAverageLightLevel = nits_from_u16(infoframe.max_fall),
	};
	g_device.vk.SetHdrMetadataEXT(g_device.device(), 1, &g_output.swapChain, &metadata);
}

void vulkan_present_to_window( void )
{
	static uint64_t s_lastPresentId = 0;

	uint64_t presentId = ++s_lastPresentId;
	
	auto feedback = steamcompmgr_get_base_layer_swapchain_feedback();
	if (feedback && feedback->hdr_metadata_blob)
	{
		if ( feedback->hdr_metadata_blob != g_output.swapchainHDRMetadata )
		{
			g_output.swapchainHDRMetadata = feedback->hdr_metadata_blob;
			vulkan_update_swapchain_hdr_metadata( &g_output );
		}
	}
	else if ( g_output.swapchainHDRMetadata != nullptr )
	{
		// Only way to clear hdr metadata for a swapchain in Vulkan
		// is to recreate the swapchain.
		g_output.swapchainHDRMetadata = nullptr;
		vulkan_remake_swapchain();
	}


	VkPresentIdKHR presentIdInfo = {
		.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR,
		.swapchainCount = 1,
		.pPresentIds = &presentId,
	};

	VkPresentInfoKHR presentInfo = {
		.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
		.pNext = &presentIdInfo,
		.swapchainCount = 1,
		.pSwapchains = &g_output.swapChain,
		.pImageIndices = &g_output.nOutImage,
	};

	if ( g_device.vk.QueuePresentKHR( g_device.queue(), &presentInfo ) == VK_SUCCESS )
	{
		g_currentPresentWaitId = presentId;
		g_currentPresentWaitId.notify_all();
	}
	else
		vulkan_remake_swapchain();

	while ( !acquire_next_image() )
		vulkan_remake_swapchain();
}

gamescope::Rc<CVulkanTexture> vulkan_create_1d_lut(uint32_t size)
{
	CVulkanTexture::createFlags flags;
	flags.bSampled = true;
	flags.bTransferDst = true;
	flags.imageType = VK_IMAGE_TYPE_1D;

	auto texture = new CVulkanTexture();
	auto drmFormat = VulkanFormatToDRM( VK_FORMAT_R16G16B16A16_UNORM );
	bool bRes = texture->BInit( size, 1u, 1u, drmFormat, flags );
	assert( bRes );

	return texture;
}

gamescope::Rc<CVulkanTexture> vulkan_create_3d_lut(uint32_t width, uint32_t height, uint32_t depth)
{
	CVulkanTexture::createFlags flags;
	flags.bSampled = true;
	flags.bTransferDst = true;
	flags.imageType = VK_IMAGE_TYPE_3D;

	auto texture = new CVulkanTexture();
	auto drmFormat = VulkanFormatToDRM( VK_FORMAT_R16G16B16A16_UNORM );
	bool bRes = texture->BInit( width, height, depth, drmFormat, flags );
	assert( bRes );

	return texture;
}

void vulkan_update_luts(const gamescope::Rc<CVulkanTexture>& lut1d, const gamescope::Rc<CVulkanTexture>& lut3d, void* lut1d_data, void* lut3d_data)
{
	size_t lut1d_size = lut1d->width() * sizeof(uint16_t) * 4;
	size_t lut3d_size = lut3d->width() * lut3d->height() * lut3d->depth() * sizeof(uint16_t) * 4;

	auto [base_dst, base_offset] = g_device.uploadBufferData(lut1d_size + lut3d_size);

	void* lut1d_dst = base_dst;
	void *lut3d_dst = ((uint8_t*)base_dst) + lut1d_size;
	memcpy(lut1d_dst, lut1d_data, lut1d_size);
	memcpy(lut3d_dst, lut3d_data, lut3d_size);

	auto cmdBuffer = g_device.commandBuffer();
	cmdBuffer->copyBufferToImage(g_device.uploadBuffer(), base_offset, 0, lut1d);
	cmdBuffer->copyBufferToImage(g_device.uploadBuffer(), base_offset + lut1d_size, 0, lut3d);
	g_device.submit(std::move(cmdBuffer));
	g_device.waitIdle(); // TODO: Sync this better
}

gamescope::Rc<CVulkanTexture> vulkan_get_hacky_blank_texture()
{
	return g_output.temporaryHackyBlankImage.get();
}

gamescope::OwningRc<CVulkanTexture> vulkan_create_flat_texture( uint32_t width, uint32_t height, uint8_t r, uint8_t g, uint8_t b, uint8_t a )
{
	CVulkanTexture::createFlags flags;
	flags.bFlippable = true;
	flags.bSampled = true;
	flags.bTransferDst = true;

	gamescope::OwningRc<CVulkanTexture> texture = new CVulkanTexture();
	bool bRes = texture->BInit( width, height, 1u, VulkanFormatToDRM( VK_FORMAT_B8G8R8A8_UNORM ), flags );
	assert( bRes );

	auto [_dst, offset] = g_device.uploadBufferData( width * height * 4 );
	uint8_t *dst = (uint8_t *)_dst;
	for ( uint32_t i = 0; i < width * height * 4; i += 4 )
	{
		dst[i + 0] = b;
		dst[i + 1] = g;
		dst[i + 2] = r;
		dst[i + 3] = a;
	}

	auto cmdBuffer = g_device.commandBuffer();
	cmdBuffer->copyBufferToImage(g_device.uploadBuffer(), offset, 0, texture.get());
	g_device.submit(std::move(cmdBuffer));
	g_device.waitIdle();

	return texture;
}

gamescope::OwningRc<CVulkanTexture> vulkan_create_debug_blank_texture()
{
	// To match Steam's scaling, which is capped at 1080p
	int width = std::min<int>( g_nOutputWidth, 1920 );
	int height = std::min<int>( g_nOutputHeight, 1080 );

	return vulkan_create_flat_texture( width, height, 0, 0, 0, 0 );
}

bool vulkan_supports_hdr10()
{
	for ( auto& format : g_output.surfaceFormats )
	{
		if ( format.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT )
			return true;
	}

	return false;
}

extern bool g_bOutputHDREnabled;

bool vulkan_make_swapchain( VulkanOutput_t *pOutput )
{
	uint32_t imageCount = pOutput->surfaceCaps.minImageCount + 1;
	uint32_t formatCount = pOutput->surfaceFormats.size();
	uint32_t surfaceFormat = formatCount;
	VkColorSpaceKHR preferredColorSpace = g_bOutputHDREnabled ? VK_COLOR_SPACE_HDR10_ST2084_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;

	if ( surfaceFormat == formatCount )
	{
		for ( surfaceFormat = 0; surfaceFormat < formatCount; surfaceFormat++ )
		{
			if ( pOutput->surfaceFormats[ surfaceFormat ].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
				 pOutput->surfaceFormats[ surfaceFormat ].colorSpace == preferredColorSpace )
				break;
		}
	}

	if ( surfaceFormat == formatCount )
	{
		for ( surfaceFormat = 0; surfaceFormat < formatCount; surfaceFormat++ )
		{
			if ( pOutput->surfaceFormats[ surfaceFormat ].format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 &&
				 pOutput->surfaceFormats[ surfaceFormat ].colorSpace == preferredColorSpace )
				break;
		}
	}

	if ( surfaceFormat == formatCount )
	{
		for ( surfaceFormat = 0; surfaceFormat < formatCount; surfaceFormat++ )
		{
			if ( pOutput->surfaceFormats[ surfaceFormat ].format == VK_FORMAT_B8G8R8A8_UNORM &&
				 pOutput->surfaceFormats[ surfaceFormat ].colorSpace == preferredColorSpace )
				break;
		}
	}
	
	if ( surfaceFormat == formatCount )
		return false;

	VkFormat eVkFormat = pOutput->surfaceFormats[ surfaceFormat ].format;
	pOutput->uOutputFormat = VulkanFormatToDRM( pOutput->surfaceFormats[ surfaceFormat ].format );
	
	VkFormat formats[2] =
	{
		ToSrgbVulkanFormat( eVkFormat ),
		ToLinearVulkanFormat( eVkFormat ),
	};

	VkImageFormatListCreateInfo usageListInfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
		.viewFormatCount = 2,
		.pViewFormats = formats,
	};

	vk_log.infof("Creating Gamescope nested swapchain with format %u and colorspace %u", eVkFormat, pOutput->surfaceFormats[surfaceFormat].colorSpace);

	VkSwapchainCreateInfoKHR createInfo = {
		.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
		.pNext = formats[0] != formats[1] ? &usageListInfo : nullptr,
		.flags = formats[0] != formats[1] ? VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR : (VkSwapchainCreateFlagBitsKHR )0,
		.surface = pOutput->surface,
		.minImageCount = imageCount,
		.imageFormat = eVkFormat,
		.imageColorSpace = pOutput->surfaceFormats[surfaceFormat].colorSpace,
		.imageExtent = {
			.width = g_nOutputWidth,
			.height = g_nOutputHeight,
		},
		.imageArrayLayers = 1,
		.imageUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
		.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.preTransform = pOutput->surfaceCaps.currentTransform,
		.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
		.presentMode = VK_PRESENT_MODE_FIFO_KHR,
		.clipped = VK_TRUE,
	};

	if (g_device.vk.CreateSwapchainKHR( g_device.device(), &createInfo, nullptr, &pOutput->swapChain) != VK_SUCCESS ) {
		return false;
	}

	g_device.vk.GetSwapchainImagesKHR( g_device.device(), pOutput->swapChain, &imageCount, nullptr );
	std::vector<VkImage> swapchainImages( imageCount );
	g_device.vk.GetSwapchainImagesKHR( g_device.device(), pOutput->swapChain, &imageCount, swapchainImages.data() );

	pOutput->outputImages.resize(imageCount);

	for ( uint32_t i = 0; i < pOutput->outputImages.size(); i++ )
	{
		pOutput->outputImages[i] = new CVulkanTexture();

		if ( !pOutput->outputImages[i]->BInitFromSwapchain(swapchainImages[i], g_nOutputWidth, g_nOutputHeight, eVkFormat))
			return false;
	}

	VkFenceCreateInfo fenceInfo = {
		.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
	};

	g_device.vk.CreateFence( g_device.device(), &fenceInfo, nullptr, &pOutput->acquireFence );

	vulkan_update_swapchain_hdr_metadata(pOutput);

	return true;
}

bool vulkan_remake_swapchain( void )
{
	std::unique_lock lock(present_wait_lock);
	g_currentPresentWaitId = 0;
	g_currentPresentWaitId.notify_all();

	VulkanOutput_t *pOutput = &g_output;
	g_device.waitIdle();
	g_device.vk.QueueWaitIdle( g_device.queue() );

	pOutput->outputImages.clear();

	g_device.vk.DestroySwapchainKHR( g_device.device(), pOutput->swapChain, nullptr );

	// Delete screenshot/capture textures to be remade if needed
	for (auto& pScreenshotTexture : pOutput->pScreenshotTextures)
		pScreenshotTexture = nullptr;
	for (auto& pCaptureTexture : pOutput->pCaptureTextures)
		pCaptureTexture = nullptr;

	bool bRet = vulkan_make_swapchain( pOutput );
	assert( bRet ); // Something has gone horribly wrong!
	return bRet;
}

// A host scanning an image out holds it until the next page flip, and the one committed
// behind it until that flip too, which left too few images to keep drawing at 280 Hz.
// Five were tried on 2026-11-22 for a host that tears and removed the same day: it did not
// help there, and four are enough without host tearing (superdoc/features/backend-wayland.md).
static uint32_t vulkan_output_image_count()
{
	return GetBackend()->HostMayScanOutOutputImages() ? 4u : 3u;
}

static bool vulkan_make_output_images( VulkanOutput_t *pOutput )
{
	CVulkanTexture::createFlags outputImageflags;
	outputImageflags.bFlippable = true;
	outputImageflags.bStorage = true;
	outputImageflags.bTransferSrc = true; // for screenshots
	outputImageflags.bSampled = true; // for pipewire blits
	outputImageflags.bOutputImage = true;

	const uint32_t uImageCount = vulkan_output_image_count();
	pOutput->outputImages.assign( uImageCount, nullptr ); // extra image for partial composition.
	pOutput->outputImagesPartialOverlay.assign( uImageCount, nullptr );

	uint32_t uDRMFormat = pOutput->uOutputFormat;

	// Output images are physical-oriented; the panel scans out unrotated.
	uint32_t uOutputWidth = g_nOutputWidth;
	uint32_t uOutputHeight = g_nOutputHeight;
	if ( g_uOutputRotation & 1u )
		std::swap( uOutputWidth, uOutputHeight );

	for ( uint32_t i = 0; i < uImageCount; i++ )
	{
		pOutput->outputImages[i] = new CVulkanTexture();
		if ( !pOutput->outputImages[i]->BInit( uOutputWidth, uOutputHeight, 1u, uDRMFormat, outputImageflags ) )
		{
			vk_log.errorf( "failed to allocate buffer for KMS" );
			return false;
		}
	}

	// Oh no.
	pOutput->temporaryHackyBlankImage = vulkan_create_debug_blank_texture();

	if ( pOutput->uOutputFormatOverlay != VK_FORMAT_UNDEFINED && !kDisablePartialComposition )
	{
		uint32_t uPartialDRMFormat = pOutput->uOutputFormatOverlay;

		for ( uint32_t i = 0; i < uImageCount; i++ )
		{
			pOutput->outputImagesPartialOverlay[i] = new CVulkanTexture();
			if ( !pOutput->outputImagesPartialOverlay[i]->BInit( uOutputWidth, uOutputHeight, 1u, uPartialDRMFormat, outputImageflags, nullptr, 0, 0, pOutput->outputImages[i].get() ) )
			{
				vk_log.errorf( "failed to allocate buffer for KMS" );
				return false;
			}
		}
	}

	return true;
}

bool vulkan_remake_output_images()
{
	VulkanOutput_t *pOutput = &g_output;
	g_device.waitIdle();

	pOutput->nOutImage = 0;

	// Delete screenshot/capture textures to be remade if needed
	for (auto& pScreenshotTexture : pOutput->pScreenshotTextures)
		pScreenshotTexture = nullptr;
	for (auto& pCaptureTexture : pOutput->pCaptureTextures)
		pCaptureTexture = nullptr;

	bool bRet = vulkan_make_output_images( pOutput );
	assert( bRet );
	return bRet;
}

bool vulkan_make_output()
{
	VulkanOutput_t *pOutput = &g_output;

	VkResult result;
	
	if ( GetBackend()->UsesVulkanSwapchain() )
	{
		result = g_device.vk.GetPhysicalDeviceSurfaceCapabilitiesKHR( g_device.physDev(), pOutput->surface, &pOutput->surfaceCaps );
		if ( result != VK_SUCCESS )
		{
			vk_errorf( result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed" );
			return false;
		}
		
		uint32_t formatCount = 0;
		result = g_device.vk.GetPhysicalDeviceSurfaceFormatsKHR( g_device.physDev(), pOutput->surface, &formatCount, nullptr );
		if ( result != VK_SUCCESS )
		{
			vk_errorf( result, "vkGetPhysicalDeviceSurfaceFormatsKHR failed" );
			return false;
		}
		
		if ( formatCount != 0 ) {
			pOutput->surfaceFormats.resize( formatCount );
			g_device.vk.GetPhysicalDeviceSurfaceFormatsKHR( g_device.physDev(), pOutput->surface, &formatCount, pOutput->surfaceFormats.data() );
			if ( result != VK_SUCCESS )
			{
				vk_errorf( result, "vkGetPhysicalDeviceSurfaceFormatsKHR failed" );
				return false;
			}
		}
		
		uint32_t presentModeCount = false;
		result = g_device.vk.GetPhysicalDeviceSurfacePresentModesKHR(g_device.physDev(), pOutput->surface, &presentModeCount, nullptr );
		if ( result != VK_SUCCESS )
		{
			vk_errorf( result, "vkGetPhysicalDeviceSurfacePresentModesKHR failed" );
			return false;
		}
		
		if ( presentModeCount != 0 ) {
			pOutput->presentModes.resize(presentModeCount);
			result = g_device.vk.GetPhysicalDeviceSurfacePresentModesKHR( g_device.physDev(), pOutput->surface, &presentModeCount, pOutput->presentModes.data() );
			if ( result != VK_SUCCESS )
			{
				vk_errorf( result, "vkGetPhysicalDeviceSurfacePresentModesKHR failed" );
				return false;
			}
		}
		
		if ( !vulkan_make_swapchain( pOutput ) )
			return false;

		while ( !acquire_next_image() )
			vulkan_remake_swapchain();
	}
	else
	{
		GetBackend()->GetPreferredOutputFormat( &pOutput->uOutputFormat, &pOutput->uOutputFormatOverlay );

		if ( pOutput->uOutputFormat == DRM_FORMAT_INVALID )
		{
			vk_log.errorf( "failed to find Vulkan format suitable for KMS" );
			return false;
		}

		if ( pOutput->uOutputFormatOverlay == DRM_FORMAT_INVALID )
		{
			vk_log.errorf( "failed to find Vulkan format suitable for KMS partial overlays" );
			return false;
		}

		if ( !vulkan_make_output_images( pOutput ) )
			return false;
	}

	return true;
}

static void update_tmp_images( uint32_t width, uint32_t height )
{
	if ( g_output.tmpOutput != nullptr
			&& width == g_output.tmpOutput->width()
			&& height == g_output.tmpOutput->height() )
	{
		return;
	}

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;

	g_output.tmpOutput = new CVulkanTexture();
	bool bSuccess = g_output.tmpOutput->BInit( width, height, 1u, DRM_FORMAT_ARGB8888, createFlags, nullptr );

	if ( !bSuccess )
	{
		vk_log.errorf( "failed to create fsr output" );
		return;
	}
}

// The shrink pass's output, same pooling as update_tmp_images() above.
static bool update_downscale_image( uint32_t width, uint32_t height )
{
	if ( g_output.downscaleOutput != nullptr
			&& width == g_output.downscaleOutput->width()
			&& height == g_output.downscaleOutput->height() )
	{
		return true;
	}

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;

	g_output.downscaleOutput = new CVulkanTexture();
	if ( !g_output.downscaleOutput->BInit( width, height, 1u, DRM_FORMAT_ARGB8888, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create downscale output" );
		g_output.downscaleOutput = nullptr;
		return false;
	}
	return true;
}

// Storage format for the native effects pre-pass output: the base layer's own
// DRM format when the device can use it as an optimal-tiled storage+sampled
// image (keeps a 10-bit game at 10 bits), else ARGB8888. Why the check: 10-bit
// storage images are an optional Vulkan feature -- see
// vulkan_get_rgb10_capture_format()'s note about NVIDIA -- and the answer is
// per-format and constant for the process, so it is cached per format.
static uint32_t effects_storage_format( uint32_t uInputDrmFormat )
{
	static std::unordered_map<uint32_t, uint32_t> s_cache;
	auto it = s_cache.find( uInputDrmFormat );
	if ( it != s_cache.end() )
		return it->second;

	uint32_t uResult = DRM_FORMAT_ARGB8888;
	VkFormat vkFormat = DRMFormatToVulkan( uInputDrmFormat, false );
	if ( vkFormat != VK_FORMAT_UNDEFINED && uInputDrmFormat != DRM_FORMAT_ARGB8888 )
	{
		VkFormatProperties props;
		g_device.vk.GetPhysicalDeviceFormatProperties( g_device.physDev(), vkFormat, &props );
		constexpr VkFormatFeatureFlags uNeeded = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
		if ( ( props.optimalTilingFeatures & uNeeded ) == uNeeded )
			uResult = uInputDrmFormat;
	}
	s_cache[ uInputDrmFormat ] = uResult;
	return uResult;
}

// Pooled output for the native effects pre-pass, same shape as
// update_tmp_images() above: re-created only when the base layer's source
// size or format changes.
static bool update_effects_image( uint32_t width, uint32_t height, uint32_t uInputDrmFormat )
{
	const uint32_t uFormat = effects_storage_format( uInputDrmFormat );

	if ( g_output.effectsOutput != nullptr
			&& width == g_output.effectsOutput->width()
			&& height == g_output.effectsOutput->height()
			&& uFormat == g_output.effectsOutput->drmFormat() )
	{
		return true;
	}

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;
	createFlags.bTransferSrc = true;   // the effects_ab_log probe pixel

	g_output.effectsOutput = new CVulkanTexture();
	if ( !g_output.effectsOutput->BInit( width, height, 1u, uFormat, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create native effects output" );
		g_output.effectsOutput = nullptr;
		return false;
	}
	return true;
}

// Bloom's two glow buffers (2026-09-08), sized 1/kEffectsBloomDown of the
// base layer in each axis and pooled the same way effectsOutput is:
// re-created only when the source size changes, never freed. Both are pure
// scratch -- cs_effects_bloom_down.comp rewrites every texel of A each frame
// and the horizontal blur rewrites every texel of B -- so, unlike the
// history, there is nothing here whose contents have to survive a barrier,
// and prepareDestImage()'s UNDEFINED discard on first sight is exactly right.
//
// Format: ABGR8888, the one storage format Vulkan makes mandatory (the same
// reason update_effects_history() gives). `What 8 bits costs here:` the glow
// is stored in 1/255 steps, so a contribution below that quantises to zero --
// in practice a single isolated bright pixel inside an 8x8 block, whose glow
// would be invisible anyway and whose appearing and disappearing under a pan
// is the shimmer the smoothstep gate exists to avoid. Above that the
// bilinear upsample interpolates BETWEEN quantised texels, so the falloff
// the user sees is continuous rather than stepped; there is no banding to
// trade against.
// == effects_common.h's BLOOM_DOWN.
static constexpr uint32_t kEffectsBloomDown = 8;

// The shared allocator for a spatial effect's ping-pong pair -- Bloom's own,
// today; the Brightness Map effect (removed 2026-09-14) also used to go
// through this. Kept generic on purpose: same reduction, same format, same
// pooling rule, same both-or-neither failure handling for whichever effect
// needs a scratch pair next.
static bool update_effects_scratch_pair( gamescope::OwningRc<CVulkanTexture> &pOutA,
                                         gamescope::OwningRc<CVulkanTexture> &pOutB,
                                         uint32_t uSrcWidth, uint32_t uSrcHeight,
                                         uint32_t uDown, const char *pszWhat )
{
	const uint32_t uWidth  = std::max( 1u, ( uSrcWidth  + uDown - 1 ) / uDown );
	const uint32_t uHeight = std::max( 1u, ( uSrcHeight + uDown - 1 ) / uDown );

	if ( pOutA != nullptr
			&& pOutB != nullptr
			&& uWidth == pOutA->width()
			&& uHeight == pOutA->height() )
	{
		return true;
	}

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;

	gamescope::OwningRc<CVulkanTexture> pA = new CVulkanTexture();
	gamescope::OwningRc<CVulkanTexture> pB = new CVulkanTexture();
	if ( !pA->BInit( uWidth, uHeight, 1u, DRM_FORMAT_ABGR8888, createFlags, nullptr )
		|| !pB->BInit( uWidth, uHeight, 1u, DRM_FORMAT_ABGR8888, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create native effects %s buffers", pszWhat );
		// Both or neither: a half-allocated pair would let the ping-pong
		// read a texture the other pass never wrote.
		pOutA = nullptr;
		pOutB = nullptr;
		return false;
	}
	pOutA = std::move( pA );
	pOutB = std::move( pB );
	return true;
}

static bool update_effects_bloom_images( uint32_t uSrcWidth, uint32_t uSrcHeight )
{
	return update_effects_scratch_pair( g_output.effectsBloomA, g_output.effectsBloomB,
	                                    uSrcWidth, uSrcHeight, kEffectsBloomDown, "bloom" );
}

// The Sharpener's edge buffer (2026-12-24): one full-size ABGR8888 texture (the
// storage format Vulkan makes mandatory). 8 bits are enough because no colour goes
// through it, see cs_effects_sharp_edges.comp. Pooled like effectsOutput.
static bool update_effects_sharp_image( uint32_t uWidth, uint32_t uHeight )
{
	if ( g_output.effectsSharp != nullptr
			&& uWidth == g_output.effectsSharp->width()
			&& uHeight == g_output.effectsSharp->height() )
		return true;

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;

	g_output.effectsSharp = new CVulkanTexture();
	if ( !g_output.effectsSharp->BInit( uWidth, uHeight, 1u, DRM_FORMAT_ABGR8888, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create the sharpener's edge buffer" );
		g_output.effectsSharp = nullptr;
		return false;
	}
	return true;
}

// Adaptive Brightness V2's guided-filter pair (NEW 2026-09-14) -- the same
// shared allocator, at 1/4 of the base layer's size (effects_common.h's
// v2_coef_sample() divisor; plan section 4.5's "quarter resolution").
static constexpr uint32_t kEffectsV2Down = 4;

static bool update_effects_v2_images( uint32_t uSrcWidth, uint32_t uSrcHeight )
{
	return update_effects_scratch_pair( g_output.effectsV2A, g_output.effectsV2B,
	                                    uSrcWidth, uSrcHeight, kEffectsV2Down, "v2" );
}

// Stage 3 Clarity's own pair (NEW 2026-09-14) -- same reduction, same
// allocator, at the SAME size as effectsV2A/B (both pairs sample the same
// quarter-res Y4 grid, just at two different box radii). Called only while
// Clarity > 0 -- see vulkan_composite()'s bV2Clarity -- so "off" allocates
// nothing extra and dispatches nothing extra.
static bool update_effects_v2_fine_images( uint32_t uSrcWidth, uint32_t uSrcHeight )
{
	return update_effects_scratch_pair( g_output.effectsV2FineA, g_output.effectsV2FineB,
	                                    uSrcWidth, uSrcHeight, kEffectsV2Down, "v2 fine" );
}

// The zoom's projection texture (FrameInfo_t::Zoom_t), at the projection's
// own on-screen size. ABGR8888 for the reason Bloom's buffers are; pure
// scratch, every texel rewritten per zoomed frame (the shape's outside is
// written transparent), so the first-sight UNDEFINED discard is right.
static bool update_zoom_image( uint32_t uWidth, uint32_t uHeight )
{
	if ( g_output.zoomOutput != nullptr
			&& uWidth == g_output.zoomOutput->width()
			&& uHeight == g_output.zoomOutput->height() )
		return true;

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;

	g_output.zoomOutput = new CVulkanTexture();
	if ( !g_output.zoomOutput->BInit( uWidth, uHeight, 1u, DRM_FORMAT_ABGR8888, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create the zoom's texture" );
		g_output.zoomOutput = nullptr;
		return false;
	}
	return true;
}

// Adaptive Brightness's persistent history -- kEffectsHistoryWidth x
// kEffectsHistoryHeight. Row 0 is one smoothed statistic per texel (mean,
// p2, p50, p98, then the same four raw; the shader's HISTORY_* indices),
// and the sixteen rows under it are Local adaptation's 16x16 map of
// smoothed LOCAL mean luminances -- one texture, one storage target, one
// sampler slot for both (see effects_common.h's AB_LOCAL_* note for why the
// map rides along in here rather than becoming a second target the shared
// descriptor set would have to learn). Created once and kept: unlike
// effectsOutput it does not
// depend on the game's size or format, and its contents ARE the effect's
// cross-frame state. Sets bCreated when this call made the texture, so the
// caller can discard its undefined contents and tell the shader to start from
// the measurement (EFFECT_RESET_HISTORY) instead of blending with garbage.
//
// Format: ABGR8888 (VK_FORMAT_R8G8B8A8_UNORM), whose storage-image support is
// mandatory in Vulkan, holding one float spread over the four channels --
// effects_common.h's history_pack() explains the encoding and why it is
// lossless. Why not R32F: `dst` in descriptor_set.h is rgba8 and
// CVulkanCmdBuffer::dispatch() binds a single RGB target there; an r32f
// second-target path through the shared descriptor set for this one texel
// was judged more plumbing than four exact byte lanes.
// == HISTORY_TEX_W / HISTORY_TEX_H in effects_common.h -- keep in step.
static constexpr uint32_t kEffectsHistoryWidth  = 16;  // >= HISTORY_COUNT (8) and == AB_LOCAL_GRID
// +1 (NEW 2026-09-14): Adaptive Brightness V2's scene-cut histogram row
// (effects_common.h's V2_HIST_PREV_ROW) -- == HISTORY_TEX_H there, keep in step.
static constexpr uint32_t kEffectsHistoryHeight = 18;  // row 0 statistics + AB_LOCAL_GRID map rows + V2's cut row
static constexpr uint32_t kEffectsLocalGrid     = 16;  // == AB_LOCAL_GRID
static constexpr uint32_t kEffectsLocalRow      = 1;   // == AB_LOCAL_ROW
static constexpr uint32_t kEffectsHistoryStats  = 8;   // == HISTORY_COUNT (4 smoothed + 4 raw), row 0

static bool update_effects_history( bool &bCreated )
{
	bCreated = false;
	if ( g_output.effectsHistory != nullptr )
		return true;

	CVulkanTexture::createFlags createFlags;
	createFlags.bSampled = true;
	createFlags.bStorage = true;
	createFlags.bTransferSrc = true;   // the effects_ab_log readback copy

	g_output.effectsHistory = new CVulkanTexture();
	if ( !g_output.effectsHistory->BInit( kEffectsHistoryWidth, kEffectsHistoryHeight, 1u, DRM_FORMAT_ABGR8888, createFlags, nullptr ) )
	{
		vk_log.errorf( "failed to create native effects history" );
		g_output.effectsHistory = nullptr;
		return false;
	}
	bCreated = true;
	return true;
}


// ---- GPU timestamps around the effects pre-pass (NEW 2026-09-14) ----------
//
// adaptive-brightness-v2-plan.md Stage 0: every cost figure in
// shader-effects.md has been an ESTIMATE from tap counts, never a
// measurement, because vulkan_composite() had no GPU timing at all. This adds
// exactly one vkCmdWriteTimestamp pair, bracketing the WHOLE pre-pass block
// (measure, Bloom's three dispatches, V2's guided-filter passes, the
// per-pixel apply), read back through the `effects_timing` ConCommand and the
// Shaders area's Diagnostics "pre-pass" fact.
//
// FOUR queries, not two: a double-buffered pair of pairs (indices 0,1 one
// frame, 2,3 the next), so the CPU's readback of "last frame's" pair never
// races the GPU's reset+write of "this frame's" pair on the SAME two query
// slots -- without VK_EXT_host_query_reset, resetting/writing a query while
// another submission's read of it may still be in flight is undefined by the
// spec (a query pool has no equivalent of a texture's execution-dependency
// barrier). A full frame boundary between "written" and "read" is what makes
// the read genuinely non-blocking: by the time this frame's collect() call
// runs, the pair it is reading is from a submission at least one whole frame
// old, essentially always complete.
static constexpr uint32_t kEffectsTimerHistory = 120;   // ~2s at 60fps
static std::atomic<float> g_flEffectsGpuUs{ -1.0f };     // -1 = "no measurement yet / unsupported"
static float    s_flEffectsGpuUsHistory[ kEffectsTimerHistory ] = {};
static uint32_t s_nEffectsTimerHistoryCount = 0;   // render thread only
static uint32_t s_nEffectsTimerWriteIdx = 0;       // render thread only
static uint32_t s_nEffectsTimerFrame = 0;          // render thread only -- which pair is "this frame's"

static bool update_effects_gpu_timer()
{
	if ( g_output.effectsTimerPool != VK_NULL_HANDLE )
		return true;
	if ( !g_device.supportsTimestamps() )
		return false;

	VkQueryPoolCreateInfo createInfo = {
		.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
		.queryType = VK_QUERY_TYPE_TIMESTAMP,
		.queryCount = 4,
	};
	VkResult res = g_device.vk.CreateQueryPool( g_device.device(), &createInfo, nullptr, &g_output.effectsTimerPool );
	if ( res != VK_SUCCESS )
	{
		vk_log.errorf( "failed to create the effects pre-pass GPU timer query pool" );
		g_output.effectsTimerPool = VK_NULL_HANDLE;
		return false;
	}

	// Every query must be reset before its first vkCmdWriteTimestamp (and
	// reading an unreset query without VK_QUERY_RESULT_WITH_AVAILABILITY_BIT
	// is undefined, not just "not ready") -- reset all four right here, once,
	// on a throwaway command buffer, rather than special-casing "the first
	// couple of frames" in effects_gpu_timer_collect()'s reader.
	auto cmdBuffer = g_device.commandBuffer();
	g_device.vk.CmdResetQueryPool( cmdBuffer->rawBuffer(), g_output.effectsTimerPool, 0, 4 );
	g_device.submit( std::move( cmdBuffer ) );
	return true;
}

// Reads back the OTHER pair from the one this frame is about to (re)write --
// i.e. last time's -- with no VK_QUERY_RESULT_WAIT_BIT, so a not-yet-signalled
// result (VK_NOT_READY, or any other non-VK_SUCCESS) just keeps the previous
// reading rather than stalling. Called from effects_gpu_timer_begin(), before
// this frame's reset, so it can never observe its own frame's in-flight pair.
static void effects_gpu_timer_collect()
{
	if ( g_output.effectsTimerPool == VK_NULL_HANDLE )
		return;

	const uint32_t uPrevPair = ( ( s_nEffectsTimerFrame + 1u ) % 2u ) * 2u;
	uint64_t results[2] = { 0, 0 };
	VkResult res = g_device.vk.GetQueryPoolResults(
		g_device.device(), g_output.effectsTimerPool, uPrevPair, 2,
		sizeof( results ), results, sizeof( uint64_t ), VK_QUERY_RESULT_64_BIT );
	if ( res != VK_SUCCESS )   // VK_NOT_READY (first two frames) or an error
		return;

	const double flPeriodNs = double( g_device.timestampPeriodNs() );
	const float flUs = float( double( results[1] - results[0] ) * flPeriodNs / 1000.0 );
	// Sanity, not a real bound: a wrapped/torn counter pair (a wrapped
	// 64-bit tick counter is theoretical, not measured) must not become a
	// silent negative-looking spike in the history the ConCommand prints.
	if ( flUs < 0.0f || flUs > 1'000'000.0f )
		return;

	g_flEffectsGpuUs.store( flUs, std::memory_order_relaxed );
	s_flEffectsGpuUsHistory[ s_nEffectsTimerWriteIdx % kEffectsTimerHistory ] = flUs;
	s_nEffectsTimerWriteIdx++;
	s_nEffectsTimerHistoryCount = std::min( s_nEffectsTimerHistoryCount + 1u, kEffectsTimerHistory );
}

// ---- DIAGNOSTIC: paint split (Frame generation status line) -----------------
// One slot per in-flight paint, four timestamps each: frame generation's command
// buffer (start, end; it is its own submission, queued ahead of the composite) and
// the composite's (start, end). exec = both spans; wait = (GPU finished) minus
// (first submit of the paint) minus exec. "GPU finished" is the CPU time at which
// vulkan_wait() on the composite's sequence returned: every backend waits right
// after the composite, so it is accurate to the wait's wake-up latency (small), but
// a backend that waited late would inflate wait. Results are read a paint later with
// no WAIT bit, never blocking. Same thread as the paint loop; the aggregate has a
// mutex only because the status line reads it.
// Miss = wake to GPU-finished past GetLastLead(); a lower bound of the draw time
// the timer sees (Present's own tail is not in it). cpu uses the vblank wake time,
// so a paint not woken by the vblank timer shows a long cpu.
//
// Between the composite's start and end stands a timestamp after every stage (paint_mark()): what
// the delay profiler shows as the parts of drawing. insertBarrier() puts a full barrier before
// every dispatch, so the stages do not overlap, and a timestamp adds no wait that is not there.
static constexpr uint32_t kPaintSplitSlots = 4;
static constexpr uint32_t kPaintSplitMarks = 32, kPaintSplitQueries = 3 + kPaintSplitMarks;
struct PaintSplitSlot_t
{
	bool bBusy = false, bFg = false, bPair = false;
	bool bStats = false;   // for the status line (else a sample for the delay profiler only)
	bool bDelay = false;   // for the delay profiler
	uint64_t ulSeq = 0, ulWake = 0, ulFirstSubmit = 0, ulSubmit = 0, ulDone = 0;
	std::array<delayprofile::Mark, kPaintSplitMarks> aMark{};
	uint32_t nMarks = 0;
	delayprofile::GpuTimes gpu;   // what is known without the queries
	uint64_t ulMenuDraw = 0;      // SettingsOverlay's own drawing of this paint
	uint64_t ulPaintStart = 0, ulPaintEnd = 0;   // vulkan_paint_split_painted()
	double flMenuCpu = 0;
	bool bMenu = false, bPlayDrawn = false;
};
static VkQueryPool s_psPool = VK_NULL_HANDLE;
static VkCommandBuffer s_psComposite = VK_NULL_HANDLE;   // the composite's buffer while it is timed
static PaintSplitSlot_t s_psSlot[ kPaintSplitSlots ];
static uint32_t s_psNext = 0;
static int s_psCur = -1;   // slot being built this paint
static int s_psLast = -1;  // ... and once submitted, until vulkan_paint_split_painted()
static std::mutex s_psMutex;
static PaintSplitStats_t s_psStats;

static void paint_split_collect()
{
	for ( uint32_t i = 0; i < kPaintSplitSlots; i++ )
	{
		PaintSplitSlot_t &S = s_psSlot[ i ];
		if ( !S.bBusy || S.ulSeq == 0 )
			continue;
		if ( S.ulDone == 0 )
		{
			if ( g_device.completedSeqNo() >= S.ulSeq )
				S = {};   // finished but never waited on: no sample
			continue;
		}
		uint64_t r[ kPaintSplitQueries ] = {};
		// Without a frame generation buffer only the composite's were written.
		const uint32_t uFirst = S.bFg ? 0 : 2, uCount = 3 + S.nMarks - uFirst;
		if ( g_device.vk.GetQueryPoolResults( g_device.device(), s_psPool, i * kPaintSplitQueries + uFirst, uCount, uCount * sizeof( uint64_t ), r + uFirst, sizeof( uint64_t ), VK_QUERY_RESULT_64_BIT ) != VK_SUCCESS )
			continue;   // not ready yet: try next paint
		const auto Span = []( uint64_t a, uint64_t b ) { return b > a ? double( b - a ) * double( g_device.timestampPeriodNs() ) / 1e6 : 0.0; };
		const double flFg = S.bFg ? Span( r[ 0 ], r[ 1 ] ) : 0.0, flComposite = Span( r[ 2 ], r[ 2 + S.nMarks ] );
		const double flExec = flComposite + flFg;
		const double flCpu = double( S.ulSubmit - S.ulWake ) / 1e6;
		const double flWait = std::max( 0.0, double( S.ulDone - S.ulFirstSubmit ) / 1e6 - flExec );
		if ( flExec < 1000.0 )
		{
			if ( S.bDelay && S.ulPaintStart )
			{
				delayprofile::GpuTimes &g = S.gpu;
				for ( uint32_t n = 0; n < S.nMarks; n++ )
				{
					g.aMs[ (size_t)S.aMark[ n ] ] += Span( r[ 2 + n ], r[ 3 + n ] );
					g.bPlay |= S.aMark[ n ] == delayprofile::Mark::PlayFull;
					g.bHudApart |= S.aMark[ n ] == delayprofile::Mark::PlayBare;
				}
				g.flFrameGen = flFg;
				g.flExec = flComposite;
				g.ulSubmit = S.ulSubmit;
				g.ulDone = S.ulDone;
				const uint64_t ulNow = get_time_in_nanos();
				if ( S.bMenu )
				{
					g.flMenuLate = gamescope::SettingsOverlay_DrawnAfter( S.ulMenuDraw, S.ulSubmit );
					delayprofile::InMenu().Stages( S.ulPaintStart, S.ulPaintEnd, ulNow, g, S.flMenuCpu, S.bPlayDrawn );
				}
				else
					delayprofile::Global().Stages( S.ulPaintStart, ulNow, delayprofile::StagesOf( S.ulPaintStart, S.ulPaintEnd, g ) );
			}
			if ( !S.bStats )
			{
				S = {};
				continue;
			}
			std::lock_guard<std::mutex> lock( s_psMutex );
			PaintSplitAgg_t &A = S.bPair ? s_psStats.pair : s_psStats.other;
			A.n++;
			A.miss += ( S.ulDone - S.ulWake ) > GetVBlankTimer().GetLastLead();
			A.cpuSum += flCpu; A.execSum += flExec; A.waitSum += flWait;
			A.cpuMax = std::max( A.cpuMax, float( flCpu ) );
			A.execMax = std::max( A.execMax, float( flExec ) );
			A.waitMax = std::max( A.waitMax, float( flWait ) );
		}
		S = {};
	}
}

// Opens this paint's slot (once) and resets its queries; false = diagnostic off/busy.
static bool paint_split_open( CVulkanCmdBuffer *pCmd, uint32_t uFirstQuery, uint32_t uCount )
{
	if ( !g_device.supportsTimestamps() )
		return false;
	if ( s_psPool == VK_NULL_HANDLE )
	{
		VkQueryPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = kPaintSplitSlots * kPaintSplitQueries };
		if ( g_device.vk.CreateQueryPool( g_device.device(), &ci, nullptr, &s_psPool ) != VK_SUCCESS )
		{
			s_psPool = VK_NULL_HANDLE;
			return false;
		}
	}
	if ( s_psCur < 0 )
	{
		paint_split_collect();
		const uint32_t i = s_psNext % kPaintSplitSlots;
		if ( s_psSlot[ i ].bBusy )
			return false;   // still in flight: skip this paint
		s_psNext++;
		s_psSlot[ i ] = {};
		s_psSlot[ i ].bBusy = true;
		s_psSlot[ i ].bStats = fghost::RenderWanted();
		s_psSlot[ i ].ulWake = g_SteamCompMgrVBlankTime.ulWakeupTime;
		s_psCur = int( i );
	}
	g_device.vk.CmdResetQueryPool( pCmd->rawBuffer(), s_psPool, s_psCur * kPaintSplitQueries + uFirstQuery, uCount );
	g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_psPool, s_psCur * kPaintSplitQueries + uFirstQuery );
	return true;
}

// What was recorded since the last mark (or the start of the composite) belongs to eMark.
static void paint_mark( CVulkanCmdBuffer *pCmd, delayprofile::Mark eMark )
{
	if ( s_psCur < 0 || pCmd->rawBuffer() != s_psComposite )
		return;
	PaintSplitSlot_t &S = s_psSlot[ s_psCur ];
	if ( S.nMarks >= kPaintSplitMarks )
		return;
	S.aMark[ S.nMarks++ ] = eMark;
	g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_psPool, s_psCur * kPaintSplitQueries + 2 + S.nMarks );
}
static void paint_mark( CVulkanCmdBuffer *pCmd, delayprofile::Stage eStage ) { paint_mark( pCmd, delayprofile::At( eStage ) ); }

void vulkan_paint_split_painted( uint64_t ulStart, uint64_t ulEnd, bool bMenu, double flMenuCpu, bool bPlayDrawn )
{
	const int n = std::exchange( s_psLast, -1 );
	if ( n < 0 || !s_psSlot[ n ].bBusy )
		return;
	PaintSplitSlot_t &S = s_psSlot[ n ];
	S.ulPaintStart = ulStart;
	S.ulPaintEnd = ulEnd;
	S.bMenu = bMenu;
	S.flMenuCpu = flMenuCpu;
	S.bPlayDrawn = bPlayDrawn;
}

void vulkan_paint_split_begin( CVulkanCmdBuffer *pCmd )
{
	if ( paint_split_open( pCmd, 0, 2 ) )
		s_psSlot[ s_psCur ].bFg = true;
}

void vulkan_paint_split_end( CVulkanCmdBuffer *pCmd )
{
	if ( s_psCur < 0 || !s_psSlot[ s_psCur ].bFg )
		return;
	g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_psPool, s_psCur * kPaintSplitQueries + 1 );
	s_psSlot[ s_psCur ].ulFirstSubmit = get_time_in_nanos();
}

void vulkan_paint_split_mark_pair()
{
	if ( s_psCur >= 0 )
		s_psSlot[ s_psCur ].bPair = true;
}

void vulkan_paint_split_take( PaintSplitStats_t *pOut )
{
	paint_split_collect();
	std::lock_guard<std::mutex> lock( s_psMutex );
	*pOut = s_psStats;
	s_psStats = {};
}

// Called once, right after slot 0 is bound and before the measure dispatch --
// i.e. the very top of the pre-pass block.
static void effects_gpu_timer_begin( CVulkanCmdBuffer *cmdBuffer )
{
	if ( !update_effects_gpu_timer() )
		return;
	effects_gpu_timer_collect();

	const uint32_t uPair = ( s_nEffectsTimerFrame % 2u ) * 2u;
	g_device.vk.CmdResetQueryPool( cmdBuffer->rawBuffer(), g_output.effectsTimerPool, uPair, 2 );
	g_device.vk.CmdWriteTimestamp( cmdBuffer->rawBuffer(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_output.effectsTimerPool, uPair );
}

// Called once, right after the per-pixel apply dispatch -- i.e. the very
// bottom of the pre-pass block, before the sampler slots are cleared.
static void effects_gpu_timer_end( CVulkanCmdBuffer *cmdBuffer )
{
	if ( g_output.effectsTimerPool == VK_NULL_HANDLE )
		return;
	const uint32_t uPair = ( s_nEffectsTimerFrame % 2u ) * 2u;
	g_device.vk.CmdWriteTimestamp( cmdBuffer->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_output.effectsTimerPool, uPair + 1 );
	s_nEffectsTimerFrame++;
}

// The Shaders area's Diagnostics/Pipeline fact reads this (PanelShaders.cpp);
// -1.0 means "no measurement yet, or the device does not support
// timestamps" -- the caller prints "unmeasured", never a bogus 0.00 ms.
float vulkan_effects_gpu_us()
{
	return g_flEffectsGpuUs.load( std::memory_order_relaxed );
}

static gamescope::ConCommand cc_effects_timing(
	"effects_timing",
	"Print the effects pre-pass's measured GPU time: the last reading, and the mean/min/max "
	"over whatever history is available (up to the last 120 frames it ran). Unsupported on "
	"this device (no GPU timestamps) prints that instead of a number.",
	[]( std::span<std::string_view> args )
	{
		if ( !g_device.supportsTimestamps() )
		{
			console_log.infof( "effects_timing: GPU timestamps are not supported on this device" );
			return;
		}
		const float flLast = g_flEffectsGpuUs.load( std::memory_order_relaxed );
		if ( flLast < 0.0f || s_nEffectsTimerHistoryCount == 0 )
		{
			console_log.infof( "effects_timing: no measurement yet -- the pre-pass hasn't run" );
			return;
		}
		float flSum = 0.0f, flMin = s_flEffectsGpuUsHistory[0], flMax = s_flEffectsGpuUsHistory[0];
		for ( uint32_t i = 0; i < s_nEffectsTimerHistoryCount; i++ )
		{
			const float v = s_flEffectsGpuUsHistory[i];
			flSum += v;
			flMin = std::min( flMin, v );
			flMax = std::max( flMax, v );
		}
		console_log.infof( "effects_timing: last=%.1fus mean=%.1fus min=%.1fus max=%.1fus (n=%u)",
			flLast, flSum / float( s_nEffectsTimerHistoryCount ), flMin, flMax, s_nEffectsTimerHistoryCount );
	} );

// ---- `effects_ab_log` -- Adaptive Brightness's per-frame debug readback ----
//
// requests-2026-09-08.md, "the whole image pulsates" in Dynamic mode. The
// history texture is the effect's entire state and lives on the GPU, so
// until this existed the only way to see what the adaptation was doing was
// to screenshot the result at a few frames per second and guess. This arms
// N composites: each one copies the history (smoothed AND raw statistics,
// effects_common.h's HISTORY_RAW) and one probe pixel of the graded output
// into host-mappable staging, waits for the GPU right after the submit, and
// prints one line per composite on console_log:
//
//   ab_log n=<i> t=<ms> dt=<ms> <mode> raw mean/p2/p50/p98=... smooth ...=...
//          gain=<g> gamma=<g> px(<x>,<y>)=<r>,<g>,<b>
//
// gain and gamma are recomputed on the host with the same effects_curve.h
// the shader compiles, from the smoothed values -- exactly what the pixel
// pass used for that frame. The wait stalls the render thread by one GPU
// frame per logged composite, which is why this is a bounded count and not
// a switch. `effects_ab_log [frames] [x y]`: frames defaults to 1, the probe
// defaults to the centre of the game image.
static std::atomic<int> s_nAbLogFrames{ 0 };
static std::atomic<int> s_nAbLogProbeX{ -1 };
static std::atomic<int> s_nAbLogProbeY{ -1 };
static bool s_bAbLogPending = false;     // render thread only: a copy was recorded this composite
static uint64_t s_ulAbLogFirstNs = 0;
static int s_nAbLogIndex = 0;

static gamescope::ConCommand cc_effects_ab_log(
	"effects_ab_log",
	"Print Adaptive Brightness's statistics for the next N composites: raw and smoothed "
	"mean/p2/p50/p98, the gain and gamma the pixel pass used, and one probe pixel of the "
	"graded output. Usage: effects_ab_log [frames=1] [x y] (probe defaults to the centre).",
	[]( std::span<std::string_view> args )
	{
		// args[0] is the command's own name (ConCommand::Exec).
		int nFrames = 1;
		if ( args.size() >= 2 )
			nFrames = std::max( 0, (int)atoi( std::string( args[1] ).c_str() ) );
		if ( args.size() >= 4 )
		{
			s_nAbLogProbeX = atoi( std::string( args[2] ).c_str() );
			s_nAbLogProbeY = atoi( std::string( args[3] ).c_str() );
		}
		else
		{
			s_nAbLogProbeX = -1;
			s_nAbLogProbeY = -1;
		}
		s_ulAbLogFirstNs = 0;
		s_nAbLogIndex = 0;
		s_nAbLogFrames = nFrames;
		console_log.infof( "effects_ab_log: armed for %d composite(s)", nFrames );
	} );

static bool update_effects_debug_staging( uint32_t uPixelFormat )
{
	CVulkanTexture::createFlags flags;
	flags.bMappable = true;
	flags.bTransferDst = true;

	if ( g_output.effectsDebugHistory == nullptr )
	{
		g_output.effectsDebugHistory = new CVulkanTexture();
		if ( !g_output.effectsDebugHistory->BInit( kEffectsHistoryWidth, kEffectsHistoryHeight, 1u, DRM_FORMAT_ABGR8888, flags, nullptr ) )
		{
			g_output.effectsDebugHistory = nullptr;
			return false;
		}
	}
	if ( g_output.effectsDebugPixel == nullptr || g_output.effectsDebugPixel->drmFormat() != uPixelFormat )
	{
		g_output.effectsDebugPixel = new CVulkanTexture();
		if ( !g_output.effectsDebugPixel->BInit( 1u, 1u, 1u, uPixelFormat, flags, nullptr ) )
		{
			g_output.effectsDebugPixel = nullptr;
			return false;
		}
	}
	return true;
}

// Records the two copies. Called inside the pre-pass block, after the
// per-pixel dispatch, only while a log is armed.
static void effects_ab_log_record( CVulkanCmdBuffer *cmdBuffer, uint32_t uWidth, uint32_t uHeight )
{
	if ( s_nAbLogFrames.load( std::memory_order_relaxed ) <= 0 )
		return;
	if ( !update_effects_debug_staging( g_output.effectsOutput->drmFormat() ) )
		return;

	int x = s_nAbLogProbeX.load( std::memory_order_relaxed );
	int y = s_nAbLogProbeY.load( std::memory_order_relaxed );
	if ( x < 0 || y < 0 ) { x = uWidth / 2; y = uHeight / 2; }
	x = std::min( x, (int)uWidth - 1 );
	y = std::min( y, (int)uHeight - 1 );

	cmdBuffer->copyImage( g_output.effectsHistory, g_output.effectsDebugHistory );
	cmdBuffer->copyImageRegion( g_output.effectsOutput, x, y, g_output.effectsDebugPixel );
	s_bAbLogPending = true;
}

// Waits for the submitted composite and prints the line. Called right after
// g_device.submit() in vulkan_composite().
static void effects_ab_log_flush( uint64_t ulSequence, const NativeEffectsState_t &state, float flDt, uint32_t uWidth, uint32_t uHeight )
{
	if ( !s_bAbLogPending )
		return;
	s_bAbLogPending = false;

	g_device.wait( ulSequence, false );

	const uint8_t *pHist = g_output.effectsDebugHistory->mappedData();
	const uint32_t uHistPitch = g_output.effectsDebugHistory->rowPitch();
	auto HistTexel = [&]( uint32_t x, uint32_t y ) -> float
	{
		uint32_t uBits = 0;
		memcpy( &uBits, pHist + y * uHistPitch + x * 4, 4 );   // R8G8B8A8 bytes == the float's little-endian bits (history_pack)
		return std::bit_cast<float>( uBits );
	};

	float h[ kEffectsHistoryStats ];
	for ( uint32_t i = 0; i < kEffectsHistoryStats; i++ )
		h[i] = HistTexel( i, 0 );

	// The local map's extremes, and the cell the probe pixel falls in.
	// These three are what makes Local adaptation measurable the same way
	// the pulse investigation made the global statistics measurable: the
	// spread lmin..lmax IS how much local variation the operator sees, and
	// gainlo/gainhi are the two extreme per-pixel gains it produces from it.
	float flLocalMin = 1.0f, flLocalMax = 0.0f, flLocalProbe = 0.0f;
	{
		int px = s_nAbLogProbeX.load( std::memory_order_relaxed );
		int py = s_nAbLogProbeY.load( std::memory_order_relaxed );
		if ( px < 0 || py < 0 ) { px = uWidth / 2; py = uHeight / 2; }
		const uint32_t uProbeCx = std::min<uint32_t>( uint32_t( std::max( px, 0 ) ) * kEffectsLocalGrid / std::max( uWidth, 1u ), kEffectsLocalGrid - 1 );
		const uint32_t uProbeCy = std::min<uint32_t>( uint32_t( std::max( py, 0 ) ) * kEffectsLocalGrid / std::max( uHeight, 1u ), kEffectsLocalGrid - 1 );
		flLocalProbe = HistTexel( uProbeCx, kEffectsLocalRow + uProbeCy );
		for ( uint32_t cy = 0; cy < kEffectsLocalGrid; cy++ )
		{
			for ( uint32_t cx = 0; cx < kEffectsLocalGrid; cx++ )
			{
				const float v = HistTexel( cx, kEffectsLocalRow + cy );
				flLocalMin = std::min( flLocalMin, v );
				flLocalMax = std::max( flLocalMax, v );
			}
		}
	}

	const uint8_t *pPx = g_output.effectsDebugPixel->mappedData();
	const uint32_t uFmt = g_output.effectsDebugPixel->drmFormat();
	int r = pPx[0], g = pPx[1], b = pPx[2];
	if ( uFmt == DRM_FORMAT_ARGB8888 || uFmt == DRM_FORMAT_XRGB8888 )
		std::swap( r, b );   // B,G,R,A in memory

	// The gain/gamma the pixel pass used at the probe, plus -- when Local
	// adaptation is on -- the gains the darkest and brightest cells of the
	// map get, which bound every per-pixel gain in the frame.
	namespace ec = gamescope::effects_curve;
	float flGain, flGamma = 1.0f, flGainLo = 0.0f, flGainHi = 0.0f;
	int nBinding = ec::AB_BIND_NONE;
	const char *pszBindText = nullptr;
	// Adaptive Gamma reads the same statistics and the same 16x16 map, so it
	// gets the same trace: `gain` is 1.0 (it has none), `gamma` is its one
	// exponent at the probe, gainlo/gainhi become the exponents the darkest
	// and brightest cells of the map produce, and `bind` is ag_binding()'s
	// code in ag_binding_text()'s words. One line format for both effects, so
	// effects_regression_sample.py's ablog parser needs no second shape.
	// The one place this file asks "is Adaptive Gamma the effect running" --
	// the same condition EffectsPushData_t drops the flag on.
	const bool bAgActive = state.bAdaptiveGamma && !state.bAdaptiveBrightness;
	if ( bAgActive )
	{
		const float flShift   = ec::ab_local_shift( flLocalProbe, h[0], state.flAgLocal );
		const float flShiftLo = ec::ab_local_shift( flLocalMin, h[0], state.flAgLocal );
		const float flShiftHi = ec::ab_local_shift( flLocalMax, h[0], state.flAgLocal );
		flGain   = 1.0f;
		flGamma  = ec::ag_gamma( h[2] * flShift, state.flAgTarget, state.flAgMaxLift, state.flAgMaxDarken );
		flGainLo = ec::ag_gamma( h[2] * flShiftLo, state.flAgTarget, state.flAgMaxLift, state.flAgMaxDarken );
		flGainHi = ec::ag_gamma( h[2] * flShiftHi, state.flAgTarget, state.flAgMaxLift, state.flAgMaxDarken );
		nBinding = ec::ag_binding( h[2] * flShift, state.flAgTarget,
		                           state.flAgMaxLift, state.flAgMaxDarken, state.flAgStrength );
		pszBindText = ec::ag_binding_text( nBinding );
	}
	else if ( state.bAbDynamic )
	{
		const float flShift = ec::ab_local_shift( flLocalProbe, h[0], state.flAbLocal );
		flGain  = ec::ab_dyn_gain( h[3] * flShift, h[2] * flShift, state.flAbTarget, state.flAbMinGain, state.flAbMaxGain );
		flGamma = ec::ab_dyn_gamma( h[1] * flShift, h[2] * flShift, flGain, state.flAbTarget, state.flAbMinGain, state.flAbMaxGain );
		const float flShiftLo = ec::ab_local_shift( flLocalMin, h[0], state.flAbLocal );
		const float flShiftHi = ec::ab_local_shift( flLocalMax, h[0], state.flAbLocal );
		flGainLo = ec::ab_dyn_gain( h[3] * flShiftLo, h[2] * flShiftLo, state.flAbTarget, state.flAbMinGain, state.flAbMaxGain );
		flGainHi = ec::ab_dyn_gain( h[3] * flShiftHi, h[2] * flShiftHi, state.flAbTarget, state.flAbMinGain, state.flAbMaxGain );
		// Which limit is currently stopping the picture, in the SAME words
		// the settings panel's Diagnostics fact prints (effects_curve.h's
		// ab_binding_text) -- one classifier, so a trace and the panel can
		// never disagree about the same frame.
		nBinding = ec::ab_dyn_binding( h[1] * flShift, h[2] * flShift, h[3] * flShift,
		                               state.flAbTarget, state.flAbMinGain, state.flAbMaxGain );
	}
	else
	{
		flGain = std::clamp( state.flAbTarget / std::max( h[0], 0.001f ), state.flAbMinGain, state.flAbMaxGain );
		flGainLo = flGainHi = flGain;
	}

	const uint64_t ulNow = get_time_in_nanos();
	if ( s_ulAbLogFirstNs == 0 )
		s_ulAbLogFirstNs = ulNow;

	int x = s_nAbLogProbeX.load( std::memory_order_relaxed );
	int y = s_nAbLogProbeY.load( std::memory_order_relaxed );
	if ( x < 0 || y < 0 ) { x = uWidth / 2; y = uHeight / 2; }

	console_log.infof( "ab_log n=%d t=%.1f dt=%.2f %s raw mean=%.5f p2=%.5f p50=%.5f p98=%.5f smooth mean=%.5f p2=%.5f p50=%.5f p98=%.5f gain=%.5f gamma=%.5f px(%d,%d)=%d,%d,%d local=%.3f lmin=%.5f lmax=%.5f lprobe=%.5f gainlo=%.5f gainhi=%.5f bind=%d (%s) tau=%.3f/%.3f",
		s_nAbLogIndex++, double( ulNow - s_ulAbLogFirstNs ) * 1e-6, double( flDt ) * 1e3,
		state.bAdaptiveBrightness ? ( state.bAbDynamic ? "dynamic" : "whole" )
		                          : ( state.bAdaptiveGamma ? "gamma" : "off" ),
		h[4], h[5], h[6], h[7], h[0], h[1], h[2], h[3], flGain, flGamma, x, y, r, g, b,
		bAgActive ? state.flAgLocal : state.flAbLocal,
		flLocalMin, flLocalMax, flLocalProbe, flGainLo, flGainHi,
		nBinding, pszBindText ? pszBindText : ec::ab_binding_text( nBinding ),
		// The two EMA time constants the frame ACTUALLY used (2026-09-09).
		// Appended, so an older parser's regex still matches: this is the
		// evidence that a settling-time measurement was taken at the speeds
		// it claims, and it names WHOSE pair -- the active effect's, which
		// since Adaptive Gamma got its own is no longer always Adaptive
		// Brightness's.
		double( bAgActive ? state.flAgUpSpeed   : state.flAbUpSpeed ),
		double( bAgActive ? state.flAgDownSpeed : state.flAbDownSpeed ) );

	if ( s_nAbLogFrames.load( std::memory_order_relaxed ) > 0 )
		s_nAbLogFrames.fetch_sub( 1, std::memory_order_relaxed );
}

// ---- The Inspector's Adaptive Brightness before/after preview capture ----
//
// requests-2026-09-08.md: "a small comparison picture to the inspector rail,
// split in half (left/right) with one being the original image (captured
// frame, when the UI was opened) and the one modified by the adaptive
// brightness".
//
// WHAT IS CAPTURED, AND WHY BOTH HALVES OF IT. Exactly two things, on one
// composite: (1) cs_effects_preview.comp's downscaled, grade()d copy of the
// base layer -- the image the Adaptive Brightness block is about to receive
// -- and (2) the history texture cs_effects_measure.comp wrote for that same
// frame. The overlay then re-runs effects_curve.h on the CPU over the
// captured pixels using the captured statistics, so the strip's "after" half
// is what THIS frame would look like at the CURRENT slider positions, and it
// updates as the user drags without touching the game. Capturing the
// statistics rather than re-estimating them on the CPU is the whole reason
// the right half agrees with a screenshot to within rounding: it is the same
// curve, fed the same numbers, applied to the same pixels.
//
// It reads and never writes: layer 0 and the history are sources, the target
// is a private texture nothing else composites. The pass runs only on the
// composite that serves an armed request -- one per Inspector open, not per
// frame -- and costs one 256x144 dispatch, two small copies and one GPU wait.
static std::atomic<bool> s_bAbPreviewArmed{ false };
static std::atomic<uint64_t> s_ulAbPreviewGeneration{ 0 };
static std::mutex s_AbPreviewMutex;
static AbPreviewFrame_t s_AbPreviewFrame;        // guarded by s_AbPreviewMutex
static bool s_bAbPreviewPending = false;         // render thread only

void vulkan_effects_preview_request()
{
	s_bAbPreviewArmed.store( true, std::memory_order_relaxed );
}

bool vulkan_effects_preview_fetch( AbPreviewFrame_t *pOut, uint64_t ulHaveGeneration )
{
	if ( !pOut )
		return false;
	// The cheap check first: the generation is bumped last, after the frame
	// is fully written under the mutex, so an unchanged generation means
	// there is provably nothing new to copy and the lock is not taken.
	if ( s_ulAbPreviewGeneration.load( std::memory_order_acquire ) <= ulHaveGeneration )
		return false;
	std::scoped_lock lock( s_AbPreviewMutex );
	if ( s_AbPreviewFrame.ulGeneration <= ulHaveGeneration )
		return false;
	*pOut = s_AbPreviewFrame;
	return true;
}

static bool update_effects_preview_images()
{
	if ( g_output.effectsPreview == nullptr )
	{
		CVulkanTexture::createFlags flags;
		flags.bStorage     = true;
		flags.bSampled     = true;
		flags.bTransferSrc = true;
		g_output.effectsPreview = new CVulkanTexture();
		if ( !g_output.effectsPreview->BInit( kAbPreviewWidth, kAbPreviewHeight, 1u, DRM_FORMAT_ABGR8888, flags, nullptr ) )
		{
			g_output.effectsPreview = nullptr;
			return false;
		}
	}

	CVulkanTexture::createFlags staging;
	staging.bMappable   = true;
	staging.bTransferDst = true;
	if ( g_output.effectsPreviewStaging == nullptr )
	{
		g_output.effectsPreviewStaging = new CVulkanTexture();
		if ( !g_output.effectsPreviewStaging->BInit( kAbPreviewWidth, kAbPreviewHeight, 1u, DRM_FORMAT_ABGR8888, staging, nullptr ) )
		{
			g_output.effectsPreviewStaging = nullptr;
			return false;
		}
	}
	if ( g_output.effectsPreviewHistory == nullptr )
	{
		g_output.effectsPreviewHistory = new CVulkanTexture();
		if ( !g_output.effectsPreviewHistory->BInit( kEffectsHistoryWidth, kEffectsHistoryHeight, 1u, DRM_FORMAT_ABGR8888, staging, nullptr ) )
		{
			g_output.effectsPreviewHistory = nullptr;
			return false;
		}
	}
	return true;
}

// Records the capture. Called from inside the pre-pass block, AFTER the
// measure dispatch (so the history holds this frame's statistics) and before
// the per-pixel dispatch rebinds the pipeline and the target. Slot 0 is
// already layer 0 on its raw UNORM view with the unnormalised nearest
// sampler -- the exact binding cs_effects_preview.comp's grade() taps need --
// and the effects_t block is already uploaded, so this adds no state of its
// own beyond the pipeline and the target, both of which the caller rebinds
// immediately after.
// Returns whether it recorded anything.
static bool effects_preview_record( CVulkanCmdBuffer *cmdBuffer )
{
	if ( !s_bAbPreviewArmed.load( std::memory_order_relaxed ) )
		return false;
	if ( !update_effects_preview_images() )
	{
		// Allocation failed: disarm rather than retry every composite. The
		// overlay keeps showing its placeholder.
		s_bAbPreviewArmed.store( false, std::memory_order_relaxed );
		return false;
	}
	s_bAbPreviewArmed.store( false, std::memory_order_relaxed );

	cmdBuffer->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_PREVIEW ) );
	cmdBuffer->bindTarget( g_output.effectsPreview );

	const int nPixelsPerGroup = 8;   // == cs_effects_preview.comp's local_size
	cmdBuffer->dispatch( div_roundup( kAbPreviewWidth, (uint32_t)nPixelsPerGroup ),
	                     div_roundup( kAbPreviewHeight, (uint32_t)nPixelsPerGroup ) );

	cmdBuffer->copyImage( g_output.effectsPreview, g_output.effectsPreviewStaging );
	cmdBuffer->copyImage( g_output.effectsHistory, g_output.effectsPreviewHistory );
	s_bAbPreviewPending = true;
	return true;
}

// Waits for the composite that carried the copies and publishes the frame.
// Called right after g_device.submit(), like effects_ab_log_flush(). The wait
// is one GPU frame, ONCE per armed request -- not per frame.
static void effects_preview_flush( uint64_t ulSequence )
{
	if ( !s_bAbPreviewPending )
		return;
	s_bAbPreviewPending = false;

	g_device.wait( ulSequence, false );

	const uint8_t *pPix = g_output.effectsPreviewStaging->mappedData();
	const uint8_t *pHist = g_output.effectsPreviewHistory->mappedData();
	if ( !pPix || !pHist )
		return;

	const uint32_t uPixPitch  = g_output.effectsPreviewStaging->rowPitch();
	const uint32_t uHistPitch = g_output.effectsPreviewHistory->rowPitch();

	std::scoped_lock lock( s_AbPreviewMutex );

	// ABGR8888 == VK_FORMAT_R8G8B8A8_UNORM: R, G, B, A in memory, which is
	// the order the overlay wants. Row pitch is the staging texture's own
	// (linear tiling pads rows), so it is read per row, never as one memcpy.
	for ( uint32_t y = 0; y < kAbPreviewHeight; y++ )
	{
		const uint8_t *pRow = pPix + y * uPixPitch;
		uint8_t *pOut = s_AbPreviewFrame.rgb + y * kAbPreviewWidth * 3;
		for ( uint32_t x = 0; x < kAbPreviewWidth; x++ )
		{
			pOut[ x * 3 + 0 ] = pRow[ x * 4 + 0 ];
			pOut[ x * 3 + 1 ] = pRow[ x * 4 + 1 ];
			pOut[ x * 3 + 2 ] = pRow[ x * 4 + 2 ];
		}
	}

	auto HistTexel = [&]( uint32_t x, uint32_t y ) -> float
	{
		uint32_t uBits = 0;
		memcpy( &uBits, pHist + y * uHistPitch + x * 4, 4 );   // history_pack: the float's bytes
		const float fl = std::bit_cast<float>( uBits );
		return std::isfinite( fl ) ? std::clamp( fl, 0.0f, 1.0f ) : 0.0f;
	};

	s_AbPreviewFrame.flMean = HistTexel( 0, 0 );
	s_AbPreviewFrame.flP2   = HistTexel( 1, 0 );
	s_AbPreviewFrame.flP50  = HistTexel( 2, 0 );
	s_AbPreviewFrame.flP98  = HistTexel( 3, 0 );
	for ( uint32_t cy = 0; cy < kAbPreviewLocalGrid; cy++ )
		for ( uint32_t cx = 0; cx < kAbPreviewLocalGrid; cx++ )
			s_AbPreviewFrame.flLocal[ cy * kAbPreviewLocalGrid + cx ] = HistTexel( cx, kEffectsLocalRow + cy );

	// Published last: vulkan_effects_preview_fetch() reads the generation
	// without the lock to decide whether there is anything to copy at all.
	s_AbPreviewFrame.ulGeneration = s_ulAbPreviewGeneration.load( std::memory_order_relaxed ) + 1;
	s_ulAbPreviewGeneration.store( s_AbPreviewFrame.ulGeneration, std::memory_order_release );
}

struct LiveCopyPushData_t
{
	float flOrigin[ 2 ] = {};
	float flStep[ 2 ] = { 1.0f, 1.0f };
	uint32_t uWidth = 0, uHeight = 0;
	uint32_t uTransfer = 0;       // cs_fg_crop.comp's u_transfer
	float flSdrWhite = 203.0f;    // nits, the usual reference white of an HDR picture
};

// ---- the running game as a picture (see rendervulkan.hpp) ----
bool vulkan_live_copy( CVulkanCmdBuffer *pCmd, const gamescope::Rc<CVulkanTexture> &pSrc, GamescopeAppTextureColorspace eColorspace,
	const gamescope::Rc<CVulkanTexture> &pDst, const LiveCopy_t &copy )
{
	if ( !pCmd || !pSrc || !pDst || !copy.uW || !copy.uH || copy.uW > pDst->width() || copy.uH > pDst->height() )
		return false;

	LiveCopyPushData_t push;
	push.flOrigin[ 0 ] = copy.flX;
	push.flOrigin[ 1 ] = copy.flY;
	push.flStep[ 0 ] = copy.flStepX;
	push.flStep[ 1 ] = copy.flStepY;
	push.uWidth = copy.uW;
	push.uHeight = copy.uH;
	// Pass-through content is in the screen's own encoding already.
	if ( eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ
		|| ( eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU && g_bOutputHDREnabled ) )
		push.uTransfer = 2;
	else if ( eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB )
		push.uTransfer = 3;

	const bool bYcbcr = pSrc->isYcbcr();
	pCmd->uploadConstants<LiveCopyPushData_t>( push );
	pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_FG_CROP, 1, bYcbcr ? 1u : 0u ) );
	pCmd->bindTexture( 0, pSrc );
	pCmd->setTextureSrgb( 0, true );   // the raw view: encoded values, as the effects pass reads them
	pCmd->setSamplerUnnormalized( 0, !bYcbcr );
	pCmd->setSamplerNearest( 0, false );
	pCmd->bindTarget( pDst );
	pCmd->dispatch( div_roundup( copy.uW + 1u, 8u ), div_roundup( copy.uH + 1u, 8u ) );   // + the copied edge
	pCmd->bindTexture( 0, nullptr );
	return true;
}

static bool init_nis_data()
{
	// Create the NIS images
	// Select between the FP16 or FP32 coefficients

	void* coefScaleData = g_device.supportsFp16() ? (void*) coef_scale_fp16 : (void*) coef_scale;

	void* coefUsmData = g_device.supportsFp16() ? (void*) coef_usm_fp16 : (void*) coef_usm;

	uint32_t nisFormat = g_device.supportsFp16() ? DRM_FORMAT_ABGR16161616F : DRM_FORMAT_ABGR32323232F;

	uint32_t width = kFilterSize / 4;
	uint32_t height = kPhaseCount;

	g_output.nisScalerImage = vulkan_create_texture_from_bits( width, height, width, height, nisFormat, {}, coefScaleData );
	g_output.nisUsmImage = vulkan_create_texture_from_bits( width, height, width, height, nisFormat, {}, coefUsmData );

	return true;
}

VkInstance vulkan_get_instance( void )
{
	static VkInstance s_pVkInstance = []() -> VkInstance
	{
		VkResult result = VK_ERROR_INITIALIZATION_FAILED;

		if ( ( result = vulkan_load_module() ) != VK_SUCCESS )
		{
			vk_errorf( result, "Failed to load vulkan module." );
			return nullptr;
		}

		auto instanceExtensions = GetBackend()->GetInstanceExtensions();

		const VkApplicationInfo appInfo = {
			.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
			.pApplicationName   = "gamescope",
			.applicationVersion = VK_MAKE_VERSION(1, 0, 0),
			.pEngineName        = "hopefully not just some code",
			.engineVersion      = VK_MAKE_VERSION(1, 0, 0),
			.apiVersion         = VK_API_VERSION_1_3,
		};

		const VkInstanceCreateInfo createInfo = {
			.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
			.pApplicationInfo        = &appInfo,
			.enabledExtensionCount   = (uint32_t)instanceExtensions.size(),
			.ppEnabledExtensionNames = instanceExtensions.data(),
		};

		VkInstance instance = nullptr;
		result = g_pfn_vkCreateInstance(&createInfo, 0, &instance);
		if ( result != VK_SUCCESS )
		{
			vk_errorf( result, "vkCreateInstance failed" );
		}

		return instance;
	}();

	return s_pVkInstance;
}

bool vulkan_init( VkInstance instance, VkSurfaceKHR surface )
{
	static bool s_bInitted = false;
	if ( s_bInitted )
	{
		g_output.surface = surface;
		return true;
	}

	if (!g_device.BInit(instance, surface))
		return false;

	if (!init_nis_data())
		return false;

	if ( GetBackend()->UsesVulkanSwapchain() )
	{
		std::thread present_wait_thread( present_wait_thread_func );
		present_wait_thread.detach();
	}

	s_bInitted = true;

	return true;
}

gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_dmabuf( struct wlr_dmabuf_attributes *pDMA, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb )
{
	gamescope::OwningRc<CVulkanTexture> pTex = new CVulkanTexture();

	CVulkanTexture::createFlags texCreateFlags;
	texCreateFlags.bSampled = true;

	//fprintf(stderr, "pDMA->width: %d pDMA->height: %d pDMA->format: 0x%x pDMA->modifier: 0x%lx pDMA->n_planes: %d\n",
	//	pDMA->width, pDMA->height, pDMA->format, pDMA->modifier, pDMA->n_planes);
	
	if ( pTex->BInit( pDMA->width, pDMA->height, 1u, pDMA->format, texCreateFlags, pDMA, 0, 0, nullptr, pBackendFb ) == false )
		return nullptr;
	
	return pTex;
}

gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_bits( uint32_t width, uint32_t height, uint32_t contentWidth, uint32_t contentHeight, uint32_t drmFormat, CVulkanTexture::createFlags texCreateFlags, void *bits )
{
	gamescope::OwningRc<CVulkanTexture> pTex = new CVulkanTexture();

	texCreateFlags.bSampled = true;
	texCreateFlags.bTransferDst = true;

	if ( pTex->BInit( width, height, 1u, drmFormat, texCreateFlags, nullptr,  contentWidth, contentHeight) == false )
		return nullptr;

	size_t size = width * height * DRMFormatGetBPP(drmFormat);
	auto [ dst, offset ] = g_device.uploadBufferData(size);
	memcpy( dst, bits, size );

	auto cmdBuffer = g_device.commandBuffer();

	cmdBuffer->copyBufferToImage(g_device.uploadBuffer(), offset, 0, pTex.get());
	// TODO: Sync this copyBufferToImage.

	g_device.submit(std::move(cmdBuffer));
	g_device.waitIdle();

	return pTex;
}

static uint32_t s_frameId = 0;

void vulkan_garbage_collect( void )
{
	g_device.garbageCollect();
}

static gamescope::Rc<CVulkanTexture> acquire_pooled_texture( auto& pool, uint32_t width, uint32_t height, bool exportable, uint32_t drmFormat, EStreamColorspace colorspace )
{
	for (auto& pTexture : pool)
	{
		// Evict a stale texture and reuse the slot
		if (pTexture && pTexture->GetRefCount() == 0 &&
			(width != pTexture->width() ||
			 height != pTexture->height() ||
			 drmFormat != pTexture->drmFormat()))
		{
			pTexture = nullptr;
		}

		if (pTexture == nullptr)
		{
			pTexture = new CVulkanTexture();

			CVulkanTexture::createFlags textureFlags;
			textureFlags.bMappable = true;
			textureFlags.bTransferDst = true;
			textureFlags.bStorage = true;
			textureFlags.bSampled = true; // required for RGB-to-NV12 shader to sample this texture
			if (exportable || drmFormat == DRM_FORMAT_NV12) {
				textureFlags.bExportable = true;
				textureFlags.bLinear = true; // TODO: support multi-planar DMA-BUF export via PipeWire
			}

			bool bSuccess = pTexture->BInit( width, height, 1u, drmFormat, textureFlags );
			pTexture->setStreamColorspace(colorspace);

			assert( bSuccess );
		}

		if (pTexture->GetRefCount() != 0 ||
			width != pTexture->width() ||
			height != pTexture->height() ||
			drmFormat != pTexture->drmFormat())
			continue;

		return pTexture.get();
	}

	return nullptr;
}

gamescope::Rc<CVulkanTexture> vulkan_acquire_screenshot_texture(uint32_t width, uint32_t height, bool exportable, uint32_t drmFormat, EStreamColorspace colorspace)
{
	auto texture = acquire_pooled_texture(g_output.pScreenshotTextures, width, height, exportable, drmFormat, colorspace);
	if (!texture)
		vk_log.errorf("Unable to acquire screenshot texture. Out of textures.");
	return texture;
}

gamescope::Rc<CVulkanTexture> vulkan_acquire_capture_texture(uint32_t width, uint32_t height, bool exportable, uint32_t drmFormat, EStreamColorspace colorspace)
{
	auto texture = acquire_pooled_texture(g_output.pCaptureTextures, width, height, exportable, drmFormat, colorspace);
	if (!texture)
		vk_log.errorf("Unable to acquire capture texture. Out of textures.");
	return texture;
}

// XRGB2101010 storage images are an optional Vulkan feature that NVIDIA hardware
// doesn't support, and imageStore lands in XBGR order there, swapping R/B.
uint32_t vulkan_get_rgb10_capture_format( void )
{
	static uint32_t s_uFormat = []()
	{
		// Pooled capture textures are mappable, hence linear-tiled.
		VkFormatProperties props;
		g_device.vk.GetPhysicalDeviceFormatProperties( g_device.physDev(), VK_FORMAT_A2R10G10B10_UNORM_PACK32, &props );
		constexpr VkFormatFeatureFlags uNeeded = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
		if ( ( props.linearTilingFeatures & uNeeded ) == uNeeded )
			return DRM_FORMAT_XRGB2101010;

		vk_log.infof( "XRGB2101010 lacks linear storage/sampled support, capturing as XBGR2101010" );
		return DRM_FORMAT_XBGR2101010;
	}();
	return s_uFormat;
}

// Internal display's native brightness.
float g_flInternalDisplayBrightnessNits = 500.0f;

float g_flHDRItmSdrNits = 100.f;
float g_flHDRItmTargetNits = 1000.f;

#pragma pack(push, 1)
struct BlitPushData_t
{
	vec2_t scale[k_nMaxLayers];
	vec2_t offset[k_nMaxLayers];
	float opacity[k_nMaxLayers];
	glm::mat3x4 ctm[k_nMaxLayers];
	uint32_t borderMask;
	uint32_t frameId;
	uint32_t blurRadius;

	uint32_t u_shaderFilter;
	uint32_t u_alphaMode;

    float u_linearToNits; // unset
    float u_nitsToLinear; // unset
    float u_itmSdrNits; // unset
    float u_itmTargetNits; // unset

	uint32_t u_rotation;

	// The FPS HUD's single-sample Inverted colour mode -- see
	// FrameInfo_t::invertSamplePos's own comment and blit_push_data.h.
	vec2_t u_invertSamplePos;
	uint32_t u_hasInvertSample;

	BlurWindow_t blurWindow;
	uint32_t u_blurAround = 0;

	explicit BlitPushData_t(const struct FrameInfo_t *frameInfo, uint32_t rotation = 0)
	{
		blurWindow = frameInfo->blurWindow;
		u_shaderFilter = 0;
		u_alphaMode = 0;
		u_rotation = rotation;
		u_invertSamplePos = frameInfo->invertSamplePos;
		u_hasInvertSample = frameInfo->bNeedsDestinationBlend ? 1u : 0u;

		for (int i = 0; i < frameInfo->layers.count(); i++) {
			const FrameInfo_t::Layer_t *layer = &frameInfo->layers.get( i );
			scale[i] = layer->scale;
			offset[i] = layer->offsetPixelCenter();
			opacity[i] = layer->opacity;
            if (layer->isScreenSize() || (layer->filter == GamescopeUpscaleFilter::LINEAR && layer->viewConvertsToLinearAutomatically()))
                u_shaderFilter |= ((uint32_t)GamescopeUpscaleFilter::FROM_VIEW) << (i * 4);
            else
                u_shaderFilter |= ((uint32_t)layer->filter) << (i * 4);

			u_alphaMode |= ((uint32_t)layer->eAlphaBlendingMode) << ( i * 4 );

			if (layer->ctm)
			{
				ctm[i] = layer->ctm->View<glm::mat3x4>();
			}
			else
			{
				ctm[i] = glm::mat3x4
				{
					1, 0, 0, 0,
					0, 1, 0, 0,
					0, 0, 1, 0
				};
			}
		}

		borderMask = frameInfo->borderMask();
		frameId = s_frameId++;
		blurRadius = frameInfo->blurRadius ? ( frameInfo->blurRadius * 2 ) - 1 : 0;

		u_linearToNits = g_flInternalDisplayBrightnessNits;
		u_nitsToLinear = 1.0f / g_flInternalDisplayBrightnessNits;
		u_itmSdrNits = g_flHDRItmSdrNits;
		u_itmTargetNits = g_flHDRItmTargetNits;
	}

	explicit BlitPushData_t(float blit_scale) {
		scale[0] = { blit_scale, blit_scale };
		offset[0] = { 0.5f, 0.5f };
		opacity[0] = 1.0f;
        u_shaderFilter = (uint32_t)GamescopeUpscaleFilter::LINEAR;
		u_alphaMode = 0;
		u_rotation = 0;
		u_invertSamplePos = { 0.0f, 0.0f };
		u_hasInvertSample = 0;
		ctm[0] = glm::mat3x4
		{
			1, 0, 0, 0,
			0, 1, 0, 0,
			0, 0, 1, 0
		};
		borderMask = 0;
		frameId = s_frameId;

		u_linearToNits = g_flInternalDisplayBrightnessNits;
		u_nitsToLinear = 1.0f / g_flInternalDisplayBrightnessNits;
		u_itmSdrNits = g_flHDRItmSdrNits;
		u_itmTargetNits = g_flHDRItmTargetNits;
	}
};

struct CaptureConvertBlitData_t
{
	vec2_t scale[1];
	vec2_t offset[1];
	float opacity[1];
	glm::mat3x4 ctm[1];
	mat3x4 outputCTM;
	uint32_t borderMask;
	uint32_t halfExtent[2];

	explicit CaptureConvertBlitData_t(float blit_scale, const mat3x4 &color_matrix) {
		scale[0] = { blit_scale, blit_scale };
		offset[0] = { 0.0f, 0.0f };
		opacity[0] = 1.0f;
		borderMask = 0;
		ctm[0] = glm::mat3x4
		{
			1, 0, 0, 0,
			0, 1, 0, 0,
			0, 0, 1, 0
		};
		outputCTM = color_matrix;
	}
};

struct uvec4_t
{
	uint32_t  x;
	uint32_t  y;
	uint32_t  z;
	uint32_t  w;
};
struct uvec2_t
{
	uint32_t x;
	uint32_t y;
};

struct EasuPushData_t
{
	uvec4_t Const0;
	uvec4_t Const1;
	uvec4_t Const2;
	uvec4_t Const3;

	EasuPushData_t(uint32_t inputX, uint32_t inputY, uint32_t tempX, uint32_t tempY)
	{
		FsrEasuCon(&Const0.x, &Const1.x, &Const2.x, &Const3.x, inputX, inputY, inputX, inputY, tempX, tempY);
	}
};

// cs_zoom.comp's block (src/shaders/cs_zoom.comp's zoom_t), field for field.
struct ZoomPushData_t
{
	float    flSrcCenterX, flSrcCenterY;   // source texel of the projection's centre
	float    flSrcPerDstX, flSrcPerDstY;   // source texels per projection pixel (layer scale / magnification)
	uint32_t uWidth, uHeight;              // the projection, pixels
	uint32_t uCircle;
	uint32_t uOutlinePx;
	// Sharpen (2026-09-22, zoom.sharpen; retuned 2026-09-22, superdoc/
	// features/zoom.md's "Sharpen" section): the contrast-clamped
	// unsharp-mask amount cs_zoom.comp applies, a plain float -- no bit-cast
	// needed, since nothing here packs it into FFX's uint-SIMD constants the
	// way RCAS did. Exactly 0.0f is off. Already mapped from the 0..1
	// slider AND ramped by the fade -- see Zoom_SharpenAmount() (Overlay/
	// Zoom.h, the one place the nonlinear 0..1 -> amount curve lives) and
	// Zoom_FillRequest() (Overlay/Zoom.cpp), which computes
	// FrameInfo_t::Zoom_t::flSharpen and hands it straight to this
	// constructor -- no mapping logic lives in rendervulkan.cpp any more.
	float    uSharpenAmount;

	ZoomPushData_t( float cx, float cy, float sx, float sy, uint32_t w, uint32_t h, bool bCircle, uint32_t uOutline, float flSharpenAmount )
		: flSrcCenterX( cx ), flSrcCenterY( cy ), flSrcPerDstX( sx ), flSrcPerDstY( sy )
		, uWidth( w ), uHeight( h ), uCircle( bCircle ? 1u : 0u ), uOutlinePx( uOutline )
		, uSharpenAmount( flSharpenAmount )
	{
	}
};

// Uniform block for cs_effects_layer0.comp and cs_effects_measure.comp --
// mirrors effects_common.h's `effects_t` block field-for-field. One upload
// serves both dispatches of a frame (they read the same values).
struct EffectsPushData_t
{
	// Bit assignments are the contract with the shader's EFFECT_* consts.
	static constexpr uint32_t kShadowLift        = 1u << 0;
	// Renamed from kVibrancy/kVibrancySkin 2026-09-08 -- see
	// NativeEffectsState_t's comment. Same bit values, maths unchanged.
	static constexpr uint32_t kSaturation        = 1u << 1;
	static constexpr uint32_t kSaturationSkin    = 1u << 2;
	static constexpr uint32_t kPreSharpen        = 1u << 3;
	static constexpr uint32_t kAdaptiveBrightness = 1u << 4;
	static constexpr uint32_t kAbDynamic         = 1u << 5;
	// NEW 2026-09-08: the "punchy colours punchier" effect. A new bit
	// rather than reusing one of the above -- see NativeEffectsState_t.
	static constexpr uint32_t kVibrancy          = 1u << 6;
	// NEW 2026-09-08: Adaptive Gamma (effects_curve.h's ag_* block).
	static constexpr uint32_t kAdaptiveGamma     = 1u << 7;
	// NEW 2026-09-08: Bloom. Gates only the composite in
	// cs_effects_layer0.comp -- the three dispatches that build the glow
	// buffer are simply not recorded when this is clear.
	static constexpr uint32_t kBloom             = 1u << 8;
	// Bit 1u << 9 was kBrightnessMap (the experimental Brightness Map effect,
	// removed 2026-09-14) -- REUSED the same day for Adaptive Brightness V2,
	// matching effects_common.h's own EFFECT_ADAPTIVE_V2.
	static constexpr uint32_t kAdaptiveV2        = 1u << 9;
	// NEW 2026-09-14: Preview (split screen) -- a display-only override the
	// shader applies LAST, after every effect above; see
	// effects_common.h's EFFECT_PREVIEW_SPLIT.
	static constexpr uint32_t kPreviewSplit      = 1u << 10;
	// NEW 2026-10-29: Color Boost (effects_common.h's EFFECT_COLOR_BOOST).
	static constexpr uint32_t kColorBoost        = 1u << 11;
	// NEW 2026-12-24: the Sharpener (effects_common.h's EFFECT_SHARPENER).
	static constexpr uint32_t kSharpener         = 1u << 12;
	// The history texture was created this frame: the measure pass writes
	// the measurement straight in rather than blending with undefined bits.
	static constexpr uint32_t kResetHistory      = 1u << 31;

	uint32_t u_flags;
	float    u_saturation;
	float    u_vibrancy;
	float    u_shadowLift;
	uint32_t u_rcasCon;

	float    u_abTarget;
	// The ACTIVE adaptive effect's EMA time constants -- renamed from
	// u_abUp/u_abDown 2026-09-09, see the constructor.
	float    u_adaptUp;
	float    u_adaptDown;
	float    u_abMin;
	float    u_abMax;
	float    u_abStrength;
	float    u_abDt;
	float    u_abLocal;

	float    u_agTarget;
	float    u_agMaxLift;
	float    u_agMaxDarken;
	float    u_agStrength;
	float    u_agLocal;

	float    u_darkFloor;

	float    u_bloomThreshold;
	float    u_bloomIntensity;
	float    u_bloomRadius;

	float    u_v2Lift;
	float    u_v2Target;
	float    u_v2MaxLift;
	float    u_v2Detail;
	float    u_v2AdaptUp;
	float    u_v2AdaptDown;
	float    u_v2Radius;
	uint32_t u_v2Mode;
	uint32_t u_v2Knee;
	// Stage 3 Clarity (NEW 2026-09-14) -- see effects_common.h's own comment
	// on these two fields; must stay LAST and in this order, mirroring the
	// GLSL side's own append.
	float    u_v2RadiusFine;
	float    u_v2Clarity;
	// DARKENING (NEW 2026-09-14) -- must stay LAST, mirroring the GLSL
	// side's own append (effects_common.h).
	float    u_v2MaxDarken;
	float    u_v2Darken;
	float    u_colorBoost;   // Color Boost (NEW 2026-10-29)
	// Sharpener (NEW 2026-12-24) -- must stay LAST, mirroring the GLSL side.
	float    u_shStrength;
	float    u_shAntiAlias;
	float    u_shDetail;
	float    u_shHalo;
	float    u_shNoise;

	// Pre-Sharpen slider (0..2, 0.5 default) -> RCAS con.x. RCAS scales its
	// clip-limited lobe by con.x in 0..1 (FsrRcasCon() derives it as
	// exp2(-sharpness_in_stops)); mapping k -> k / (0.75 * (1 + k)) keeps
	// today's slider feel: 0 -> 0 (off), 0.5 -> 0.444, 1 -> 0.667, 2 -> 0.889,
	// monotonic and saturating so the top of the slider is "as sharp as RCAS
	// goes" rather than a cliff. Passed as float bits, exactly like
	// RcasPushData_t::u_c1 (RCAS reads con.x with AF1_AU1).
	static float RcasConX( float flStrength )
	{
		const float k = std::clamp( flStrength, 0.0f, 2.0f );
		return std::clamp( k / ( 0.75f * ( 1.0f + k ) ), 0.0f, 1.0f );
	}

	EffectsPushData_t( const NativeEffectsState_t &s, float flAbDtSeconds, bool bResetHistory, uint32_t uSrcHeight )
	{
		u_flags = 0;
		if ( s.bShadowLift )            u_flags |= kShadowLift;
		if ( s.bSaturation )            u_flags |= kSaturation;
		if ( s.bSaturationProtectSkin ) u_flags |= kSaturationSkin;
		if ( s.bVibrancy )              u_flags |= kVibrancy;
		if ( s.bColorBoost )            u_flags |= kColorBoost;
		// Two sharpeners on one picture would sharpen twice; the panel makes
		// them exclusive, this covers a hand-edited config.
		if ( s.bSharpener )             u_flags |= kSharpener;
		else if ( s.bPreSharpen )       u_flags |= kPreSharpen;
		if ( s.bBloom )                 u_flags |= kBloom;
		if ( s.bAdaptiveBrightness )    u_flags |= kAdaptiveBrightness;
		if ( s.bAbDynamic )             u_flags |= kAbDynamic;
		// ADAPTIVE GAMMA IS DROPPED WHEN ADAPTIVE BRIGHTNESS IS ON. Both aim
		// the frame's mid-tones at a target, and both derive that from the
		// SAME pre-effect statistics (the measure pass grades its taps but
		// knows nothing about either effect), so running them together would
		// apply the same correction twice -- the second one fitted to a
		// median the first one has already moved. The panel makes this
		// unreachable (turning either switch on turns the other off), so
		// this only ever fires for a hand-edited config; Adaptive Brightness
		// wins because it is the older, richer effect and the one every
		// existing config, capture and doc refers to. See
		// superdoc/features/shader-effects.md's "Adaptive Gamma vs Adaptive
		// Brightness".
		const bool bAdaptiveGamma = s.bAdaptiveGamma && !s.bAdaptiveBrightness;
		if ( bAdaptiveGamma )           u_flags |= kAdaptiveGamma;
		// ADAPTIVE BRIGHTNESS V2 -- a THIRD choice in the same exclusion,
		// added 2026-09-14. It aims the same mid-tones at the same target
		// from the same pre-effect statistics as the two above, so the same
		// "only one may apply the correction" rule extends to it: dropped if
		// EITHER older effect is on. The panel makes this unreachable
		// (PanelShaders.cpp's three-way exclusion); this only ever fires for
		// a hand-edited config, and the two OLDER effects win for the same
		// "richer effect, every existing config refers to it" reason
		// bAdaptiveGamma's own drop does.
		const bool bAdaptiveV2 = s.bAdaptiveV2 && !s.bAdaptiveBrightness && !bAdaptiveGamma;
		if ( bAdaptiveV2 )              u_flags |= kAdaptiveV2;
		// PREVIEW (SPLIT SCREEN) -- NEW 2026-09-14. No exclusion, no
		// masking: this constructor only ever runs while AnyEnabled() is
		// true (see vulkan_composite()), so there is always some effect to
		// preview by the time this bit could matter, and the bit itself
		// carries exactly what the config says either way.
		if ( s.bPreviewSplit )          u_flags |= kPreviewSplit;
		if ( bResetHistory )            u_flags |= kResetHistory;

		u_saturation = s.flSaturation;
		u_vibrancy   = s.flVibrancy;
		u_shadowLift = s.flShadowLift;
		const float flCon = s.bPreSharpen ? RcasConX( s.flPreSharpen ) : 0.0f;
		u_rcasCon = std::bit_cast<uint32_t>( flCon );

		u_abTarget   = s.flAbTarget;
		u_abMin      = s.flAbMinGain;
		u_abMax      = s.flAbMaxGain;
		u_abStrength = s.flAbStrength;
		u_abDt       = flAbDtSeconds;
		// Dynamic only: the Whole-image path has no curve to fit locally,
		// and the request that added this deliberately left that mode
		// untouched. Masked here rather than in the shader so the uniform
		// says exactly what the frame did, which is what ab_log prints.
		u_abLocal    = s.bAbDynamic ? std::clamp( s.flAbLocal, 0.0f, 1.0f ) : 0.0f;

		// Adaptive Gamma. Masked to its neutral values when the effect is
		// not the one running, for the same reason u_abLocal is masked
		// above: the uniform block should say exactly what the frame did,
		// which is what the `effects_ab_log` trace prints.
		u_agTarget    = bAdaptiveGamma ? s.flAgTarget : 0.5f;
		u_agMaxLift   = bAdaptiveGamma ? s.flAgMaxLift : 1.0f;
		u_agMaxDarken = bAdaptiveGamma ? s.flAgMaxDarken : 1.0f;
		u_agStrength  = bAdaptiveGamma ? std::clamp( s.flAgStrength, 0.0f, 1.0f ) : 0.0f;
		u_agLocal     = bAdaptiveGamma ? std::clamp( s.flAgLocal, 0.0f, 1.0f ) : 0.0f;

		// Dark floor (NEW 2026-09-14; split into a per-effect config field
		// the SAME day -- ConfigSchema.h's ReshadeAdaptiveBrightnessSettings
		// / ReshadeAdaptiveGammaSettings each carry their own dark_floor
		// now). This is the ONE place that resolves "whichever effect is
		// running" into the single u_darkFloor the shader reads -- the
		// shader and the uniform block are unchanged, since neither ever
		// cared which config field the number came from, only that there
		// is exactly one of it per frame. Masked to 0 -- effects_curve.h's
		// dark_weight() reads that as "off", i.e. weight always 1 -- when
		// NEITHER effect is the one running this frame, for the same "the
		// uniform says exactly what the frame did" reason as u_abLocal
		// above.
		u_darkFloor = s.bAdaptiveBrightness ? std::clamp( s.flAbDarkFloor, 0.0f, 1.0f )
			: bAdaptiveGamma               ? std::clamp( s.flAgDarkFloor, 0.0f, 1.0f )
			: 0.0f;

		// ADAPTATION SPEED: whichever effect is running supplies it (2026-09-09,
		// "For adaptive gamma, there should also be some value, to adjust the
		// speed of it"). The measure pass runs ONE EMA over statistics neither
		// effect owns, and the two effects cannot both be on -- so giving
		// Adaptive Gamma its own speeds needs no second EMA, no second history
		// and no extra dispatch, only this choice. Before it, the EMA always
		// used Adaptive Brightness's pair, which meant Adaptive Gamma adapted
		// at a rate set by sliders that are unreachable while it is the active
		// effect. Neither effect on: keep Adaptive Brightness's, so the history
		// a user warms with some other effect running keeps tracking at the
		// speed the row they can actually see says. Clamped to the panel's own
		// slider floor, the same way u_agStrength / u_agLocal / u_abLocal and
		// the Bloom fields just above are: this block's rule is that the
		// uniform says exactly what the frame did, and a hand-edited value
		// below what any slider can reach would otherwise be a speed no user
		// can see or set. ema_alpha() floors tau again in the shader, so even
		// a 0 is "as fast as the control goes", never a frozen history and
		// never a divide by zero.
		const float flSpeedFloor = 0.1f;   // == the panel's Range() floor
		u_adaptUp    = std::max( bAdaptiveGamma ? s.flAgUpSpeed   : s.flAbUpSpeed,   flSpeedFloor );
		u_adaptDown  = std::max( bAdaptiveGamma ? s.flAgDownSpeed : s.flAbDownSpeed, flSpeedFloor );

		// Bloom. Threshold and Radius are read by the two dispatches that
		// build the glow buffer, Intensity only by the composite; all three
		// are masked to their neutral values when the effect is off, for the
		// same "the uniform says exactly what the frame did" reason as
		// u_abLocal above. Neutral for the threshold is 1.0 -- nothing at
		// all glows -- so even a stray dispatch would produce a black glow
		// buffer rather than an unexpected one.
		u_bloomThreshold = s.bBloom ? std::clamp( s.flBloomThreshold, 0.0f, 1.0f ) : 1.0f;
		u_bloomIntensity = s.bBloom ? std::max( s.flBloomIntensity, 0.0f ) : 0.0f;
		u_bloomRadius    = s.bBloom ? std::clamp( s.flBloomRadius, 0.0f, 1.0f ) : 0.0f;

		// Adaptive Brightness V2 (NEW 2026-09-14). Masked to neutral values
		// when it is not the effect running this frame, for the same "the
		// uniform says exactly what the frame did" reason every other
		// masked field above is. Neutral: Lift 0 (no static floor), Target
		// irrelevant (Mode Off below makes it unread), Max lift 1 (no lift
		// at all -- effects_curve.h's abv2_toe()/abv2_knee() are then exact
		// identities), Detail 0, Mode Off, Knee toe (0).
		u_v2Lift      = bAdaptiveV2 ? std::clamp( s.flV2Lift, 0.0f, 1.0f ) : 0.0f;
		u_v2Target    = bAdaptiveV2 ? std::clamp( s.flV2Target, 0.1f, 0.9f ) : 0.5f;
		u_v2MaxLift   = bAdaptiveV2 ? std::max( s.flV2MaxLift, 1.0f ) : 1.0f;
		u_v2Detail    = bAdaptiveV2 ? std::max( s.flV2Detail, 0.0f ) : 0.0f;
		u_v2Mode      = ( bAdaptiveV2 && s.bV2Scene ) ? 1u : 0u;
		u_v2Knee      = ( bAdaptiveV2 && s.bV2Knee ) ? 1u : 0u;
		// This row's OWN adapt speed: ONE slider, Adapt speed, with a fixed
		// 1:2 ratio (plan 4.8 -- "a bounded operator needs one number", not
		// the older effects' up/down pair). Floored the same way
		// u_adaptUp/u_adaptDown above are.
		const float flV2SpeedFloor = 0.1f;   // == the panel's Range() floor
		u_v2AdaptUp   = std::max( s.flV2AdaptSpeed, flV2SpeedFloor );
		u_v2AdaptDown = u_v2AdaptUp * 2.0f;
		// The guided filter's box radius, in QUARTER-resolution texels:
		// round(Scale% * srcHeight / 4), bounded 2..12 -- plan 4.5. Computed
		// here (not in PanelShaders.cpp) because it needs the frame's own
		// height, which this constructor is the first point in the pipeline
		// to have.
		const float flScalePixels = ( s.flV2Scale * 0.01f ) * float( std::max( uSrcHeight, 1u ) );
		u_v2Radius = bAdaptiveV2
			? std::clamp( std::round( flScalePixels / 4.0f ), 2.0f, 12.0f )
			: 4.0f;

		// STAGE 3 CLARITY (NEW 2026-09-14, plan section 4.9): the finer
		// pair's radius, r2 = r/4, floored at 1 texel (never 0 -- a 0-radius
		// box is the single texel itself, which is a valid, if degenerate,
		// "no smoothing at all" filter, not a divide-by-zero, but 1 keeps
		// the fine pass a genuine box rather than a same-texel no-op).
		// Masked to 0 the same way every other field here is when the
		// caller has already decided (in vulkan_composite(), BEFORE this
		// constructor runs) that the fine buffers could not be allocated or
		// the slider is at 0 -- s.flV2Clarity already carries that decision.
		u_v2RadiusFine = bAdaptiveV2
			? std::max( std::round( u_v2Radius / 4.0f ), 1.0f )
			: 1.0f;
		u_v2Clarity = bAdaptiveV2 ? std::clamp( s.flV2Clarity, 0.0f, 1.0f ) : 0.0f;

		// DARKENING (NEW 2026-09-14). Neutral: Max darken 1 (no darken at
		// all -- abv2_toe_dark()'s own identity guard), Darken 0 (no static
		// floor), same masking discipline as every other field above.
		u_v2MaxDarken = bAdaptiveV2 ? std::max( s.flV2MaxDarken, 1.0f ) : 1.0f;
		u_v2Darken    = bAdaptiveV2 ? std::clamp( s.flV2Darken, 0.0f, 1.0f ) : 0.0f;
		u_colorBoost  = s.bColorBoost ? std::clamp( s.flColorBoost, 0.0f, 3.0f ) : 0.0f;

		u_shStrength  = s.bSharpener ? std::clamp( s.flShStrength, 0.0f, 1.0f ) : 0.0f;
		u_shAntiAlias = s.bSharpener ? std::clamp( s.flShAntiAlias, 0.0f, 1.0f ) : 0.0f;
		u_shDetail    = s.bSharpener ? std::clamp( s.flShDetail, 0.0f, 1.0f ) : 0.0f;
		u_shHalo      = s.bSharpener ? std::clamp( s.flShHalo, 0.0f, 1.0f ) : 1.0f;
		u_shNoise     = s.bSharpener ? std::clamp( s.flShNoise, 0.0f, 1.0f ) : 0.0f;
	}
};

struct RcasPushData_t
{
	uvec2_t u_layer0Offset;
	vec2_t u_scale[k_nMaxLayers - 1];
	vec2_t u_offset[k_nMaxLayers - 1];
	float u_opacity[k_nMaxLayers];
	glm::mat3x4 ctm[k_nMaxLayers];
	uint32_t u_borderMask;
	uint32_t u_frameId;
	uint32_t u_c1;

	uint32_t u_shaderFilter;
	uint32_t u_alphaMode;

    float u_linearToNits; // unset
    float u_nitsToLinear; // unset
    float u_itmSdrNits; // unset
    float u_itmTargetNits; // unset

	uint32_t u_rotation;

	// The FPS HUD's single-sample Inverted colour mode -- see
	// FrameInfo_t::invertSamplePos's own comment.
	vec2_t u_invertSamplePos;
	uint32_t u_hasInvertSample;

	RcasPushData_t(const struct FrameInfo_t *frameInfo, float sharpness, uint32_t rotation = 0)
	{
		uvec4_t tmp;
		FsrRcasCon(&tmp.x, sharpness);
		u_rotation = rotation;
		u_layer0Offset.x = uint32_t(int32_t(frameInfo->layers.get( 0 ).offset.x));
		u_layer0Offset.y = uint32_t(int32_t(frameInfo->layers.get( 0 ).offset.y));
		u_borderMask = frameInfo->borderMask() >> 1u;
		u_frameId = s_frameId++;
		u_c1 = tmp.x;
		u_shaderFilter = 0;
		u_alphaMode = 0;
		u_invertSamplePos = frameInfo->invertSamplePos;
		u_hasInvertSample = frameInfo->bNeedsDestinationBlend ? 1u : 0u;

		for (int i = 0; i < frameInfo->layers.count(); i++)
		{
			const FrameInfo_t::Layer_t *layer = &frameInfo->layers.get( i );

            if (i == 0 || layer->isScreenSize() || (layer->filter == GamescopeUpscaleFilter::LINEAR && layer->viewConvertsToLinearAutomatically()))
                u_shaderFilter |= ((uint32_t)GamescopeUpscaleFilter::FROM_VIEW) << (i * 4);
            else
                u_shaderFilter |= ((uint32_t)layer->filter) << (i * 4);

			u_alphaMode |= ((uint32_t)layer->eAlphaBlendingMode) << ( i * 4 );

			if (layer->ctm)
			{
				ctm[i] = layer->ctm->View<glm::mat3x4>();
			}
			else
			{
				ctm[i] = glm::mat3x4
				{
					1, 0, 0, 0,
					0, 1, 0, 0,
					0, 0, 1, 0
				};
			}

			u_opacity[i] = frameInfo->layers.get( i ).opacity;
		}

		u_linearToNits = g_flInternalDisplayBrightnessNits;
		u_nitsToLinear = 1.0f / g_flInternalDisplayBrightnessNits;
		u_itmSdrNits = g_flHDRItmSdrNits;
		u_itmTargetNits = g_flHDRItmTargetNits;

		for (int i = 1; i < frameInfo->layers.count(); i++)
		{
			u_scale[i - 1] = frameInfo->layers.get( i ).scale;
			u_offset[i - 1] = frameInfo->layers.get( i ).offsetPixelCenter();
		}
	}
};

struct NisPushData_t
{
	NISConfig nisConfig;

	NisPushData_t(uint32_t inputX, uint32_t inputY, uint32_t tempX, uint32_t tempY, float sharpness)
	{
		NVScalerUpdateConfig(
			nisConfig, sharpness,
			0, 0,
			inputX, inputY,
			inputX, inputY,
			0, 0,
			tempX, tempY,
			tempX, tempY);
	}
};

struct DownscalePushData_t
{
	uint32_t uSrcWidth, uSrcHeight;
	uint32_t uDstWidth, uDstHeight;
};
#pragma pack(pop)

void bind_all_layers(CVulkanCmdBuffer* cmdBuffer, const struct FrameInfo_t *frameInfo)
{
	for ( int i = 0; i < frameInfo->layers.count(); i++ )
	{
		const FrameInfo_t::Layer_t *layer = &frameInfo->layers.get( i );

		bool nearest = layer->isScreenSize()
                    || layer->filter == GamescopeUpscaleFilter::NEAREST
                    || (layer->filter == GamescopeUpscaleFilter::LINEAR && !layer->viewConvertsToLinearAutomatically());

		cmdBuffer->bindTexture(i, layer->tex);
		cmdBuffer->setTextureSrgb(i, layer->colorspace != GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR);
		cmdBuffer->setSamplerNearest(i, nearest);
		cmdBuffer->setSamplerUnnormalized(i, true);
	}
	for (uint32_t i = frameInfo->layers.count(); i < VKR_SAMPLER_SLOTS; i++)
	{
		cmdBuffer->bindTexture(i, nullptr);
	}
}

std::optional<uint64_t> vulkan_screenshot( const struct FrameInfo_t *frameInfo, gamescope::Rc<CVulkanTexture> pScreenshotTexture, gamescope::Rc<CVulkanTexture> pYUVOutTexture )
{
	EOTF outputTF = frameInfo->outputEncodingEOTF;
	if (!frameInfo->applyOutputColorMgmt)
		outputTF = EOTF_Count; //Disable blending stuff.

	auto cmdBuffer = g_device.commandBuffer();

	// Same cross-queue sync point as vulkan_composite() -- a screenshot taken
	// while the settings overlay is up is a second consumer of its texture,
	// on its own separate compute submission.
	gamescope::SettingsOverlay_WaitForRender( cmdBuffer.get() );
	gamescope::FpsDisplay_WaitForRender( cmdBuffer.get() );
	gamescope::Notifications::WaitForRender( cmdBuffer.get() );

	for (uint32_t i = 0; i < EOTF_Count; i++)
		cmdBuffer->bindColorMgmtLuts(i, frameInfo->shaperLut[i], frameInfo->lut3D[i]);

	cmdBuffer->bindPipeline( g_device.pipeline(SHADER_TYPE_BLIT, frameInfo->layers.count(), frameInfo->ycbcrMask(), 0u, frameInfo->colorspaceMask(), outputTF ));
	bind_all_layers(cmdBuffer.get(), frameInfo);
	cmdBuffer->bindTarget(pScreenshotTexture);
	cmdBuffer->uploadConstants<BlitPushData_t>(frameInfo);

	const int pixelsPerGroup = 8;

	cmdBuffer->dispatch(div_roundup(currentOutputWidth, pixelsPerGroup), div_roundup(currentOutputHeight, pixelsPerGroup));

	if ( pYUVOutTexture != nullptr )
	{
		float scale = (float)pScreenshotTexture->width() / pYUVOutTexture->width();

		CaptureConvertBlitData_t constants( scale, colorspace_to_conversion_from_srgb_matrix( pYUVOutTexture->streamColorspace() ) );
		constants.halfExtent[0] = pYUVOutTexture->width() / 2.0f;
		constants.halfExtent[1] = pYUVOutTexture->height() / 2.0f;
		cmdBuffer->uploadConstants<CaptureConvertBlitData_t>(constants);

		for (uint32_t i = 0; i < EOTF_Count; i++)
			cmdBuffer->bindColorMgmtLuts(i, nullptr, nullptr);

		cmdBuffer->bindPipeline(g_device.pipeline( SHADER_TYPE_RGB_TO_NV12, 1, 0, 0, GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB, EOTF_Count ));
		cmdBuffer->bindTexture(0, pScreenshotTexture);
		cmdBuffer->setTextureSrgb(0, true);
		cmdBuffer->setSamplerNearest(0, false);
		cmdBuffer->setSamplerUnnormalized(0, true);
		for (uint32_t i = 1; i < VKR_SAMPLER_SLOTS; i++)
		{
			cmdBuffer->bindTexture(i, nullptr);
		}
		cmdBuffer->bindTarget(pYUVOutTexture);

		const int pixelsPerGroup = 8;

		// For ycbcr, we operate on 2 pixels at a time, so use the half-extent.
		const int dispatchSize = pixelsPerGroup * 2;

		cmdBuffer->dispatch(div_roundup(pYUVOutTexture->width(), dispatchSize), div_roundup(pYUVOutTexture->height(), dispatchSize));
	}

	uint64_t sequence = g_device.submit(std::move(cmdBuffer));
	return sequence;
}

extern std::string g_reshade_effect;
extern uint32_t g_reshade_technique_idx;

ReshadeEffectPipeline *g_pLastReshadeEffect = nullptr;

// M6 (superdoc/planning/SPEC.md Feature 2, DECISIONS.md #15): the Shaders panel
// greys out ReShade effect controls -- with an explanation -- whenever the
// base/game layer isn't SDR (LINEAR/SRGB), rather than silently applying
// effect math that assumes clamped 0..1 SDR RGB to scRGB/HDR10_PQ content.
// Stashed here, on the same per-frame cadence this function already reads the
// base layer's colourspace at, independent of whether a ReShade effect is
// actually loaded (g_reshade_effect can be empty while this still needs to be
// current, so the panel knows what it *would* apply to). Read from
// PanelShaders.cpp on the same (steamcompmgr) thread -- relaxed atomic is the
// same pattern FpsDisplay.cpp's g_ulLastAppFrametimeNs (src/commit.cpp) uses
// for the same single-writer-thread, cross-file-read shape.
std::atomic<GamescopeAppTextureColorspace> g_eLastBaseLayerColorspace{ GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB };

NativeEffectsState_t g_nativeEffects;

bool vulkan_native_effects_active()
{
	return g_nativeEffects.AnyEnabled();
}

bool vulkan_user_effect_active()
{
	return !g_reshade_effect.empty() && !g_nativeEffects.bAllOff;
}

// Only of the layers that are blurred, so that the menu, a message or the HUD on top do not ask for
// another pipeline of the same thing.
static uint32_t blur_colorspace_mask( const FrameInfo_t *pFrameInfo, uint32_t uLayers )
{
	return pFrameInfo->colorspaceMask() & ( ( 1u << ( 3u * uLayers ) ) - 1u );   // descriptor_set.h's colorspace_max_bits
}

// The pipelines of a blur without the last pass, which depends on what lies on top.
static std::vector<PipelineInfo_t> blur_first_keys( const FrameInfo_t *pFrameInfo, EOTF outputTF )
{
	const uint32_t uLayers = pFrameInfo->layers.count() >= 2 && pFrameInfo->layers.get( 1 ).zpos == g_zposOverride ? 2 : 1;
	const uint32_t uMask = blur_colorspace_mask( pFrameInfo, 1 );
	return { { SHADER_TYPE_BLUR_FIRST_PASS, uLayers, pFrameInfo->ycbcrMask() & ( ( 1u << uLayers ) - 1u ), 0, 0, blur_colorspace_mask( pFrameInfo, uLayers ), outputTF, false },
		{ SHADER_TYPE_BLUR_SMALL, 1, 0, 1, 0, uMask, outputTF, false }, { SHADER_TYPE_BLUR_SMALL, 1, 0, 2, 0, uMask, outputTF, false } };
}

// Records the pre-pass: every dispatch of the effects that are on in `state`, over pSrc, into pOut.
// The scratch images they need exist already, and what has none is off in `state`. No pHistory: no
// adaptive effect. bShown: this is what the game is shown with, not a picture for the menu, so it is
// timed and may feed the before/after strip.
static void record_effects( CVulkanCmdBuffer *pCmd, const gamescope::Rc<CVulkanTexture> &pSrc, const NativeEffectsState_t &state, float flAbDt,
	const gamescope::OwningRc<CVulkanTexture> &pHistory, bool bHistoryCreated, bool bResetHistory, const gamescope::OwningRc<CVulkanTexture> &pOut, bool bShown )
{
	const uint32_t uWidth = pSrc->width(), uHeight = pSrc->height();
	const bool bHaveHistory = pHistory != nullptr, bBloom = state.bBloom, bV2 = state.bAdaptiveV2, bV2Clarity = bV2 && state.flV2Clarity > 0.0f;
	const auto Mark = [ & ]( delayprofile::Stage e ) { if ( bShown ) paint_mark( pCmd, e ); };

	// One upload for every dispatch this block records: the
	// measure pass and the per-pixel pass (and, on the frames
	// it runs, V2's three guided-filter passes) all read the
	// same effects_t block, and the descriptor offset
	// uploadConstants() records persists until the next
	// upload.
	pCmd->uploadConstants<EffectsPushData_t>( state, flAbDt, bResetHistory, uHeight );

	// Encoded in, encoded out: setTextureSrgb(0, true) selects the
	// raw UNORM view (srgbView() == "values still sRGB-encoded";
	// bind_all_layers does the same for SRGB layers), and the
	// storage targets are written through their UNORM views too.
	pCmd->bindTexture( 0, pSrc );
	pCmd->setTextureSrgb( 0, true );
	pCmd->setSamplerUnnormalized( 0, true );
	pCmd->setSamplerNearest( 0, true );

	// GPU TIMESTAMP (NEW 2026-09-14, Stage 0): brackets the
	// WHOLE pre-pass -- measure, Bloom, V2's guided filter
	// (Clarity's fine pair included), and the per-pixel
	// apply below -- with effects_gpu_timer_end() at the
	// other end, right before the sampler slots are
	// cleared. No-op if the device does not support
	// timestamps.
	if ( bShown )
		effects_gpu_timer_begin( pCmd );

	if ( bHaveHistory )
	{
		// Adaptive Brightness measure/adapt: one workgroup that
		// measures the graded base layer (mean + three
		// percentiles) and blends the results into the 4x1
		// history, which the per-pixel pass below
		// reads THIS frame (no lag). Runs whenever the pre-pass
		// runs (regardless of the switch), matching the .fx's
		// Adapt pass -- but unlike the .fx, this history is
		// NOT kept warm by tracking through a gap where the
		// pre-pass doesn't run at all (see
		// s_bEffectsPassRanLastTime above): a fully-off
		// Adaptive Brightness stops this dispatch outright
		// rather than paying full composite (DRM direct
		// scanout would otherwise be defeated) to keep
		// tracking an inactive effect, and resuming instead
		// resets straight to the current measurement.
		//
		// HISTORY BARRIERS -- read carefully, this is the part a
		// different driver would break silently. The history is
		// bound to this dispatch both as sampler slot
		// VKR_EFFECTS_HISTORY_SLOT and as the storage target, and
		// dispatch() drives CVulkanCmdBuffer's per-command-buffer
		// m_textureState in this order:
		//   1. prepareSrcImage(history) -- first sight of the
		//      image this command buffer: tracked with
		//      discarded=false. Then prepareDestImage(history)
		//      returns early (already tracked), so it does NOT
		//      set discarded=true the way it does for a target it
		//      sees first. insertBarrier() therefore emits either
		//      nothing for the history (steady state: not dirty,
		//      not discarded) or GENERAL->GENERAL -- never
		//      oldLayout=UNDEFINED, which would license the driver
		//      to drop last frame's value. That is what makes the
		//      persistence a contract instead of the empirical
		//      luck the .fx relied on (DECISIONS.md #14 spike).
		//   2. The one exception is the creation frame: the
		//      VkImage is genuinely in UNDEFINED layout, so
		//      discardImage() below marks it discarded FIRST
		//      (emplace wins; prepareSrcImage's emplace then no-
		//      ops), insertBarrier() emits UNDEFINED->GENERAL, and
		//      kResetHistory tells the shader not to read it.
		//   3. dispatch() ends with markDirty(history). The per-
		//      pixel dispatch below binds the history as a source
		//      again; its insertBarrier() sees dirty=true and
		//      emits srcAccess=SHADER_WRITE -> dstAccess=SHADER_READ,
		//      GENERAL->GENERAL, ALL_COMMANDS->ALL_COMMANDS: the
		//      read-after-write hazard between the two dispatches,
		//      closed.
		//   4. Across frames: the barrier in step 3 made frame
		//      N's write available to every later shader read on
		//      this queue (and the fresh command buffer's
		//      m_textureState starts empty, so frame N+1 goes
		//      through step 1 again). Frame N+1's measure dispatch
		//      overwrites the texel frame N's per-pixel pass read
		//      (a WAR hazard, execution-only): insertBarrier()
		//      records a vkCmdPipelineBarrier ALL_COMMANDS ->
		//      ALL_COMMANDS unconditionally, even with zero image
		//      barriers, and pipeline barriers order against all
		//      earlier work on the same queue across command
		//      buffers, so N's read completes before N+1's write.
		//      Every vulkan_composite() runs on this compute
		//      queue; nothing else touches the history.
		if ( bHistoryCreated )
			pCmd->discardImage( pHistory.get() );
		pCmd->bindTexture( VKR_EFFECTS_HISTORY_SLOT, pHistory );
		pCmd->setTextureSrgb( VKR_EFFECTS_HISTORY_SLOT, true );
		pCmd->setSamplerUnnormalized( VKR_EFFECTS_HISTORY_SLOT, true );
		pCmd->setSamplerNearest( VKR_EFFECTS_HISTORY_SLOT, true );

		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_MEASURE ) );
		pCmd->bindTarget( pHistory );
		pCmd->dispatch( 1, 1, 1 );
		Mark( delayprofile::Stage::Measure );

		// The Inspector's before/after strip, when it has
		// asked for a frame. Here and not elsewhere because
		// this is the one point where BOTH halves of what it
		// needs are current: slot 0 still holds layer 0 on
		// the raw view, and the history one line above now
		// holds this frame's statistics. Only an adaptive
		// effect's own switch arms it, so this never runs
		// on a frame neither is on for -- Adaptive Gamma
		// shares the strip (they are mutually exclusive,
		// so only one of them can ever be previewing).
		// Adaptive Brightness V2 (2026-09-14) is armed here
		// too, in EITHER Adaptation mode: its own preview
		// re-derives the content anchor from the captured
		// pixels directly (EffectPreviewMath.h), so it does
		// not need NeedsStatistics()'s "Scene mode only"
		// gate the way the GPU pass's history dependency does.
		if ( bShown && ( state.NeedsStatistics() || state.bAdaptiveV2 ) && effects_preview_record( pCmd ) )
			paint_mark( pCmd, delayprofile::Mark::Menu );
	}

	// BLOOM'S THREE DISPATCHES. Bloom is the only effect in
	// this pass that is not a per-pixel function, so it is
	// the only one that needs work of its own before the
	// per-pixel pass runs:
	//
	//   1. bright pass + 8x downsample  layer0 -> bloomA
	//   2. separable Gaussian, horizontal  bloomA -> bloomB
	//   3. ... and vertical                bloomB -> bloomA
	//
	// and cs_effects_layer0.comp below then samples bloomA
	// bilinearly and screens it on. Everything after the
	// first pass runs at 1/64 of the frame's pixels, which is
	// what makes a wide, genuinely Gaussian glow affordable
	// here; see superdoc/features/shader-effects.md's Bloom
	// section for the cost breakdown.
	//
	// The ping-pong needs no hand-written barriers: every
	// dispatch() calls prepareSrcImage() on each bound
	// texture and prepareDestImage() on the target, and
	// insertBarrier() emits the read-after-write between them
	// (and, unconditionally, an ALL_COMMANDS execution
	// dependency, which is what orders the write-after-read
	// when pass 3 writes the texture pass 2 was reading).
	// Nothing here is cross-frame state, so a first-sight
	// UNDEFINED discard on either texture is correct: pass 1
	// writes every texel of A and pass 2 every texel of B.
	//
	// Slot 0 is still the base layer from the bind above --
	// pass 1 needs exactly that, with the same raw UNORM view
	// and the same unnormalised nearest sampler grade()'s
	// taps use everywhere else.
	if ( bBloom )
	{
		const uint32_t uBloomW = g_output.effectsBloomA->width();
		const uint32_t uBloomH = g_output.effectsBloomA->height();
		const int nBloomGroup = 8;   // == the bloom shaders' local_size
		const uint32_t uGroupsX = div_roundup( uBloomW, nBloomGroup );
		const uint32_t uGroupsY = div_roundup( uBloomH, nBloomGroup );

		auto BindBloomSource = [&]( const gamescope::OwningRc<CVulkanTexture> &tex )
		{
			pCmd->bindTexture( VKR_EFFECTS_BLOOM_SLOT, tex );
			pCmd->setTextureSrgb( VKR_EFFECTS_BLOOM_SLOT, true );
			pCmd->setSamplerUnnormalized( VKR_EFFECTS_BLOOM_SLOT, true );
			pCmd->setSamplerNearest( VKR_EFFECTS_BLOOM_SLOT, true );
		};

		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_BLOOM_DOWN ) );
		pCmd->bindTarget( g_output.effectsBloomA );
		pCmd->dispatch( uGroupsX, uGroupsY );

		BindBloomSource( g_output.effectsBloomA );
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_BLOOM_BLURH ) );
		pCmd->bindTarget( g_output.effectsBloomB );
		pCmd->dispatch( uGroupsX, uGroupsY );

		BindBloomSource( g_output.effectsBloomB );
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_BLOOM_BLURV ) );
		pCmd->bindTarget( g_output.effectsBloomA );
		pCmd->dispatch( uGroupsX, uGroupsY );
		Mark( delayprofile::Stage::Bloom );

		// ... and leave the finished glow bound for the
		// per-pixel pass below.
		BindBloomSource( g_output.effectsBloomA );
	}

	// ADAPTIVE BRIGHTNESS V2's THREE DISPATCHES (NEW
	// 2026-09-14) -- Stage 2's guided filter, the same
	// ping-pong shape as Bloom's block just above:
	//
	//   1. quarter-res luma down pass     layer0 -> v2A.r
	//   2. guided filter's first box      v2A    -> v2B.rg
	//   3. ... and its second (smoothing)  v2B    -> v2A.rg
	//
	// and cs_effects_layer0.comp below then samples v2A
	// bilinearly for the base B(p) = a * Y(p) + b. Slot 0 is
	// still the base layer from the bind far above -- pass 1
	// needs exactly that, same raw UNORM view, same
	// unnormalised nearest sampler grade()'s taps use
	// everywhere else. No hand-written barriers needed, for
	// the same reason Bloom's ping-pong needs none: every
	// dispatch() calls prepareSrcImage()/prepareDestImage()
	// and insertBarrier() orders the read-after-write
	// between them.
	if ( bV2 )
	{
		const uint32_t uV2W = g_output.effectsV2A->width();
		const uint32_t uV2H = g_output.effectsV2A->height();
		const int nV2Group = 8;   // == the v2 shaders' local_size
		const uint32_t uGroupsX = div_roundup( uV2W, nV2Group );
		const uint32_t uGroupsY = div_roundup( uV2H, nV2Group );

		auto BindV2Source = [&]( const gamescope::OwningRc<CVulkanTexture> &tex )
		{
			pCmd->bindTexture( VKR_EFFECTS_V2_SLOT, tex );
			pCmd->setTextureSrgb( VKR_EFFECTS_V2_SLOT, true );
			pCmd->setSamplerUnnormalized( VKR_EFFECTS_V2_SLOT, true );
			pCmd->setSamplerNearest( VKR_EFFECTS_V2_SLOT, true );
		};

		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_V2_DOWN ) );
		pCmd->bindTarget( g_output.effectsV2A );
		pCmd->dispatch( uGroupsX, uGroupsY );

		BindV2Source( g_output.effectsV2A );
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_V2_BOX1 ) );
		pCmd->bindTarget( g_output.effectsV2B );
		pCmd->dispatch( uGroupsX, uGroupsY );

		// STAGE 3 CLARITY'S FINE BOX1 (NEW 2026-09-14): reads
		// the SAME Y4 the coarse box1 just read -- v2A is
		// still untouched by anything downstream at this
		// point (box1 wrote to v2B, not v2A), so this MUST
		// run here, before the coarse box2 dispatch below
		// overwrites v2A with (a, b) and destroys Y4. See
		// update_effects_v2_fine_images()'s own comment for
		// why this is a second buffer pair, not a widened
		// v2A/B.
		if ( bV2Clarity )
		{
			BindV2Source( g_output.effectsV2A );
			pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_V2_BOX1_FINE ) );
			pCmd->bindTarget( g_output.effectsV2FineB );
			pCmd->dispatch( uGroupsX, uGroupsY );
		}

		BindV2Source( g_output.effectsV2B );
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_V2_BOX2 ) );
		pCmd->bindTarget( g_output.effectsV2A );
		pCmd->dispatch( uGroupsX, uGroupsY );

		// ... and the fine pair's own second box, smoothing
		// what box1_fine wrote -- independent of the coarse
		// box2 above (different source, different target),
		// so the order between these two is a formality.
		if ( bV2Clarity )
		{
			BindV2Source( g_output.effectsV2FineB );
			pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_V2_BOX2_FINE ) );
			pCmd->bindTarget( g_output.effectsV2FineA );
			pCmd->dispatch( uGroupsX, uGroupsY );
		}

		Mark( delayprofile::Stage::Contrast );

		// ... and leave the finished coefficients bound for
		// the per-pixel pass below: the coarse pair on its
		// usual slot, the fine pair (if built this frame) on
		// its own second slot -- cs_effects_layer0.comp reads
		// BOTH at once (v2_coef_sample() and
		// v2_coef_sample_fine()), unlike every other ping-
		// pong pair here, which only ever needs its last
		// write.
		BindV2Source( g_output.effectsV2A );
		if ( bV2Clarity )
		{
			pCmd->bindTexture( VKR_EFFECTS_V2_FINE_SLOT, g_output.effectsV2FineA );
			pCmd->setTextureSrgb( VKR_EFFECTS_V2_FINE_SLOT, true );
			pCmd->setSamplerUnnormalized( VKR_EFFECTS_V2_FINE_SLOT, true );
			pCmd->setSamplerNearest( VKR_EFFECTS_V2_FINE_SLOT, true );
		}
	}

	// THE SHARPENER'S EDGE PASS (NEW 2026-12-24): layer0 ->
	// effectsSharp, full size. Both this pass and the per-pixel
	// one below use textureGather, which needs a NORMALISED
	// sampler; slot 0 goes back to the unnormalised one right
	// after (the per-pixel pass only fetches from it).
	if ( state.bSharpener )
	{
		pCmd->setSamplerUnnormalized( 0, false );
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_SHARP_EDGES ) );
		pCmd->bindTarget( g_output.effectsSharp );
		pCmd->dispatch( div_roundup( uWidth, 8u ), div_roundup( uHeight, 8u ) );
		Mark( delayprofile::Stage::Sharpener );
		pCmd->setSamplerUnnormalized( 0, true );

		pCmd->bindTexture( VKR_EFFECTS_SHARP_SLOT, g_output.effectsSharp );
		pCmd->setTextureSrgb( VKR_EFFECTS_SHARP_SLOT, true );
		pCmd->setSamplerUnnormalized( VKR_EFFECTS_SHARP_SLOT, false );
		pCmd->setSamplerNearest( VKR_EFFECTS_SHARP_SLOT, true );
	}

	pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_EFFECTS_LAYER0 ) );
	pCmd->bindTarget( pOut );

	const int nPixelsPerGroup = 8;
	pCmd->dispatch( div_roundup( uWidth, nPixelsPerGroup ), div_roundup( uHeight, nPixelsPerGroup ) );
	Mark( delayprofile::Stage::Effects );

	// GPU TIMESTAMP (NEW 2026-09-14, Stage 0): the other
	// half of the pair opened above.
	if ( bShown )
		effects_gpu_timer_end( pCmd );

	// Leave slots 1 and 2 clear for the FSR/NIS/blit
	// dispatches that follow; they bind layers 0..n-1 and
	// would otherwise carry a stray history or glow
	// descriptor on frames with fewer layers than that.
	pCmd->bindTexture( VKR_EFFECTS_HISTORY_SLOT, nullptr );
	pCmd->bindTexture( VKR_EFFECTS_BLOOM_SLOT, nullptr );
	pCmd->bindTexture( VKR_EFFECTS_V2_SLOT, nullptr );
	pCmd->bindTexture( VKR_EFFECTS_V2_FINE_SLOT, nullptr );
	pCmd->bindTexture( VKR_EFFECTS_SHARP_SLOT, nullptr );
}

// ---- a second pass for the menu's pictures (Overlay/LiveView.h) ---------------------------------
// The game with other effects than it is shown with: all but the one that is being judged. The same
// pass with an output and a history of its own, because the adaptive effects measure what the others
// left them. Null: no memory.
static gamescope::Rc<CVulkanTexture> record_menu_effects( CVulkanCmdBuffer *pCmd, const gamescope::Rc<CVulkanTexture> &pSrc, const NativeEffectsState_t &state, uint32_t uWhat )
{
	static uint32_t s_uWhat = 0;
	static uint64_t s_ulLast = 0;
	CVulkanTexture::createFlags flags;
	flags.bSampled = flags.bStorage = true;
	const uint32_t uFormat = effects_storage_format( pSrc->drmFormat() );
	gamescope::OwningRc<CVulkanTexture> &pOut = g_output.effectsMenuOutput, &pHistory = g_output.effectsMenuHistory;
	if ( !pOut || pOut->width() != pSrc->width() || pOut->height() != pSrc->height() || pOut->drmFormat() != uFormat )
	{
		pOut = new CVulkanTexture();
		if ( !pOut->BInit( pSrc->width(), pSrc->height(), 1u, uFormat, flags, nullptr ) )
		{
			pOut = nullptr;
			return nullptr;
		}
	}
	const bool bCreated = !pHistory;
	if ( bCreated )
	{
		pHistory = new CVulkanTexture();
		if ( !pHistory->BInit( kEffectsHistoryWidth, kEffectsHistoryHeight, 1u, DRM_FORMAT_ABGR8888, flags, nullptr ) )
		{
			pHistory = nullptr;
			return nullptr;
		}
	}
	const uint64_t ulNow = get_time_in_nanos();
	const float flDt = float( ulNow - s_ulLast ) * 1e-9f;
	const bool bReset = bCreated || uWhat != s_uWhat || flDt > 0.25f;
	s_uWhat = uWhat;
	s_ulLast = ulNow;
	record_effects( pCmd, pSrc, state, bReset ? 0.0f : flDt, pHistory, bCreated, bReset, pOut, false );
	return pOut;
}

// ---- the last passes of a composite ---------------------------------------------------------------
// DOWNSCALING UNDER FSR/NIS (superdoc/features/scaling-filters.md). Neither
// EASU nor NIS can scale down, so the downscaled axes of layer 0 are first
// area-averaged to the output size; record_filtered() then sees a layer at
// native size (or still upscaled on the other axis). After the effects and
// zoom, which both want the source-resolution picture. SDR RGB only, which
// the callers that set the flags guarantee (FilterPassApplies()).
static bool filter_shrinks( const FrameInfo_t &f )
{
	return ( f.useFSRLayer0 || f.useNISLayer0 )
		&& ( FilterAxisDownscales( f.layers.get( 0 ).scale.x ) || FilterAxisDownscales( f.layers.get( 0 ).scale.y ) );
}

// Layer 0 of f becomes the shrunk picture. Returns whether EASU still has something to do.
static bool record_downscale( CVulkanCmdBuffer *pCmd, FrameInfo_t &f )
{
	FrameInfo_t::Layer_t &base = f.layers.get( 0 );
	const vec2_t scale = base.scale;
	const uint32_t uSrcW = base.tex->width();
	const uint32_t uSrcH = base.tex->height();
	const uint32_t uDstW = FilterShrunkSize( uSrcW, scale.x );
	const uint32_t uDstH = FilterShrunkSize( uSrcH, scale.y );
	if ( !update_downscale_image( uDstW, uDstH ) )
	{
		// No scratch image: the plain blit, rather than a filter fed a downscale.
		f.useFSRLayer0 = f.useNISLayer0 = false;
		return true;
	}
	pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_DOWNSCALE ) );
	pCmd->bindTarget( g_output.downscaleOutput );
	pCmd->bindTexture( 0, base.tex );
	pCmd->setTextureSrgb( 0, true );
	pCmd->setSamplerUnnormalized( 0, true );
	pCmd->setSamplerNearest( 0, true );
	pCmd->uploadConstants<DownscalePushData_t>( uSrcW, uSrcH, uDstW, uDstH );
	pCmd->dispatch( div_roundup( uDstW, 8 ), div_roundup( uDstH, 8 ) );

	base.tex = g_output.downscaleOutput;
	// An axis that is not upscaled is now exactly at output size.
	if ( !FilterAxisUpscales( scale.x ) )
		base.scale.x = 1.0f;
	if ( !FilterAxisUpscales( scale.y ) )
		base.scale.y = 1.0f;
	return FilterNeedsEasu( scale.x, scale.y );
}

// Every layer over the other, in the output's colours.
static void record_blend( CVulkanCmdBuffer *pCmd, const FrameInfo_t &f, EOTF outputTF, uint32_t uRotation, const gamescope::Rc<CVulkanTexture> &pTarget )
{
	pCmd->bindPipeline( g_device.pipeline(SHADER_TYPE_BLIT, f.layers.count(), f.ycbcrMask(), 0u, f.colorspaceMask(), outputTF ));
	bind_all_layers(pCmd, &f);
	pCmd->bindTarget(pTarget);
	pCmd->uploadConstants<BlitPushData_t>(&f, uRotation);

	const int pixelsPerGroup = 8;

	pCmd->dispatch(div_roundup(currentOutputWidth, pixelsPerGroup), div_roundup(currentOutputHeight, pixelsPerGroup));
}

// FSR or NIS: layer 0 scaled into pScaled (at its size on the screen), then everything into pTarget.
static void record_filtered( CVulkanCmdBuffer *pCmd, const FrameInfo_t &f, EOTF outputTF, uint32_t uRotation, bool bEasu,
	const gamescope::Rc<CVulkanTexture> &pScaled, const gamescope::Rc<CVulkanTexture> &pTarget, delayprofile::Mark eScaled, delayprofile::Mark eFinal )
{
	const FrameInfo_t::Layer_t &base = f.layers.get( 0 );
	const uint32_t inputX = base.tex->width(), inputY = base.tex->height();
	const uint32_t tempX = base.integerWidth(), tempY = base.integerHeight();
	if ( f.useFSRLayer0 )
	{
		// Without EASU the shrunk image is already what RCAS reads.
		if ( bEasu )
		{
			pCmd->bindPipeline(g_device.pipeline(SHADER_TYPE_EASU));
			pCmd->bindTarget(pScaled);
			pCmd->bindTexture(0, base.tex);
			pCmd->setTextureSrgb(0, true);
			pCmd->setSamplerUnnormalized(0, false);
			pCmd->setSamplerNearest(0, false);
			pCmd->uploadConstants<EasuPushData_t>(inputX, inputY, tempX, tempY);

			pCmd->dispatch(div_roundup(tempX, 16), div_roundup(tempY, 16));
			paint_mark( pCmd, eScaled );
		}

		int pixelsPerGroup = 16;

		pCmd->bindPipeline(g_device.pipeline(SHADER_TYPE_RCAS, f.layers.count(), f.ycbcrMask() & ~1, 0u, f.colorspaceMask(), outputTF ));
		bind_all_layers(pCmd, &f);
		pCmd->bindTexture(0, bEasu ? pScaled : base.tex);
		pCmd->setTextureSrgb(0, true);
		pCmd->setSamplerUnnormalized(0, false);
		pCmd->setSamplerNearest(0, false);
		pCmd->bindTarget(pTarget);
		pCmd->uploadConstants<RcasPushData_t>(&f, g_upscaleFilterSharpness / 10.0f, uRotation);

		pCmd->dispatch(div_roundup(currentOutputWidth, pixelsPerGroup), div_roundup(currentOutputHeight, pixelsPerGroup));
	}
	else
	{
		float nisSharpness = (20 - g_upscaleFilterSharpness) / 20.0f;

		pCmd->bindPipeline(g_device.pipeline(SHADER_TYPE_NIS));
		pCmd->bindTarget(pScaled);
		pCmd->bindTexture(0, base.tex);
		pCmd->setTextureSrgb(0, true);
		pCmd->setSamplerUnnormalized(0, false);
		pCmd->setSamplerNearest(0, false);
		pCmd->bindTexture(VKR_NIS_COEF_SCALER_SLOT, g_output.nisScalerImage);
		pCmd->setSamplerUnnormalized(VKR_NIS_COEF_SCALER_SLOT, false);
		pCmd->setSamplerNearest(VKR_NIS_COEF_SCALER_SLOT, false);
		pCmd->bindTexture(VKR_NIS_COEF_USM_SLOT, g_output.nisUsmImage);
		pCmd->setSamplerUnnormalized(VKR_NIS_COEF_USM_SLOT, false);
		pCmd->setSamplerNearest(VKR_NIS_COEF_USM_SLOT, false);
		pCmd->uploadConstants<NisPushData_t>(inputX, inputY, tempX, tempY, nisSharpness);

		int pixelsPerGroupX = 32;
		int pixelsPerGroupY = 24;

		pCmd->dispatch(div_roundup(tempX, pixelsPerGroupX), div_roundup(tempY, pixelsPerGroupY));
		paint_mark( pCmd, eScaled );

		struct FrameInfo_t nisFrameInfo = f;
		nisFrameInfo.layers.get( 0 ).tex = pScaled;
		nisFrameInfo.layers.get( 0 ).scale.x = 1.0f;
		nisFrameInfo.layers.get( 0 ).scale.y = 1.0f;
		record_blend( pCmd, nisFrameInfo, outputTF, uRotation, pTarget );
	}
	paint_mark( pCmd, eFinal );
}

// The last passes as play has them, into images of their own, a few times a second while the menu is
// open: scaling, everything put together, and that again without HUD and crosshair, whose share is
// the difference. pBase: this frame after the effects. The big pipelines are never compiled here:
// until they are there it does nothing.
static void record_play_passes( CVulkanCmdBuffer *pCmd, const FrameInfo_t &play, const gamescope::Rc<CVulkanTexture> &pBase, EOTF outputTF, uint32_t uRotation, uint64_t ulNow )
{
	static uint64_t s_ulLast = 0;
	if ( !pBase || !play.layers.count() || ulNow - s_ulLast < delayprofile::kGpuEvery )
		return;

	FrameInfo_t full = play;
	full.layers.get( 0 ).tex = pBase;
	int nHud = -1;
	for ( int i = 1; i < full.layers.count(); i++ )
		if ( full.layers.get( i ).zpos == g_zposFpsDisplay )
			nHud = i;
	const auto WithoutHud = [ & ]( FrameInfo_t f )
	{
		for ( int i = nHud; i + 1 < f.layers.count(); i++ )
			f.layers.get( i ) = f.layers.get( i + 1 );
		f.layers.pop();
		return f;
	};
	const auto Key = [ & ]( const FrameInfo_t &f ) -> PipelineInfo_t
	{
		const bool bFsr = f.useFSRLayer0;
		const uint32_t uYcbcr = f.ycbcrMask() & ( bFsr || f.useNISLayer0 ? ~1u : ~0u );
		return { bFsr ? SHADER_TYPE_RCAS : SHADER_TYPE_BLIT, (uint32_t)f.layers.count(), uYcbcr, 0u, 0u, f.colorspaceMask(), outputTF, false };
	};
	std::vector<PipelineInfo_t> keys{ Key( full ) };
	if ( nHud > 0 )
		keys.push_back( Key( WithoutHud( full ) ) );
	if ( !g_device.compiled( keys ) )
	{
		if ( !g_device.compilesLater() )
			g_device.compileLater( std::move( keys ) );
		return;
	}

	const auto Image = []( gamescope::OwningRc<CVulkanTexture> &p, uint32_t uWidth, uint32_t uHeight, uint32_t uFormat )
	{
		if ( p && p->width() == uWidth && p->height() == uHeight && p->drmFormat() == uFormat )
			return true;
		CVulkanTexture::createFlags flags;
		flags.bSampled = flags.bStorage = true;
		p = new CVulkanTexture();
		if ( !p->BInit( uWidth, uHeight, 1u, uFormat, flags, nullptr ) )
			p = nullptr;
		return p != nullptr;
	};
	if ( !Image( g_output.playOutput, currentOutputWidth, currentOutputHeight, effects_storage_format( g_output.uOutputFormat ) ) )
		return;
	s_ulLast = ulNow;

	using delayprofile::Mark;
	paint_mark( pCmd, Mark::Menu );
	bool bEasu = true;
	if ( filter_shrinks( full ) )
	{
		bEasu = record_downscale( pCmd, full );
		paint_mark( pCmd, Mark::PlayUpscale );
	}
	const bool bFiltered = full.useFSRLayer0 || full.useNISLayer0;
	if ( bFiltered && !Image( g_output.playScaled, full.layers.get( 0 ).integerWidth(), full.layers.get( 0 ).integerHeight(), DRM_FORMAT_ARGB8888 ) )
		return;
	if ( bFiltered )
		record_filtered( pCmd, full, outputTF, uRotation, bEasu, g_output.playScaled, g_output.playOutput, Mark::PlayUpscale, Mark::PlayFull );
	else
	{
		record_blend( pCmd, full, outputTF, uRotation, g_output.playOutput );
		paint_mark( pCmd, Mark::PlayFull );
	}
	if ( nHud <= 0 )
		return;
	const FrameInfo_t bare = WithoutHud( full );
	if ( bFiltered )   // the scaling once more: it is the menu's cost
		record_filtered( pCmd, bare, outputTF, uRotation, bEasu, g_output.playScaled, g_output.playOutput, Mark::Menu, Mark::PlayBare );
	else
	{
		record_blend( pCmd, bare, outputTF, uRotation, g_output.playOutput );
		paint_mark( pCmd, Mark::PlayBare );
	}
}

std::optional<uint64_t> vulkan_composite( const struct FrameInfo_t *pCallerFrameInfo, gamescope::Rc<CVulkanTexture> pPipewireTexture, bool partial, gamescope::Rc<CVulkanTexture> pOutputOverride, bool increment, std::unique_ptr<CVulkanCmdBuffer> pInCommandBuffer )
{
	// THE CALLER'S FrameInfo_t IS NEVER WRITTEN. The two layer-0 effect
	// passes below (ReShade, then the native pre-pass) hand the rest of this
	// function a processed texture in place of layer 0 -- but through a
	// private copy of the struct, never by swapping the caller's layer 0.
	//
	// Why: this function runs more than once on one frame's struct. The
	// backend's Present() composites paint_all()'s frameInfo (SDL/Wayland/
	// OpenVR pass the pointer straight through; DRM composites a copy), and
	// `gamescopectl screenshot` types 3 and 4 then composite that very struct
	// again into a mappable texture (steamcompmgr.cpp's screenshot block).
	// The previous design swapped layer 0 for the effects output in place and
	// set bBaseLayerEffectsApplied on the struct so the second call would skip
	// the pass -- which made every later composite depend on the FIRST
	// call's side effects: which struct it ran on (DRM's copy vs paint_all's
	// own), whether the flag travelled with the layer it described, and
	// whether the pooled texture layer 0 now pointed at still held THIS
	// frame. Measured live: the screenshot showed the effects twice under
	// the .fx (no flag) and not at all after the flag was added, while the
	// screen showed them once. With no writes to the caller's struct, every
	// composite starts from the same raw layer 0 and runs the passes fresh,
	// so each one applies them exactly once and a screenshot composite is
	// pixel-identical to the presented one (same source, same shaders, same
	// uniforms). The pass is a fraction of a millisecond of compute, and a
	// screenshot frame is the only time it runs twice.
	//
	// The one remaining input from the caller is bBaseLayerEffectsApplied
	// (rendervulkan.hpp), which steamcompmgr sets on a struct whose layer 0
	// IS the pre-emptively upscaled texture -- a texture the passes already
	// ran on, at source resolution, when it was built. That is a fact about
	// the texture in the struct, set by the code that put it there; nothing
	// here sets it.
	const uint64_t ulPsRecord = get_time_in_nanos();
	const FrameInfo_t *frameInfo = pCallerFrameInfo;
	FrameInfo_t effectsFrameInfo{};
	auto SubstituteLayer0 = [&]( gamescope::Rc<CVulkanTexture> pTex )
	{
		if ( frameInfo != &effectsFrameInfo )
		{
			effectsFrameInfo = *pCallerFrameInfo;
			frameInfo = &effectsFrameInfo;
		}
		effectsFrameInfo.layers.get( 0 ).tex = std::move( pTex );
	};

	// FRAME GENERATION (src/FrameGen/FrameGenHost.h, decision D3): runs FIRST,
	// on the RAW layer 0 -- before ReShade and before the native effects
	// pre-pass -- and, when this composite shows a generated slot, hands back a
	// texture that replaces layer 0 for everything below, exactly as the
	// effects output does. ReShade, the pre-pass, zoom, FSR/NIS and the colour
	// management then treat the generated frame as the frame.
	//
	// Off costs this one relaxed atomic load: RenderWanted() is false unless
	// frame generation is on or still holds resources that this call must
	// release (the release happens here because it needs a g_device.waitIdle(),
	// and fghost does all its recording in a command buffer of its OWN, so that
	// wait can never land in the middle of this function's upload-buffer use).
	//
	// Eligible composites only: not `partial` (layer 0 is then NOT the game:
	// DRM's partial path has removed the base layer), not the pre-emptive
	// upscale composite (pInCommandBuffer is only ever passed by that caller --
	// its result is cached on the commit and presented later, which a per-slot
	// substitution cannot be; steamcompmgr must not pre-upscale while
	// fghost::Enabled()), and not a layer 0 that already carries the effects.
	bool bFgSubstituted = false;
	if ( fghost::RenderWanted() )
	{
		const bool bFgEligible = !partial && !pInCommandBuffer
			&& !frameInfo->bBaseLayerEffectsApplied
			&& frameInfo->layers.count() > 0 && frameInfo->layers.get( 0 ).tex;
		gamescope::Rc<CVulkanTexture> pGenerated = fghost::RecordBaseLayer(
			bFgEligible ? frameInfo->layers.get( 0 ).tex : nullptr,
			bFgEligible ? frameInfo->layers.get( 0 ).colorspace : GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB );
		bFgSubstituted = bool( pGenerated );
		if ( pGenerated )
			SubstituteLayer0( std::move( pGenerated ) );
	}

	double flPsReShade = 0;
	EOTF outputTF = frameInfo->outputEncodingEOTF;
	if (!frameInfo->applyOutputColorMgmt)
		outputTF = EOTF_Count; //Disable blending stuff.

	if (frameInfo->layers.get( 0 ).tex)
		g_eLastBaseLayerColorspace.store( frameInfo->layers.get( 0 ).colorspace, std::memory_order_relaxed );

	if (g_reshade_effect.empty())
	{
		g_pLastReshadeEffect = nullptr;
		g_reshadeManager.clear();
	}
	// Switched off with "Shaders": the compiled pipeline stays, so switching back on does
	// not compile the file again.
	else if (!vulkan_user_effect_active())
	{
		g_pLastReshadeEffect = nullptr;
	}
	// Issue #20 fix: skip re-applying ReShade to a base layer that was
	// already ReShaded by an earlier vulkan_composite() call this same
	// frame (steamcompmgr's preemptive-upscale path -- see the flag's
	// comment in rendervulkan.hpp). Re-running it here would double-apply
	// the effect on already-upscaled, output-resolution content, and would
	// build a ReshadeEffectKey with different buffer dimensions than the
	// first call's, defeating ReshadeEffectManager's single-entry pipeline
	// cache and forcing a full FX recompile on literally every composite
	// call. Deliberately leave g_pLastReshadeEffect/g_reshadeManager's
	// cached pipeline untouched here -- they still reflect the pipeline
	// the earlier call in this frame already built and ran.
	else if (!frameInfo->bBaseLayerEffectsApplied)
	{
		if (frameInfo->layers.get( 0 ).tex)
		{
			ReshadeEffectKey key
			{
				.path             = g_reshade_effect,
				.bufferWidth      = frameInfo->layers.get( 0 ).tex->width(),
				.bufferHeight     = frameInfo->layers.get( 0 ).tex->height(),
				.bufferColorSpace = frameInfo->layers.get( 0 ).colorspace,
				.bufferFormat     = frameInfo->layers.get( 0 ).tex->format(),
				.techniqueIdx     = g_reshade_technique_idx,
			};

			ReshadeEffectPipeline* pipeline = g_reshadeManager.pipeline(key);
			g_pLastReshadeEffect = pipeline;

			if (pipeline != nullptr)
			{
				// The effect's output replaces layer 0 for the rest of THIS
				// call only (see the head of the function): the caller's
				// struct keeps the raw texture, so a later composite of the
				// same frame runs the effect on the raw texture again, not on
				// this output (which was the gain^2 a gamescopectl screenshot
				// showed under the in-place swap). Same-size input, same key,
				// so the manager's cached pipeline is reused, not rebuilt.
				gamescope::Rc<CVulkanTexture> pReshadeOutput = frameInfo->layers.get( 0 ).tex;
				const uint64_t ulFrom = get_time_in_nanos();
				uint64_t seq = pipeline->execute(frameInfo->layers.get( 0 ).tex, &pReshadeOutput);
				g_device.wait(seq);
				flPsReShade = double( get_time_in_nanos() - ulFrom ) / 1e6;
				SubstituteLayer0( std::move( pReshadeOutput ) );
			}
		}
	}

	gamescope::Rc<CVulkanTexture> compositeImage;
	if ( pOutputOverride )
		compositeImage = pOutputOverride;
	else
		compositeImage = partial ? g_output.outputImagesPartialOverlay[ g_output.nOutImage ] : g_output.outputImages[ g_output.nOutImage ];

	// Overrides (screenshots, upscale cache) are logical-sized, so never rotated.
	const uint32_t uOutputRotation = pOutputOverride ? 0u : g_uOutputRotation;

	const bool bPreemptiveUpscale = pInCommandBuffer != nullptr;
	const bool bPaintSplitEligible = !bPreemptiveUpscale;
	auto cmdBuffer = pInCommandBuffer ? std::move( pInCommandBuffer ) : g_device.commandBuffer();

	// Diagnostic paint split: the presented composite, every one while Frame generation renders or
	// the menu is open, else one now and then for the delay profiler.
	const bool bPsShown = bPaintSplitEligible && pOutputOverride == nullptr && increment;
	const FrameInfo_t *pPlay = bPsShown ? pCallerFrameInfo->pPlay : nullptr;
	const bool bPsDelay = bPsShown && ( pPlay || delayprofile::Global().GpuDue( get_time_in_nanos() ) );
	const bool bPaintSplit = bPsShown && ( bPsDelay || fghost::RenderWanted() )
		&& paint_split_open( cmdBuffer.get(), 2, 1 + kPaintSplitMarks );
	s_psComposite = bPaintSplit ? cmdBuffer->rawBuffer() : VK_NULL_HANDLE;
	uint64_t ulPsMenuCpu = 0;

	// Cross-queue sync point: if the settings overlay drew a new frame on the
	// general queue this vblank, make this (compute-queue) submission wait on
	// its timeline semaphore before it can be recorded to sample that texture,
	// so vulkan_composite() never reads a torn/still-in-progress overlay frame.
	gamescope::SettingsOverlay_WaitForRender( cmdBuffer.get() );
	gamescope::FpsDisplay_WaitForRender( cmdBuffer.get() );
	gamescope::Notifications::WaitForRender( cmdBuffer.get() );

	for (uint32_t i = 0; i < EOTF_Count; i++)
		cmdBuffer->bindColorMgmtLuts(i, frameInfo->shaperLut[i], frameInfo->lut3D[i]);

	// Native layer-0 effects pre-pass (DECISIONS.md #27): the bundled
	// Shaders-area effects (Shadow Control, Vibrancy, Pre-Sharpen, Adaptive
	// Brightness) as one per-pixel compute dispatch over the base layer at
	// source resolution -- preceded by Adaptive Brightness's one-workgroup
	// measure/adapt dispatch -- whose output is swapped into layer 0 so
	// the FSR/NIS/blur/blit paths below consume it exactly as they consumed
	// the ReShade output before. Same command buffer, same compute queue --
	// no general-queue detour and no g_device.wait() CPU stall like the
	// ReShade block above pays.
	//
	// Why here and not in the composite shaders: layer 0 is read four
	// different ways there (composite.h, cs_composite_rcas.comp, blur.h,
	// cs_composite_blur*.comp), Pre-Sharpen needs its neighbours at SOURCE
	// resolution before scaling, and the composite chain has already
	// degamma'd by the time it has a colour -- these effects were authored
	// for encoded 0..1 values (see the shader's header).
	//
	// Gates: SDR only (DECISIONS.md #15 -- HDR/scRGB/passthru layers are
	// skipped, and the panel greys the switches via
	// g_eLastBaseLayerColorspace); no YCbCr (the shader samples one RGB
	// plane); at least one effect on; and layer 0 is not a texture the pass
	// already ran on.
	//
	// EXACTLY ONCE PER COMPOSITE. The rule is about the TEXTURE in layer 0,
	// never about which call this is: grade it unless it already carries the
	// effects. Two textures do -- the pre-emptively upscaled one, which
	// steamcompmgr marks with bBaseLayerEffectsApplied on the struct it puts
	// it in (the passes ran at source resolution while building it, and a
	// second run here would be post-upscale and visibly doubled), and the
	// pooled effects output itself, which no caller's struct can hold now
	// that this function never writes one (see the head of the function),
	// kept as a cheap identity check all the same. Everything else is raw
	// and gets the pass, so the present composite, DRM's copy, and a
	// gamescopectl screenshot's re-composite each apply it once from the
	// same source and agree pixel for pixel.
	//
	// s_bEffectsPassRanLastTime tracks, across ELIGIBLE calls only (i.e.
	// calls that reach this scope -- a dedup'd call that skips because
	// bBaseLayerEffectsApplied or the identity check above fired never
	// touches it, since the real work for the frame already happened, or
	// will happen, on a different eligible call), whether the measure/adapt
	// dispatch actually ran last time. Adaptive Brightness as the sole
	// effect switched off makes AnyEnabled() false below, which stops the
	// dispatch entirely and leaves the 1x1 history frozen; the same gap
	// happens when content goes HDR/passthru or YCbCr, or a texture
	// allocation fails. Resuming after any such gap reuses the
	// history-just-created reset path (kResetHistory) instead of blending
	// with stale data -- DECISIONS.md #27. Deliberately NOT "ran last
	// frame": a gamescopectl screenshot's re-composite is a second eligible
	// call within the same frame and must not be seen as a gap.
	static bool s_bEffectsPassRanLastTime = false;

	// The game's picture before the effects, for LiveView_Record() below.
	const gamescope::Rc<CVulkanTexture> pBeforeEffects = frameInfo->layers.get( 0 ).tex;
	NativeEffectsState_t effectsShown;   // what really ran

	// What effects_ab_log_flush() prints after the submit below, captured
	// here because the pre-pass state is local to this block.
	NativeEffectsState_t abLogState;
	float flAbLogDt = 0.0f;
	uint32_t uAbLogWidth = 0, uAbLogHeight = 0;

	if ( frameInfo->layers.get( 0 ).tex
		&& !frameInfo->bBaseLayerEffectsApplied
		&& frameInfo->layers.get( 0 ).tex.get() != g_output.effectsOutput.get() )
	{
		bool bMeasureRanThisTime = false;

		if ( g_nativeEffects.AnyEnabled() )
		{
			const FrameInfo_t::Layer_t &layer0 = frameInfo->layers.get( 0 );
			const GamescopeAppTextureColorspace eColorspace = layer0.colorspace;
			const bool bSdr = !ColorspaceIsHDR( eColorspace ) && eColorspace != GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU;

			if ( bSdr && !layer0.isYcbcr() )
			{
				const uint32_t uWidth  = layer0.tex->width();
				const uint32_t uHeight = layer0.tex->height();

				if ( update_effects_image( uWidth, uHeight, layer0.tex->drmFormat() ) )
				{
					// Inside the success branch on purpose: a history created on
					// a frame whose pass then did not run would be read next
					// frame without its reset (bHistoryCreated is per call).
					bool bHistoryCreated = false;
					const bool bHaveHistory = update_effects_history( bHistoryCreated );

					// A freshly-created history is one reset trigger;
					// resuming after a gap (see s_bEffectsPassRanLastTime
					// above) is the other -- either way the shader must
					// write the measurement straight in rather than blend.
					const bool bResumedAfterGap = !s_bEffectsPassRanLastTime;
					const bool bResetHistory = bHistoryCreated || bResumedAfterGap;

					// Adaptive Brightness's dt: wall time since the previous
					// effects dispatch, in seconds for the EMA's exp(-dt / tau).
					// Wall time, not a per-frame constant, so the EMA integrates
					// elapsed time however many composites a frame gets: a
					// gamescopectl screenshot's re-composite runs the measure
					// dispatch again a fraction of a millisecond after the
					// present one, and that second step is worth exactly that
					// fraction -- the next frame's step is shorter by the same
					// amount, and the adaptation over any interval is unchanged.
					// Clamped so a hitch, a pause, or the first frame after a
					// long idle nudges the history by at most a quarter-second's
					// worth instead of slamming it to the new measurement in one
					// step.
					static uint64_t s_ulLastEffectsDispatchNs = 0;
					const uint64_t ulNow = get_time_in_nanos();
					float flAbDt = 0.0f;
					if ( s_ulLastEffectsDispatchNs != 0 && ulNow > s_ulLastEffectsDispatchNs )
						flAbDt = std::min( float( ulNow - s_ulLastEffectsDispatchNs ) * 1e-9f, 0.25f );
					s_ulLastEffectsDispatchNs = ulNow;

					// Without a history texture (allocation failed) the visible
					// gain must not read an unbound slot: run the pass with the
					// effect masked off and skip the measure dispatch.
					NativeEffectsState_t state = g_nativeEffects;
					if ( !bHaveHistory )
					{
						state.bAdaptiveBrightness = false;
						state.bAdaptiveGamma = false;   // reads the same history
					}

					// BLOOM (2026-09-08). Decided BEFORE the upload below,
					// not after, because the uniform has to say what the
					// frame actually did: if the glow buffers cannot be
					// allocated the effect is dropped for this frame, and
					// the per-pixel pass must then not be told to sample a
					// slot nothing was bound to. Same shape as the
					// !bHaveHistory masking just above.
					const bool bBloom = state.bBloom
						&& update_effects_bloom_images( uWidth, uHeight );
					state.bBloom = bBloom;

					// The Sharpener's edge buffer, decided the same way.
					state.bSharpener = state.bSharpener
						&& update_effects_sharp_image( uWidth, uHeight );

					// ADAPTIVE BRIGHTNESS V2's guided-filter pair (NEW
					// 2026-09-14), decided the same way and for the same
					// reason as Bloom's just above: if the buffers cannot be
					// allocated, the effect is dropped for this frame before
					// the uniform is built, not after.
					const bool bV2 = state.bAdaptiveV2
						&& !state.bAdaptiveBrightness && !state.bAdaptiveGamma
						&& update_effects_v2_images( uWidth, uHeight );
					state.bAdaptiveV2 = bV2;

					// STAGE 3 CLARITY (NEW 2026-09-14): decided the same way,
					// for the same reason -- the uniform must say what the
					// frame actually did, so a failed allocation (or the
					// slider genuinely at 0) masks flV2Clarity to 0 BEFORE
					// EffectsPushData_t's constructor runs, not after.
					const bool bV2Clarity = bV2 && state.flV2Clarity > 1e-4f
						&& update_effects_v2_fine_images( uWidth, uHeight );
					if ( !bV2Clarity )
						state.flV2Clarity = 0.0f;

					record_effects( cmdBuffer.get(), layer0.tex, state, flAbDt, bHaveHistory ? g_output.effectsHistory : gamescope::OwningRc<CVulkanTexture>{}, bHistoryCreated, bResetHistory, g_output.effectsOutput, true );
					bMeasureRanThisTime = bHaveHistory;

					// `effects_ab_log` debug readback (see the command above).
					if ( bHaveHistory )
					{
						effects_ab_log_record( cmdBuffer.get(), uWidth, uHeight );
						abLogState = state;
						flAbLogDt = flAbDt;
						uAbLogWidth = uWidth;
						uAbLogHeight = uHeight;
					}

					// The graded image stands in for layer 0 from here on, in
					// this call's private copy of the struct only.
					effectsShown = state;
					SubstituteLayer0( g_output.effectsOutput );
				}
			}
		}

		s_bEffectsPassRanLastTime = bMeasureRanThisTime;
	}

	// The menu's live picture of the game (Overlay/LiveView.h): here both halves exist, and
	// neither zoom, scaling nor blur is in them. Only the composite that is shown, never a
	// screenshot's or a pre-emptive upscale's. Costs one comparison while no picture is wanted.
	if ( !partial && !pOutputOverride && gamescope::overlay::LiveView_Wanted() )
	{
		const uint64_t ulFrom = get_time_in_nanos();
		gamescope::overlay::LiveViewInput in;
		if ( pBeforeEffects && !frameInfo->bBaseLayerEffectsApplied )
		{
			const FrameInfo_t::Layer_t &game = pCallerFrameInfo->layers.get( 0 );
			const gamescope::Rc<CVulkanTexture> &pNow = frameInfo->layers.get( 0 ).tex;
			in.pGame = game.tex;
			in.pBefore = pBeforeEffects;
			in.pAfter = pNow.get() == g_output.effectsOutput.get() ? pNow : nullptr;
			in.eColorspace = game.colorspace;
			in.effects = effectsShown;
			in.fnGrade = [ & ]( const gamescope::Rc<CVulkanTexture> &pSrc, const NativeEffectsState_t &state, uint32_t uWhat )
			{
				return record_menu_effects( cmdBuffer.get(), pSrc, state, uWhat );
			};
			in.ulCommitId = pCallerFrameInfo->ulBaseCommitID;
			in.ulCommitNs = pCallerFrameInfo->ulBaseCommitNs;
			in.bSubstituted = bFgSubstituted;
			in.bMade = bFgSubstituted && fghost::ShowsMadeFrame();
		}
		gamescope::overlay::LiveView_Record( cmdBuffer.get(), in );
		paint_mark( cmdBuffer.get(), delayprofile::Mark::Menu );
		ulPsMenuCpu += get_time_in_nanos() - ulFrom;
	}
	else if ( !partial && !pOutputOverride && g_output.effectsMenuOutput )
		g_output.effectsMenuOutput = nullptr;

	const gamescope::Rc<CVulkanTexture> pProcessed = frameInfo->layers.get( 0 ).tex;   // for the play passes below

	// THE ZOOM (2026-09-14, FrameInfo_t::Zoom_t, superdoc/features/zoom.md).
	// After the effects pre-pass, so the picture inside it is the graded
	// one, and before the scaling passes, so it is never upscaled: one
	// dispatch samples layer 0 bilinearly around its centre at
	// scale/magnification source texels per output pixel, masks the shape,
	// draws the 1 px black ring, and the result goes in as LAYER 1 of this
	// call's private copy -- above the game, beneath every overlay
	// paint_all() pushed. Encoded in, encoded out, exactly as the effects
	// pass: slot 0 on the raw view, written through the UNORM view, and the
	// layer carries layer 0's own colorspace so the composite decodes it the
	// same way. Skipped, with a rate-limited line, when the layer budget is
	// full; the frame then draws without it rather than without something
	// else. YCbCr and HDR bases are skipped too, as the effects pass skips
	// them -- the sampler would not give encoded RGB back.
	const bool bPlacedZoom = frameInfo->zoom.bActive && frameInfo->zoom.bPlaced;
	int nPlacedFailure = 1; // 0 once the projection is built (placed requests only)
	if ( frameInfo->zoom.bActive && frameInfo->layers.count() > 0 && frameInfo->layers.get( 0 ).tex )
	{
		const FrameInfo_t::Layer_t &base = frameInfo->layers.get( 0 );
		const bool bSdr = !ColorspaceIsHDR( base.colorspace )
			&& base.colorspace != GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU;
		if ( bSdr && !base.isYcbcr() && base.scale.x > 0.0f && base.scale.y > 0.0f )
		{
			const float flOnScreenW = (float)base.tex->width() / base.scale.x;
			const float flOnScreenH = (float)base.tex->height() / base.scale.y;
			const uint32_t uW = std::clamp( (uint32_t)lroundf( bPlacedZoom ? frameInfo->zoom.flPlaceW : frameInfo->zoom.flWidth * flOnScreenW ), 4u, currentOutputWidth );
			const uint32_t uH = std::clamp( (uint32_t)lroundf( bPlacedZoom ? frameInfo->zoom.flPlaceH : frameInfo->zoom.flHeight * flOnScreenH ), 4u, currentOutputHeight );
			const float flFactor = std::max( frameInfo->zoom.flFactor, 1.0f );

			// The projection is placed at WHOLE pixels (the composite then
			// copies it texel for texel), so the fetch has to be centred on
			// where it actually lands rather than on the base's exact
			// middle. The two disagree by up to half a pixel, and at
			// magnification 1.0 that half pixel makes every interior texel
			// the average of two neighbours instead of the texel itself --
			// exact only when (base - projection) happens to be even per
			// axis. Deriving the centre from the floored origin makes the
			// 1.0x identity unconditional; above 1.0 it moves the view by
			// at most half a source texel, which is not visible.
			const float flCenterX = -base.offset.x + flOnScreenW * 0.5f;
			const float flCenterY = -base.offset.y + flOnScreenH * 0.5f;
			const float flDstX = bPlacedZoom ? std::floor( frameInfo->zoom.flPlaceX ) : std::floor( flCenterX - (float)uW * 0.5f );
			const float flDstY = bPlacedZoom ? std::floor( frameInfo->zoom.flPlaceY ) : std::floor( flCenterY - (float)uH * 0.5f );

			if ( frameInfo->layers.count() >= k_nMaxLayers )
			{
				nPlacedFailure = 2;
				static uint32_t s_nDropped = 0;
				if ( ( ++s_nDropped % 600 ) == 1 )
					vk_log.warnf( "zoom layer dropped: layer budget full (%d/%d), %u drop(s) so far",
						frameInfo->layers.count(), k_nMaxLayers, s_nDropped );
			}
			else if ( update_zoom_image( uW, uH ) )
			{
				nPlacedFailure = 0;
				// A placed request names its own source part: the centre as a fraction of the base
				// texture and the part's height as a fraction of the texture's height (the same on
				// both axes, so the part is square in source texels). No outline ring.
				const float flSrcCx = bPlacedZoom ? frameInfo->zoom.flSrcCenterX * (float)base.tex->width()
					: ( flDstX + (float)uW * 0.5f + base.offset.x ) * base.scale.x;
				const float flSrcCy = bPlacedZoom ? frameInfo->zoom.flSrcCenterY * (float)base.tex->height()
					: ( flDstY + (float)uH * 0.5f + base.offset.y ) * base.scale.y;
				const float flSrcPerDstX = bPlacedZoom ? frameInfo->zoom.flSrcHeightFrac * (float)base.tex->height() / (float)uH
					: base.scale.x / flFactor;
				const float flSrcPerDstY = bPlacedZoom ? flSrcPerDstX : base.scale.y / flFactor;
				cmdBuffer->uploadConstants<ZoomPushData_t>(
					flSrcCx, flSrcCy,
					flSrcPerDstX, flSrcPerDstY,
					uW, uH, bPlacedZoom ? false : frameInfo->zoom.bCircle, bPlacedZoom ? 0u : 1u,
					// Already ramped to 0 through the fade's phase 1 by
					// Zoom_FillRequest() (Zoom_SharpenRamp, Zoom.h) -- see
					// zoom.md's fade-identity invariant this preserves.
					frameInfo->zoom.flSharpen );
				cmdBuffer->bindPipeline( g_device.pipeline( SHADER_TYPE_ZOOM ) );
				cmdBuffer->bindTexture( 0, base.tex );
				cmdBuffer->setTextureSrgb( 0, true );
				cmdBuffer->setSamplerUnnormalized( 0, false );
				cmdBuffer->setSamplerNearest( 0, false );
				cmdBuffer->bindTarget( g_output.zoomOutput );
				cmdBuffer->dispatch( div_roundup( uW, 8 ), div_roundup( uH, 8 ) );
				paint_mark( cmdBuffer.get(), delayprofile::Stage::Zoom );

				if ( frameInfo != &effectsFrameInfo )
				{
					effectsFrameInfo = *pCallerFrameInfo;
					frameInfo = &effectsFrameInfo;
				}
				effectsFrameInfo.layers.push();
				for ( int i = effectsFrameInfo.layers.count() - 1; i > 1; i-- )
					effectsFrameInfo.layers.get( i ) = effectsFrameInfo.layers.get( i - 1 );

				FrameInfo_t::Layer_t &z = effectsFrameInfo.layers.get( 1 );
				z = FrameInfo_t::Layer_t{};
				z.tex = g_output.zoomOutput;
				z.zpos = effectsFrameInfo.layers.get( 0 ).zpos;
				// Placed at exactly the whole-pixel origin the fetch above
				// was centred on, so the composite copies it texel for texel.
				z.offset = { -flDstX, -flDstY };
				z.scale = { 1.0f, 1.0f };
				z.opacity = std::clamp( frameInfo->zoom.flAlpha, 0.0f, 1.0f );
				z.filter = GamescopeUpscaleFilter::LINEAR;
				z.blackBorder = false;
				z.applyColorMgmt = effectsFrameInfo.layers.get( 0 ).applyColorMgmt;
				z.eAlphaBlendingMode = ALPHA_BLENDING_MODE_PREMULTIPLIED;
				z.colorspace = effectsFrameInfo.layers.get( 0 ).colorspace;
			}
		}
	}

	if ( bPlacedZoom )
	{
		// Tell the HUD whether the live half exists; when that changes it must repaint to switch layout.
		if ( g_nPlacedZoomFailure.exchange( nPlacedFailure, std::memory_order_relaxed ) != nPlacedFailure )
			force_repaint();
	}

	// With the menu in the picture its last passes are not the ones play has: those are timed below.
	const delayprofile::Mark eScaled = pPlay ? delayprofile::Mark::Menu : delayprofile::At( delayprofile::Stage::Upscale );
	const delayprofile::Mark eFinal = pPlay ? delayprofile::Mark::Menu : delayprofile::At( delayprofile::Stage::Output );

	bool bEasu = true;
	if ( filter_shrinks( *frameInfo ) )
	{
		if ( frameInfo != &effectsFrameInfo )
		{
			effectsFrameInfo = *pCallerFrameInfo;
			frameInfo = &effectsFrameInfo;
		}
		bEasu = record_downscale( cmdBuffer.get(), effectsFrameInfo );
		paint_mark( cmdBuffer.get(), eScaled );
	}
	if ( frameInfo->useFSRLayer0 || frameInfo->useNISLayer0 )
	{
		if ( frameInfo->useNISLayer0 || bEasu )
			update_tmp_images( frameInfo->layers.get( 0 ).integerWidth(), frameInfo->layers.get( 0 ).integerHeight() );
		record_filtered( cmdBuffer.get(), *frameInfo, outputTF, uOutputRotation, bEasu, g_output.tmpOutput, compositeImage, eScaled, eFinal );
	}

	// Under FSR and NIS a blur comes only around a window (FrameInfo_t::blurWindow): over what they drew.
	const bool bFiltered = frameInfo->useFSRLayer0 || frameInfo->useNISLayer0;
	static bool s_bBlurImages = false;
	if ( frameInfo->blurLayer0 && ( !bFiltered || frameInfo->blurWindow.flAmount >= 1.0f ) )
	{
		s_bBlurImages = true;
		// A wide blur works on a quarter of the width and height (blur.h, wide_blur()).
		const bool bWide = frameInfo->blurRadius > (int)kMaxBlurRadius
			&& update_effects_scratch_pair( g_output.blurA, g_output.blurB,
				std::max( currentOutputWidth & ~3u, 4u ), std::max( currentOutputHeight & ~3u, 4u ), 4, "wide blur" );   // whole blocks of 4 x 4 only: no black edge
		if ( !bWide )
			update_tmp_images(currentOutputWidth, currentOutputHeight);
		const gamescope::Rc<CVulkanTexture> pBlurred = bWide ? g_output.blurA : g_output.tmpOutput;

		ShaderType type = SHADER_TYPE_BLUR_FIRST_PASS;

		uint32_t blur_layer_count = 1;
		// Also blur the override on top if we have one.
		if (frameInfo->layers.count() >= 2 && frameInfo->layers.get( 1 ).zpos == g_zposOverride)
			blur_layer_count++;

		cmdBuffer->bindPipeline(g_device.pipeline(type, blur_layer_count, frameInfo->ycbcrMask() & 0x3u, 0, blur_colorspace_mask( frameInfo, blur_layer_count ), outputTF ));
		cmdBuffer->bindTarget(pBlurred);
		for (uint32_t i = 0; i < blur_layer_count; i++)
		{
			cmdBuffer->bindTexture(i, frameInfo->layers.get( i ).tex);
			cmdBuffer->setTextureSrgb(i, false);
			cmdBuffer->setSamplerUnnormalized(i, true);
			cmdBuffer->setSamplerNearest(i, false);
		}
		BlitPushData_t constants( frameInfo, uOutputRotation );
		constants.u_blurAround = bFiltered ? 1 : 0;
		if ( !bWide )
			constants.blurRadius = std::min( constants.blurRadius, kMaxBlurRadius * 2 - 1 );
		cmdBuffer->uploadConstants<BlitPushData_t>( constants );

		int pixelsPerGroup = 8;

		const int nFirst = pixelsPerGroup * ( bWide ? 4 : 1 );
		cmdBuffer->dispatch(div_roundup(currentOutputWidth, nFirst), div_roundup(currentOutputHeight, nFirst));

		bool useSrgbView = frameInfo->layers.get( 0 ).colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR;

		const auto BindBlurred = [&]( const gamescope::Rc<CVulkanTexture> &pTex )
		{
			cmdBuffer->bindTexture(VKR_BLUR_EXTRA_SLOT, pTex);
			cmdBuffer->setTextureSrgb(VKR_BLUR_EXTRA_SLOT, !useSrgbView); // Inverted because it chooses whether to view as linear (sRGB view) or sRGB (raw view). It's horrible. I need to change it.
			cmdBuffer->setSamplerUnnormalized(VKR_BLUR_EXTRA_SLOT, true);
			cmdBuffer->setSamplerNearest(VKR_BLUR_EXTRA_SLOT, false);
		};
		// Along x into the other one, along y back.
		for ( uint32_t uPass = 1; bWide && uPass <= 2; uPass++ )
		{
			cmdBuffer->bindPipeline( g_device.pipeline( SHADER_TYPE_BLUR_SMALL, 1, 0, uPass, blur_colorspace_mask( frameInfo, 1 ), outputTF ) );
			BindBlurred( uPass == 1 ? g_output.blurA : g_output.blurB );
			cmdBuffer->bindTarget( uPass == 1 ? g_output.blurB : g_output.blurA );
			cmdBuffer->dispatch( div_roundup( g_output.blurA->width(), pixelsPerGroup ), div_roundup( g_output.blurA->height(), pixelsPerGroup ) );
		}

		type = frameInfo->blurLayer0 == BLUR_MODE_COND ? SHADER_TYPE_BLUR_COND : SHADER_TYPE_BLUR;
		cmdBuffer->bindPipeline(g_device.pipeline(type, frameInfo->layers.count(), frameInfo->ycbcrMask(), blur_layer_count, frameInfo->colorspaceMask(), outputTF ));
		bind_all_layers(cmdBuffer.get(), frameInfo);
		cmdBuffer->bindTarget(compositeImage);
		BindBlurred( pBlurred );

		cmdBuffer->dispatch(div_roundup(currentOutputWidth, pixelsPerGroup), div_roundup(currentOutputHeight, pixelsPerGroup));
		paint_mark( cmdBuffer.get(), eFinal );
	}
	else if ( !bFiltered )
	{
		if ( s_bBlurImages && !partial && !pOutputOverride )
		{
			// The blur is over: full-size images that nothing else may need for hours.
			s_bBlurImages = false;
			g_output.blurA = g_output.blurB = g_output.tmpOutput = nullptr;
		}
		record_blend( cmdBuffer.get(), *frameInfo, outputTF, uOutputRotation, compositeImage );
		paint_mark( cmdBuffer.get(), eFinal );
	}

	if ( pPlay && bPaintSplit )
	{
		const uint64_t ulFrom = get_time_in_nanos();
		if ( pCallerFrameInfo->bPlayDrawn )
			record_play_passes( cmdBuffer.get(), *pPlay, pProcessed, outputTF, uOutputRotation, ulFrom );
		ulPsMenuCpu += get_time_in_nanos() - ulFrom;
	}
	else if ( bPsShown && g_output.playOutput )
		g_output.playScaled = g_output.playOutput = nullptr;

	if ( pPipewireTexture != nullptr )
	{

		if (compositeImage->format() == pPipewireTexture->format() &&
			compositeImage->width() == pPipewireTexture->width() &&
		    compositeImage->height() == pPipewireTexture->height()) {
			cmdBuffer->copyImage(compositeImage, pPipewireTexture);
		} else {
			const bool ycbcr = pPipewireTexture->isYcbcr();

			float scale = (float)compositeImage->width() / pPipewireTexture->width();
			if ( ycbcr )
			{
				CaptureConvertBlitData_t constants( scale, colorspace_to_conversion_from_srgb_matrix( pPipewireTexture->streamColorspace() ) );
				constants.halfExtent[0] = pPipewireTexture->width() / 2.0f;
				constants.halfExtent[1] = pPipewireTexture->height() / 2.0f;
				cmdBuffer->uploadConstants<CaptureConvertBlitData_t>(constants);
			}
			else
			{
				BlitPushData_t constants( scale );
				cmdBuffer->uploadConstants<BlitPushData_t>(constants);
			}

			for (uint32_t i = 0; i < EOTF_Count; i++)
				cmdBuffer->bindColorMgmtLuts(i, nullptr, nullptr);

			cmdBuffer->bindPipeline(g_device.pipeline( ycbcr ? SHADER_TYPE_RGB_TO_NV12 : SHADER_TYPE_BLIT, 1, 0, 0, GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB, EOTF_Count ));
			cmdBuffer->bindTexture(0, compositeImage);
			cmdBuffer->setTextureSrgb(0, true);
			cmdBuffer->setSamplerNearest(0, false);
			cmdBuffer->setSamplerUnnormalized(0, true);
			for (uint32_t i = 1; i < VKR_SAMPLER_SLOTS; i++)
			{
				cmdBuffer->bindTexture(i, nullptr);
			}
			cmdBuffer->bindTarget(pPipewireTexture);

			const int pixelsPerGroup = 8;

			// For ycbcr, we operate on 2 pixels at a time, so use the half-extent.
			const int dispatchSize = ycbcr ? pixelsPerGroup * 2 : pixelsPerGroup;

			cmdBuffer->dispatch(div_roundup(pPipewireTexture->width(), dispatchSize), div_roundup(pPipewireTexture->height(), dispatchSize));
		}
		paint_mark( cmdBuffer.get(), delayprofile::Stage::Capture );
	}

	s_psComposite = VK_NULL_HANDLE;
	const uint64_t ulPsSubmit = bPaintSplit ? get_time_in_nanos() : 0;
	uint64_t sequence = g_device.submit(std::move(cmdBuffer));
	if ( bPaintSplit )
	{
		PaintSplitSlot_t &S = s_psSlot[ s_psCur ];
		S.ulSeq = sequence;
		S.ulSubmit = ulPsSubmit;
		if ( !S.ulFirstSubmit )
			S.ulFirstSubmit = ulPsSubmit;
		S.bDelay = bPsDelay;
		S.gpu.ulRecord = ulPsRecord;
		S.gpu.flReShade = flPsReShade;
		S.gpu.flMenuCpu = double( ulPsMenuCpu ) / 1e6;
		S.ulMenuDraw = pPlay ? gamescope::SettingsOverlay_LastDraw() : 0;
		s_psLast = std::exchange( s_psCur, -1 );
	}

	effects_ab_log_flush( sequence, abLogState, flAbLogDt, uAbLogWidth, uAbLogHeight );
	effects_preview_flush( sequence );

	// Issue #22: the read-done points recorded by *_WaitForRender() above are
	// only reachable now that this submission is on the queue. Promoting them
	// here (and only here) is what lets the overlays' next general-queue
	// render safely wait on them without any chance of waiting on a signal
	// that will never come.
	gamescope::SettingsOverlay_CommitReads();
	gamescope::FpsDisplay_CommitReads();
	gamescope::Notifications::CommitReads();

	if ( !GetBackend()->UsesVulkanSwapchain() && pOutputOverride == nullptr && increment )
	{
		g_output.nOutImage = ( g_output.nOutImage + 1 ) % uint32_t( g_output.outputImages.size() );
	}

	return sequence;
}

// requests-2026-09-05 item 6, second pass ("chase the residual first-toast
// cost"). compileAllPipelines() precompiles every (layer count, ycbcr, blur)
// combination on a background thread, but its PipelineInfo_t keys are built
// with the trailing members defaulted: colorspaceMask = 0, outputEOTF = 0
// (EOTF_Gamma22), itmEnable = false. A real composite keys on
// frameInfo->colorspaceMask(), and any sRGB layer (GAMESCOPE_APP_TEXTURE_
// COLORSPACE_SRGB == 1) makes that mask non-zero -- so with a game on screen
// the precompiled set is never hit, and every new (layer count, colorspace)
// combination compiles synchronously in pipeline(), on the render thread, on
// the first frame that needs it. For the overlay that frame is the first toast
// (or the first Shell open) mid-game: a shader compile of the fully-unrolled
// blit shader, tens of milliseconds on a slow CPU, and invisible to
// Notifications.cpp's cv_notifications_time_render because it happens in the
// composite after AddLayer() returns.
//
// This pays it at launch instead: for the frame the launch block sees (the game
// layers, plus the HUD if it is already on), push nExtraLayers sRGB layers one
// at a time onto a COPY and ask pipeline() for the key the final pass would
// use each time. Synchronous on purpose -- it is launch time, the user asked
// for launch-time cost over mid-game cost, and when the startup announcement
// is enabled the +1 key was already being compiled synchronously on this very
// frame by the announcement's own composite; this just adds the next one(s).
// Only the fields the key reads need to be right on the pushed layer:
// colorspace (sRGB, what all three overlays push) and isYcbcr() (false for a
// null tex, so a texture is not needed).
//
// Mirrors vulkan_composite()'s final-pass selection: RCAS under FSR (layer 0's
// ycbcr bit cleared -- it samples the EASU output), BLIT otherwise (NIS also
// ends in BLIT with layer 0 swapped for the RGBA tmpOutput, hence the same
// cleared bit), and the BLUR/BLUR_COND pair when blurLayer0 is set at launch
// (the Steam-overlay blur on a Deck).
void vulkan_warm_overlay_composite_pipelines( const struct FrameInfo_t *pFrameInfo, uint32_t nExtraLayers )
{
	if ( pFrameInfo == nullptr || pFrameInfo->layers.count() == 0 )
		return;

	FrameInfo_t warm = *pFrameInfo;

	EOTF outputTF = warm.outputEncodingEOTF;
	if ( !warm.applyOutputColorMgmt )
		outputTF = EOTF_Count; // same rule as vulkan_composite()

	// Opening the menu blurs the game: its passes, for every number of layers that can lie on it (the HUD
	// is not among them while the menu is open). In the background: nothing needs them for a while yet.
	std::vector<PipelineInfo_t> later;
	if ( !warm.blurLayer0 )
		later = blur_first_keys( &warm, outputTF );
	const auto BlurLater = [ & ]
	{
		if ( !warm.blurLayer0 )
			later.push_back( { SHADER_TYPE_BLUR, (uint32_t)warm.layers.count(), warm.ycbcrMask(), 1, 0, warm.colorspaceMask(), outputTF, false } );
	};
	if ( warm.layers.count() > 1 )
		BlurLater();

	for ( uint32_t i = 0; i < nExtraLayers; i++ )
	{
		FrameInfo_t::Layer_t *layer = warm.layers.push();
		if ( layer == nullptr )
			break; // k_nMaxLayers: nothing could push a layer here later either

		*layer = {};
		layer->zpos = g_zposOverlay;
		layer->scale = { 1.0f, 1.0f };
		layer->opacity = 1.0f;
		layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
		layer->eAlphaBlendingMode = ALPHA_BLENDING_MODE_COVERAGE;

		BlurLater();
		const uint32_t uLayerCount = warm.layers.count();
		const uint32_t uColorspaceMask = warm.colorspaceMask();
		uint32_t uYcbcrMask = warm.ycbcrMask();

		if ( warm.useFSRLayer0 )
		{
			g_device.pipeline( SHADER_TYPE_RCAS, uLayerCount, uYcbcrMask & ~1u, 0u, uColorspaceMask, outputTF );
		}
		else if ( warm.blurLayer0 )
		{
			uint32_t blur_layer_count = 1;
			if ( warm.layers.count() >= 2 && warm.layers.get( 1 ).zpos == g_zposOverride )
				blur_layer_count++;
			const ShaderType type = warm.blurLayer0 == BLUR_MODE_COND ? SHADER_TYPE_BLUR_COND : SHADER_TYPE_BLUR;
			g_device.pipeline( type, uLayerCount, uYcbcrMask, blur_layer_count, uColorspaceMask, outputTF );
		}
		else
		{
			if ( warm.useNISLayer0 )
				uYcbcrMask &= ~1u;
			g_device.pipeline( SHADER_TYPE_BLIT, uLayerCount, uYcbcrMask, 0u, uColorspaceMask, outputTF );
		}
	}
	g_device.compileLater( std::move( later ) );
}

bool vulkan_blur_ready( const FrameInfo_t *pFrameInfo )
{
	const EOTF outputTF = pFrameInfo->applyOutputColorMgmt ? pFrameInfo->outputEncodingEOTF : EOTF_Count;   // same rule as vulkan_composite()
	std::vector<PipelineInfo_t> keys = blur_first_keys( pFrameInfo, outputTF );
	const uint32_t uLayers = pFrameInfo->layers.count(), uBlurred = keys.front().layerCount;
	const auto Last = [ & ]( const FrameInfo_t &f ) { return PipelineInfo_t{ SHADER_TYPE_BLUR, (uint32_t)f.layers.count(), f.ycbcrMask(), uBlurred, 0, f.colorspaceMask(), outputTF, false }; };
	keys.push_back( Last( *pFrameInfo ) );
	if ( g_device.compiled( keys ) )
		return true;
	if ( g_device.compilesLater() )
		return false;
	// A cursor or a message may come on top meanwhile.
	FrameInfo_t more = *pFrameInfo;
	for ( uint32_t i = 0; i < 2 && uLayers + i < (uint32_t)k_nMaxLayers; i++ )
	{
		FrameInfo_t::Layer_t *pLayer = more.layers.push();
		if ( !pLayer )
			break;
		*pLayer = {};
		pLayer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
		keys.push_back( Last( more ) );
	}
	g_device.compileLater( std::move( keys ) );
	return false;
}

void vulkan_wait( uint64_t ulSeqNo, bool bReset )
{
	g_device.wait( ulSeqNo, bReset );
	const uint64_t ulPsNow = get_time_in_nanos();
	for ( PaintSplitSlot_t &S : s_psSlot )
		if ( S.bBusy && S.ulSeq == ulSeqNo && !S.ulDone )
			S.ulDone = ulPsNow;   // diagnostic paint split: "GPU finished" as the CPU sees it
	return;
}

bool vulkan_has_drm_props()
{
	for (const auto& ext : g_device.supportedExtensions()) {
		if ( strcmp(ext.extensionName, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME) == 0 )
			return true;
	}

	return false;
}

bool vulkan_has_drm_modifiers_for_features(VkFormat format, VkFormatFeatureFlags features)
{
	if ( !g_device.supportsModifiers() )
		return false;

	VkDrmFormatModifierPropertiesListEXT modifierPropList = {
		.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
	};
	VkFormatProperties2 formatProps = {
		.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
		.pNext = &modifierPropList,
	};

	g_device.vk.GetPhysicalDeviceFormatProperties2( g_device.physDev(), format, &formatProps );

	if ( modifierPropList.drmFormatModifierCount == 0 )
		return false;

	std::vector<VkDrmFormatModifierPropertiesEXT> modifierProps(modifierPropList.drmFormatModifierCount);
	modifierPropList.pDrmFormatModifierProperties = modifierProps.data();
	g_device.vk.GetPhysicalDeviceFormatProperties2( g_device.physDev(), format, &formatProps );

	for ( size_t j = 0; j < modifierProps.size(); j++ ) {
		if ( ( modifierProps[j].drmFormatModifierTilingFeatures & features ) == features )
			return true;
	}

	return false;
}

// Points g_output.nOutImage at an output image nobody else holds, so the next
// vulkan_composite() never draws into a picture still on screen. Returns false
// (nOutImage untouched) when all of them are held.
//
// Only for a backend that hands its output images to a host compositor (nested
// Wayland): the host keeps an image from the commit that attaches it until its
// wl_buffer.release, which IsInUse() sees as the backend Fb's acquisition
// count. The plain (n + 1) % 3 ring assumed the host lets go of an image within
// two frames. GNOME/Mutter showing a fullscreen window held all three at once,
// including the ring's next pick (measured on a 9070 XT, 165 Hz), so the next
// composite overwrote a buffer the host was still reading. Picking a free image keeps
// vulkan_get_last_output_image()'s "+2" meaning "the image just drawn", because
// vulkan_composite() advances from the index chosen here.
bool vulkan_select_free_output_image()
{
	const uint32_t uCount = uint32_t( g_output.outputImages.size() );
	for ( uint32_t i = 0; i < uCount; i++ )
	{
		const uint32_t n = ( g_output.nOutImage + i ) % uCount;
		if ( g_output.outputImages[ n ] && !g_output.outputImages[ n ]->IsInUse() )
		{
			g_output.nOutImage = n;
			return true;
		}
	}
	return false;
}

gamescope::Rc<CVulkanTexture> vulkan_get_last_output_image( bool partial, bool defer )
{
	// Get previous image ( -1 )
	// 1 2 3
	//   |
	// |
	const uint32_t uCount = uint32_t( g_output.outputImages.size() );
	uint32_t nRegularImage = ( g_output.nOutImage + uCount - 1 ) % uCount;

	// Get previous previous image ( -2 )
	// 1 2 3
	//   |
	//     |
	uint32_t nDeferredImage = ( g_output.nOutImage + uCount - 2 ) % uCount;

	uint32_t nOutImage = defer ? nDeferredImage : nRegularImage;

	if ( partial )
	{

		//vk_log.infof( "Partial overlay frame: %d", nDeferredImage );
		return g_output.outputImagesPartialOverlay[ nOutImage ];
	}


	return g_output.outputImages[ nOutImage ];
}

bool vulkan_primary_dev_id(dev_t *id)
{
	*id = g_device.primaryDevId();
	return g_device.hasDrmPrimaryDevId();
}

bool vulkan_supports_modifiers(void)
{
	return g_device.supportsModifiers();
}

static void texture_destroy( struct wlr_texture *wlr_texture )
{
	VulkanWlrTexture_t *tex = (VulkanWlrTexture_t *)wlr_texture;
	wlr_buffer_unlock( tex->buf );
	delete tex;
}

static const struct wlr_texture_impl texture_impl = {
	.destroy = texture_destroy,
};

static const struct wlr_drm_format_set *renderer_get_texture_formats( struct wlr_renderer *wlr_renderer, uint32_t buffer_caps )
{
	if (buffer_caps & WLR_BUFFER_CAP_DMABUF)
	{
		return &sampledDRMFormats;
	}
	else if (buffer_caps & WLR_BUFFER_CAP_DATA_PTR)
	{
		return &sampledShmFormats;
	}
	else
	{
		return nullptr;
	}
}

static int renderer_get_drm_fd( struct wlr_renderer *wlr_renderer )
{
	return g_device.drmRenderFd();
}

static struct wlr_texture *renderer_texture_from_buffer( struct wlr_renderer *wlr_renderer, struct wlr_buffer *buf )
{
	VulkanWlrTexture_t *tex = new VulkanWlrTexture_t();
	wlr_texture_init( &tex->base, wlr_renderer, &texture_impl, buf->width, buf->height );
	tex->buf = wlr_buffer_lock( buf );
	// TODO: check format/modifier
	// TODO: if DMA-BUF, try importing it into Vulkan
	return &tex->base;
}

static struct wlr_render_pass *renderer_begin_buffer_pass( struct wlr_renderer *renderer, struct wlr_buffer *buffer, const struct wlr_buffer_pass_options *options )
{
	abort(); // unreachable
}

static const struct wlr_renderer_impl renderer_impl = {
	.get_texture_formats = renderer_get_texture_formats,
	.get_drm_fd = renderer_get_drm_fd,
	.texture_from_buffer = renderer_texture_from_buffer,
	.begin_buffer_pass = renderer_begin_buffer_pass,
};

struct wlr_renderer *vulkan_renderer_create( void )
{
	VulkanRenderer_t *renderer = new VulkanRenderer_t();
	wlr_renderer_init(&renderer->base, &renderer_impl, WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_DATA_PTR);
	return &renderer->base;
}

gamescope::OwningRc<CVulkanTexture> vulkan_create_texture_from_wlr_buffer( struct wlr_buffer *buf, gamescope::OwningRc<gamescope::IBackendFb> pBackendFb )
{

	struct wlr_dmabuf_attributes dmabuf = {0};
	if ( wlr_buffer_get_dmabuf( buf, &dmabuf ) )
	{
		return vulkan_create_texture_from_dmabuf( &dmabuf, pBackendFb );
	}

	VkResult result;

	void *src;
	uint32_t drmFormat;
	size_t stride;
	if ( !wlr_buffer_begin_data_ptr_access( buf, WLR_BUFFER_DATA_PTR_ACCESS_READ, &src, &drmFormat, &stride ) )
	{
		return nullptr;
	}

	uint32_t width = buf->width;
	uint32_t height = buf->height;

	VkBufferCreateInfo bufferCreateInfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = stride * height,
		.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
	};
	VkBuffer buffer;
	result = g_device.vk.CreateBuffer( g_device.device(), &bufferCreateInfo, nullptr, &buffer );
	if ( result != VK_SUCCESS )
	{
		wlr_buffer_end_data_ptr_access( buf );
		return nullptr;
	}

	VkMemoryRequirements memRequirements;
	g_device.vk.GetBufferMemoryRequirements(g_device.device(), buffer, &memRequirements);

	uint32_t memTypeIndex =  g_device.findMemoryType(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, memRequirements.memoryTypeBits );
	if ( memTypeIndex == ~0u )
	{
		wlr_buffer_end_data_ptr_access( buf );
		return nullptr;
	}

	VkMemoryAllocateInfo allocInfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = memRequirements.size,
		.memoryTypeIndex = memTypeIndex,
	};

	VkDeviceMemory bufferMemory;
	result = g_device.vk.AllocateMemory( g_device.device(), &allocInfo, nullptr, &bufferMemory);
	if ( result != VK_SUCCESS )
	{
		wlr_buffer_end_data_ptr_access( buf );
		return nullptr;
	}

	result = g_device.vk.BindBufferMemory( g_device.device(), buffer, bufferMemory, 0 );
	if ( result != VK_SUCCESS )
	{
		wlr_buffer_end_data_ptr_access( buf );
		return nullptr;
	}

	void *dst;
	result = g_device.vk.MapMemory( g_device.device(), bufferMemory, 0, VK_WHOLE_SIZE, 0, &dst );
	if ( result != VK_SUCCESS )
	{
		wlr_buffer_end_data_ptr_access( buf );
		return nullptr;
	}

	memcpy( dst, src, stride * height );

	g_device.vk.UnmapMemory( g_device.device(), bufferMemory );

	wlr_buffer_end_data_ptr_access( buf );

	gamescope::OwningRc<CVulkanTexture> pTex = new CVulkanTexture();
	CVulkanTexture::createFlags texCreateFlags;
	texCreateFlags.bSampled = true;
	texCreateFlags.bTransferDst = true;
	texCreateFlags.bFlippable = true;
	if ( pTex->BInit( width, height, 1u, drmFormat, texCreateFlags, nullptr, 0, 0, nullptr, pBackendFb ) == false )
		return nullptr;

	auto cmdBuffer = g_device.commandBuffer();

	cmdBuffer->copyBufferToImage( buffer, 0, stride / DRMFormatGetBPP(drmFormat), pTex);
	// TODO: Sync this copyBufferToImage

	uint64_t sequence = g_device.submit(std::move(cmdBuffer));

	g_device.wait(sequence);

	g_device.vk.DestroyBuffer(g_device.device(), buffer, nullptr);
	g_device.vk.FreeMemory(g_device.device(), bufferMemory, nullptr);

	return pTex;
}

// superdoc/planning/requests-2026-09-05-round2.md item 2: prints the layer
// budget stats LayerStack_t::push() has been keeping since startup, so
// "has this ever been full" is one command away instead of only visible as
// a missing HUD/notification/etc with no clue why.
static gamescope::ConCommand cc_layer_budget_stats(
	"layer_budget_stats",
	"Print the layer-budget stats LayerStack_t::push() has tracked since startup: how many "
	"pushes were dropped for hitting k_nMaxLayers, and the highest layer count any frame has "
	"reached.",
	[]( std::span<std::string_view> args )
	{
		console_log.infof( "layer_budget_stats: %lu drop(s), high-water mark %d / %d layers",
		                    (unsigned long)g_nLayerPushDrops.load( std::memory_order_relaxed ),
		                    g_nLayerPushMaxCount.load( std::memory_order_relaxed ),
		                    k_nMaxLayers );
	} );
