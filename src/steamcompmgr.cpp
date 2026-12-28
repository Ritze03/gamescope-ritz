/*
 * Based on xcompmgr by Keith Packard et al.
 * http://cgit.freedesktop.org/xorg/app/xcompmgr/
 * Original xcompmgr legal notices follow:
 *
 * Copyright © 2003 Keith Packard
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that
 * copyright notice and this permission notice appear in supporting
 * documentation, and that the name of Keith Packard not be used in
 * advertising or publicity pertaining to distribution of the software without
 * specific, written prior permission.  Keith Packard makes no
 * representations about the suitability of this software for any purpose.  It
 * is provided "as is" without express or implied warranty.
 *
 * KEITH PACKARD DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL KEITH PACKARD BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */


/* Modified by Matthew Hawn. I don't know what to say here so follow what it
 *   says above. Not that I can really do anything about it
 */

#include "DelayMenu.h"
#include "backend.h"
#include "ForceGrab.h"
#include "Clipboard/ClipboardSync.h"
#include "gamescope_shared.h"
#include "xwayland_ctx.hpp"
#include <X11/X.h>
#include <X11/Xlib.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/extensions/xfixeswire.h>
#include <X11/extensions/XInput2.h>
#include <cstdint>
#include <memory>
#include <thread>
#include <condition_variable>
#include <mutex>
#include <atomic>
#include <vector>
#include <algorithm>
#include <array>
#include <iostream>
#include <fstream>
#include <string>
#include <queue>
#include <filesystem>
#include <variant>
#include <unordered_set>

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/poll.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/types.h>
#if defined(__linux__)
#include <sys/prctl.h>
#elif defined(__DragonFly__) || defined(__FreeBSD__)
#include <sys/procctl.h>
#endif
#include <sys/socket.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>
#include <spawn.h>
#include <signal.h>
#include <linux/input-event-codes.h>
#include <X11/Xmu/CurUtil.h>
#include "waitable.h"
#include <inttypes.h>

#include "main.hpp"
#include "wlserver.hpp"
#include "LaunchOptions.h"
#include "PointerMapping.h"
#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"
#include "UpscaleFilterGate.h"
#include "LimiterPace.h"
#include "AutoVsync.h"
#include "ArrivalPaint.h"
#include "vblankmanager.hpp"
#include "log.hpp"
#include "Utils/Defer.h"
#include "win32_styles.h"
#include "edid.h"
#include "hdmi.h"
#include "convar.h"
#include "Script/Script.h"
#include "refresh_rate.h"
#include "commit.h"
#include "reshade_effect_manager.hpp"
#include "Overlay/OverlaySurface.h"
#include "SettingsOverlay.h"
#include "Overlay/ForceQuit.h"
#include "Overlay/LoadedEvent.h"
#include "Overlay/CursorArt.h"
#include "Overlay/PanelCursor.h"
#include "Overlay/FpsDisplay.h"
#include "Overlay/Crosshair.h"
#include "Overlay/LiveViewRecord.h"
#include "Overlay/Zoom.h"
#include "Overlay/PanelDisplay.h"
#include "Overlay/NullBinds.h"
#include "Overlay/TrueSens.h"
#include "Overlay/Notifications.h"
#include "Overlay/Pictures.h"
#include "Overlay/SteamOverlay.h"
#include "FrameGen/AtRefreshExtra.h"
#include "FrameGen/FrameGenCapture.h"
#include "FrameGen/FrameGenHost.h"
#include "FrameGen/FrameGenV3.h"
#include "FrameGen/HeadStart.h"
#include "FrameGen/HostShown.h"
#include "FrameGen/MouseEvents.h"
#include "FrameGen/MouseWarp.h"
#include "FrameGen/PairSpanGuard.h"
#include "FrameGen/StaleFrame.h"
#include <xf86drm.h>
#include "FrameGen/TearHint.h"
#include "../subprojects/FrameGen/gpu/pacing.h"
#include "Config/ConfigManager.h"
#include "Overlay/LogCapture.h"
#include "Audio/Volume.h"
#include "Audio/Capture.h"
#include "BufferMemo.h"
#include "Utils/Process.h"
#include "Utils/Algorithm.h"

#include "wlr_begin.hpp"
#include "wlr/types/wlr_pointer_constraints_v1.h"
#include "wlr_end.hpp"

#if HAVE_AVIF
#include "avif/avif.h"
#endif

static const int g_nBaseCursorScale = 36;

#if HAVE_PIPEWIRE
#include "pipewire.hpp"
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>
#include <stb_image_resize.h>

#define GPUVIS_TRACE_IMPLEMENTATION
#include "gpuvis_trace_utils.h"
#include "MouseLog.h"

LogScope xwm_log("xwm");
LogScope focus_log("focus");
LogScope fg_log("framegen_pacing");
LogScope g_WaitableLog("waitable");

gamescope::ConVar<bool> cv_overlay_unmultiplied_alpha{ "overlay_unmultiplied_alpha", false };

gamescope::ConVar<bool> cv_vr_show_forwarded_overlays{ "vr_show_forwarded_overlays", false };

std::string *g_pVROverlayKey = nullptr;
bool g_bWasPartialComposite = false;

bool ShouldDrawCursor();

std::atomic<uint32_t> g_unCurrentVRSceneAppId;
std::atomic<uint64_t> g_FocusedVROverlayMouse;
std::atomic<uint64_t> g_FocusedVROverlayKeyboard;

///
// Color Mgmt
//

gamescope_color_mgmt_tracker_t g_ColorMgmt{};

static gamescope_color_mgmt_luts g_ColorMgmtLutsOverride[ EOTF_Count ];
std::atomic<std::shared_ptr<lut3d_t>> g_ColorMgmtLooks[EOTF_Count];


gamescope_color_mgmt_luts g_ColorMgmtLuts[ EOTF_Count ];

gamescope_color_mgmt_luts g_ScreenshotColorMgmtLuts[ EOTF_Count ];
gamescope_color_mgmt_luts g_ScreenshotColorMgmtLutsHDR[ EOTF_Count ];

static lut1d_t g_tmpLut1d;
static lut3d_t g_tmpLut3d;

extern int g_nDynamicRefreshHz;

bool g_bForceHDRSupportDebug = false;
extern float g_flInternalDisplayBrightnessNits;
extern float g_flHDRItmSdrNits;
extern float g_flHDRItmTargetNits;

uint64_t g_lastWinSeq = 0;

static std::shared_ptr<gamescope::BackendBlob> s_scRGB709To2020Matrix;

std::string clipboard;
std::string primarySelection;
// `clipboard` is written on the steamcompmgr thread (gamescope_set_selection)
// and read there too (handle_selection_request), but the overlay's draw thread
// reads it for Ctrl+V and the Paste button, so every access takes this.
static std::mutex g_ClipboardMutex;

std::string g_reshade_effect{};
extern ReshadeEffectPipeline *g_pLastReshadeEffect;
uint32_t g_reshade_technique_idx = 0;

bool g_bSteamIsActiveWindow = false;
bool g_bForceInternal = false;

namespace gamescope
{
	extern std::shared_ptr<INestedHints::CursorInfo> GetX11HostCursor();
}

static std::unordered_map<std::string, uint64_t> g_vramCapacities;

static const char *cgroupPathFromPID(pid_t pid) {
	if (!pid)
		return NULL;

	char procfsPath[512];
	if (snprintf(procfsPath, 512, "/proc/%ld/cgroup", (long)pid) < 0)
		return NULL;

	FILE *procfsFile = fopen(procfsPath, "r");
	if (!procfsFile)
		return NULL;

	char *retPath = NULL;

	char *line = NULL;
	size_t lineSize;
	while (getline(&line, &lineSize, procfsFile) > 0) {
		/* cgroup v2 pathsi are always in the format "0::$PATH" */
		const char *pathHeader = "0::";
		/* Does the line start with "0::"? */
		if (strncmp(line, pathHeader, strlen(pathHeader)))
			continue;
		char *path = line;
		/* Skip over the header */
		path = path + strlen(pathHeader);

		/* According to https://docs.kernel.org/admin-guide/cgroup-v2.html,
		 * (deleted) is added to the path if pid refers to a zombie process,
		 * and the process's cgroup has been deleted.
		 * It's nonsensical for us to try setting cgroup limits in such a case,
		 * so bail out.
		 */
		if (strstr(path, "(deleted)"))
			break;

		/* Remove trailing newlines. */
		char *delim = strstr(path, "\n");
		if (delim)
			*delim = '\0';

		retPath = strdup(path);
		break;
	}

	free(line);
	fclose(procfsFile);
	return retPath;
}

static int setDMemMemoryLow(const char *cgroupPath, bool focused) {
	char *limitPath;

	int r = asprintf(&limitPath, "/sys/fs/cgroup%s/dmem.low", cgroupPath);
	if (r < 0)
		return r;

	FILE *limitFile = fopen(limitPath, "w");

	free(limitPath);
	if (!limitFile)
		return -1;

	for (const auto& cap : g_vramCapacities) {
		fprintf(limitFile, "%s %" PRIu64 "\n", cap.first.c_str(), focused ? cap.second : 0);
	}

	fclose(limitFile);
	return 0;
}

static std::vector< steamcompmgr_win_t* > GetGlobalPossibleFocusWindows();
static bool
pick_primary_focus_and_override(
	focus_t *out,
	Window focusControlWindow,
	const std::vector<steamcompmgr_win_t*>& vecPossibleFocusWindows,
	bool globalFocus,
	const std::vector<uint32_t>& ctxFocusControlAppIDs,
	uint64_t ulVirtualFocusKey = 0,
	gamescope::VirtualConnectorStrategy eStrategy = gamescope::VirtualConnectorStrategies::PerWindow);

bool env_to_bool(const char *env)
{
	if (!env || !*env)
		return false;

	return !!atoi(env);
}

uint64_t timespec_to_nanos(struct timespec& spec)
{
	return spec.tv_sec * 1'000'000'000ul + spec.tv_nsec;
}

timespec nanos_to_timespec( uint64_t ulNanos )
{
	timespec ts =
	{
		.tv_sec = time_t( ulNanos / 1'000'000'000ul ),
		.tv_nsec = long( ulNanos % 1'000'000'000ul ),
	};
	return ts;
}

static void
update_runtime_info();

gamescope::ConVar<bool> cv_adaptive_sync( "adaptive_sync", false, "Whether or not adaptive sync is enabled if available." );
gamescope::ConVar<bool> cv_adaptive_sync_ignore_overlay( "adaptive_sync_ignore_overlay", false, "Whether or not to ignore overlay planes for pushing commits with adaptive sync." );
gamescope::ConVar<int> cv_adaptive_sync_overlay_cycles( "adaptive_sync_overlay_cycles", 1, "Number of vblank cycles to ignore overlay repaints before forcing a commit with adaptive sync." );

gamescope::ConVar<bool> cv_upscale_preemptive( "upscale_preemptive", true, "Allow pre-emptive upscaling" );
gamescope::ConVar<bool> cv_upscale_preemptive_debug_force_sync( "upscale_preemptive_debug_force_sync", false, "Force synchronize pre-emptive upscaling" );

uint64_t g_SteamCompMgrLimitedAppRefreshCycle = 16'666'666;
uint64_t g_SteamCompMgrAppRefreshCycle = 16'666'666;

static const gamescope_color_mgmt_t k_ScreenshotColorMgmt =
{
	.enabled = true,
	.displayColorimetry = displaycolorimetry_709,
	.displayEOTF = EOTF_Gamma22,
	.outputEncodingColorimetry = displaycolorimetry_709,
	.outputEncodingEOTF = EOTF_Gamma22,
};

static const gamescope_color_mgmt_t k_ScreenshotColorMgmtHDR =
{
	.enabled = true,
	.displayColorimetry = displaycolorimetry_2020,
	.displayEOTF = EOTF_PQ,
	.outputEncodingColorimetry = displaycolorimetry_2020,
	.outputEncodingEOTF = EOTF_PQ,
};

//#define COLOR_MGMT_MICROBENCH
// sudo cpupower frequency-set --governor performance

static void
create_color_mgmt_luts(const gamescope_color_mgmt_t& newColorMgmt, gamescope_color_mgmt_luts outColorMgmtLuts[ EOTF_Count ])
{
	const displaycolorimetry_t& displayColorimetry = newColorMgmt.displayColorimetry;
	const displaycolorimetry_t& outputEncodingColorimetry = newColorMgmt.outputEncodingColorimetry;

	for ( uint32_t nInputEOTF = 0; nInputEOTF < EOTF_Count; nInputEOTF++ )
	{
		if (!outColorMgmtLuts[nInputEOTF].vk_lut1d)
			outColorMgmtLuts[nInputEOTF].vk_lut1d = vulkan_create_1d_lut(s_nLutSize1d);

		if (!outColorMgmtLuts[nInputEOTF].vk_lut3d)
			outColorMgmtLuts[nInputEOTF].vk_lut3d = vulkan_create_3d_lut(s_nLutEdgeSize3d, s_nLutEdgeSize3d, s_nLutEdgeSize3d);

		if ( g_ColorMgmtLutsOverride[nInputEOTF].HasLuts() )
		{
			memcpy(g_ColorMgmtLuts[nInputEOTF].lut1d, g_ColorMgmtLutsOverride[nInputEOTF].lut1d, sizeof(g_ColorMgmtLutsOverride[nInputEOTF].lut1d));
			memcpy(g_ColorMgmtLuts[nInputEOTF].lut3d, g_ColorMgmtLutsOverride[nInputEOTF].lut3d, sizeof(g_ColorMgmtLutsOverride[nInputEOTF].lut3d));
		}
		else
		{
			displaycolorimetry_t inputColorimetry{};
			colormapping_t colorMapping{};

			tonemapping_t tonemapping{};
			tonemapping.bUseShaper = true;

			EOTF inputEOTF = static_cast<EOTF>( nInputEOTF );
			float flGain = 1.f;
			std::shared_ptr<lut3d_t> pSharedLook = g_ColorMgmtLooks[ nInputEOTF ];
			lut3d_t * pLook = pSharedLook && pSharedLook->lutEdgeSize > 0 ? pSharedLook.get() : nullptr;

			if ( inputEOTF == EOTF_Gamma22 )
			{
				flGain = newColorMgmt.flSDRInputGain;
				if ( newColorMgmt.outputEncodingEOTF == EOTF_Gamma22 )
				{
					// G22 -> G22. Does not matter what the g22 mult is
					tonemapping.g22_luminance = 1.f;
					// xwm_log.infof("G22 -> G22");
				}
				else if ( newColorMgmt.outputEncodingEOTF == EOTF_PQ )
				{
					// G22 -> PQ. SDR content going on an HDR output
					tonemapping.g22_luminance = newColorMgmt.flSDROnHDRBrightness;
					// xwm_log.infof("G22 -> PQ");
				}

				// The final display colorimetry is used to build the output mapping, as we want a gamut-aware handling
				// for sdrGamutWideness indepdendent of the output encoding (for SDR data), and when mapping SDR -> PQ output
				// we only want to utilize a portion of the gamut the actual display can reproduce
				buildSDRColorimetry( &inputColorimetry, &colorMapping, newColorMgmt.sdrGamutWideness, displayColorimetry );
			}
			else if ( inputEOTF == EOTF_PQ )
			{
				flGain = newColorMgmt.flHDRInputGain;
				if ( newColorMgmt.outputEncodingEOTF == EOTF_Gamma22 )
				{
					// PQ -> G22  Leverage the display's native brightness
					tonemapping.g22_luminance = newColorMgmt.flInternalDisplayBrightness;

					// Determine the tonemapping parameters
					// Use the external atoms if provided
					tonemap_info_t source = newColorMgmt.hdrTonemapSourceMetadata;
					tonemap_info_t dest = newColorMgmt.hdrTonemapDisplayMetadata;
					// Otherwise, rely on the Vulkan source info and the EDID
					// TODO: If source is invalid, use the provided metadata.
					// TODO: If hdrTonemapDisplayMetadata is invalid, use the one provided by the display

					// Adjust the source brightness range by the requested HDR input gain
					dest.flBlackPointNits /= flGain;
					dest.flWhitePointNits /= flGain;

					if ( source.BIsValid() && dest.BIsValid() )
					{
						tonemapping.eOperator = newColorMgmt.hdrTonemapOperator;
						tonemapping.eetf2390.init( source, newColorMgmt.hdrTonemapDisplayMetadata );
					}
					else
					{
						tonemapping.eOperator = ETonemapOperator_None;
					}
					/*
					xwm_log.infof("PQ -> 2.2  -   g22_luminance %f gain %f", tonemapping.g22_luminance, flGain );
					xwm_log.infof("source %f %f", source.flBlackPointNits, source.flWhitePointNits );
					xwm_log.infof("dest %f %f", dest.flBlackPointNits, dest.flWhitePointNits );
					xwm_log.infof("operator %d", (int) tonemapping.eOperator );*/
				}
				else if ( newColorMgmt.outputEncodingEOTF == EOTF_PQ )
				{
					// PQ -> PQ passthrough (though this does apply gain)
					// TODO: should we manipulate the output static metadata to reflect the gain factor?
					tonemapping.g22_luminance = 1.f;
					// xwm_log.infof("PQ -> PQ");
				}

				buildPQColorimetry( &inputColorimetry, &colorMapping, displayColorimetry );
			}

			calcColorTransform<s_nLutEdgeSize3d>( &g_tmpLut1d, s_nLutSize1d, &g_tmpLut3d, inputColorimetry, inputEOTF,
				outputEncodingColorimetry, newColorMgmt.outputEncodingEOTF,
				newColorMgmt.outputVirtualWhite, newColorMgmt.chromaticAdaptationMode,
				colorMapping, newColorMgmt.nightmode, tonemapping, pLook, flGain );

			// Create quantized output luts
			for ( size_t i=0, end = g_tmpLut1d.dataR.size(); i<end; ++i )
			{
				outColorMgmtLuts[nInputEOTF].lut1d[4*i+0] = quantize_lut_value_16bit( g_tmpLut1d.dataR[i] );
				outColorMgmtLuts[nInputEOTF].lut1d[4*i+1] = quantize_lut_value_16bit( g_tmpLut1d.dataG[i] );
				outColorMgmtLuts[nInputEOTF].lut1d[4*i+2] = quantize_lut_value_16bit( g_tmpLut1d.dataB[i] );
				outColorMgmtLuts[nInputEOTF].lut1d[4*i+3] = 0;
			}

			for ( size_t i=0, end = g_tmpLut3d.data.size(); i<end; ++i )
			{
				outColorMgmtLuts[nInputEOTF].lut3d[4*i+0] = quantize_lut_value_16bit( g_tmpLut3d.data[i].r );
				outColorMgmtLuts[nInputEOTF].lut3d[4*i+1] = quantize_lut_value_16bit( g_tmpLut3d.data[i].g );
				outColorMgmtLuts[nInputEOTF].lut3d[4*i+2] = quantize_lut_value_16bit( g_tmpLut3d.data[i].b );
				outColorMgmtLuts[nInputEOTF].lut3d[4*i+3] = 0;
			}
		}

		outColorMgmtLuts[nInputEOTF].bHasLut1D = true;
		outColorMgmtLuts[nInputEOTF].bHasLut3D = true;

		vulkan_update_luts(outColorMgmtLuts[nInputEOTF].vk_lut1d, outColorMgmtLuts[nInputEOTF].vk_lut3d, outColorMgmtLuts[nInputEOTF].lut1d, outColorMgmtLuts[nInputEOTF].lut3d);
	}
}

gamescope::ConVar<bool> cv_tearing_enabled{ "tearing_enabled", false, "Whether or not tearing is enabled." };
// Display > General "Auto V-Sync" (gamescope.auto_vsync mirrors into it; AutoVsync.h).
gamescope::ConVar<bool> cv_ritz_auto_vsync{ "ritz_auto_vsync", false,
	"Nested Wayland: limit the game to the refresh while the output cannot show frames faster (tearing off, or a host that does not tear)." };
// Display > General "Low-latency output" (gamescope.low_latency_output mirrors into it). Off:
// ritz_arrival_composite acts as 0, commits are imported after the done ones are handled, and
// the HUD's paint waits for its draw (FpsDisplay.cpp). superdoc/features/display-general.md.
gamescope::ConVar<bool> cv_ritz_low_latency_output{ "ritz_low_latency_output", true,
	"Show new game frames sooner (arrival paint, same-pass commit import, HUD drawn without holding the paint)." };
int g_nSteamMaxHeight = 0;
bool g_bVRRCapable_CachedValue = false;
bool g_bVRRInUse_CachedValue = false;
bool g_bSupportsHDR_CachedValue = false;
bool g_bForceHDR10OutputDebug = false;
gamescope::ConVar<bool> cv_hdr_enabled{ "hdr_enabled", false, "Whether or not HDR is enabled if it is available." };
bool g_bHDRItmEnable = false;
int g_nCurrentRefreshRate_CachedValue = 0;

static void
update_color_mgmt()
{
	if ( !GetBackend()->GetCurrentConnector() )
		return;

	GetBackend()->GetCurrentConnector()->GetNativeColorimetry(
		g_bOutputHDREnabled,
		&g_ColorMgmt.pending.displayColorimetry, &g_ColorMgmt.pending.displayEOTF,
		&g_ColorMgmt.pending.outputEncodingColorimetry, &g_ColorMgmt.pending.outputEncodingEOTF );

	g_ColorMgmt.pending.flInternalDisplayBrightness =
		GetBackend()->GetCurrentConnector()->GetHDRInfo().uMaxContentLightLevel;

#ifdef COLOR_MGMT_MICROBENCH
	struct timespec t0, t1;
#else
	// check if any part of our color mgmt stack is dirty
	if ( g_ColorMgmt.pending == g_ColorMgmt.current && g_ColorMgmt.serial != 0 )
		return;
#endif

#ifdef COLOR_MGMT_MICROBENCH
	clock_gettime(CLOCK_MONOTONIC_RAW, &t0);
#endif

	if (g_ColorMgmt.pending.enabled)
	{
		create_color_mgmt_luts(g_ColorMgmt.pending, g_ColorMgmtLuts);
	}
	else
	{
		for ( uint32_t i = 0; i < EOTF_Count; i++ )
			g_ColorMgmtLuts[i].reset();
	}

#ifdef COLOR_MGMT_MICROBENCH
	clock_gettime(CLOCK_MONOTONIC_RAW, &t1);
#endif

#ifdef COLOR_MGMT_MICROBENCH
	double delta = (timespec_to_nanos(t1) - timespec_to_nanos(t0)) / 1000000.0;

	static uint32_t iter = 0;
	static const uint32_t iter_count = 120;
	static double accum = 0;

	accum += delta;

	if (iter++ == iter_count)
	{
		printf("update_color_mgmt: %.3fms\n", accum / iter_count);

		iter = 0;
		accum = 0;
	}
#endif

	static uint32_t s_NextColorMgmtSerial = 0;

	g_ColorMgmt.serial = ++s_NextColorMgmtSerial;
	g_ColorMgmt.current = g_ColorMgmt.pending;
}

static void
update_screenshot_color_mgmt()
{
	create_color_mgmt_luts(k_ScreenshotColorMgmt, g_ScreenshotColorMgmtLuts);
	create_color_mgmt_luts(k_ScreenshotColorMgmtHDR, g_ScreenshotColorMgmtLutsHDR);
}

bool set_color_sdr_gamut_wideness( float flVal )
{
	if ( g_ColorMgmt.pending.sdrGamutWideness == flVal )
		return false;

	g_ColorMgmt.pending.sdrGamutWideness = flVal;

	return g_ColorMgmt.pending.enabled;
}

bool set_internal_display_brightness( float flVal )
{
	if ( flVal < 1.f )
	{
		flVal = 500.f;
	}

	if ( g_ColorMgmt.pending.flInternalDisplayBrightness == flVal )
		return false;

	g_ColorMgmt.pending.flInternalDisplayBrightness = flVal;
	g_flInternalDisplayBrightnessNits = flVal;

	return g_ColorMgmt.pending.enabled;
}

bool set_sdr_on_hdr_brightness( float flVal )
{
	if ( flVal < 1.f )
	{
		flVal = 203.f;
	}

	if ( g_ColorMgmt.pending.flSDROnHDRBrightness == flVal )
		return false;

	g_ColorMgmt.pending.flSDROnHDRBrightness = flVal;

	return g_ColorMgmt.pending.enabled;
}

bool set_hdr_input_gain( float flVal )
{
	if ( flVal < 0.f )
	{
		flVal = 1.f;
	}

	if ( g_ColorMgmt.pending.flHDRInputGain == flVal )
		return false;

	g_ColorMgmt.pending.flHDRInputGain = flVal;

	return g_ColorMgmt.pending.enabled;
}

bool set_sdr_input_gain( float flVal )
{
	if ( flVal < 0.f )
	{
		flVal = 1.f;
	}

	if ( g_ColorMgmt.pending.flSDRInputGain == flVal )
		return false;

	g_ColorMgmt.pending.flSDRInputGain = flVal;
	return g_ColorMgmt.pending.enabled;
}

bool set_color_nightmode( const nightmode_t &nightmode )
{
	if ( g_ColorMgmt.pending.nightmode == nightmode )
		return false;

	g_ColorMgmt.pending.nightmode = nightmode;

	return g_ColorMgmt.pending.enabled;
}
bool set_color_mgmt_enabled( bool bEnabled )
{
	if ( g_ColorMgmt.pending.enabled == bEnabled )
		return false;

	g_ColorMgmt.pending.enabled = bEnabled;

	return true;
}

static gamescope::OwningRc<CVulkanTexture> s_MuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT];
static std::shared_ptr<gamescope::BackendBlob> s_MuraCTMBlob[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT];
static float g_flMuraScale = 1.0f;
static bool g_bMuraCompensationDisabled = false;

bool is_mura_correction_enabled()
{
	if ( !GetBackend()->GetCurrentConnector() )
		return false;

	return s_MuraCorrectionImage[GetBackend()->GetCurrentConnector()->GetScreenType()] != nullptr && !g_bMuraCompensationDisabled;
}

void update_mura_ctm()
{
	s_MuraCTMBlob[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = nullptr;
	if (s_MuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] == nullptr)
		return;

	static constexpr float kMuraMapScale = 0.0625f;
	static constexpr float kMuraOffset = -127.0f / 255.0f;

	// Mura's influence scales non-linearly with brightness, so we have an additional scale
	// on top of the scale factor for the underlying mura map.
	const float flScale = g_flMuraScale * kMuraMapScale;
	glm::mat3x4 mura_scale_offset = glm::mat3x4
	{
		flScale, 0,       0,       kMuraOffset * flScale,
		0,       flScale, 0,       kMuraOffset * flScale,
		0,       0,       0,       0, // No mura comp for blue channel.
	};
	s_MuraCTMBlob[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = GetBackend()->CreateBackendBlob( mura_scale_offset );
}

bool g_bMuraDebugFullColor = false;

bool set_mura_overlay( const char *path )
{
	xwm_log.infof("[josh mura correction] Setting mura correction image to: %s", path);
	s_MuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = nullptr;
	update_mura_ctm();

	std::string red_path = std::string(path) + "_red.png";
	std::string green_path = std::string(path) + "_green.png";

	int red_w, red_h, red_comp;
	unsigned char *red_data = stbi_load(red_path.c_str(), &red_w, &red_h, &red_comp, 1);
	int green_w, green_h, green_comp;
	unsigned char *green_data = stbi_load(green_path.c_str(), &green_w, &green_h, &green_comp, 1);
	if (!red_data || !green_data || red_w != green_w || red_h != green_h || red_comp != green_comp || red_comp != 1 || green_comp != 1)
	{
		xwm_log.infof("[josh mura correction] Couldn't load mura correction image, disabling mura correction.");
		return true;
	}

	int w = red_w;
	int h = red_h;
	unsigned char *data = (unsigned char*)malloc(red_w * red_h * 4);

	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			data[(y * w * 4) + (x * 4) + 0] = g_bMuraDebugFullColor ? 255 : red_data[y * w + x];
			data[(y * w * 4) + (x * 4) + 1] = g_bMuraDebugFullColor ? 255 : green_data[y * w + x];
			data[(y * w * 4) + (x * 4) + 2] = 127; // offset of 0.
			data[(y * w * 4) + (x * 4) + 3] = 0;   // Make alpha = 0 so we act as addtive.
		}
	}
	free(red_data);
	free(green_data);

	CVulkanTexture::createFlags texCreateFlags;
	texCreateFlags.bFlippable = true;
	texCreateFlags.bSampled = true;
	s_MuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = vulkan_create_texture_from_bits(w, h, w, h, DRM_FORMAT_ABGR8888, texCreateFlags, (void*)data);
	free(data);

	xwm_log.infof("[josh mura correction] Loaded new mura correction image!");

	update_mura_ctm();

	return true;
}

bool set_mura_scale(float new_scale)
{
	bool diff = g_flMuraScale != new_scale;
	g_flMuraScale = new_scale;
	update_mura_ctm();
	return diff;
}

bool set_color_3dlut_override(const char *path)
{
	int nLutIndex = EOTF_Gamma22;
	g_ColorMgmt.pending.externalDirtyCtr++;
	g_ColorMgmtLutsOverride[nLutIndex].bHasLut3D = false;

	FILE *f = fopen(path, "rb");
	if (!f) {
		return true;
	}
	defer( fclose(f) );

	fseek(f, 0, SEEK_END);
	long fsize = ftell(f);
	fseek(f, 0, SEEK_SET);

	size_t elems = fsize / sizeof(uint16_t);

	if (elems == 0) {
		return true;
	}

	fread(g_ColorMgmtLutsOverride[nLutIndex].lut3d, elems, sizeof(uint16_t), f);
	g_ColorMgmtLutsOverride[nLutIndex].bHasLut3D = true;

	return true;
}

bool set_color_shaperlut_override(const char *path)
{
	int nLutIndex = EOTF_Gamma22;
	g_ColorMgmt.pending.externalDirtyCtr++;
	g_ColorMgmtLutsOverride[nLutIndex].bHasLut1D = false;

	FILE *f = fopen(path, "rb");
	if (!f) {
		return true;
	}
	defer( fclose(f) );

	fseek(f, 0, SEEK_END);
	long fsize = ftell(f);
	fseek(f, 0, SEEK_SET);

	size_t elems = fsize / sizeof(uint16_t);

	if (elems == 0) {
		return true;
	}

	fread(g_ColorMgmtLutsOverride[nLutIndex].lut1d, elems, sizeof(uint16_t), f);
	g_ColorMgmtLutsOverride[nLutIndex].bHasLut1D = true;

	return true;
}

bool set_color_look_pq(const char *path)
{
	bool bRaisesBlackLevelFloor = false;
	g_ColorMgmtLooks[EOTF_PQ] = LoadCubeLut( path, bRaisesBlackLevelFloor );
	cv_overlay_unmultiplied_alpha = bRaisesBlackLevelFloor;
	g_ColorMgmt.pending.externalDirtyCtr++;
	return true;
}

bool set_color_look_g22(const char *path)
{
	bool bRaisesBlackLevelFloor = false;
	g_ColorMgmtLooks[EOTF_Gamma22] = LoadCubeLut( path, bRaisesBlackLevelFloor );
	cv_overlay_unmultiplied_alpha = bRaisesBlackLevelFloor;
	g_ColorMgmt.pending.externalDirtyCtr++;
	return true;
}

bool g_bColorSliderInUse = false;

template< typename T >
constexpr const T& clamp( const T& x, const T& min, const T& max )
{
    return x < min ? min : max < x ? max : x;
}

extern bool g_bForceRelativeMouse;

CommitDoneList_t g_steamcompmgr_xdg_done_commits;


static std::mutex s_KeysToCloseMutex;
static std::vector<gamescope::VirtualConnectorKey_t> s_KeysToClose;
void close_virtual_connector_key(gamescope::VirtualConnectorKey_t eKey)
{
	std::unique_lock lock{ s_KeysToCloseMutex };
	s_KeysToClose.push_back( eKey );
}

struct ignore {
	struct ignore	*next;
	unsigned long	sequence;
};

gamescope::CAsyncWaiter<gamescope::Rc<commit_t>> g_ImageWaiter{ "gamescope_img" };

gamescope::CWaiter g_SteamCompMgrWaiter;

Window x11_win(steamcompmgr_win_t *w) {
	if (w == nullptr)
		return None;
	if (w->type != steamcompmgr_win_type_t::XWAYLAND)
		return None;
	return w->xwayland().id;
}

static std::atomic<uint64_t> s_ulFocusSerial = 0ul;
void MakeFocusDirty()
{
	s_ulFocusSerial++;
}

static inline uint64_t GetFocusSerial()
{
	return s_ulFocusSerial;
}

bool focus_t::IsDirty()
{
	return ulCurrentFocusSerial != GetFocusSerial();
}

struct global_focus_t : public focus_t
{
	steamcompmgr_win_t	  	 		*keyboardFocusWindow;
	steamcompmgr_win_t		  	 		*fadeWindow;
	MouseCursor		*cursor;

	gamescope::VirtualConnectorKey_t ulVirtualFocusKey = 0;
	std::shared_ptr<gamescope::IBackendConnector> pVirtualConnector;

	gamescope::INestedHints *GetNestedHints()
	{
		gamescope::IBackendConnector *pConnector = this->pVirtualConnector.get();
		if ( !pConnector )
			pConnector = GetBackend()->GetCurrentConnector();

		if ( pConnector )
		{
			return pConnector->GetNestedHints();
		}

		return nullptr;
	}
};

std::unordered_map<gamescope::VirtualConnectorKey_t, global_focus_t> g_VirtualConnectorFocuses;
global_focus_t *GetCurrentFocus()
{
	uint64_t ulKey = GetBackend()->GetCurrentConnector() ? GetBackend()->GetCurrentConnector()->GetVirtualConnectorKey() : 0;

	auto iter = g_VirtualConnectorFocuses.find( ulKey );
	if ( iter != g_VirtualConnectorFocuses.end() )
		return &iter->second;

	return nullptr;
}

global_focus_t *GetCurrentMouseFocus()
{
	uint64_t ulKey = GetBackend()->GetCurrentMouseConnector() ? GetBackend()->GetCurrentMouseConnector()->GetVirtualConnectorKey() : 0;

	auto iter = g_VirtualConnectorFocuses.find( ulKey );
	if ( iter != g_VirtualConnectorFocuses.end() )
		return &iter->second;

	return GetCurrentFocus();
}

uint32_t		currentOutputWidth, currentOutputHeight;
int 			currentOutputRefresh;
uint32_t		currentOutputRotation = 0;
bool			currentHDROutput = false;
bool			currentHDRForce = false;

std::vector< uint32_t > vecFocuscontrolAppIDs;

bool			gameFocused;

unsigned int 	gamesRunningCount;

float			overscanScaleRatio = 1.0;
float			zoomScaleRatio = 1.0;
float			globalScaleRatio = 1.0f;

float			focusedWindowScaleX = 1.0f;
float			focusedWindowScaleY = 1.0f;
float			focusedWindowOffsetX = 0.0f;
float			focusedWindowOffsetY = 0.0f;

uint32_t		inputCounter;
uint32_t		lastPublishedInputCounter;

std::atomic<bool> hasRepaint = false;
bool			hasRepaintNonBasePlane = false;

bool			g_bUpdateForwardedVROverlays = false;

static gamescope::ConCommand cc_debug_force_repaint( "debug_force_repaint", "Force a repaint",
[]( std::span<std::string_view> args )
{
	hasRepaint = true;
});

// The main loop dumps this on the steamcompmgr thread, which owns the
// focus state and the X connections.
static std::atomic<bool> g_bPendingFocusInfo = { false };

static gamescope::ConCommand cc_focus_info( "focus_info", "Dump debug info about the focus state",
[]( std::span<std::string_view> args )
{
	g_bPendingFocusInfo = true;
});

unsigned long	damageSequence = 0;

uint64_t		cursorHideTime = 10'000ul * 1'000'000ul;

bool			gotXError = false;

unsigned int	fadeOutStartTime = 0;

unsigned int 	g_FadeOutDuration = 0;

extern float g_flMaxWindowScale;

bool			synchronize;

std::mutex g_SteamCompMgrXWaylandServerMutex;

gamescope::VBlankTime g_SteamCompMgrVBlankTime = {};

uint64_t g_uCurrentBasePlaneCommitID = 0;
uint32_t g_uCurrentBasePlaneAppID = 0;
bool g_bCurrentBasePlaneIsFifo = false;

// The base plane's game frame in the paint in progress: its arrival (commit_t::present_time),
// the content time of a native paint for the judder measure (FrameGen/Judder.h). 0 = none.
static uint64_t g_ulCurrentBasePlanePresentNs = 0;
// Frame generation's content time for the paint in progress (FrameGen_PrePaint()); while not
// set, the paint's content time is the base plane's above.
static bool s_bFGPaintContentSet = false;
static uint64_t s_ulFGPaintContentNs = 0;
// ... for the delay profiler: it is a new picture, and motion blur mixes in twice this much before it.
static bool s_bFGPaintNew = false;
static float s_flFGPaintBlurMs = -1.0f;
// The `status:` line's counters over its interval (ConVar ritz_status, StatusLine_Tick()).
struct StatusCounters_t
{
	uint64_t ulPaints = 0, ulAsyncPaints = 0, ulGameFrames = 0, ulFifoPaints = 0, ulWantsAsyncPaints = 0, ulTimerTicks = 0;
	uint64_t ulCompositePaints = 0;   // paints the backend composited (WasCompositing() after Present)
	// `status: timer` (field test 2026-11-23): what started each paint, the focused game's
	// commits by kind, and frame generation's arrivals by kind.
	uint64_t ulPaintsTick = 0, ulPaintsExtra = 0, ulPaintsOther = 0;
	uint64_t ulGameCommitsNew = 0, ulGameCommitsSameBuf = 0, ulGameCommitsRecommit = 0, ulGameCommitsDropped = 0;
	uint64_t ulArrivalsNew = 0, ulArrivalsRecommit = 0, ulArrivalsSameBuf = 0;
	// The focused game's commits whose acquire point was already signalled when imported
	// (no nudge follows), how many of those were imported in a timer-tick pass, and how
	// many non-FIFO ones were only taken as done by a later main-loop pass.
	uint64_t ulReadyAtImport = 0, ulReadyInTickPass = 0, ulReadyTakenLater = 0;
};
static StatusCounters_t s_Status;
// Main loop pass number and whether the vblank timer woke this one (StatusCounters_t).
static uint64_t s_ulLoopPass = 0;
static bool s_bTickPass = false;
static uint64_t s_ulStatusLastBaseCommitId = 0;
// What started the paint paint_all() is doing (set right before it, main loop).
enum class PaintCause_t { Other, Tick, Extra };
static PaintCause_t s_ePaintCause = PaintCause_t::Other;

// The delay profiler (DelayProfile.h, superdoc/features/delay-profiler.md): what the main loop
// knew when it decided the paint in progress. Only read by the profiler, never by a paint.
static delaysave::FrameFacts s_DelayFacts;
static delaysave::ArrivalMean s_DelayArrivals;   // the focused game's frames since the last sample
// A sample that needs to know when the loop wakes next (delaysave::FrameFacts::ulNextPass).
static delayprofile::Paint s_DelayPending;
static bool s_bDelayPending = false;
// What Low-latency output does to the FPS limit: s_bLimitFreed = the game paces itself only
// because it is on, s_bLimitQueues = it would, but the switch is off.
static bool s_bLimitFreed = false, s_bLimitQueues = false;

static int g_nSteamCompMgrTargetFPS = 0;
// The frame limiter's rate for the WSI layer to pace the game to, or 0 while the limiter
// holds commits to the vblank grid here instead (see the main loop).
static uint32_t g_uLimiterPaceFps = 0;
static uint64_t g_uDynamicRefreshEqualityTime = 0;
static int g_nDynamicRefreshRate[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT] = { 0, 0 };
// Delay to stop modes flickering back and forth.
static const uint64_t g_uDynamicRefreshDelay = 600'000'000; // 600ms

static int g_nCombinedAppRefreshCycleOverride[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT] = { 0, 0 };
bool g_nCombinedAppRefreshCycleChangeRefresh[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT] = { true, true };
bool g_nCombinedAppRefreshCycleChangeFPS[gamescope::GAMESCOPE_SCREEN_TYPE_COUNT] = { true, true };

static void _update_app_target_refresh_cycle()
{
	if ( !GetBackend()->GetCurrentConnector() )
		return;

	gamescope::GamescopeScreenType type = GetBackend()->GetCurrentConnector()->GetScreenType();

	int target_fps = g_nCombinedAppRefreshCycleOverride[type];

	g_nDynamicRefreshRate[ type ] = 0;
	g_nSteamCompMgrTargetFPS = 0;

	if ( !target_fps )
	{
		return;
	}

	if ( g_nCombinedAppRefreshCycleChangeFPS[ type ] )
	{
		g_nSteamCompMgrTargetFPS = target_fps;
	}

	if ( g_nCombinedAppRefreshCycleChangeRefresh[ type ] )
	{
		auto rates = GetBackend()->GetCurrentConnector()->GetValidDynamicRefreshRates();

		// Find highest mode to do refresh doubling with.
		for ( auto rate = rates.rbegin(); rate != rates.rend(); rate++ )
		{
			if (*rate % target_fps == 0)
			{
				g_nDynamicRefreshRate[ type ] = *rate;
				return;
			}
		}
	}
}

static int AutoVsync_Apply( int nUserLimit );

static void update_app_target_refresh_cycle()
{
	int nPrevFPSLimit = g_nSteamCompMgrTargetFPS;
	_update_app_target_refresh_cycle();
	// Auto V-Sync: a runtime overlay on the limit just computed from the user's own
	// (stepper / protocol / --framerate-limit), which it never rewrites.
	if ( GetBackend()->GetCurrentConnector() )
		g_nSteamCompMgrTargetFPS = AutoVsync_Apply( g_nSteamCompMgrTargetFPS );
	if ( !!g_nSteamCompMgrTargetFPS != !!nPrevFPSLimit )
		update_runtime_info();
}

void steamcompmgr_set_app_refresh_cycle_override( gamescope::GamescopeScreenType type, int override_fps, bool change_refresh, bool change_fps_cap )
{
	g_nCombinedAppRefreshCycleOverride[ type ] = override_fps;
	g_nCombinedAppRefreshCycleChangeRefresh[ type ] = change_refresh;
	g_nCombinedAppRefreshCycleChangeFPS[ type ] = change_fps_cap;
	update_app_target_refresh_cycle();
}

// Issue #68: g_bForceRelativeMouse (extern'd in main.hpp) has always been a
// startup-only CLI flag (--force-grab-cursor) in practice, despite the
// Overlay's Force Grab Cursor toggle (PanelDisplay.cpp) writing it live the
// same way the pre-#25-fix frame limiter wrote g_nSteamCompMgrTargetFPS
// directly. Two consumers exist, and neither gives a *live* toggle any
// effect:
//   - CWaylandConnector::Init()/CSDLBackend::Run() each read it exactly
//     once, at backend startup, to call SetRelativeMouseMode(true) if it
//     was already set by the CLI flag before the backend ever came up.
//   - The per-frame cursor-visibility path below (this function's own
//     caller loop, "if ( pPaintFocus->GetNestedHints() &&
//     !g_bForceRelativeMouse )") is deliberately a no-op whenever the flag
//     is true -- correct for the CLI-flag case (the one-time init call
//     already put the backend in relative mode, so the per-frame flip
//     logic should stay out of the way), but it means nothing EVER calls
//     SetRelativeMouseMode() again after that -- so flipping the panel's
//     toggle on mid-session writes the bool and then nothing acts on it.
// Fix mirrors #25's: route every live write through one function that also
// pushes the new mode to every focused window's own INestedHints right now,
// instead of relying on a startup-only call path. Turning the toggle off
// works either way already (the per-frame path resumes and corrects the
// mode within a frame).
//
// The setter is also called from other threads (a console command runs on
// wlserver's), and the per-frame path below sets the same mode, so the setter only
// marks it and the loop pushes it. Pushing it right there freed the pointer
// lock twice (crash, 2026-12-25).
//
// "Only in fullscreen" (ForceGrab.h): the argument is the WANTED grab (what the
// switch, a profile or --force-grab-cursor asked for); g_bForceRelativeMouse
// becomes the EFFECTIVE one, which is what every consumer reads.
static bool s_bForceGrabCursorWanted = false;
static bool s_bForceGrabFullscreenOnly = false;
static std::atomic<bool> s_bOuterWindowFullscreen = { true }; // embedded: no outer window
static std::atomic<bool> s_bForceGrabDirty = { false };

bool steamcompmgr_force_grab_cursor_wanted()
{
	return s_bForceGrabCursorWanted;
}

void steamcompmgr_set_force_relative_mouse( bool bForce )
{
	s_bForceGrabCursorWanted = bForce;
	const bool bEffective = gamescope::EffectiveForceGrab( bForce, s_bForceGrabFullscreenOnly, s_bOuterWindowFullscreen );
	g_bForceRelativeMouse = bEffective;
	steamcompmgr_apply_force_grabs();
}

namespace gamescope
{
	extern void SDLBackend_SetKeyboardGrabbed( bool bGrabbed );
	extern void WaylandBackend_SetKeyboardGrabbed( bool bGrabbed );
}

// Re-applies both grabs. g_bGrabbed is the WANTED keyboard grab (-g, the
// switch, Super+G); only the backends are told the effective value.
void steamcompmgr_apply_force_grabs()
{
	s_bForceGrabDirty = true;
	nudge_steamcompmgr();
}

// Only on the steamcompmgr thread.
static void push_force_grabs()
{
	g_bForceRelativeMouse = gamescope::EffectiveForceGrab( s_bForceGrabCursorWanted, s_bForceGrabFullscreenOnly, s_bOuterWindowFullscreen );
	for ( auto &iter : g_VirtualConnectorFocuses )
		if ( gamescope::INestedHints *pHints = iter.second.GetNestedHints() )
			pHints->SetRelativeMouseMode( g_bForceRelativeMouse );
	const bool bKeyboard = gamescope::EffectiveForceGrab( g_bGrabbed, s_bForceGrabFullscreenOnly, s_bOuterWindowFullscreen );
#if HAVE_SDL2
	gamescope::SDLBackend_SetKeyboardGrabbed( bKeyboard );
#endif
	gamescope::WaylandBackend_SetKeyboardGrabbed( bKeyboard );
}

void steamcompmgr_set_force_grab_fullscreen_only( bool bOnly )
{
	s_bForceGrabFullscreenOnly = bOnly;
}

// Backends call this from their own threads; the grab calls touch compositor
// state, so only flag it here and let the steamcompmgr loop apply it.
void steamcompmgr_set_outer_window_fullscreen( bool bFullscreen )
{
	if ( s_bOuterWindowFullscreen.exchange( bFullscreen ) != bFullscreen )
		s_bForceGrabDirty = true;
}

// Overlay entry point for --force-windows-fullscreen's per-Xwayland-ctx
// state (xwayland_ctx_t::force_windows_fullscreen), added for the Quick
// toggles' "Force maximize nested window". The flag already had a live path
// -- an external tool writing the GAMESCOPE_FORCE_WINDOWS_FULLSCREEN root
// X11 property, read back by the PropertyNotify handler below ("ev->atom ==
// ctx->atoms.gamescopeForceWindowsFullscreen") -- this just gives the
// in-process overlay the same effect without round-tripping through X11.
// Sets every currently-live ctx (there is normally one; more with
// --xwayland-count) and marks focus dirty so determine_and_apply_focus()
// force-resizes the focused game window on the very next frame, exactly as
// the PropertyNotify path does -- see that function's win_has_game_id()
// branch and handle_desktop_window() for the two places the flag is read.
void steamcompmgr_set_force_windows_fullscreen( bool bForce )
{
	gamescope_xwayland_server_t *server = nullptr;
	for ( size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++ )
	{
		if ( server->ctx )
			server->ctx->force_windows_fullscreen = bForce;
	}
	MakeFocusDirty();
}

bool steamcompmgr_get_force_windows_fullscreen()
{
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( 0 );
	return server && server->ctx && server->ctx->force_windows_fullscreen;
}

// Runtime nested resolution and refresh -- the fork's UI entry point for what
// Steam Deck's GAMESCOPE_XWAYLAND_MODE_CONTROL root atom already does (see
// handle_property_notify()'s gamescopeXWaylandModeControl branch below).
// That atom path deliberately does NOT touch g_nNestedWidth/Height (Steam owns
// those numbers on the Deck); this one must, because the cursor-scale ratios
// (steamcompmgr.cpp's XOutputRatio/XRatio), the layer-shell configure size
// (wlserver.cpp) and the Resolution area's own read-back all come from them.
//
// The chain, verified against the code rather than assumed:
//   wlserver_set_xwayland_server_mode() commits a new custom mode on the
//   headless wlr_output backing Xwayland #idx
//   -> Xwayland updates its RandR screen (xrandr inside gamescope reports the
//      new WxH@Hz) and the X server sends a ConfigureNotify on the ROOT window
//   -> configure_win() takes the ce->window == ctx->root branch, stores
//      root_width/height, re-arms placement and MakeFocusDirty()
//   -> determine_and_apply_focus() force-resizes the focused fullscreen game
//      window to root_width x root_height (the win_has_game_id() branch).
// Windowed games with size hints keep their size; games that read the mode
// list once need a relaunch -- hence the UI's "most games switch instantly; a
// few only list it after a restart".
//
// Refresh needs no chain at all: the vblank timer re-reads g_nNestedRefresh
// every cycle (vblankmanager.cpp) and the per-frame body recomputes
// g_SteamCompMgrAppRefreshCycle from it. The only trap is SDL's focus cache,
// handed to the backend through INestedHints::OnNestedRefreshChanged().
//
// With --xwayland-count > 1, server #0 is Steam's and is kept at the OUTPUT
// size by the per-frame output-changed block (which would fight a nested size
// written here), so only the game servers (#1..) get the new mode then.
//
// Thread: TWO callers with opposite lock states. The Shell's setters run on
// the steamcompmgr thread WITHOUT the wlserver lock (PanelDisplay.cpp's
// file-top comment); `overlay_e2_set display.resolution.aspect N` (or one of
// the `display.resolution.preset_16_9` / `_4_3` / `_16_10` / `_21_9` size
// rows) reaches the same setter from gamescope_private_execute()
// (wlserver.cpp), which wlserver
// dispatches WITH the lock already held. wlserver_set_xwayland_server_mode()
// asserts the lock, so it must be taken here for the first caller -- and the
// lock is a plain (non-recursive) pthread mutex, so taking it unconditionally
// deadlocked the second: the gamescopectl command never returned and every
// later console command queued behind it (laptop, 2026-09-05). Hence the
// conditional take, the same pattern wlserver_debug_key / _mouse_button use.
void steamcompmgr_set_nested_mode( int nWidth, int nHeight, int nRefreshmHz )
{
	if ( nWidth <= 0 || nHeight <= 0 || nRefreshmHz < 0 )
		return;

	g_nNestedWidth = nWidth;
	g_nNestedHeight = nHeight;
	g_nNestedRefresh = nRefreshmHz;

	if ( gamescope::IBackendConnector *pConnector = GetBackend()->GetCurrentConnector() )
	{
		if ( gamescope::INestedHints *pHints = pConnector->GetNestedHints() )
			pHints->OnNestedRefreshChanged( nRefreshmHz );
	}

	// The mode's advertised refresh is what the game sees in xrandr; 0 here
	// would be an invalid mode, so "follow host" advertises the host's rate,
	// exactly as wlserver's own startup path does (wlserver.cpp, the
	// `refresh == 0 -> g_nOutputRefresh` fallback).
	const int nModeRefreshmHz = nRefreshmHz ? nRefreshmHz : g_nOutputRefresh;

	const size_t uFirstServer = g_nXWaylandCount > 1 ? 1 : 0;

	const bool bNeedLock = !wlserver_is_lock_held();
	if ( bNeedLock )
		wlserver_lock();
	for ( size_t i = uFirstServer; wlserver_get_xwayland_server( i ); i++ )
		wlserver_set_xwayland_server_mode( i, nWidth, nHeight, nModeRefreshmHz );
	if ( bNeedLock )
		wlserver_unlock();

	hasRepaint = true;
}

// scripts/pointer-regression.sh's way of firing a real mapping change
// (2026-09-06): enters steamcompmgr_set_nested_mode() exactly as the Display
// > Resolution rows do, so the game window is resized, the next painted
// frame moves the absolute-pointer mapping, and update_touch_scaling()'s
// change detection + wlserver_resync_absolute_pointer() run for real.
// Through gamescopectl the arguments must be ONE quoted argument:
// gamescopectl steamcompmgr_debug_set_nested_mode "1280 960 0".
gamescope::ConCommand cc_steamcompmgr_debug_set_nested_mode( "steamcompmgr_debug_set_nested_mode",
	"Set the nested (game) resolution and refresh at runtime: steamcompmgr_debug_set_nested_mode "
	"<width> <height> [refresh-mHz, 0 = follow host]. Same path as Display > Resolution.",
[]( std::span<std::string_view> svArgs )
{
	if ( svArgs.size() < 3 )
	{
		console_log.errorf( "usage: steamcompmgr_debug_set_nested_mode <width> <height> [refresh-mHz]" );
		return;
	}
	const std::optional<int> onWidth = gamescope::Parse<int>( svArgs[1] );
	const std::optional<int> onHeight = gamescope::Parse<int>( svArgs[2] );
	const std::optional<int> onRefresh = svArgs.size() >= 4 ? gamescope::Parse<int>( svArgs[3] ) : std::optional<int>( 0 );
	if ( !onWidth || !onHeight || !onRefresh || *onWidth <= 0 || *onHeight <= 0 || *onRefresh < 0 )
	{
		console_log.errorf( "steamcompmgr_debug_set_nested_mode: bad argument; usage: <width> <height> [refresh-mHz]" );
		return;
	}
	steamcompmgr_set_nested_mode( *onWidth, *onHeight, *onRefresh );
});

gamescope::ConCommand cc_debug_set_force_relative_mouse( "debug_set_force_relative_mouse", "Set force-relative-mouse mode (debug)",
[](std::span<std::string_view> svArgs)
{
	if ( svArgs.size() < 2 )
		return;

	std::optional<bool> obForce = gamescope::Parse<bool>( svArgs[1] );
	if ( !obForce )
	{
		console_log.errorf( "Failed to parse bool." );
		return;
	}

	steamcompmgr_set_force_relative_mouse( *obForce );
});

gamescope::ConCommand cc_debug_set_fps_limit( "debug_set_fps_limit", "Set refresh cycle (debug)",
[](std::span<std::string_view> svArgs)
{
	if ( svArgs.size() < 2 )
		return;

	// TODO: Expose all facets as args.
	std::optional<int32_t> onFps = gamescope::Parse<int32_t>( svArgs[1] );
	if ( !onFps )
	{
		console_log.errorf( "Failed to parse FPS." );
		return;
	}

	int32_t nFps = *onFps;

	steamcompmgr_set_app_refresh_cycle_override( GetBackend()->GetScreenType(), nFps, true, true );
});

static int g_nRuntimeInfoFd = -1;

bool g_bFSRActive = false;

BlurMode g_BlurMode = BLUR_MODE_OFF;
BlurMode g_BlurModeOld = BLUR_MODE_OFF;
unsigned int g_BlurFadeDuration = 0;
int g_BlurRadius = 5;
unsigned int g_BlurFadeStartTime = 0;

pid_t focusWindow_pid, sdFocusWindow_pid;
std::atomic<std::shared_ptr<std::string>> focusWindow_engine = nullptr;

focus_t g_steamcompmgr_xdg_focus;
std::vector<std::shared_ptr<steamcompmgr_win_t>> g_steamcompmgr_xdg_wins;

static bool
window_is_steam( steamcompmgr_win_t *w )
{
	return w && ( w->isSteamLegacyBigPicture || w->appID == 769 );
}

static bool
window_is_vr_scene_app( steamcompmgr_win_t *w )
{
	return w && w->appID && w->appID == g_unCurrentVRSceneAppId.load( std::memory_order_relaxed );
}

bool g_bChangeDynamicRefreshBasedOnGameOpenRatherThanActive = false;

bool steamcompmgr_window_should_limit_fps( steamcompmgr_win_t *w )
{
	return w && !window_is_steam( w ) && !window_is_vr_scene_app( w ) && !w->isOverlay && !w->isExternalOverlay;
}

static bool
steamcompmgr_user_has_any_game_open()
{
	gamescope_xwayland_server_t *server = NULL;
	for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
	{
		if (!server->ctx)
			continue;

		if (steamcompmgr_window_should_limit_fps( server->ctx->focus.focusWindow ))
			return true;
	}

	return false;
}

bool steamcompmgr_window_should_refresh_switch( steamcompmgr_win_t *w )
{
	if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive() )
		return false;

	if ( g_bChangeDynamicRefreshBasedOnGameOpenRatherThanActive )
		return steamcompmgr_user_has_any_game_open();

	return steamcompmgr_window_should_limit_fps( w );
}


enum HeldCommitTypes_t
{
	HELD_COMMIT_BASE,
	HELD_COMMIT_FADE,

	HELD_COMMIT_COUNT,
};

std::array<gamescope::Rc<commit_t>, HELD_COMMIT_COUNT> g_HeldCommits;
bool g_bPendingFade = false;

/* opacity property name; sometime soon I'll write up an EWMH spec for it */
#define OPACITY_PROP		"_NET_WM_WINDOW_OPACITY"
#define GAME_PROP			"STEAM_GAME"
#define STEAM_PROP			"STEAM_BIGPICTURE"
#define OVERLAY_PROP		"STEAM_OVERLAY"
#define EXTERNAL_OVERLAY_PROP		"GAMESCOPE_EXTERNAL_OVERLAY"
#define GAMES_RUNNING_PROP 	"STEAM_GAMES_RUNNING"
#define SCREEN_SCALE_PROP	"STEAM_SCREEN_SCALE"
#define SCREEN_MAGNIFICATION_PROP	"STEAM_SCREEN_MAGNIFICATION"

#define TRANSLUCENT	0x00000000
#define OPAQUE		0xffffffff

#define ICCCM_WITHDRAWN_STATE 0
#define ICCCM_NORMAL_STATE 1
#define ICCCM_ICONIC_STATE 3

#define NET_WM_STATE_REMOVE 0
#define NET_WM_STATE_ADD 1
#define NET_WM_STATE_TOGGLE 2

#define SYSTEM_TRAY_REQUEST_DOCK 0
#define SYSTEM_TRAY_BEGIN_MESSAGE 1
#define SYSTEM_TRAY_CANCEL_MESSAGE 2

#define			FRAME_RATE_SAMPLING_PERIOD 160

unsigned int	frameCounter;
unsigned int	lastSampledFrameTime;
float			currentFrameRate;

static bool		debugFocus = false;
static bool		drawDebugInfo = false;
static bool		debugEvents = false;
extern bool		steamMode;

gamescope::ConVar<bool> cv_composite_force{ "composite_force", false, "Force composition always, never use scanout" };
static bool		useXRes = true;

namespace gamescope
{
	CScreenshotManager &CScreenshotManager::Get()
	{
		static CScreenshotManager s_Instance;
		return s_Instance;
	}

	static ConCommand cc_screenshot( "screenshot", "Take a screenshot to a given path.",
	[]( std::span<std::string_view> args )
	{
		std::string_view szPath = "/tmp/gamescope.png";
		if ( args.size() > 1 )
			szPath = args[1];

		gamescope_control_screenshot_type eScreenshotType = GAMESCOPE_CONTROL_SCREENSHOT_TYPE_BASE_PLANE_ONLY;
		if ( args.size() > 2 )
		{
			std::optional<uint32_t> oType = Parse<uint32_t>( args[2] );
			if ( oType )
				eScreenshotType = static_cast<gamescope_control_screenshot_type>( *oType );
		}

		gamescope::CScreenshotManager::Get().TakeScreenshot( gamescope::GamescopeScreenshotInfo
		{
			.szScreenshotPath      = std::string( szPath ),
			.eScreenshotType       = eScreenshotType,
			.uScreenshotFlags      = 0,
			.bX11PropertyRequested = false,
		} );
	});
}


static std::atomic<bool> g_bForceRepaint{false};

extern int g_nCursorScaleHeight;

// poor man's semaphore
class sem
{
public:
	void wait( void )
	{
		std::unique_lock<std::mutex> lock(mtx);

		while(count == 0){
			cv.wait(lock);
		}
		count--;
	}

	void signal( void )
	{
		std::unique_lock<std::mutex> lock(mtx);
		count++;
		cv.notify_one();
	}

private:
	std::mutex mtx;
	std::condition_variable cv;
	int count = 0;
};

sem statsThreadSem;
std::mutex statsEventQueueLock;
std::vector< std::string > statsEventQueue;

std::string statsThreadPath;
int			statsPipeFD = -1;

bool statsThreadRun;

void statsThreadMain( void )
{
	pthread_setname_np( pthread_self(), "gamescope-stats" );
	signal(SIGPIPE, SIG_IGN);

	while ( statsPipeFD == -1 )
	{
		statsPipeFD = open( statsThreadPath.c_str(), O_WRONLY | O_CLOEXEC );

		if ( statsPipeFD == -1 )
		{
			sleep( 10 );
		}
	}

wait:
	statsThreadSem.wait();

	if ( statsThreadRun == false )
	{
		return;
	}

	std::string event;

retry:
	{
		std::unique_lock< std::mutex > lock( statsEventQueueLock );

		if( statsEventQueue.empty() )
		{
			goto wait;
		}

		event = statsEventQueue[ 0 ];
		statsEventQueue.erase( statsEventQueue.begin() );
	}

	dprintf( statsPipeFD, "%s", event.c_str() );

	goto retry;
}

static inline void stats_printf( const char* format, ...)
{
	static char buffer[256];
	static std::string eventstr;

	va_list args;
	va_start(args, format);
	vsprintf(buffer,format, args);
	va_end(args);

	eventstr = buffer;

	{
		{
			std::unique_lock< std::mutex > lock( statsEventQueueLock );

			if( statsEventQueue.size() > 50 )
			{
				// overflow, drop event
				return;
			}

			statsEventQueue.push_back( eventstr );

			statsThreadSem.signal();
		}
	}
}

uint64_t get_time_in_nanos()
{
	timespec ts;
	// Kernel reports page flips with CLOCK_MONOTONIC.
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return timespec_to_nanos(ts);
}

void sleep_for_nanos(uint64_t nanos)
{
	timespec ts = nanos_to_timespec( nanos );
	nanosleep(&ts, nullptr);
}

void sleep_until_nanos(uint64_t nanos)
{
	uint64_t now = get_time_in_nanos();
	if (now >= nanos)
		return;
	sleep_for_nanos(nanos - now);
}

unsigned int
get_time_in_milliseconds(void)
{
	return (unsigned int)(get_time_in_nanos() / 1'000'000ul);
}

bool xwayland_ctx_t::HasQueuedEvents()
{
	// If mode is QueuedAlready, XEventsQueued() returns the number of
	// events already in the event queue (and never performs a system call).
	return XEventsQueued( dpy, QueuedAlready ) != 0;
}

static steamcompmgr_win_t *
find_win(xwayland_ctx_t *ctx, Window id, bool find_children = true)
{
	steamcompmgr_win_t	*w;

	if (id == None)
	{
		return NULL;
	}

	for (w = ctx->list; w; w = w->xwayland().next)
	{
		if (w->xwayland().id == id)
		{
			return w;
		}
	}

	if ( !find_children )
		return nullptr;

	// Didn't find, must be a children somewhere; try again with parent.
	Window root = None;
	Window parent = None;
	Window *children = NULL;
	unsigned int childrenCount;
	XQueryTree(ctx->dpy, id, &root, &parent, &children, &childrenCount);
	if (children)
		XFree(children);

	if (root == parent || parent == None)
	{
		return NULL;
	}

	return find_win(ctx, parent);
}

static steamcompmgr_win_t * find_win( xwayland_ctx_t *ctx, struct wlr_surface *surf )
{
	steamcompmgr_win_t	*w = nullptr;

	for (w = ctx->list; w; w = w->xwayland().next)
	{
		if ( w->xwayland().surface.main_surface == surf )
			return w;

		if ( w->xwayland().surface.override_surface == surf )
			return w;
	}

	return nullptr;
}

static gamescope::CBufferMemoizer s_BufferMemos;

// This really needs cleanup, this function is so silly...
static gamescope::Rc<commit_t>
import_commit (
	steamcompmgr_win_t *w,
	struct wlr_surface *surf,
	struct wlr_buffer *buf,
	bool async,
	std::shared_ptr<wlserver_vk_swapchain_feedback> swapchain_feedback,
	std::vector<struct wl_resource*> presentation_feedbacks,
	std::optional<uint32_t> present_id,
	uint64_t desired_present_time,
	bool fifo )
{
	gamescope::Rc<commit_t> commit = new commit_t;

	commit->win_seq = w->seq;
	commit->surf = surf;
	commit->buf = buf;
	commit->async = async;
	commit->fifo = fifo;
	commit->is_steam = window_is_steam( w );
	commit->appID = w->appID;
	commit->presentation_feedbacks = std::move(presentation_feedbacks);
	if (swapchain_feedback)
		commit->feedback = *swapchain_feedback;
	commit->present_id = present_id;
	commit->desired_present_time = desired_present_time;
	if (window_is_vr_scene_app( w )) {
		commit->async = true;
		commit->fifo = false;
	}

	if ( gamescope::OwningRc<CVulkanTexture> pTexture = s_BufferMemos.LookupVulkanTexture( buf ) )
	{
		// Going from OwningRc -> Rc now.
		commit->vulkanTex = pTexture;
		return commit;
	}

	struct wlr_dmabuf_attributes dmabuf = {0};
	gamescope::OwningRc<gamescope::IBackendFb> pBackendFb;
	if ( wlr_buffer_get_dmabuf( buf, &dmabuf ) )
	{
		pBackendFb = GetBackend()->ImportDmabufToBackend( &dmabuf );
	}

	gamescope::OwningRc<CVulkanTexture> pOwnedTexture = vulkan_create_texture_from_wlr_buffer( buf, std::move( pBackendFb ) );

	if ( pOwnedTexture == nullptr ) {
		// Failed to create Vulkan texture from Wayland buffer for some reason.
		return nullptr;
	}

	commit->vulkanTex = pOwnedTexture;

	s_BufferMemos.MemoizeBuffer( buf, std::move( pOwnedTexture ) );

	return commit;
}

static int32_t
window_last_done_commit_index( steamcompmgr_win_t *w )
{
	int32_t lastCommit = -1;
	for ( uint32_t i = 0; i < w->commit_queue.size(); i++ )
	{
		if ( w->commit_queue[ i ]->done )
		{
			lastCommit = i;
		}
	}

	return lastCommit;
}

static bool
window_has_commits( steamcompmgr_win_t *w )
{
	return window_last_done_commit_index( w ) != -1;
}

static void
get_window_last_done_commit( steamcompmgr_win_t *w, gamescope::Rc<commit_t> &commit )
{
	int32_t lastCommit = window_last_done_commit_index( w );

	if ( lastCommit == -1 )
	{
		return;
	}

	if ( commit != w->commit_queue[ lastCommit ] )
		commit = w->commit_queue[ lastCommit ];
}

static commit_t*
get_window_last_done_commit_peek( steamcompmgr_win_t *w )
{
	int32_t lastCommit = window_last_done_commit_index( w );

	if ( lastCommit == -1 )
	{
		return nullptr;
	}

	return w->commit_queue[ lastCommit ].get();
}

static int64_t
window_last_done_commit_id( steamcompmgr_win_t *w )
{
	if ( !w )
		return 0;

	commit_t *pCommit = get_window_last_done_commit_peek( w );
	if ( !pCommit )
		return 0;

	return pCommit->commitID;
}

// For Steam, etc.
static bool
window_wants_no_focus_when_mouse_hidden( steamcompmgr_win_t *w )
{
	return window_is_steam( w );
}

static bool
window_is_fullscreen( steamcompmgr_win_t *w )
{
	return w && ( window_is_steam( w ) || w->isFullscreen );
}

// The scaler's per-axis source -> output ratios. The arithmetic itself is
// gamescope::ComputeScalerRatios() (PointerMapping.h), pure and unit-tested;
// this wrapper only supplies the globals. It is the one formula behind both
// what is drawn (paint_window_commit(), MouseCursor::paint()) and where the
// absolute pointer lands in the game (wlserver_touchmotion(), through
// update_touch_scaling()'s cache), so the two cannot disagree per axis.
void calc_scale_factor_scaler(float &out_scale_x, float &out_scale_y, float sourceWidth, float sourceHeight)
{
	const gamescope::ScalerRatios r = gamescope::ComputeScalerRatios(
		g_upscaleScaler,
		(float)currentOutputWidth, (float)currentOutputHeight,
		(float)g_nNestedWidth, (float)g_nNestedHeight,
		sourceWidth, sourceHeight,
		g_flMaxWindowScale );
	out_scale_x = r.x;
	out_scale_y = r.y;
}

void calc_scale_factor(float &out_scale_x, float &out_scale_y, float sourceWidth, float sourceHeight)
{
	calc_scale_factor_scaler(out_scale_x, out_scale_y, sourceWidth, sourceHeight);

	out_scale_x *= globalScaleRatio;
	out_scale_y *= globalScaleRatio;
}

/**
 * Constructor for a cursor. It is hidden in the beginning (normally until moved by user).
 */
MouseCursor::MouseCursor(xwayland_ctx_t *ctx)
	: m_texture(nullptr)
	, m_dirty(true)
	, m_imageEmpty(false)
	, m_ctx(ctx)
{
	updateCursorFeedback( true );
}

void MouseCursor::UpdatePosition()
{
	wlserver_lock();
	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();
	m_bConstrained = !!pConstraint;
	if ( pConstraint && pConstraint->current.cursor_hint.enabled )
	{
		m_x = pConstraint->current.cursor_hint.x;
		m_y = pConstraint->current.cursor_hint.y;
	}
	else
	{
		m_x = wlserver.mouse_surface_cursorx;
		m_y = wlserver.mouse_surface_cursory;
	}
	wlserver_unlock();
}

void MouseCursor::checkSuspension()
{
	getTexture();

	if ( ShouldDrawCursor() )
	{
		const bool suspended = int64_t( get_time_in_nanos() ) - int64_t( wlserver.ulLastMovedCursorTime ) > int64_t( cursorHideTime );
		if (!wlserver.bCursorHidden && suspended) {
			wlserver.bCursorHidden = true;

			steamcompmgr_win_t *window = m_ctx->focus.inputFocusWindow;
			// Rearm warp count
			if (window)
			{
				// Move the cursor to the bottom right corner, just off screen if we can
				// if the window (ie. Steam) doesn't want hover/focus events.
				if ( window_wants_no_focus_when_mouse_hidden(window) )
				{
					wlserver_lock();
					wlserver_fake_mouse_pos( window->GetGeometry().nWidth - 1, window->GetGeometry().nHeight - 1 );
					wlserver_mousehide();
					wlserver_unlock();
				}
			}

			// We're hiding the cursor, force redraw if we were showing it
			if (window && !m_imageEmpty ) {
				hasRepaintNonBasePlane = true;
				nudge_steamcompmgr();
			}
		}
	}
	else
	{
		wlserver.bCursorHidden = false;
	}

	wlserver.bCursorHasImage = !m_imageEmpty;

	updateCursorFeedback();
}

void MouseCursor::setDirty()
{
	// We can't prove it's empty until checking again
	m_imageEmpty = false;
	m_dirty = true;
}

bool MouseCursor::setCursorImage(char *data, int w, int h, int hx, int hy)
{
	XRenderPictFormat *pictformat;
	Picture picture;
	XImage* ximage;
	Pixmap pixmap;
	Cursor cursor;
	GC gc;

	if (!(ximage = XCreateImage(
		m_ctx->dpy,
		DefaultVisual(m_ctx->dpy, DefaultScreen(m_ctx->dpy)),
		32, ZPixmap,
		0,
		data,
		w, h,
		32, 0)))
	{
		xwm_log.errorf("Failed to make ximage for cursor");
		goto error_image;
	}

	if (!(pixmap = XCreatePixmap(m_ctx->dpy, DefaultRootWindow(m_ctx->dpy), w, h, 32)))
	{
		xwm_log.errorf("Failed to make pixmap for cursor");
		goto error_pixmap;
	}

	if (!(gc = XCreateGC(m_ctx->dpy, pixmap, 0, NULL)))
	{
		xwm_log.errorf("Failed to make gc for cursor");
		goto error_gc;
	}

	XPutImage(m_ctx->dpy, pixmap, gc, ximage, 0, 0, 0, 0, w, h);

	if (!(pictformat = XRenderFindStandardFormat(m_ctx->dpy, PictStandardARGB32)))
	{
		xwm_log.errorf("Failed to create pictformat for cursor");
		goto error_pictformat;
	}

	if (!(picture = XRenderCreatePicture(m_ctx->dpy, pixmap, pictformat, 0, NULL)))
	{
		xwm_log.errorf("Failed to create picture for cursor");
		goto error_picture;
	}

	if (!(cursor = XRenderCreateCursor(m_ctx->dpy, picture, hx, hy)))
	{
		xwm_log.errorf("Failed to create cursor");
		goto error_cursor;
	}

	XDefineCursor(m_ctx->dpy, DefaultRootWindow(m_ctx->dpy), cursor);
	XFlush(m_ctx->dpy);
	setDirty();
	return true;

error_cursor:
	XRenderFreePicture(m_ctx->dpy, picture);
error_picture:
error_pictformat:
	XFreeGC(m_ctx->dpy, gc);
error_gc:
	XFreePixmap(m_ctx->dpy, pixmap);
error_pixmap:
	// XDestroyImage frees the data.
	XDestroyImage(ximage);
error_image:
	return false;
}

bool MouseCursor::setCursorImageByName(const char *name)
{
	int index = XmuCursorNameToIndex(name);
	if (index < 0)
		return false;

	Cursor cursor = XcursorShapeLoadCursor( m_ctx->dpy, index );

	XDefineCursor(m_ctx->dpy, DefaultRootWindow(m_ctx->dpy), cursor);
	XFlush(m_ctx->dpy);
	setDirty();
	return true;
}

int MouseCursor::x() const
{
	return m_x;
}

int MouseCursor::y() const
{
	return m_y;
}

bool MouseCursor::getTexture()
{
	uint64_t ulConnectorId = 0;
	if ( GetBackend()->GetCurrentConnector() )
		ulConnectorId = GetBackend()->GetCurrentConnector()->GetConnectorID();

	if ( ulConnectorId != m_ulLastConnectorId )
	{
		m_ulLastConnectorId = ulConnectorId;
		m_dirty = true;
	}

	if (!m_dirty) {
		return !m_imageEmpty;
	}

	auto *image = XFixesGetCursorImage(m_ctx->dpy);

	if (!image) {
		return false;
	}

	m_hotspotX = image->xhot;
	m_hotspotY = image->yhot;

	int nDesiredWidth = image->width;
	int nDesiredHeight = image->height;
	if ( g_nCursorScaleHeight > 0 )
	{
		GetDesiredSize( nDesiredWidth, nDesiredHeight );
	}

	uint32_t surfaceWidth;
	uint32_t surfaceHeight;
	glm::uvec2 surfaceSize = GetBackend()->CursorSurfaceSize( glm::uvec2{ (uint32_t)nDesiredWidth, (uint32_t)nDesiredHeight } );
	surfaceWidth = surfaceSize.x;
	surfaceHeight = surfaceSize.y;

	m_texture = nullptr;

	// Assume the cursor is fully translucent unless proven otherwise.
	bool bNoCursor = true;

	std::vector<uint32_t> cursorBuffer;

	int nContentWidth = image->width;
	int nContentHeight = image->height;

	if (image->width && image->height)
	{
		if ( nDesiredWidth < image->width || nDesiredHeight < image->height )
		{
			std::vector<uint32_t> pixels(image->width * image->height);
			for (int i = 0; i < image->height; i++)
			{
				for (int j = 0; j < image->width; j++)
				{
					pixels[i * image->width + j] = image->pixels[i * image->width + j];
				}
			} 
			std::vector<uint32_t> resizeBuffer( nDesiredWidth * nDesiredHeight );
			stbir_resize_uint8_srgb( (unsigned char *)pixels.data(),       image->width,  image->height,  0,
									 (unsigned char *)resizeBuffer.data(), nDesiredWidth, nDesiredHeight, 0,
									 4, 3, STBIR_FLAG_ALPHA_PREMULTIPLIED );

			cursorBuffer = std::vector<uint32_t>(surfaceWidth * surfaceHeight);
			for (int i = 0; i < nDesiredHeight; i++)
			{
				for (int j = 0; j < nDesiredWidth; j++)
				{
					cursorBuffer[i * surfaceWidth + j] = resizeBuffer[i * nDesiredWidth + j];
				}
			}

			m_hotspotX = ( m_hotspotX * nDesiredWidth ) / image->width;
			m_hotspotY = ( m_hotspotY * nDesiredHeight ) / image->height;

			nContentWidth = nDesiredWidth;
			nContentHeight = nDesiredHeight;
		}
		else
		{
			cursorBuffer = std::vector<uint32_t>(surfaceWidth * surfaceHeight);
			for (int i = 0; i < image->height; i++)
			{
				for (int j = 0; j < image->width; j++)
				{
					cursorBuffer[i * surfaceWidth + j] = image->pixels[i * image->width + j];
				}
			}
		}
	}

	for (uint32_t i = 0; i < surfaceHeight; i++)
	{
		for (uint32_t j = 0; j < surfaceWidth; j++)
		{
			if ( cursorBuffer[i * surfaceWidth + j] & 0xff000000 )
			{
				bNoCursor = false;
				break;
			}
		}
	}

	if (bNoCursor)
		cursorBuffer.clear();

	m_imageEmpty = bNoCursor;

	m_dirty = false;
	updateCursorFeedback();

	if (m_imageEmpty) {
		if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->GetNestedHints() )
			GetBackend()->GetCurrentConnector()->GetNestedHints()->SetCursorImage( nullptr );
		return false;
	}

	// cursor_override_game (opt-in, off by default -- Overlay/PanelCursor.cpp's
	// "Override game cursor" row): the game DID set a real cursor here --
	// m_imageEmpty is false, we already returned above otherwise -- so
	// substitute our own rasterised pointer for it instead of trusting
	// XFixesGetCursorImage(), on every repaint. Deliberately placed AFTER the
	// m_imageEmpty early-return above, never before it: a game that hid its
	// cursor (every first-person game during locked-pointer gameplay) must
	// still get no cursor -- overriding that would paint our triangle in the
	// middle of a crosshair the game drew into its own frame. See
	// superdoc/features/cursor-pipeline.md.
	if ( gamescope::GetCursorAppearance().bOverrideGame )
	{
		std::vector<uint32_t> vecOverrideBits;
		int nOverrideWidth = 0, nOverrideHeight = 0, nOverrideHotX = 0, nOverrideHotY = 0;
		if ( gamescope::overlay::CursorArt_Rasterise( vecOverrideBits, &nOverrideWidth, &nOverrideHeight, &nOverrideHotX, &nOverrideHotY ) )
		{
			glm::uvec2 overrideSurfaceSize = GetBackend()->CursorSurfaceSize( glm::uvec2{ (uint32_t)nOverrideWidth, (uint32_t)nOverrideHeight } );
			surfaceWidth = overrideSurfaceSize.x;
			surfaceHeight = overrideSurfaceSize.y;

			cursorBuffer.assign( (size_t)surfaceWidth * surfaceHeight, 0u );
			for ( int i = 0; i < nOverrideHeight && i < (int)surfaceHeight; i++ )
				for ( int j = 0; j < nOverrideWidth && j < (int)surfaceWidth; j++ )
					cursorBuffer[ (size_t)i * surfaceWidth + j ] = vecOverrideBits[ (size_t)i * nOverrideWidth + j ];

			nContentWidth = nOverrideWidth;
			nContentHeight = nOverrideHeight;
			// Honour the hotspot handling: the visible tip, not the game's
			// own hotspot, is what clicks should land on now that the
			// image itself is ours.
			m_hotspotX = nOverrideHotX;
			m_hotspotY = nOverrideHotY;
		}
		// If the rasteriser fails (degenerate geometry -- practically
		// unreachable at any UI-reachable scale/outline-width), fall
		// through and composite the game's own image instead: still a
		// real, visible cursor, unlike SetDefaultCursorImage()'s root
		// fallback, which must never go blank.
	}

	CVulkanTexture::createFlags texCreateFlags;
	texCreateFlags.bFlippable = true;
	if ( GetBackend()->SupportsPlaneHardwareCursor() )
	{
		texCreateFlags.bLinear = true; // cursor buffer needs to be linear
		// TODO: choose format & modifiers from cursor plane
	}

	m_texture = vulkan_create_texture_from_bits(surfaceWidth, surfaceHeight, nContentWidth, nContentHeight, DRM_FORMAT_ARGB8888, texCreateFlags, cursorBuffer.data());

	if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->GetNestedHints() )
	{
		auto info = std::make_shared<gamescope::INestedHints::CursorInfo>(
			gamescope::INestedHints::CursorInfo
			{
				.pPixels   = std::move( cursorBuffer ),
				// nContentWidth/Height and m_hotspotX/Y already equal
				// nDesiredWidth/Height and image->xhot/yhot in the
				// unoverridden case (both branches above keep them in
				// sync), and reflect the cursor_override_game substitution
				// when that's on -- so this stays correct either way
				// instead of quietly handing the host a mismatched size
				// for whichever image cursorBuffer actually now holds.
				.uWidth    = (uint32_t) nContentWidth,
				.uHeight   = (uint32_t) nContentHeight,
				.uXHotspot = (uint32_t) m_hotspotX,
				.uYHotspot = (uint32_t) m_hotspotY,
			});
		GetBackend()->GetCurrentConnector()->GetNestedHints()->SetCursorImage( std::move( info ) );
	}

	assert(m_texture);
	XFree(image);

	return true;
}

void MouseCursor::GetDesiredSize( int& nWidth, int &nHeight )
{
	int nSize = g_nBaseCursorScale;
	if ( g_nCursorScaleHeight > 0 )
	{
		nSize = nSize * floor(g_nOutputHeight / (float)g_nCursorScaleHeight);
		nSize = std::clamp( nSize, g_nBaseCursorScale, 256 );
	}

	nSize = std::min<int>( nSize, glm::compMin( GetBackend()->CursorSurfaceSize( glm::uvec2{ (uint32_t)nSize, (uint32_t)nSize } ) ) );

	nWidth = nSize;
	nHeight = nSize;
}

void MouseCursor::paint(steamcompmgr_win_t *window, steamcompmgr_win_t *fit, struct FrameInfo_t *frameInfo)
{
	if ( m_imageEmpty || wlserver.bCursorHidden )
		return;

	int winX = x();
	int winY = y();

	// Also need new texture
	if (!getTexture()) {
		return;
	}

	int32_t sourceWidth = window->GetGeometry().nWidth;
	int32_t sourceHeight = window->GetGeometry().nHeight;

	if ( fit )
	{
		// If we have an override window, try to fit it in as long as it won't make our scale go below 1.0.
		sourceWidth = std::max<int32_t>( sourceWidth, clamp<int>( fit->GetGeometry().nX - window->GetGeometry().nX + fit->GetGeometry().nWidth, 0, currentOutputWidth ) );
		sourceHeight = std::max<int32_t>( sourceHeight, clamp<int>( fit->GetGeometry().nY - window->GetGeometry().nY + fit->GetGeometry().nHeight, 0, currentOutputHeight ) );
	}

	float cursor_scale = 1.0f;
	if ( g_nCursorScaleHeight > 0 )
	{
		int nDesiredWidth, nDesiredHeight;
		GetDesiredSize( nDesiredWidth, nDesiredHeight );
		cursor_scale = nDesiredHeight / (float)m_texture->contentHeight();
	}
	cursor_scale = std::max(cursor_scale, 1.0f);

	float scaledX, scaledY;
	float currentScaleRatio_x = 1.0;
	float currentScaleRatio_y = 1.0;
	int cursorOffsetX, cursorOffsetY;

	calc_scale_factor(currentScaleRatio_x, currentScaleRatio_y, sourceWidth, sourceHeight);

	cursorOffsetX = (currentOutputWidth - sourceWidth * currentScaleRatio_x) / 2.0f;
	cursorOffsetY = (currentOutputHeight - sourceHeight * currentScaleRatio_y) / 2.0f;

	// Actual point on scaled screen where the cursor hotspot should be.
	// Compositing ignores the focused window's X11 origin, so the cursor
	// must also ignore it to stay consistent with the composited output.
	bool isFocusWindow = (window == m_ctx->focus.focusWindow);
	int32_t winOriginX = isFocusWindow ? 0 : window->GetGeometry().nX;
	int32_t winOriginY = isFocusWindow ? 0 : window->GetGeometry().nY;
	scaledX = (winX - winOriginX) * currentScaleRatio_x + cursorOffsetX;
	scaledY = (winY - winOriginY) * currentScaleRatio_y + cursorOffsetY;

	if ( zoomScaleRatio != 1.0 )
	{
		scaledX += ((sourceWidth / 2) - winX) * currentScaleRatio_x;
		scaledY += ((sourceHeight / 2) - winY) * currentScaleRatio_y;
	}

	// Apply the cursor offset inside the texture using the display scale
	scaledX = scaledX - (m_hotspotX * cursor_scale);
	scaledY = scaledY - (m_hotspotY * cursor_scale);

	FrameInfo_t::Layer_t *layer = frameInfo->layers.push();
	if ( !layer )
	{
		// superdoc/planning/requests-2026-09-05-round2.md item 2: was a
		// silent drop -- log it, rate-limited.
		static uint32_t s_nDropped = 0;
		if ( ( ++s_nDropped % 600 ) == 1 )
			xwm_log.warnf( "cursor layer dropped: layer budget full (%d/%d), %u drop(s) so far",
			                frameInfo->layers.count(), k_nMaxLayers, s_nDropped );
		return;
	}

	layer->opacity = 1.0;

	layer->scale.x = 1.0f / cursor_scale;
	layer->scale.y = 1.0f / cursor_scale;

	layer->offset.x = -scaledX;
	layer->offset.y = -scaledY;

	layer->zpos = g_zposCursor; // cursor, on top of both bottom layers
	layer->applyColorMgmt = false;

	layer->tex = m_texture;

	layer->filter = cursor_scale != 1.0f ? GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::NEAREST;
	layer->blackBorder = false;
	layer->ctm = nullptr;
	layer->hdr_metadata_blob = nullptr;
	layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

	layer->eAlphaBlendingMode = cv_overlay_unmultiplied_alpha ? ALPHA_BLENDING_MODE_COVERAGE : ALPHA_BLENDING_MODE_PREMULTIPLIED;
}

void MouseCursor::updateCursorFeedback( bool bForce )
{
	// Can't resolve this until cursor is un-dirtied.
	if ( m_dirty && !bForce )
		return;

	bool bVisible = !isHidden();

	if ( m_bCursorVisibleFeedback == bVisible && !bForce )
		return;

	uint32_t value = bVisible ? 1 : 0;

	XChangeProperty(m_ctx->dpy, m_ctx->root, m_ctx->atoms.gamescopeCursorVisibleFeedback, XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&value, 1 );

	m_bCursorVisibleFeedback = bVisible;
	m_needs_server_flush = true;
}

struct BaseLayerInfo_t
{
	float scale[2];
	float offset[2];
	float opacity;
	GamescopeUpscaleFilter filter;
	AlphaBlendingMode_t eAlphaBlendingMode = ALPHA_BLENDING_MODE_PREMULTIPLIED;
};

std::array< BaseLayerInfo_t, HELD_COMMIT_COUNT > g_CachedPlanes = {};

static void
paint_cached_base_layer(const gamescope::Rc<commit_t>& commit, const BaseLayerInfo_t& base, struct FrameInfo_t *frameInfo, float flOpacityScale, bool bOverrideOpacity )
{
	FrameInfo_t::Layer_t *layer = frameInfo->layers.push();
	if ( !layer )
	{
		// superdoc/planning/requests-2026-09-05-round2.md item 2: was a
		// silent drop -- log it, rate-limited.
		static uint32_t s_nDropped = 0;
		if ( ( ++s_nDropped % 600 ) == 1 )
			xwm_log.warnf( "base layer dropped: layer budget full (%d/%d), %u drop(s) so far",
			                frameInfo->layers.count(), k_nMaxLayers, s_nDropped );
		return;
	}

	layer->scale.x = base.scale[0];
	layer->scale.y = base.scale[1];
	layer->offset.x = base.offset[0];
	layer->offset.y = base.offset[1];
	layer->opacity = bOverrideOpacity ? flOpacityScale : base.opacity * flOpacityScale;

	layer->colorspace = commit->colorspace();
	layer->hdr_metadata_blob = nullptr;
	if (commit->feedback)
	{
		layer->hdr_metadata_blob = commit->feedback->hdr_metadata_blob;
	}
	layer->ctm = nullptr;
	if (layer->colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB)
		layer->ctm = s_scRGB709To2020Matrix;
	layer->tex = commit->vulkanTex;

	layer->filter = base.filter;
	layer->eAlphaBlendingMode = base.eAlphaBlendingMode;
	layer->blackBorder = true;
}

namespace PaintWindowFlag
{
	static const uint32_t BasePlane = 1u << 0;
	static const uint32_t FadeTarget = 1u << 1;
	static const uint32_t NotificationMode = 1u << 2;
	static const uint32_t DrawBorders = 1u << 3;
	static const uint32_t NoScale = 1u << 4;
	static const uint32_t NoFilter = 1u << 5;
	static const uint32_t CoverageMode = 1u << 6;
	static const uint32_t ClampToOutput = 1u << 7;
}
using PaintWindowFlags = uint32_t;

wlserver_vk_swapchain_feedback* steamcompmgr_get_base_layer_swapchain_feedback()
{
	if ( g_HeldCommits[ HELD_COMMIT_BASE ] == nullptr )
		return nullptr;

	if ( !g_HeldCommits[ HELD_COMMIT_BASE ]->feedback )
		return nullptr;

	return &(*g_HeldCommits[ HELD_COMMIT_BASE ]->feedback);
}

gamescope::ConVar<bool> cv_paint_debug_pause_base_plane( "paint_debug_pause_base_plane", false, "Pause updates to the base plane." );

// See steamcompmgr.hpp -- read by Overlay/FpsDisplay.cpp for the crosshair.
uint32_t g_uBaseLayerSourceWidth = 0;
uint32_t g_uBaseLayerSourceHeight = 0;

static FrameInfo_t::Layer_t *
paint_window_commit( const gamescope::Rc<commit_t> &lastCommit, steamcompmgr_win_t *w, steamcompmgr_win_t *scaleW, struct FrameInfo_t *frameInfo,
			  MouseCursor *cursor, PaintWindowFlags flags = 0, float flOpacityScale = 1.0f, steamcompmgr_win_t *fit = nullptr )

{
	int32_t sourceWidth, sourceHeight;
	int32_t baseWidth, baseHeight;
	int drawXOffset = 0, drawYOffset = 0;
	float currentScaleRatio_x = 1.0;
	float currentScaleRatio_y = 1.0;
	float baseScaleRatio_x = 1.0;
	float baseScaleRatio_y = 1.0;

	if ( !GetBackend()->ShouldFitWindows() )
		fit = nullptr;

	// Exit out if we have no window or
	// no commit.
	//
	// We may have no commit if we're an overlay,
	// in which case, we don't want to add it,
	// or in the case of the base plane, this is our
	// first ever frame so we have no cached base layer
	// to hold on to, so we should not add a layer in that
	// instance either.
	if (!w || lastCommit == nullptr)
		return nullptr;

	// Base plane will stay as tex=0 if we don't have contents yet, which will
	// make us fall back to compositing and use the Vulkan null texture

	FrameInfo_t::Layer_t *layer = frameInfo->layers.push();
	if ( !layer )
	{
		// superdoc/planning/requests-2026-09-05-round2.md item 2: was a
		// silent drop -- log it, rate-limited.
		static uint32_t s_nDropped = 0;
		if ( ( ++s_nDropped % 600 ) == 1 )
			xwm_log.warnf( "window layer dropped: layer budget full (%d/%d), %u drop(s) so far",
			                frameInfo->layers.count(), k_nMaxLayers, s_nDropped );
		return nullptr;
	}

	layer->filter = ( flags & PaintWindowFlag::NoFilter ) ? GamescopeUpscaleFilter::LINEAR : g_upscaleFilter;

	layer->tex = lastCommit->GetTexture( layer->filter, g_upscaleScaler, layer->colorspace );

	if ( layer == &frameInfo->layers.get( 0 ) )
	{
		frameInfo->ulBaseCommitID = lastCommit->commitID;
		frameInfo->ulBaseCommitNs = lastCommit->present_time;
	}
	// The menu's live game picture needs the frame before the effects, and a paused game
	// brings no new one, so the pre-emptively upscaled (and graded) copy is not used then.
	if ( layer == &frameInfo->layers.get( 0 ) && lastCommit->upscaledTexture && gamescope::overlay::LiveView_Wanted() )
	{
		layer->tex = lastCommit->vulkanTex;
		layer->colorspace = lastCommit->colorspace();
	}

	// Issue #20 fix: if GetTexture() above handed back
	// lastCommit->upscaledTexture (the commit was pre-emptively upscaled,
	// see ShouldPreemptivelyUpscale() and the vulkan_composite() call
	// around HELD_COMMIT_BASE import below), that texture already went
	// through vulkan_composite()'s layer-0 effect passes -- the native
	// effects pre-pass and ReShade, pre-upscale, at source resolution -- as
	// part of building it. Tell vulkan_composite() not to run them on it
	// again here at (now) output resolution; see the flag's comment in
	// rendervulkan.hpp for why re-running ReShade caused an unrecoverable
	// black screen (per-frame full pipeline recompilation), and re-running
	// the native pass would double-apply every effect. This is the flag's
	// ONLY writer: vulkan_composite() reads it and never touches the struct
	// it is given, so the flag describes the texture this code put in layer
	// 0 and nothing else.
	if ( layer == &frameInfo->layers.get( 0 ) &&
		 lastCommit->upscaledTexture &&
		 lastCommit->upscaledTexture->pTexture == layer->tex )
		frameInfo->bBaseLayerEffectsApplied = true;

	if ( flags & PaintWindowFlag::NoScale )
	{
		sourceWidth = currentOutputWidth;
		sourceHeight = currentOutputHeight;
	}
	else
	{
		// If w == scaleW, then scale the window by the committed buffer size
		// instead of the window size.
		//
		// Some games like Halo Infinite still make swapchains that are eg.
		// 3840x2160 on a 720p window if you do borderless fullscreen.
		//
		// Typically XWayland would do a blit here to avoid that, but when we
		// are using the bypass layer, we don't get that, so we need to handle
		// this case explicitly.
		if (w == scaleW) {
			sourceWidth = layer->tex->width();
			sourceHeight = layer->tex->height();

			baseWidth = lastCommit->vulkanTex->width();
			baseHeight = lastCommit->vulkanTex->height();
		} else {
			sourceWidth = scaleW->GetGeometry().nWidth;
			sourceHeight = scaleW->GetGeometry().nHeight;

			baseWidth = sourceWidth;
			baseHeight = sourceHeight;
		}

		if ( fit )
		{
			// If we have an override window, try to fit it in as long as it won't make our scale go below 1.0.
			int32_t fitX = fit->GetGeometry().nX - scaleW->GetGeometry().nX;
			int32_t fitY = fit->GetGeometry().nY - scaleW->GetGeometry().nY;
			sourceWidth = std::max<uint32_t>( sourceWidth, clamp<int>( fitX + fit->GetGeometry().nWidth, 0, currentOutputWidth ) );
			sourceHeight = std::max<uint32_t>( sourceHeight, clamp<int>( fitY + fit->GetGeometry().nHeight, 0, currentOutputHeight ) );

			baseWidth = std::max<uint32_t>( baseWidth, clamp<int>( fitX + fit->GetGeometry().nWidth, 0, currentOutputWidth ) );
			baseHeight = std::max<uint32_t>( baseHeight, clamp<int>( fitY + fit->GetGeometry().nHeight, 0, currentOutputHeight ) );
		}
	}

	// The game's own buffer size, for the crosshair's Apply Scaling (see
	// steamcompmgr.hpp). baseWidth/baseHeight rather than sourceWidth/
	// sourceHeight: the latter is the (possibly pre-emptively upscaled)
	// texture actually in the layer, the former the raw commit.
	if ( flags & PaintWindowFlag::BasePlane )
	{
		g_uBaseLayerSourceWidth = (uint32_t)std::max( baseWidth, 0 );
		g_uBaseLayerSourceHeight = (uint32_t)std::max( baseHeight, 0 );
	}

	// Compositing ignores the base window's origin, so position overrides relative to it.
	int32_t winOffsetX = w->GetGeometry().nX - scaleW->GetGeometry().nX;
	int32_t winOffsetY = w->GetGeometry().nY - scaleW->GetGeometry().nY;

	// Some clients position dropdowns slightly outside the output and close them
	// if the window manager moves them. Leave their X11 geometry alone and clamp
	// only the composited position.
	if ( flags & PaintWindowFlag::ClampToOutput )
	{
		winOffsetX = std::max( winOffsetX, 0 );
		winOffsetY = std::max( winOffsetY, 0 );
	}

	bool offset = ( ( winOffsetX || winOffsetY ) && w != scaleW );

	if (sourceWidth != (int32_t)currentOutputWidth || sourceHeight != (int32_t)currentOutputHeight || offset || globalScaleRatio != 1.0f)
	{
		calc_scale_factor(currentScaleRatio_x, currentScaleRatio_y, sourceWidth, sourceHeight);

		drawXOffset = ((int)currentOutputWidth - (int)sourceWidth * currentScaleRatio_x) / 2.0f;
		drawYOffset = ((int)currentOutputHeight - (int)sourceHeight * currentScaleRatio_y) / 2.0f;

		if ( w != scaleW )
		{
			drawXOffset += winOffsetX * currentScaleRatio_x;
			drawYOffset += winOffsetY * currentScaleRatio_y;
		}

		calc_scale_factor(baseScaleRatio_x, baseScaleRatio_y, baseWidth, baseHeight);
		if ( zoomScaleRatio != 1.0 )
		{
			drawXOffset += (((int)baseWidth / 2) - (cursor ? cursor->x() : 0)) * baseScaleRatio_x;
			drawYOffset += (((int)baseHeight / 2) - (cursor ? cursor->y() : 0)) * baseScaleRatio_y;
		}
	}

	layer->opacity = ( (w->isOverlay || w->isExternalOverlay) ? w->opacity / (float)OPAQUE : 1.0f ) * flOpacityScale;

	layer->scale.x = 1.0 / currentScaleRatio_x;
	layer->scale.y = 1.0 / currentScaleRatio_y;

	layer->offset.x = -drawXOffset;
	layer->offset.y = -drawYOffset;

	layer->blackBorder = flags & PaintWindowFlag::DrawBorders;

	layer->applyColorMgmt = g_ColorMgmt.pending.enabled;
	layer->zpos = g_zposBase;

	if ( w != scaleW )
	{
		layer->zpos = g_zposOverride;
	}

	if ( w->isOverlay || w->isSteamStreamingClient )
	{
		layer->zpos = g_zposOverlay;
	}
	if ( w->isExternalOverlay )
	{
		layer->zpos = g_zposExternalOverlay;
	}

	layer->hdr_metadata_blob = nullptr;
	if (lastCommit->feedback)
	{
		layer->hdr_metadata_blob = lastCommit->feedback->hdr_metadata_blob;
	}
	layer->ctm = nullptr;
	if (layer->colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB)
		layer->ctm = s_scRGB709To2020Matrix;

	if (layer->filter == GamescopeUpscaleFilter::PIXEL)
	{
		// Don't bother doing more expensive filtering if we are sharp + integer.
		if (float_is_integer(currentScaleRatio_x) && float_is_integer(currentScaleRatio_y))
			layer->filter = GamescopeUpscaleFilter::NEAREST;
	}

	layer->eAlphaBlendingMode = ( flags & PaintWindowFlag::CoverageMode ) ? ALPHA_BLENDING_MODE_COVERAGE : ALPHA_BLENDING_MODE_PREMULTIPLIED;

	return layer;
}

static void
paint_window(steamcompmgr_win_t *w, steamcompmgr_win_t *scaleW, struct FrameInfo_t *frameInfo,
			  MouseCursor *cursor, PaintWindowFlags flags = 0, float flOpacityScale = 1.0f, steamcompmgr_win_t *fit = nullptr )
{
	gamescope::Rc<commit_t> lastCommit;
	if ( w )
		get_window_last_done_commit( w, lastCommit );

	if ( flags & PaintWindowFlag::BasePlane )
	{
		if ( lastCommit == nullptr || cv_paint_debug_pause_base_plane )
		{
			// If we're the base plane and have no valid contents
			// pick up that buffer we've been holding onto if we have one.
			if ( g_HeldCommits[ HELD_COMMIT_BASE ] != nullptr )
			{
				paint_cached_base_layer( g_HeldCommits[ HELD_COMMIT_BASE ], g_CachedPlanes[ HELD_COMMIT_BASE ], frameInfo, flOpacityScale, true );
				return;
			}
		}
		else
		{
			if ( g_bPendingFade )
			{
				fadeOutStartTime = get_time_in_milliseconds();
				g_bPendingFade = false;
			}
		}
	}

	FrameInfo_t::Layer_t *layer = paint_window_commit( lastCommit, w, scaleW, frameInfo, cursor, flags, flOpacityScale, fit );

	if ( layer && ( flags & PaintWindowFlag::BasePlane ) )
	{
		BaseLayerInfo_t basePlane = {};
		basePlane.scale[0] = layer->scale.x;
		basePlane.scale[1] = layer->scale.y;
		basePlane.offset[0] = layer->offset.x;
		basePlane.offset[1] = layer->offset.y;
		basePlane.opacity = layer->opacity;
		basePlane.filter = layer->filter;
		basePlane.eAlphaBlendingMode = layer->eAlphaBlendingMode;

		g_CachedPlanes[ HELD_COMMIT_BASE ] = basePlane;
		if ( !(flags & PaintWindowFlag::FadeTarget) )
			g_CachedPlanes[ HELD_COMMIT_FADE ] = basePlane;

		g_uCurrentBasePlaneCommitID = lastCommit->commitID;
		g_ulCurrentBasePlanePresentNs = lastCommit->present_time;
		s_DelayFacts.ulNewest = lastCommit->present_time;
		s_DelayFacts.ulReceived = lastCommit->ulReceivedNs;
		s_DelayFacts.bHeld = lastCommit->fifo;
		s_DelayFacts.bReady = lastCommit->ulReadyPass != 0;
		s_DelayFacts.bReadySamePass = lastCommit->ulReadyPass == s_ulLoopPass;
		s_DelayFacts.bReadyInTick = lastCommit->bReadyInTick;
		g_uCurrentBasePlaneAppID = lastCommit->appID;
		g_bCurrentBasePlaneIsFifo = lastCommit->IsPerfOverlayFIFO();
	}
}

bool g_bFirstFrame = true;

static bool is_fading_out()
{
	return fadeOutStartTime || g_bPendingFade;
}

// Publish the just-painted input-focus layer's transform as the absolute
// pointer mapping (focusedWindowScaleX/Y, focusedWindowOffsetX/Y -- read by
// wlserver_touchmotion()/wlserver_touchdown() on the input threads).
//
// Requests 2026-09-05 item 10: the four floats used to be written bare, and
// nothing noticed when they moved. The mapping moves whenever the base layer
// is drawn differently -- a runtime resolution change from the Display >
// Resolution area (steamcompmgr_set_nested_mode()) resizes the game window
// and, under --scaler stretch, changes the per-axis scale; a fit override
// appearing changes the offset. The host pointer has not moved, but the
// game-space point under it has, and until the next host motion event the
// client kept the OLD game-space position: with force-grab off that is the
// cursor "recognised in the wrong place" the moment the mode changes. Now the
// write happens under the wlserver lock (the readers hold it), and when the
// mapping actually changed the client's pointer is re-derived from the last
// host sample -- wlserver_resync_absolute_pointer() -- so the game sees the
// pointer where the host pointer really is, without waiting for a motion.
//
// Why compare first: this runs once or twice per painted frame, and the
// values only change on the events above, so the common frame costs four
// float compares and no lock. The compare is race-free because this thread
// is the only writer.
static void update_touch_scaling( const struct FrameInfo_t *frameInfo )
{
	if ( !frameInfo->layers.count() )
		return;

	const FrameInfo_t::Layer_t &layer = frameInfo->layers.get( frameInfo->layers.count() - 1 );

	if ( focusedWindowScaleX == layer.scale.x &&
		 focusedWindowScaleY == layer.scale.y &&
		 focusedWindowOffsetX == layer.offset.x &&
		 focusedWindowOffsetY == layer.offset.y )
		return;

	wlserver_lock();
	focusedWindowScaleX = layer.scale.x;
	focusedWindowScaleY = layer.scale.y;
	focusedWindowOffsetX = layer.offset.x;
	focusedWindowOffsetY = layer.offset.y;
	wlserver_resync_absolute_pointer();
	wlserver_unlock();
}

#if HAVE_PIPEWIRE
static void pick_decoration_windows( focus_t *pFocus );
static void carry_override_underlay( focus_t *pFocus, steamcompmgr_win_t *pPreviousOverride, steamcompmgr_win_t *pPreviousUnderlay );

// Swept on window destroy so the repick can carry its override pointers forward.
static focus_t s_PipewireFocus{};

static void paint_pipewire()
{
	static struct pipewire_buffer *s_pPipewireBuffer = nullptr;

	// If the stream stopped/changed, and the underlying pw_buffer was thus
	// destroyed, then destroy this buffer and grab a new one.
	if ( s_pPipewireBuffer && s_pPipewireBuffer->IsStale() )
	{
		pipewire_destroy_buffer( s_pPipewireBuffer );
		s_pPipewireBuffer = nullptr;
	}

	// Queue up a buffer with some metadata.
	if ( !s_pPipewireBuffer )
		s_pPipewireBuffer = dequeue_pipewire_buffer();

	if ( !s_pPipewireBuffer || !s_pPipewireBuffer->texture )
		return;

	struct FrameInfo_t frameInfo = {};
	frameInfo.applyOutputColorMgmt = true;
	frameInfo.outputEncodingEOTF   = EOTF_Gamma22;
	frameInfo.allowVRR             = false;
	frameInfo.bFadingOut           = false;

	// Apply screenshot-style color management.
	for ( uint32_t nInputEOTF = 0; nInputEOTF < EOTF_Count; nInputEOTF++ )
	{
		frameInfo.lut3D[nInputEOTF]     = g_ScreenshotColorMgmtLuts[nInputEOTF].vk_lut3d;
		frameInfo.shaperLut[nInputEOTF] = g_ScreenshotColorMgmtLuts[nInputEOTF].vk_lut1d;
	}

	const uint64_t ulFocusAppId = s_pPipewireBuffer->gamescope_info.focus_appid;

	focus_t *pFocus = nullptr;
	if ( ulFocusAppId )
	{
		static uint64_t s_ulLastFocusAppId = 0;

		bool bAppIdChange = ulFocusAppId != s_ulLastFocusAppId;
		if ( bAppIdChange )
		{
			xwm_log.infof( "Exposing appid %lu (%u 32-bit) focus-wise on pipewire stream.", ulFocusAppId, uint32_t( ulFocusAppId ) );
			s_ulLastFocusAppId = ulFocusAppId;
		}

		if ( s_PipewireFocus.IsDirty() || bAppIdChange )
		{
			std::vector<steamcompmgr_win_t *> vecPossibleFocusWindows = GetGlobalPossibleFocusWindows();

			steamcompmgr_win_t *pPreviousOverride = s_PipewireFocus.overrideWindow;
			steamcompmgr_win_t *pPreviousUnderlay = s_PipewireFocus.overrideUnderlayWindow;

			std::vector<uint32_t> vecAppIds{ uint32_t( ulFocusAppId ) };
			pick_primary_focus_and_override( &s_PipewireFocus, None, vecPossibleFocusWindows, false, vecAppIds, 0, gamescope::VirtualConnectorStrategies::SteamControlled );
			pick_decoration_windows( &s_PipewireFocus );
			carry_override_underlay( &s_PipewireFocus, pPreviousOverride, pPreviousUnderlay );
		}
		pFocus = &s_PipewireFocus;
	}
	else
	{
		pFocus = GetCurrentFocus();
	}

	if ( !pFocus->focusWindow )
		return;

	const bool bAppIdMatches = !ulFocusAppId || pFocus->focusWindow->appID == ulFocusAppId;
	if ( !bAppIdMatches )
		return;

	// If the commits are the same as they were last time, don't repaint and don't push a new buffer on the stream.
	static uint64_t s_ulLastFocusCommitId = 0;
	static uint64_t s_ulLastOverrideCommitId = 0;
	static uint64_t s_ulLastUnderlayCommitId = 0;
	static uint64_t s_ulLastDecorationCommitId = 0;

	uint64_t ulFocusCommitId = window_last_done_commit_id( pFocus->focusWindow );
	uint64_t ulOverrideCommitId = window_last_done_commit_id( pFocus->overrideWindow );
	uint64_t ulUnderlayCommitId = window_last_done_commit_id( pFocus->overrideUnderlayWindow );

	// Combine the decoration commits so damage to any of them, or a change
	// in the set itself, pushes a new frame.
	uint64_t ulDecorationCommitId = 0;
	for ( steamcompmgr_win_t *decoration : pFocus->decorationWindows )
		ulDecorationCommitId = ulDecorationCommitId * 31 + window_last_done_commit_id( decoration );

	if ( ulFocusCommitId == s_ulLastFocusCommitId &&
	     ulOverrideCommitId == s_ulLastOverrideCommitId &&
	     ulUnderlayCommitId == s_ulLastUnderlayCommitId &&
	     ulDecorationCommitId == s_ulLastDecorationCommitId )
		return;

	s_ulLastFocusCommitId = ulFocusCommitId;
	s_ulLastOverrideCommitId = ulOverrideCommitId;
	s_ulLastUnderlayCommitId = ulUnderlayCommitId;
	s_ulLastDecorationCommitId = ulDecorationCommitId;

	uint32_t uWidth = s_pPipewireBuffer->texture->width();
	uint32_t uHeight = s_pPipewireBuffer->texture->height();

	const uint32_t uCompositeDebugBackup = g_uCompositeDebug;
	const uint32_t uBackupWidth = currentOutputWidth;
	const uint32_t uBackupHeight = currentOutputHeight;

	g_uCompositeDebug = 0;
	currentOutputWidth = uWidth;
	currentOutputHeight = uHeight;

	// Paint the windows we have onto the Pipewire stream.
	paint_window( pFocus->focusWindow, pFocus->focusWindow, &frameInfo, nullptr, 0, 1.0f, pFocus->overrideWindow );

	if ( pFocus->overrideUnderlayWindow && !pFocus->focusWindow->isSteamStreamingClient )
		paint_window( pFocus->overrideUnderlayWindow, pFocus->focusWindow, &frameInfo, nullptr, PaintWindowFlag::NoFilter, 1.0f, pFocus->overrideWindow );

	if ( pFocus->overrideWindow && !pFocus->focusWindow->isSteamStreamingClient )
		paint_window( pFocus->overrideWindow, pFocus->focusWindow, &frameInfo, nullptr,
			PaintWindowFlag::NoFilter | PaintWindowFlag::ClampToOutput, 1.0f, pFocus->overrideWindow );

	if ( !pFocus->focusWindow->isSteamStreamingClient )
	{
		// Leave room for the overlay painted below.
		const int nReservedLayers = ( !ulFocusAppId && pFocus->overlayWindow && pFocus->overlayWindow->opacity ) ? 1 : 0;

		for ( steamcompmgr_win_t *decoration : pFocus->decorationWindows )
		{
			if ( frameInfo.layers.count() >= k_nMaxLayers - nReservedLayers )
				break;

			if ( decoration->opacity )
				paint_window( decoration, pFocus->focusWindow, &frameInfo, nullptr, PaintWindowFlag::NoFilter, 1.0f, decoration );
		}
	}

	if ( !ulFocusAppId && pFocus->overlayWindow && pFocus->overlayWindow->opacity )
	{
		paint_window( pFocus->overlayWindow, pFocus->overlayWindow, &frameInfo, nullptr, PaintWindowFlag::DrawBorders | PaintWindowFlag::NoFilter |
				( cv_overlay_unmultiplied_alpha ? PaintWindowFlag::CoverageMode : 0 )  );
	}

	gamescope::Rc<CVulkanTexture> pRGBTexture = s_pPipewireBuffer->texture->isYcbcr()
		? vulkan_acquire_capture_texture( uWidth, uHeight, false, vulkan_get_rgb10_capture_format() )
		: gamescope::Rc<CVulkanTexture>{ s_pPipewireBuffer->texture };

	gamescope::Rc<CVulkanTexture> pYUVTexture = s_pPipewireBuffer->texture->isYcbcr() ? s_pPipewireBuffer->texture : nullptr;


	std::optional<uint64_t> oPipewireSequence = vulkan_screenshot( &frameInfo, pRGBTexture, pYUVTexture );
	// If we ever want the fat compositing path, use this.
	//std::optional<uint64_t> oPipewireSequence = vulkan_composite( &frameInfo, s_pPipewireBuffer->texture, false, pRGBTexture, false );

	g_uCompositeDebug = uCompositeDebugBackup;

	currentOutputWidth = uBackupWidth;
	currentOutputHeight = uBackupHeight;

	if ( oPipewireSequence )
	{
		vulkan_wait( *oPipewireSequence, true );

		push_pipewire_buffer( s_pPipewireBuffer );
		s_pPipewireBuffer = nullptr;
	}
}
#endif

gamescope::ConVar<int> cv_cursor_composite{ "cursor_composite", 1, "0 = Never composite a cursor. 1 = Composite cursor when not nested. 2 = Always composite a cursor manually" };
bool ShouldDrawCursor()
{
	if ( cv_cursor_composite == 2 )
		return true;

	if ( cv_cursor_composite == 0 )
		return false;

	if ( g_bForceRelativeMouse )
		return true;

	global_focus_t *pFocus = GetCurrentFocus();
	if ( !pFocus )
		return false;

	if ( !pFocus->GetNestedHints() )
		return true;

	return pFocus->GetNestedHints()->ShouldPaintCursor();
}

static void ForwardVROverlayTargets()
{
	gamescope_xwayland_server_t *server = NULL;
	for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
	{
		for ( steamcompmgr_win_t *w = server->ctx->list; w; w = w->xwayland().next )
		{
			if ( w->oulTargetVROverlay && w->bNeedsForwarding )
			{
				gamescope::Rc<commit_t> lastCommit;
				get_window_last_done_commit( w, lastCommit );
				if ( !lastCommit )
					continue;

                gamescope::IBackendFb* pFb = lastCommit->vulkanTex->GetBackendFb();
				if ( !pFb )
					continue;

				const uint64_t ulOverlayHandle = *w->oulTargetVROverlay;
				GetBackend()->ForwardFramebuffer( w->pForwarderPlane, pFb, &ulOverlayHandle );

				w->bNeedsForwarding = false;
			}
		}
	}

	gpuvis_trace_printf( "Forward VR Overlays" );
}

gamescope::ConVar<bool> cv_paint_primary_plane{ "paint_primary_plane", true };
gamescope::ConVar<bool> cv_paint_override_redirect_plane{ "paint_override_redirect_plane", true };
gamescope::ConVar<bool> cv_paint_steam_overlay_plane{ "paint_steam_overlay_plane", true };
gamescope::ConVar<bool> cv_paint_external_overlay_plane{ "paint_external_overlay_plane", true };
gamescope::ConVar<bool> cv_paint_cursor_plane{ "paint_cursor_plane", true };
gamescope::ConVar<bool> cv_paint_mura_plane{ "paint_mura_plane", true };

// Why a picture is drawn and not passed on: the conditions of the backends' Present(). Not the HUD,
// which paint_all() knows.
static uint32_t DelayProfile_Why( const FrameInfo_t &frameInfo )
{
	uint32_t uWhy = 0;
	const FrameInfo_t::Layer_t &base = frameInfo.layers.get( 0 );
	const bool bScaled = !close_enough( base.scale.x, 1.0f ) || !close_enough( base.scale.y, 1.0f );
	if ( frameInfo.useFSRLayer0 ) uWhy |= delayprofile::kFsr;
	if ( frameInfo.useNISLayer0 ) uWhy |= delayprofile::kNis;
	if ( ( g_upscaleFilter == GamescopeUpscaleFilter::NEAREST || g_upscaleFilter == GamescopeUpscaleFilter::PIXEL ) && bScaled )
		uWhy |= delayprofile::kFilter;
	if ( frameInfo.zoom.bActive && !frameInfo.zoom.bPlaced ) uWhy |= delayprofile::kZoom;
	if ( frameInfo.blurLayer0 ) uWhy |= delayprofile::kBlur;
	if ( frameInfo.bFadingOut ) uWhy |= delayprofile::kFade;
	if ( g_bColorSliderInUse ) uWhy |= delayprofile::kColor;
	if ( vulkan_user_effect_active() ) uWhy |= delayprofile::kReshade;
	if ( g_bOutputHDREnabled && g_bHDRItmEnable ) uWhy |= delayprofile::kHdr;
	if ( vulkan_native_effects_active() ) uWhy |= delayprofile::kEffects;
	if ( fghost::RenderWanted() && fghost::GetConfig().enabled ) uWhy |= delayprofile::kFrameGen;
	if ( fghost::RenderWanted() && fghost::GetBlurConfig().enabled ) uWhy |= delayprofile::kMotionBlur;
	return uWhy;
}

// Whether anything would be drawn for this picture, or the game's own go to the output: the rule of
// the nested Wayland and the DRM backend's Present(). frameInfo: without the menu.
static bool DelayProfile_Drawn( uint32_t uWhy, const FrameInfo_t &frameInfo )
{
	if ( uWhy || cv_composite_force || frameInfo.bNeedsDestinationBlend || GetBackend()->UsesVulkanSwapchain()
		|| ( g_uCompositeDebug & CompositeDebugFlag::Heatmap ) || ( GetBackend()->IsSessionBased() && g_uOutputRotation != 0 ) )
		return true;
	for ( int i = 0; i < frameInfo.layers.count(); i++ )
	{
		const FrameInfo_t::Layer_t &layer = frameInfo.layers.get( i );
		if ( !layer.tex || !layer.tex->GetBackendFb() )
			return true;
	}
	return false;
}

static void DelayProfile_Play( const delayprofile::Paint &p )
{
	if ( delayprofile::Global().Note( p ) )
		delayprofile::InMenu().Played( delayprofile::Global(), p.ulEnd );
}

// The rest of a delay profiler sample, after Present() (superdoc/features/delay-profiler.md).
// ulContent: the moment frame generation or motion blur made the picture for, 0 = a game frame as it
// is. bMenu: the menu was in it, bPlayDrawn: without it something would be drawn all the same.
static void DelayProfile_Note( delayprofile::Paint &p, bool bNewGameFrame, uint64_t ulContent, bool bMenu, bool bPlayDrawn )
{
	const uint64_t ulArrived = bNewGameFrame ? s_DelayArrivals.Take( g_ulCurrentBasePlanePresentNs ) : 0;
	p.bPaced = ulContent != 0;
	p.ulReady = p.bPaced ? ulContent : ulArrived;
	if ( p.bPaced && ulArrived && ulArrived <= p.ulStart )
		p.flOwnWaitMs = float( ( p.ulStart - ulArrived ) / 1e6 );
	p.bOnArrival = s_ePaintCause == PaintCause_t::Other;
	p.bDesktop = !GetBackend()->IsSessionBased();
	p.flLeadMs = float( GetVBlankTimer().GetLastLead() / 1e6 );
	p.facts = s_DelayFacts;

	p.uEffects = p.uWhy & delayprofile::kEffects ? g_nativeEffects.Bits() : 0;
	if ( p.uWhy & delayprofile::kMotionBlur )
		p.flBlurMs = p.bPaced ? s_flFGPaintBlurMs : 0.0f;
	p.facts.bGenerating = p.bPaced && ( p.uWhy & delayprofile::kFrameGen );
	if ( bMenu )
	{
		p.bComposited = bPlayDrawn;
		delayprofile::InMenu().Note( p, delayprofile::Global().Read() );
		return;
	}
	p.bComposited = GetVBlankTimer().WasCompositing();
	// Taken in the pass that imported it and painted at once: what that saved shows when the
	// loop wakes next.
	if ( p.facts.bReadySamePass && p.facts.eCause == delaysave::Cause::Arrival )
	{
		s_DelayPending = p;
		s_bDelayPending = true;
		return;
	}
	DelayProfile_Play( p );
}

static void
paint_all( global_focus_t *pFocus, bool async )
{
	if ( !pFocus )
		return;

	gamescope::IBackendConnector *pConnector = pFocus->pVirtualConnector.get();
	if ( !pConnector )
		pConnector = GetBackend()->GetCurrentConnector();

	gamescope_xwayland_server_t *root_server = wlserver_get_xwayland_server(0);
	xwayland_ctx_t *root_ctx = root_server->ctx.get();

	static long long int paintID = 0;

	g_ulCurrentBasePlanePresentNs = 0;   // set again when this paint draws a base plane
	// The delay profiler (DelayProfile.h).
	delayprofile::Paint profile;
	profile.ulStart = get_time_in_nanos();
	std::optional<FrameInfo_t> oPlay;   // while the menu is open: this picture without it
	double flMenuCpu = 0;

	update_color_mgmt();

	paintID++;
	gpuvis_trace_begin_ctx_printf( paintID, "paint_all" );
	steamcompmgr_win_t	*w;
	steamcompmgr_win_t	*overlay;
	steamcompmgr_win_t *externalOverlay;
	steamcompmgr_win_t	*notification;
	steamcompmgr_win_t	*override;
	steamcompmgr_win_t *input;

	unsigned int currentTime = get_time_in_milliseconds();
	bool fadingOut = ( currentTime - fadeOutStartTime < g_FadeOutDuration || g_bPendingFade ) && g_HeldCommits[HELD_COMMIT_FADE] != nullptr;

	w = pFocus->focusWindow;
	overlay = pFocus->overlayWindow;
	externalOverlay = pFocus->externalOverlayWindow;
	notification = pFocus->notificationWindow;
	override = pFocus->overrideWindow;
	input = pFocus->inputFocusWindow;

	if (++frameCounter == 300)
	{
		currentFrameRate = 300 * 1000.0f / (currentTime - lastSampledFrameTime);
		lastSampledFrameTime = currentTime;
		frameCounter = 0;

		stats_printf( "fps=%f\n", currentFrameRate );

		if ( window_is_steam( w ) )
		{
			stats_printf( "focus=steam\n" );
		}
		else
		{
			stats_printf( "focus=%i\n", w ? w->appID : 0 );
		}
	}

	struct FrameInfo_t frameInfo = {};
	frameInfo.applyOutputColorMgmt = g_ColorMgmt.pending.enabled;
	frameInfo.outputEncodingEOTF = g_ColorMgmt.pending.outputEncodingEOTF;
	frameInfo.allowVRR = cv_adaptive_sync;
	frameInfo.bFadingOut = fadingOut;

	// If the window we'd paint as the base layer is the streaming client,
	// find the video underlay and put it up first in the scenegraph
	if ( cv_paint_primary_plane )
	{
		if ( w )
		{
			if ( w->isSteamStreamingClient == true )
			{
				steamcompmgr_win_t *videow = NULL;
				bool bHasVideoUnderlay = false;

				gamescope_xwayland_server_t *server = NULL;
				for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
				{
					for ( videow = server->ctx->list; videow; videow = videow->xwayland().next )
					{
						if ( videow->isSteamStreamingClientVideo == true )
						{
							// TODO: also check matching AppID so we can have several pairs
							paint_window(videow, videow, &frameInfo, pFocus->cursor, PaintWindowFlag::BasePlane | PaintWindowFlag::DrawBorders);
							bHasVideoUnderlay = true;
							break;
						}
					}
				}
				
				int nOldLayerCount = frameInfo.layers.count();

				uint32_t flags = 0;
				if ( !bHasVideoUnderlay )
					flags |= PaintWindowFlag::BasePlane;
				paint_window(w, w, &frameInfo, pFocus->cursor, flags);
				if ( pFocus == GetCurrentFocus() )
					update_touch_scaling( &frameInfo );
				
				// paint UI unless it's fully hidden, which it communicates to us through opacity=0
				// we paint it to extract scaling coefficients above, then remove the layer if one was added
				if ( w->opacity == TRANSLUCENT && bHasVideoUnderlay && nOldLayerCount < frameInfo.layers.count() )
					frameInfo.layers.pop();
			}
			else
			{
				if ( fadingOut )
				{
					float opacityScale = g_bPendingFade
						? 0.0f
						: ((currentTime - fadeOutStartTime) / (float)g_FadeOutDuration);
			
					paint_cached_base_layer(g_HeldCommits[HELD_COMMIT_FADE], g_CachedPlanes[HELD_COMMIT_FADE], &frameInfo, 1.0f - opacityScale, false);
					paint_window(w, w, &frameInfo, pFocus->cursor, PaintWindowFlag::BasePlane | PaintWindowFlag::FadeTarget | PaintWindowFlag::DrawBorders, opacityScale, override);
				}
				else
				{
					{
						if ( g_HeldCommits[HELD_COMMIT_FADE] != nullptr )
						{
							g_HeldCommits[HELD_COMMIT_FADE] = nullptr;
							g_bPendingFade = false;
							fadeOutStartTime = 0;
							pFocus->fadeWindow = None;
						}
					}
					// Just draw focused window as normal, be it Steam or the game
					paint_window(w, w, &frameInfo, pFocus->cursor, PaintWindowFlag::BasePlane | PaintWindowFlag::DrawBorders, 1.0f, override);

					// FSR/NIS run whenever they're selected: upscaling, at native
					// resolution as a sharpen filter, and downscaling, where
					// vulkan_composite() area-averages the picture down first
					// (UpscaleFilterGate.h has the one exception).
					const FrameInfo_t::Layer_t &base = frameInfo.layers.get( 0 );
					// A pre-emptively scaled texture (bBaseLayerEffectsApplied) is
					// filtered already: a second pass would sharpen it twice.
					bool bFilterPassApplies = !frameInfo.bBaseLayerEffectsApplied &&
						FilterPassApplies( base.scale.x, base.scale.y, base.colorspace, base.isYcbcr() );
					frameInfo.useFSRLayer0 = g_upscaleFilter == GamescopeUpscaleFilter::FSR && bFilterPassApplies;
					frameInfo.useNISLayer0 = g_upscaleFilter == GamescopeUpscaleFilter::NIS && bFilterPassApplies;
				}
				if ( pFocus == GetCurrentFocus() )
					update_touch_scaling( &frameInfo );
			}
		}
		else
		{
			if ( g_HeldCommits[HELD_COMMIT_BASE] != nullptr )
			{
				float opacityScale = 1.0f;
				if ( fadingOut )
				{
					opacityScale = g_bPendingFade
						? 0.0f
						: ((currentTime - fadeOutStartTime) / (float)g_FadeOutDuration);
				}

				paint_cached_base_layer( g_HeldCommits[HELD_COMMIT_BASE], g_CachedPlanes[HELD_COMMIT_BASE], &frameInfo, opacityScale, true );
			}
		}
	}

	// TODO: We want to paint this at the same scale as the normal window and probably
	// with an offset.
	// Josh: No override if we're streaming video
	// as we will have too many layers. Better to be safe than sorry.
	// Leave room for the layers painted after these, so an underlay and a pile of helper windows
	// cannot push out the Steam overlay or the cursor. The mura plane is not reserved and yields
	// when the frame is full.
	int nReservedLayers = 1; // cursor
	if ( externalOverlay && externalOverlay->opacity && cv_paint_external_overlay_plane )
		nReservedLayers++;
	if ( cv_paint_steam_overlay_plane &&
		 ( ( overlay && overlay->opacity ) ||
		   ( !GetBackend()->UsesVulkanSwapchain() && GetBackend()->IsSessionBased() ) ) )
		nReservedLayers++;
	if ( notification && notification->opacity )
		nReservedLayers++;

	// The gate also budgets the override painted right below, which is unguarded.
	if ( pFocus->overrideUnderlayWindow && w && !w->isSteamStreamingClient && cv_paint_override_redirect_plane &&
		 frameInfo.layers.count() + ( override ? 1 : 0 ) < k_nMaxLayers - nReservedLayers )
	{
		paint_window(pFocus->overrideUnderlayWindow, w, &frameInfo, pFocus->cursor, PaintWindowFlag::NoFilter, 1.0f, override);
	}

	if ( override && w && !w->isSteamStreamingClient && cv_paint_override_redirect_plane )
	{
		paint_window(override, w, &frameInfo, pFocus->cursor,
			PaintWindowFlag::NoFilter | PaintWindowFlag::ClampToOutput, 1.0f, override);
		// Don't update touch scaling for frameInfo. We don't ever make it our
		// wlserver_mousefocus window.
		//update_touch_scaling( &frameInfo );
	}

	// Decorations (eg. Xalia's highlight) paint like overrides, above them.
	if ( w && !w->isSteamStreamingClient && cv_paint_override_redirect_plane )
	{
		for ( steamcompmgr_win_t *decoration : pFocus->decorationWindows )
		{
			if ( frameInfo.layers.count() >= k_nMaxLayers - nReservedLayers )
			{
				focus_log.debugf( "Dropping remaining decoration windows, out of layers" );
				break;
			}

			if ( decoration->opacity )
				paint_window( decoration, w, &frameInfo, pFocus->cursor, PaintWindowFlag::NoFilter, 1.0f, decoration );
		}
	}

	// If we have any layers that aren't a cursor or overlay, then we have valid contents for presentation.
	const bool bValidContents = frameInfo.layers.count() > 0;

  	if (externalOverlay && cv_paint_external_overlay_plane )
	{
		if (externalOverlay->opacity)
		{
			paint_window(externalOverlay, externalOverlay, &frameInfo, pFocus->cursor, PaintWindowFlag::NoScale | PaintWindowFlag::NoFilter |
				( cv_overlay_unmultiplied_alpha ? PaintWindowFlag::CoverageMode : 0 ) );

			if ( externalOverlay == pFocus->inputFocusWindow && pFocus == GetCurrentFocus() )
				update_touch_scaling( &frameInfo );
		}
	}

	if ( cv_paint_steam_overlay_plane )
	{
		if (overlay && overlay->opacity )
		{
			paint_window(overlay, overlay, &frameInfo, pFocus->cursor, PaintWindowFlag::DrawBorders | PaintWindowFlag::NoFilter |
				( cv_overlay_unmultiplied_alpha ? PaintWindowFlag::CoverageMode : 0 )  );

			if ( overlay == pFocus->inputFocusWindow && pFocus == GetCurrentFocus() )
				update_touch_scaling( &frameInfo );
		}
		else if ( !GetBackend()->UsesVulkanSwapchain() && GetBackend()->IsSessionBased() )
		{
			auto tex = vulkan_get_hacky_blank_texture();
			if ( tex != nullptr && frameInfo.layers.count() < k_nMaxLayers )
			{
				// HACK! HACK HACK HACK
				// To avoid stutter when toggling the overlay on 
				FrameInfo_t::Layer_t *layer = frameInfo.layers.push();
				assert( layer );


				layer->scale.x = g_nOutputWidth == tex->width() ? 1.0f : tex->width() / (float)g_nOutputWidth;
				layer->scale.y = g_nOutputHeight == tex->height() ? 1.0f : tex->height() / (float)g_nOutputHeight;
				layer->offset.x = 0.0f;
				layer->offset.y = 0.0f;
				layer->opacity = 1.0f; // BLAH
				layer->zpos = g_zposOverlay;
				layer->applyColorMgmt = g_ColorMgmt.pending.enabled;
				layer->eAlphaBlendingMode = cv_overlay_unmultiplied_alpha ? ALPHA_BLENDING_MODE_COVERAGE : ALPHA_BLENDING_MODE_PREMULTIPLIED;

				layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR;
				layer->hdr_metadata_blob = nullptr;
				layer->ctm = nullptr;
				layer->tex = tex;

				layer->filter = GamescopeUpscaleFilter::NEAREST;
				layer->blackBorder = true;
			}
		}
	}
	
	if (notification)
	{
		if (notification->opacity)
		{
			paint_window(notification, notification, &frameInfo, pFocus->cursor, PaintWindowFlag::NotificationMode | PaintWindowFlag::NoFilter);
		}
	}

	if (input)
	{
		// Make sure to un-dirty the texture before we do any painting logic.
		// We determine whether we are grabbed etc this way.
		pFocus->cursor->undirty();
	}

	// Draw cursor if we need to.
	//
	// Redundant-cursor fix: while the settings overlay is open (capturing
	// input), it draws its own software cursor into its own texture/layer
	// (ImGuiIO::MouseDrawCursor, see SettingsOverlay.cpp), positioned from
	// the overlay-local pointer position wlserver.cpp's input queue feeds
	// it. This game/host-composited cursor below is a *different* cursor --
	// positioned from wlserver.mouse_surface_cursorx/y, which the overlay's
	// input-capture gate in wlserver_mousemotion()/wlserver_touchmotion()
	// stops updating for as long as the overlay is capturing (motion is
	// routed into the overlay's own queue instead, see those functions'
	// comments) -- so without this check it would keep being painted every
	// frame, frozen at wherever it was when the overlay opened, underneath
	// (g_zposCursor < g_zposSettingsOverlay) the overlay's own live cursor:
	// two visibly different cursors at once, one of them a stale ghost. This
	// is what --force-grab-cursor (g_bForceRelativeMouse) makes into a
	// *persistent* bug rather than a one-frame flash: it makes
	// ShouldDrawCursor() unconditionally true, so this plane paints on every
	// frame regardless of window-manager nested-hint logic. Suppressing this
	// plane whenever the overlay owns input leaves exactly the overlay's own
	// cursor visible while it's open, and hands the plane straight back
	// (fresh position, no staleness -- wlserver resumes updating
	// mouse_surface_cursorx/y the instant capture drops) the moment it
	// closes.
	if (input && ShouldDrawCursor() && cv_paint_cursor_plane && !gamescope::SettingsOverlay_IsCapturingInput()) {
		pFocus->cursor->paint(
			input, w == input ? override : nullptr,
			&frameInfo);
	}

	// Third cursor source, alongside the composited plane above and ImGui's
	// own: a nested backend's real host-level cursor (SDL_SetCursor() /
	// wl_pointer_set_cursor()). Independent of ShouldDrawCursor() /
	// cv_paint_cursor_plane above -- those gate the composited plane only,
	// whereas the host cursor is a separate, OS-level source that exists
	// whether or not that plane is in play (e.g. under --force-grab-cursor,
	// ShouldDrawCursor() is unconditionally true so the plane always paints,
	// but the host cursor is governed entirely separately).
	//
	// D29 (supersedes #69's first pass): where a host cursor exists, it is
	// the one to show -- it's the system cursor the user already recognises,
	// themed and scaled by the host. So rather than suppressing it in favour
	// of ImGui's, we ask the backend to present it and let it tell us whether
	// it managed to; ImGui's software cursor then stands down for exactly as
	// long as the answer is yes, and remains the fallback everywhere the
	// answer is no (embedded/DRM and OpenVR, which have no host cursor and no
	// INestedHints host-cursor path at all, and nested-while-pointer-locked,
	// where the host cursor is pinned and hidden by the grab).
	//
	// Called every frame rather than only on the capture-state edge, so it's
	// self-correcting if the overlay closes abruptly or a frame is otherwise
	// missed -- the backend side no-ops when the value hasn't changed, so
	// this doesn't spam their event queues. The false default on the
	// SettingsOverlay side means the safe outcome (ImGui draws) also survives
	// the connector being null.
	// Issue: "Use everywhere" (CursorAppearance::bEverywhere) wants
	// gamescope's own art even where a real host cursor is usable, so it has
	// to reach this decision too -- not just SettingsOverlay's local
	// bDrawOurCursor gate -- or the host would keep presenting its system
	// cursor on top of ours (two cursors) whenever force-grab is off. See
	// CursorPolicy.h's NestedHostCursorUsable() and this option's own
	// GetCursorAppearance() comment. The same argument carries the page's main switch, "Custom
	// cursor": it only counts while the menu is open, which is where that switch asks for our own.
	bool bHostCursorVisible = false;
	if ( pConnector && pConnector->GetNestedHints() )
		bHostCursorVisible = pConnector->GetNestedHints()->PresentOverlayCursor(
			gamescope::SettingsOverlay_IsCapturingInput(),
			gamescope::GetCursorAppearance().bEnabled );

	gamescope::SettingsOverlay_SetHostCursorVisible( bHostCursorVisible );

	if ( !bValidContents || GetBackend()->IsPaused() )
	{
		return;
	}

	unsigned int blurFadeTime = get_time_in_milliseconds() - g_BlurFadeStartTime;
	bool blurFading = blurFadeTime < g_BlurFadeDuration;
	BlurMode currentBlurMode = blurFading ? std::max(g_BlurMode, g_BlurModeOld) : g_BlurMode;

	if (currentBlurMode && !(frameInfo.layers.count() <= 1 && currentBlurMode == BLUR_MODE_COND))
	{
		frameInfo.blurLayer0 = currentBlurMode;
		frameInfo.blurRadius = g_BlurRadius;

		if (blurFading)
		{
			float ratio = blurFadeTime / (float) g_BlurFadeDuration;
			bool fadingIn = g_BlurMode > g_BlurModeOld;

			if (!fadingIn)
				ratio = 1.0 - ratio;

			frameInfo.blurRadius = ratio * g_BlurRadius;
		}

		frameInfo.useFSRLayer0 = false;
		frameInfo.useNISLayer0 = false;
	}

	g_bFSRActive = frameInfo.useFSRLayer0;
	if ( const auto& heldCommit = g_HeldCommits[HELD_COMMIT_BASE]; heldCommit && heldCommit->upscaledTexture ) {
		g_bFSRActive = ( heldCommit->upscaledTexture->eFilter == GamescopeUpscaleFilter::FSR );
	}

	g_bFirstFrame = false;

	update_app_target_refresh_cycle();

	const bool bSupportsDynamicRefresh = pConnector && !pConnector->GetValidDynamicRefreshRates().empty();
	if ( bSupportsDynamicRefresh )
	{
		auto rates = pConnector->GetValidDynamicRefreshRates();

		int nDynamicRefreshHz = g_nDynamicRefreshRate[GetBackend()->GetScreenType()];

		int nTargetRefreshHz = nDynamicRefreshHz && steamcompmgr_window_should_refresh_switch( pFocus->focusWindow )
			? nDynamicRefreshHz
			: int( rates[ rates.size() - 1 ] );

		uint64_t now = get_time_in_nanos();

		// The actual output hz generated by the mode, could be off by one either side, due to rounding.
		//
		// Check what we cached for the current dynamic refresh Hz we put in -- otherwise, convert
		// g_nOutputRefresh -> Hz rounded.
		int32_t nCurrentDynamicOutputHz = g_nDynamicRefreshHz
			? g_nDynamicRefreshHz
			: gamescope::ConvertmHzToHz( g_nOutputRefresh );

		if ( nCurrentDynamicOutputHz == nTargetRefreshHz )
		{
			g_uDynamicRefreshEqualityTime = now;
		}
		else if ( g_uDynamicRefreshEqualityTime + g_uDynamicRefreshDelay < now )
		{
			GetBackend()->HackTemporarySetDynamicRefresh( nTargetRefreshHz );
		}
	}

	bool bDoMuraCompensation = is_mura_correction_enabled() && frameInfo.layers.count() && frameInfo.layers.count() < k_nMaxLayers && cv_paint_mura_plane;
	if ( bDoMuraCompensation )
	{
		auto& MuraCorrectionImage = s_MuraCorrectionImage[GetBackend()->GetScreenType()];
		FrameInfo_t::Layer_t *layer = frameInfo.layers.push();
		assert( layer );

		layer->applyColorMgmt = false;
		layer->scale = vec2_t{ 1.0f, 1.0f };
		layer->blackBorder = true;
		layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU;
		layer->hdr_metadata_blob = nullptr;
		layer->opacity = 1.0f;
		layer->zpos = g_zposMuraCorrection;
		layer->filter = GamescopeUpscaleFilter::NEAREST;
		layer->tex = MuraCorrectionImage;
		layer->ctm = s_MuraCTMBlob[GetBackend()->GetScreenType()];

		// Blending needs to be done in Gamma 2.2 space for mura correction to work.
		frameInfo.applyOutputColorMgmt = false;
	}

	// A/B flicker test kit (superdoc/planning/flicker-ab-test-plan.md): when
	// GAMESCOPE_RITZ_AB_NO_OVERLAY=1, skip both calls below entirely rather
	// than relying on each function's own "nothing to draw" early-return.
	// That guarantees the settings overlay and FPS HUD stay fully inert for
	// the whole process lifetime -- no ImGui context ever created, no
	// offscreen textures allocated, no layer ever pushed -- so a variant
	// build/run can rule the overlay subsystem in or out of a reported
	// rendering artifact with certainty, not just "it happened to be closed
	// this run".
	static const bool s_bRitzAbNoOverlay = []() {
		const char *pszEnv = getenv( "GAMESCOPE_RITZ_AB_NO_OVERLAY" );
		return pszEnv && pszEnv[0] == '1';
	}();

	if ( !s_bRitzAbNoOverlay )
	{
		gamescope::OverlayPaintBegins();

		// Push order here IS compositing order: the composite shader folds
		// layers 1..n-1 onto layer 0 strictly in the order they were pushed
		// (cs_composite_blit.comp's BlendLayer() loop; see BlitPushData_t in
		// rendervulkan.cpp) -- it does not sort by zpos. So "drawn last"
		// below means "composites on top", for real, and the g_zpos* values
		// in steamcompmgr.hpp are set to agree with this order (keep both
		// in sync if you ever reorder these calls).
		//
		// Why this order: the FPS HUD is pushed first (below), so the
		// settings overlay/Shell composites above it -- the user asked for
		// the HUD to sit beneath the Shell. The toasts come last.

		// M4 FPS display: independent visibility flag from the settings overlay
		// below (see FpsDisplay.h) -- it renders every frame the readout is
		// enabled, whether or not the settings panel itself is open.
		const int nLayersBeforeHud = frameInfo.layers.count();
		gamescope::FpsDisplay_AddLayer( &frameInfo );
		const auto NoteHud = [ & ]
		{
			profile.uWhy |= delayprofile::kHud;
			if ( gamescope::FpsDisplay_ReadoutEnabled() ) profile.uWhy |= delayprofile::kReadout;
			if ( gamescope::Crosshair_IsEnabled() ) profile.uWhy |= delayprofile::kCrosshair;
		};
		if ( frameInfo.layers.count() > nLayersBeforeHud )
			NoteHud();

		// The zoom (Overlay/Zoom.h): not a layer pushed here but a request
		// vulkan_composite() turns into layer 1 itself -- the picture in it
		// has to be the base AFTER the effects pre-pass, which only exists
		// in there. Beneath everything pushed in this block by construction.
		gamescope::Zoom_FillRequest( &frameInfo );

		// True Sens' live half (Overlay/TrueSens.h): fills the same request when, and only when,
		// the user's Zoom did not, so it is a second user of the composite's block and never Zoom.
		gamescope::TrueSens_FillLiveRequest( &frameInfo );

		// Null binds (Overlay/NullBinds.h): no layer of its own -- this is
		// the once-a-frame tick that (a) loads/refreshes its config mirror
		// the same way Zoom/Autoclicker do, so a profile with
		// null_binds.enabled=true takes effect from process start and
		// follows a profile switch live without the Shell ever having to be
		// opened, and (b) reconciles the engine across the settings
		// overlay's own keyboard-capture window (see NullBinds_Tick()'s own
		// comment). Called here, not from wlserver_key() itself, because
		// both jobs need to run every frame regardless of whether any key
		// event happens at all.
		gamescope::NullBinds_Tick();

		// True Sens (Overlay/TrueSens.h): loads its values on the first frame so
		// an enabled game entry in global.json gives its multiplier from the
		// start, keeps the mouse hook's atomics current and runs the debug
		// commands. No layer of its own.
		gamescope::TrueSens_Tick();

		// Sync with window size (Display > Resolution): follows the output
		// window's size with the game's resolution once it has settled; every
		// frame, Shell open or not, so a profile with it on syncs from the start.
		gamescope::PanelDisplay_ResolutionSyncTick();

		// M1 settings overlay: composites above every layer built above
		// (including the cursor and the FPS HUD).
		const int nLayersBeforeMenu = frameInfo.layers.count();
		if ( gamescope::SettingsOverlay_Shows() )
			oPlay = frameInfo;   // the picture without the menu, for the delay profiler
		const uint64_t ulMenuFrom = get_time_in_nanos();
		gamescope::SettingsOverlay_AddLayer( &frameInfo );
		if ( frameInfo.layers.count() > nLayersBeforeMenu )
		{
			flMenuCpu = double( get_time_in_nanos() - ulMenuFrom ) / 1e6;
			if ( delayprofile::Global().Overlay( profile.ulStart ) )
				gamescope::overlay::Pictures_PlayEnded();
			if ( oPlay )
			{
				// The pointer is the menu's; the HUD is hidden by it.
				if ( const int n = oPlay->layers.count(); n > 1 && oPlay->layers.get( n - 1 ).zpos == g_zposCursor )
					oPlay->layers.pop();
				if ( gamescope::FpsDisplay_AddPlayLayer( &*oPlay ) )
					NoteHud();
				frameInfo.pPlay = &*oPlay;
			}
		}

		// Toast notifications: same independent-lifetime reasoning as the FPS
		// display above (see Overlay/Notifications.h) -- drawn last, above the
		// menu too: see g_zposNotifications.
		const int nLayersBeforeToast = frameInfo.layers.count();
		gamescope::Notifications::AddLayer( &frameInfo );
		if ( frameInfo.layers.count() > nLayersBeforeToast )
			profile.uWhy |= delayprofile::kToast;
	}

	for (uint32_t i = 0; i < EOTF_Count; i++)
	{
		if ( g_ColorMgmtLuts[i].HasLuts() )
		{
			frameInfo.shaperLut[i] = g_ColorMgmtLuts[i].vk_lut1d;
			frameInfo.lut3D[i] = g_ColorMgmtLuts[i].vk_lut3d;
		}
	}

	// The judder measure's content time travels with this commit to its presentation
	// feedback (Wayland backend; HostShown.h). Diagnostic only.
	const bool bPaced = std::exchange( s_bFGPaintContentSet, false );
	fghostshown::Get().ulPaintContentNs = bPaced ? s_ulFGPaintContentNs : g_ulCurrentBasePlanePresentNs;

	// The delay profiler: only paints that put a new picture on the screen, a game frame or one that
	// was made.
	static uint64_t s_ulProfiledCommitId = 0;
	const bool bNewGameFrame = g_ulCurrentBasePlanePresentNs && g_uCurrentBasePlaneCommitID != s_ulProfiledCommitId;
	const bool bNewPicture = bPaced ? s_bFGPaintNew && s_ulFGPaintContentNs : bNewGameFrame;
	fghostshown::Get().bPaintNewFrame = bNewPicture;
	if ( frameInfo.pPlay )
	{
		for ( uint32_t i = 0; i < EOTF_Count; i++ )
		{
			oPlay->shaperLut[ i ] = frameInfo.shaperLut[ i ];
			oPlay->lut3D[ i ] = frameInfo.lut3D[ i ];
		}
		frameInfo.bPlayDrawn = DelayProfile_Drawn( DelayProfile_Why( *oPlay ), *oPlay );
	}
	fghostshown::Get().ulPaintTargetNs = s_DelayFacts.eCause == delaysave::Cause::Extra && !s_DelayFacts.bVrr ? delaysave::kNextRefresh : s_DelayFacts.ulTarget;

	if ( pConnector && pConnector->Present( &frameInfo, async ) != 0 )
	{
		return;
	}

	profile.ulEnd = get_time_in_nanos();
	vulkan_paint_split_painted( bNewPicture ? profile.ulStart : 0, profile.ulEnd, frameInfo.pPlay != nullptr, flMenuCpu, frameInfo.bPlayDrawn );
	if ( bNewPicture )
	{
		profile.uWhy |= DelayProfile_Why( oPlay && frameInfo.pPlay ? *oPlay : frameInfo );
		DelayProfile_Note( profile, bNewGameFrame, bPaced ? s_ulFGPaintContentNs : 0, frameInfo.pPlay != nullptr, frameInfo.bPlayDrawn );
	}
	if ( bNewGameFrame )
		s_ulProfiledCommitId = g_uCurrentBasePlaneCommitID;
	gamescope::SettingsOverlay_AfterPaint();

	// The `status:` line (StatusLine_Tick()): paints that reached the backend.
	s_Status.ulPaints++;
	if ( async )
		s_Status.ulAsyncPaints++;
	if ( GetVBlankTimer().WasCompositing() )
		s_Status.ulCompositePaints++;
	if ( g_uCurrentBasePlaneCommitID && g_uCurrentBasePlaneCommitID != s_ulStatusLastBaseCommitId )
	{
		s_ulStatusLastBaseCommitId = g_uCurrentBasePlaneCommitID;
		s_Status.ulGameFrames++;
	}
	switch ( s_ePaintCause )
	{
		case PaintCause_t::Tick:  s_Status.ulPaintsTick++; break;
		case PaintCause_t::Extra: s_Status.ulPaintsExtra++; break;
		default:                  s_Status.ulPaintsOther++; break;
	}
	if ( g_HeldCommits[ HELD_COMMIT_BASE ] != nullptr )
	{
		if ( g_HeldCommits[ HELD_COMMIT_BASE ]->fifo )
			s_Status.ulFifoPaints++;
		if ( g_HeldCommits[ HELD_COMMIT_BASE ]->async )
			s_Status.ulWantsAsyncPaints++;
	}

	std::optional<gamescope::GamescopeScreenshotInfo> oScreenshotInfo =
		gamescope::CScreenshotManager::Get().ProcessPendingScreenshot();

	if ( oScreenshotInfo )
	{
		std::filesystem::path path = std::filesystem::path{ oScreenshotInfo->szScreenshotPath };

		uint32_t drmCaptureFormat = DRM_FORMAT_INVALID;
		const uint64_t ulMemoryStartNs = oScreenshotInfo->pfnMemory ? get_time_in_nanos() : 0;

		if ( oScreenshotInfo->pfnMemory )
			drmCaptureFormat = DRM_FORMAT_XRGB8888; // in-memory destination (True Sens): 8-bit SDR, no file
		else if ( path.extension() == ".avif" )
			drmCaptureFormat = vulkan_get_rgb10_capture_format();
		else if ( path.extension() == ".png" )
			drmCaptureFormat = DRM_FORMAT_XRGB8888;
		else if ( path.extension() == ".bin" && path.stem().extension() == ".nv12" )
			drmCaptureFormat = DRM_FORMAT_NV12;
		else
			xwm_log.errorf( "Unsupported extension for a screenshot: %s", path.extension().string().c_str() );

		if ( oScreenshotInfo->pfnMemory && pFocus->focusWindow == nullptr )
		{
			oScreenshotInfo->pfnMemory( nullptr, 0, 0, 0, 0, "no game window is focused" );
			drmCaptureFormat = DRM_FORMAT_INVALID;
		}

		// Repaint base-plane-only screenshots at the game's render resolution to preserve supersampling.
		const bool bRenderSizeScreenshot =
			oScreenshotInfo->eScreenshotType == GAMESCOPE_CONTROL_SCREENSHOT_TYPE_BASE_PLANE_ONLY &&
			drmCaptureFormat != DRM_FORMAT_NV12 &&
			pFocus->focusWindow != nullptr;

		const uint32_t uScreenshotWidth = bRenderSizeScreenshot ? g_nNestedWidth : g_nOutputWidth;
		const uint32_t uScreenshotHeight = bRenderSizeScreenshot ? g_nNestedHeight : g_nOutputHeight;

		gamescope::Rc<CVulkanTexture> pScreenshotTexture;
		if ( drmCaptureFormat != DRM_FORMAT_INVALID )
			pScreenshotTexture = vulkan_acquire_screenshot_texture( uScreenshotWidth, uScreenshotHeight, false, drmCaptureFormat );

		// Logical-sized scratch keeps NV12 captures unrotated and off the live output image.
		gamescope::Rc<CVulkanTexture> pRGBTexture;
		if ( pScreenshotTexture && drmCaptureFormat == DRM_FORMAT_NV12 )
		{
			pRGBTexture = vulkan_acquire_capture_texture( g_nOutputWidth, g_nOutputHeight, false, vulkan_get_rgb10_capture_format() );
			if ( !pRGBTexture )
				pScreenshotTexture = nullptr;
		}

		if ( pScreenshotTexture )
		{
			bool bHDRScreenshot = path.extension() == ".avif" &&
								  frameInfo.layers.count() > 0 &&
								  ColorspaceIsHDR( frameInfo.layers.get( 0 ).colorspace ) &&
								  oScreenshotInfo->eScreenshotType != GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER;

			if ( drmCaptureFormat == DRM_FORMAT_NV12 || oScreenshotInfo->eScreenshotType != GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER )
			{
				// Basically no color mgmt applied for screenshots. (aside from being able to handle HDR content with LUTs)
				for ( uint32_t nInputEOTF = 0; nInputEOTF < EOTF_Count; nInputEOTF++ )
				{
					auto& luts = bHDRScreenshot ? g_ScreenshotColorMgmtLutsHDR : g_ScreenshotColorMgmtLuts;
					frameInfo.lut3D[nInputEOTF] = luts[nInputEOTF].vk_lut3d;
					frameInfo.shaperLut[nInputEOTF] = luts[nInputEOTF].vk_lut1d;
				}

				if ( oScreenshotInfo->eScreenshotType == GAMESCOPE_CONTROL_SCREENSHOT_TYPE_BASE_PLANE_ONLY )
				{
					// Remove everything but base planes from the screenshot.
					for (int i = 0; i < frameInfo.layers.count(); i++)
					{
						if (frameInfo.layers.get( i ).zpos >= (int)g_zposExternalOverlay)
						{
							frameInfo.layers.truncate( i );
							break;
						}
					}
				}
				else
				{
					if ( is_mura_correction_enabled() )
					{
						// Remove the last layer which is for mura...
						for (int i = 0; i < frameInfo.layers.count(); i++)
						{
							if (frameInfo.layers.get( i ).zpos >= (int)g_zposMuraCorrection)
							{
								frameInfo.layers.truncate( i );
								break;
							}
						}
					}
				}

				// Re-enable output color management (blending) if it was disabled by mura.
				frameInfo.applyOutputColorMgmt = true;
			}

			frameInfo.outputEncodingEOTF = bHDRScreenshot ? EOTF_PQ : EOTF_Gamma22;

			uint32_t uCompositeDebugBackup = g_uCompositeDebug;

			if ( oScreenshotInfo->eScreenshotType != GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER )
			{
				g_uCompositeDebug = 0;
			}

			std::optional<uint64_t> oScreenshotSeq;
			if ( drmCaptureFormat == DRM_FORMAT_NV12 )
				oScreenshotSeq = vulkan_composite( &frameInfo, pScreenshotTexture, false, pRGBTexture );
			else if ( oScreenshotInfo->eScreenshotType == GAMESCOPE_CONTROL_SCREENSHOT_TYPE_FULL_COMPOSITION ||
					  oScreenshotInfo->eScreenshotType == GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER )
				oScreenshotSeq = vulkan_composite( &frameInfo, nullptr, false, pScreenshotTexture );
			else if ( bRenderSizeScreenshot )
			{
				FrameInfo_t screenshotFrameInfo{};
				screenshotFrameInfo.applyOutputColorMgmt = true;
				screenshotFrameInfo.outputEncodingEOTF = bHDRScreenshot ? EOTF_PQ : EOTF_Gamma22;
				for ( uint32_t nInputEOTF = 0; nInputEOTF < EOTF_Count; nInputEOTF++ )
				{
					auto& luts = bHDRScreenshot ? g_ScreenshotColorMgmtLutsHDR : g_ScreenshotColorMgmtLuts;
					screenshotFrameInfo.lut3D[nInputEOTF] = luts[nInputEOTF].vk_lut3d;
					screenshotFrameInfo.shaperLut[nInputEOTF] = luts[nInputEOTF].vk_lut1d;
				}

				const uint32_t uBackupWidth = currentOutputWidth;
				const uint32_t uBackupHeight = currentOutputHeight;
				currentOutputWidth = uScreenshotWidth;
				currentOutputHeight = uScreenshotHeight;

				paint_window( pFocus->focusWindow, pFocus->focusWindow, &screenshotFrameInfo, nullptr, 0, 1.0f, pFocus->overrideWindow );
				if ( pFocus->overrideUnderlayWindow && !pFocus->focusWindow->isSteamStreamingClient )
					paint_window( pFocus->overrideUnderlayWindow, pFocus->focusWindow, &screenshotFrameInfo, nullptr, PaintWindowFlag::NoFilter, 1.0f, pFocus->overrideWindow );
				if ( pFocus->overrideWindow && !pFocus->focusWindow->isSteamStreamingClient )
					paint_window( pFocus->overrideWindow, pFocus->focusWindow, &screenshotFrameInfo, nullptr,
						PaintWindowFlag::NoFilter | PaintWindowFlag::ClampToOutput, 1.0f, pFocus->overrideWindow );
				if ( !pFocus->focusWindow->isSteamStreamingClient )
				{
					for ( steamcompmgr_win_t *decoration : pFocus->decorationWindows )
					{
						if ( decoration->opacity )
							paint_window( decoration, pFocus->focusWindow, &screenshotFrameInfo, nullptr, PaintWindowFlag::NoFilter, 1.0f, decoration );
					}
				}

				oScreenshotSeq = vulkan_screenshot( &screenshotFrameInfo, pScreenshotTexture, nullptr );

				currentOutputWidth = uBackupWidth;
				currentOutputHeight = uBackupHeight;
			}
			else
				oScreenshotSeq = vulkan_screenshot( &frameInfo, pScreenshotTexture, nullptr );

			if ( oScreenshotInfo->eScreenshotType != GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER )
			{
				g_uCompositeDebug = uCompositeDebugBackup;
			}

			if ( !oScreenshotSeq )
			{
				xwm_log.errorf("vulkan_screenshot failed");
				if ( oScreenshotInfo->pfnMemory )
					oScreenshotInfo->pfnMemory( nullptr, 0, 0, 0, 0, "the capture failed" );
				return;
			}

			vulkan_wait( *oScreenshotSeq, false );

			if ( oScreenshotInfo->pfnMemory )
				oScreenshotInfo->pfnMemory( pScreenshotTexture->mappedData(), pScreenshotTexture->width(), pScreenshotTexture->height(),
					pScreenshotTexture->rowPitch(), get_time_in_nanos() - ulMemoryStartNs, nullptr );

			uint16_t maxCLLNits = 0;
			uint16_t maxFALLNits = 0;

			if ( bHDRScreenshot )
			{
				// Unfortunately games give us very bogus values here.
				// Thus we don't really use them.
				// Instead rely on the display it was initially tonemapped for.
				//if ( g_ColorMgmt.current.appHDRMetadata )
				//{
				//	maxCLLNits = g_ColorMgmt.current.appHDRMetadata->metadata.hdmi_metadata_type1.max_cll;
				//	maxFALLNits = g_ColorMgmt.current.appHDRMetadata->metadata.hdmi_metadata_type1.max_fall;
				//}

				if ( !maxCLLNits && !maxFALLNits )
				{
					if ( pConnector )
					{
						maxCLLNits = pConnector->GetHDRInfo().uMaxContentLightLevel;
						maxFALLNits = pConnector->GetHDRInfo().uMaxFrameAverageLuminance;
					}
				}

				if ( !maxCLLNits && !maxFALLNits )
				{
					maxCLLNits = g_ColorMgmt.pending.flInternalDisplayBrightness;
					maxFALLNits = g_ColorMgmt.pending.flInternalDisplayBrightness * 0.8f;
				}
			}

			std::thread screenshotThread;
			if ( !oScreenshotInfo->pfnMemory ) // the in-memory destination has been served above: no file, no thread
			screenshotThread = std::thread([=] {
				pthread_setname_np( pthread_self(), "gamescope-scrsh" );

				const uint8_t *mappedData = pScreenshotTexture->mappedData();
				const uint32_t width = pScreenshotTexture->width();
				const uint32_t height = pScreenshotTexture->height();

				bool bScreenshotSuccess = false;

				if ( pScreenshotTexture->format() == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ||
				     pScreenshotTexture->format() == VK_FORMAT_A2B10G10R10_UNORM_PACK32 )
				{
					// Make our own copy of the image to remove the alpha channel.
					constexpr uint32_t kCompCnt = 3;
					auto imageData = std::vector<uint16_t>( width * height * kCompCnt );

					// R sits at bits 20-29 for XRGB, 0-9 for XBGR. B mirrors it.
					const uint32_t uRedShift = pScreenshotTexture->format() == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 20 : 0;
					const uint32_t uBlueShift = 20 - uRedShift;

					for (uint32_t y = 0; y < height; y++)
					{
						for (uint32_t x = 0; x < width; x++)
						{
							uint32_t *pInPixel = (uint32_t *)&mappedData[(y * pScreenshotTexture->rowPitch()) + x * (32 / 8)];
							uint32_t uInPixel = *pInPixel;

							imageData[y * width * kCompCnt + x * kCompCnt + 0] = (uInPixel >> uRedShift)  & 0b1111111111;
							imageData[y * width * kCompCnt + x * kCompCnt + 1] = (uInPixel >> 10) & 0b1111111111;
							imageData[y * width * kCompCnt + x * kCompCnt + 2] = (uInPixel >> uBlueShift) & 0b1111111111;
						}
					}

					assert( HAVE_AVIF );
#if HAVE_AVIF
					avifResult avifResult = AVIF_RESULT_OK;

					avifImage *pAvifImage = avifImageCreate( width, height, 10, AVIF_PIXEL_FORMAT_YUV444 );
					defer( avifImageDestroy( pAvifImage ) );
					pAvifImage->yuvRange = AVIF_RANGE_FULL;
					pAvifImage->colorPrimaries = bHDRScreenshot ? AVIF_COLOR_PRIMARIES_BT2020 : AVIF_COLOR_PRIMARIES_BT709;
					pAvifImage->transferCharacteristics = bHDRScreenshot ? AVIF_TRANSFER_CHARACTERISTICS_SMPTE2084 : AVIF_TRANSFER_CHARACTERISTICS_SRGB;
					// We are not actually using YUV, but storing raw GBR (yes not RGB) data
					// This does not compress as well, but is always lossless!
					pAvifImage->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;

					if ( oScreenshotInfo->eScreenshotType == GAMESCOPE_CONTROL_SCREENSHOT_TYPE_SCREEN_BUFFER )
					{
						// When dumping the screen output buffer for debugging,
						// mark the primaries as UNKNOWN as stuff has likely been transformed
						// to native if HDR on Deck OLED etc.
						// We want everything to be seen unadulterated by a viewer/image editor.
						pAvifImage->colorPrimaries = AVIF_COLOR_PRIMARIES_UNKNOWN;
					}

					if ( bHDRScreenshot )
					{
						pAvifImage->clli.maxCLL = maxCLLNits;
						pAvifImage->clli.maxPALL = maxFALLNits;
					}

					avifRGBImage rgbAvifImage{};
					avifRGBImageSetDefaults( &rgbAvifImage, pAvifImage );
					rgbAvifImage.format = AVIF_RGB_FORMAT_RGB;
					rgbAvifImage.ignoreAlpha = AVIF_TRUE;

					rgbAvifImage.pixels = (uint8_t *)imageData.data();
					rgbAvifImage.rowBytes = width * kCompCnt * sizeof( uint16_t );

					if ( ( avifResult = avifImageRGBToYUV( pAvifImage, &rgbAvifImage ) ) != AVIF_RESULT_OK ) // Not really! See Matrix Coefficients IDENTITY above.
					{
						xwm_log.errorf( "Failed to convert RGB to YUV: %u", avifResult );
						return;
					}

					avifEncoder *pEncoder = avifEncoderCreate();
					defer( avifEncoderDestroy( pEncoder ) );
					pEncoder->quality = AVIF_QUALITY_LOSSLESS;
					pEncoder->qualityAlpha = AVIF_QUALITY_LOSSLESS;
					pEncoder->speed = AVIF_SPEED_FASTEST;

					if ( ( avifResult = avifEncoderAddImage( pEncoder, pAvifImage, 1, AVIF_ADD_IMAGE_FLAG_SINGLE ) ) != AVIF_RESULT_OK )
					{
						xwm_log.errorf( "Failed to add image to avif encoder: %u", avifResult );
						return;
					}

					avifRWData avifOutput = AVIF_DATA_EMPTY;
					defer( avifRWDataFree( &avifOutput ) );
					if ( ( avifResult = avifEncoderFinish( pEncoder, &avifOutput ) ) != AVIF_RESULT_OK )
					{
						xwm_log.errorf( "Failed to finish encoder: %u", avifResult );
						return;
					}

					FILE *pScreenshotFile = nullptr;
					if ( ( pScreenshotFile = fopen( oScreenshotInfo->szScreenshotPath.c_str(), "wb" ) ) == nullptr )
					{
						xwm_log.errorf( "Failed to fopen file: %s", oScreenshotInfo->szScreenshotPath.c_str() );
						return;
					}

					fwrite( avifOutput.data, 1, avifOutput.size, pScreenshotFile );
					fclose( pScreenshotFile );

					xwm_log.infof( "Screenshot saved to %s", oScreenshotInfo->szScreenshotPath.c_str() );
					bScreenshotSuccess = true;
#endif
				}
				else if (pScreenshotTexture->format() == VK_FORMAT_B8G8R8A8_UNORM)
				{
					// Make our own copy of the image to remove the alpha channel.
					auto imageData = std::vector<uint8_t>(width * height * 4);
					const uint32_t comp = 4;
					const uint32_t pitch = width * comp;
					for (uint32_t y = 0; y < height; y++)
					{
						for (uint32_t x = 0; x < width; x++)
						{
							// BGR...
							imageData[y * pitch + x * comp + 0] = mappedData[y * pScreenshotTexture->rowPitch() + x * comp + 2];
							imageData[y * pitch + x * comp + 1] = mappedData[y * pScreenshotTexture->rowPitch() + x * comp + 1];
							imageData[y * pitch + x * comp + 2] = mappedData[y * pScreenshotTexture->rowPitch() + x * comp + 0];
							imageData[y * pitch + x * comp + 3] = 255;
						}
					}
					if ( stbi_write_png( oScreenshotInfo->szScreenshotPath.c_str(), width, height, 4, imageData.data(), pitch ) )
					{
						xwm_log.infof( "Screenshot saved to %s", oScreenshotInfo->szScreenshotPath.c_str() );
						bScreenshotSuccess = true;
					}
					else
					{
						xwm_log.errorf( "Failed to save screenshot to %s", oScreenshotInfo->szScreenshotPath.c_str() );
					}
				}
				else if (pScreenshotTexture->format() == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM)
				{
					FILE *file = fopen( oScreenshotInfo->szScreenshotPath.c_str(), "wb" );
					if (file)
					{
						fwrite(mappedData, 1, pScreenshotTexture->totalSize(), file );
						fclose(file);

						bScreenshotSuccess = true;
						xwm_log.infof("Screenshot saved to %s", oScreenshotInfo->szScreenshotPath.c_str());

#if 0
						char cmd[4096];
						sprintf(cmd, "ffmpeg -f rawvideo -pixel_format nv12 -video_size %dx%d -i %s %s_encoded.png", width, height, oScreenshotInfo->szScreenshotPath.c_str(), oScreenshotInfo->szScreenshotPath.c_str() );

						int ret = system(cmd);

						/* Above call may fail, ffmpeg returns 0 on success */
						if (ret) {
							xwm_log.infof("Ffmpeg call return status %i", ret);
							xwm_log.errorf( "Failed to save screenshot to %s", oScreenshotInfo->szScreenshotPath.c_str() );
						} else {
							xwm_log.infof("Screenshot saved to %s", oScreenshotInfo->szScreenshotPath.c_str());
						}
#endif
					}
					else
					{
						xwm_log.errorf( "Failed to save screenshot to %s", oScreenshotInfo->szScreenshotPath.c_str() );
					}
				}

				if ( oScreenshotInfo->bX11PropertyRequested )
				{
					XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeScreenShotAtom );
					XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDebugScreenShotAtom );
				}

				if ( bScreenshotSuccess && oScreenshotInfo->bWaylandRequested )
				{
						wlserver_lock();
						for ( const auto &control : wlserver.gamescope_controls )
						{
							gamescope_control_send_screenshot_taken( control, oScreenshotInfo->szScreenshotPath.c_str() );
						}
						wlserver_unlock();
				}
			});

			if ( screenshotThread.joinable() )
				screenshotThread.detach();
		}
		else
		{
			if ( drmCaptureFormat != DRM_FORMAT_INVALID )
				xwm_log.errorf( "Oh no, we ran out of screenshot images. Not actually writing a screenshot." );
			if ( oScreenshotInfo->pfnMemory && drmCaptureFormat != DRM_FORMAT_INVALID )
				oScreenshotInfo->pfnMemory( nullptr, 0, 0, 0, 0, "no capture image was free" );
			if ( oScreenshotInfo->bX11PropertyRequested )
			{
				XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeScreenShotAtom );
				XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDebugScreenShotAtom );
			}
		}
	}


	gpuvis_trace_end_ctx_printf( paintID, "paint_all" );
	gpuvis_trace_printf( "paint_all %i layers", (int)frameInfo.layers.count() );
}

/* Get prop from window
 *   not found: default
 *   otherwise the value
 */
__attribute__((__no_sanitize_address__)) // x11 broken, returns format 32 even when it only malloc'ed one byte. :(
static unsigned int
get_prop(xwayland_ctx_t *ctx, Window win, Atom prop, unsigned int def, bool *found = nullptr )
{
	Atom actual;
	int format;
	unsigned long n, left;

	unsigned char *data;
	int result = XGetWindowProperty(ctx->dpy, win, prop, 0L, 1L, false,
									XA_CARDINAL, &actual, &format,
								 &n, &left, &data);
	if (result == Success && data != NULL)
	{
		// A zero-element property still hands back an allocation, so we would read uninitialized memory.
		if ( n < 1 )
		{
			XFree((void *) data);
			if ( found != nullptr )
			{
				*found = false;
			}
			return def;
		}

		unsigned int i;
		memcpy(&i, data, sizeof(unsigned int));
		XFree((void *) data);
		if ( found != nullptr )
		{
			*found = true;
		}
		return i;
	}
	if ( found != nullptr )
	{
		*found = false;
	}
	return def;
}

// vectored version, return value is whether anything was found
__attribute__((__no_sanitize_address__)) // x11 broken :(
bool get_prop( xwayland_ctx_t *ctx, Window win, Atom prop, std::vector< uint32_t > &vecResult )
{
	Atom actual;
	int format;
	unsigned long n, left;

	vecResult.clear();
	uint64_t *data;
	int result = XGetWindowProperty(ctx->dpy, win, prop, 0L, ~0UL, false,
									XA_CARDINAL, &actual, &format,
									&n, &left, ( unsigned char** )&data);
	if (result == Success && data != NULL)
	{
		for ( uint32_t i = 0; i < n; i++ )
		{
			vecResult.push_back( data[ i ] );
		}
		XFree((void *) data);
		return true;
	}
	return false;
}

std::optional<uint64_t> get_u64_prop( xwayland_ctx_t *ctx, Window win, Atom prop )
{
	std::vector< uint32_t > values;
	get_prop( ctx, win, prop, values );

	if ( values.size() != 2 )
		return std::nullopt;

	return ((uint64_t)(values[0])) | (((uint64_t)values[1]) << 32ul );
}

std::string get_string_prop( xwayland_ctx_t *ctx, Window win, Atom prop )
{
	XTextProperty tp;
	if ( !XGetTextProperty( ctx->dpy, win, &tp, prop ) )
		return "";

	std::string value = reinterpret_cast<const char *>( tp.value );
	XFree( tp.value );
	return value;
}

void set_string_prop( xwayland_ctx_t *ctx, Atom prop, const std::string &value )
{
	XTextProperty text_property =
	{
		.value = ( unsigned char * )value.c_str(),
		.encoding = ctx->atoms.utf8StringAtom,
		.format = 8,
		.nitems = strlen( value.c_str() )
	};
	XSetTextProperty( ctx->dpy, ctx->root, &text_property, prop);
	XFlush( ctx->dpy );
}

void clear_prop( xwayland_ctx_t *ctx, Atom prop )
{
	XDeleteProperty( ctx->dpy, ctx->root, prop );
	XFlush( ctx->dpy );
}

static bool
win_has_game_id( steamcompmgr_win_t *w )
{
	return w->appID != 0;
}

static bool
win_is_useless( steamcompmgr_win_t *w )
{
	if ( w->isSysTrayIcon )
		return true;

	// Windows that are 1x1 are pretty useless for override redirects.
	// Just ignore them.
	// Fixes the Xbox Login in Age of Empires 2: DE.
	return w->GetGeometry().nWidth == 1 && w->GetGeometry().nHeight == 1;
}

static bool
win_is_override_redirect( steamcompmgr_win_t *w )
{
	if (w->type != steamcompmgr_win_type_t::XWAYLAND)
		return false;

	return w->xwayland().a.override_redirect && !w->ignoreOverrideRedirect && !win_is_useless( w );
}

static bool
win_skip_taskbar_and_pager( steamcompmgr_win_t *w )
{
	return w->skipTaskbar && w->skipPager;
}

static bool
win_skip_and_not_fullscreen( steamcompmgr_win_t *w )
{
	return win_skip_taskbar_and_pager( w ) && !w->isFullscreen;
}

static bool
win_maybe_a_dropdown( steamcompmgr_win_t *w )
{
	if ( w->type != steamcompmgr_win_type_t::XWAYLAND )
		return false;

	// Josh:
	// Right now we don't get enough info from Wine
	// about the true nature of windows to distringuish
	// something like the Fallout 4 Options menu from the
	// Warframe language dropdown. Until we get more stuff
	// exposed for that, there is this workaround to let that work.
	if ( w->appID == 230410 && w->maybe_a_dropdown && w->xwayland().transientFor && ( w->skipPager || w->skipTaskbar ) )
		return !win_is_useless( w );

	// Work around Antichamber splash screen until we hook up
	// the Proton window style deduction.
	if ( w->appID == 219890 )
		return false;

	// The Launcher in Witcher 2 (20920) has a clear window with WS_EX_LAYERED on top of it.
	//
	// The Age of Empires 2 Launcher also has a WS_EX_LAYERED window to separate controls
	// from its backing, which this seems to handle, although we seemingly don't handle
	// it's transparency yet, which I do not understand.
	//
	// Layered windows are windows that are meant to be transparent
	// with alpha blending + visual fx.
	// https://docs.microsoft.com/en-us/windows/win32/winmsg/window-features
	//
	// TODO: Come back to me for original Age of Empires HD launcher.
	// Does that use it? It wants blending!
	// 
	// Only do this if we have CONTROLPARENT right now. Some other apps, such as the
	// Street Fighter V (310950) Splash Screen also use LAYERED and TOOLWINDOW, and we don't
	// want that to be overlayed.
	// Ignore LAYERED if it's marked as top-level with WS_EX_APPWINDOW.
	// TODO: Find more apps using LAYERED.
	const uint32_t validLayered = WS_EX_CONTROLPARENT | WS_EX_LAYERED;
	const uint32_t invalidLayered = WS_EX_APPWINDOW;
	if ( w->hasHwndStyleEx &&
		( ( w->hwndStyleEx & validLayered   ) == validLayered ) &&
		( ( w->hwndStyleEx & invalidLayered ) == 0 ) )
		return true;

	// Forza Horizon 4 & 5 create a black background window that might incorrectly
	// be considered a valid dropdown and steal focus.
	if ( ( w->appID == 1293830 || w->appID == 1551360 ) &&
		w->maybe_a_dropdown && w->requestedWidth == 0 && w->requestedHeight == 0 )
		return false;

	// Josh:
	// The logic here is as follows. The window will be treated as a dropdown if:
	// 
	// If this window has a fixed position on the screen + static gravity:
	//  - If the window has either skipPage or skipTaskbar
	//    - If the window isn't a dialog, always treat it as a dropdown, as it's
	//      probably meant to be some form of popup.
	//    - If the window is a dialog 
	// 		- If the window has transient for, disregard it, as it is trying to redirecting us elsewhere
	//        ie. a settings menu dialog popup or something.
	//      - If the window has both skip taskbar and pager, treat it as a dialog.
	bool valid_maybe_a_dropdown =
		w->maybe_a_dropdown && ( ( !w->is_dialog || ( !w->xwayland().transientFor && win_skip_and_not_fullscreen( w ) ) ) && ( w->skipPager || w->skipTaskbar ) );
	return ( valid_maybe_a_dropdown || win_is_override_redirect( w ) ) && !win_is_useless( w );
}

static bool
win_is_disabled( steamcompmgr_win_t *w )
{
	if ( !w->hasHwndStyle )
		return false;

	return !!(w->hwndStyle & WS_DISABLED);
}

/* Returns true if a's focus priority > b's.
 *
 * This function establishes a list of criteria to decide which window should
 * have focus. The first criteria has higher priority. If the first criteria
 * is a tie, fallback to the second one, then the third, and so on.
 *
 * The general workflow is:
 *
 *     if ( windows don't have the same criteria value )
 *         return true if a should be focused;
 *     // This is a tie, fallback to the next criteria
 */
static bool
is_focus_priority_greater( steamcompmgr_win_t *a, steamcompmgr_win_t *b )
{
	if ( win_has_game_id( a ) != win_has_game_id( b ) )
		return win_has_game_id( a );

	// We allow using an override redirect window in some cases, but if we have
	// a choice between two windows we always prefer the non-override redirect
	// one.
	if ( win_is_override_redirect( a ) != win_is_override_redirect( b ) )
		return !win_is_override_redirect( a );

	// If the window is 1x1 then prefer anything else we have.
	if ( win_is_useless( a ) != win_is_useless( b ) )
		return !win_is_useless( a );

	if ( win_maybe_a_dropdown( a ) != win_maybe_a_dropdown( b ) )
		return !win_maybe_a_dropdown( a );

	if ( win_is_disabled( a ) != win_is_disabled( b ) )
		return !win_is_disabled( a );

	// Wine sets SKIP_TASKBAR and SKIP_PAGER hints for WS_EX_NOACTIVATE windows.
	// See https://github.com/Plagman/gamescope/issues/87
	if ( win_skip_and_not_fullscreen( a ) != win_skip_and_not_fullscreen( b ) )
		return !win_skip_and_not_fullscreen( a );

	// Prefer normal windows over dialogs
	// if we are an override redirect/dropdown window.
	if ( win_maybe_a_dropdown( a ) && win_maybe_a_dropdown( b ) &&
		a->is_dialog != b->is_dialog )
		return !a->is_dialog;

	if (a->type != steamcompmgr_win_type_t::XWAYLAND)
	{
		return true;
	}

	// Attempt to tie-break dropdowns by transient-for.
	if ( win_maybe_a_dropdown( a ) && win_maybe_a_dropdown( b ) &&
		!a->xwayland().transientFor != !b->xwayland().transientFor )
		return !a->xwayland().transientFor;

	if ( win_has_game_id( a ) && a->xwayland().map_sequence != b->xwayland().map_sequence )
		return a->xwayland().map_sequence > b->xwayland().map_sequence;

	// The damage sequences are only relevant for game windows.
	if ( win_has_game_id( a ) && a->xwayland().damage_sequence != b->xwayland().damage_sequence )
		return a->xwayland().damage_sequence > b->xwayland().damage_sequence;

	return false;
}

static bool windows_share_app( steamcompmgr_win_t *a, steamcompmgr_win_t *b )
{
	return ( a->appID != 0 && a->appID == b->appID ) ||
		( a->steamAppID != 0 && a->steamAppID == b->steamAppID );
}

static bool is_same_app_override_decoration( steamcompmgr_win_t *candidate, steamcompmgr_win_t *focus )
{
	if ( !focus || candidate->pid == focus->pid || !windows_share_app( candidate, focus ) )
		return false;

	// Xalia's cross-process highlight is a non-interactive, transparent layered
	// popup. Keep it out of the input-bearing override slot without rejecting
	// cross-process popups such as WebView2 dropdowns.
	const uint32_t uDecorationStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT;
	return win_is_override_redirect( candidate ) && candidate->hasHwndStyleEx &&
		( candidate->hwndStyleEx & uDecorationStyle ) == uDecorationStyle;
}

static bool is_good_override_candidate( steamcompmgr_win_t *override, steamcompmgr_win_t* focus )
{
	// Some Chrome/Edge dropdowns (ie. FH5 xbox login) will automatically close themselves if you
	// focus them while they are meant to be offscreen (-1,-1 and 1x1) so check that the
	// override's position is on-screen.
	if ( !focus )
		return false;

	auto rect = override->GetGeometry();

	// Non-interactive same-app helpers get painted as decorations instead.
	// Other same-app cross-process popups still need the override's input path.
	if ( is_same_app_override_decoration( override, focus ) )
		return false;

	if ( override->pid != focus->pid && !windows_share_app( override, focus ) )
		return false;

	return override != focus && (rect.nX + rect.nWidth) > 0 && (rect.nY + rect.nHeight) > 0;
}

// Same-app override-redirect windows from another process (eg. Xalia's
// highlight overlay) are decorations, not dropdowns. Paint them on top of
// the focused window so they coexist with its popups instead of fighting
// them for the override slot.
static void pick_decoration_windows( focus_t *pFocus )
{
	pFocus->decorationWindows.clear();

	if ( !pFocus->focusWindow || pFocus->focusWindow->type != steamcompmgr_win_type_t::XWAYLAND )
		return;

	xwayland_ctx_t *pFocusCtx = pFocus->focusWindow->xwayland().ctx;
	for ( steamcompmgr_win_t *w = pFocusCtx->list; w; w = w->xwayland().next )
	{
		if ( !is_same_app_override_decoration( w, pFocus->focusWindow ) || w == pFocus->overrideWindow )
			continue;

		if ( w->isOverlay || w->isExternalOverlay )
			continue;

		if ( w->xwayland().a.map_state != IsViewable || w->xwayland().a.c_class != InputOutput ||
			 w->opacity <= TRANSLUCENT )
			continue;

		// Skip helpers parked off-screen.
		auto rect = w->GetGeometry();
		if ( rect.nX + rect.nWidth <= 0 || rect.nY + rect.nHeight <= 0 )
			continue;

		pFocus->decorationWindows.push_back( w );
	}

	// ctx->list runs top to bottom, we paint the other way.
	std::reverse( pFocus->decorationWindows.begin(), pFocus->decorationWindows.end() );
}

// A dialog should not blink out while its own popup (eg. a combo box list or a nested
// message box) takes the override slot, so keep the previous override painted beneath it.
static void
carry_override_underlay( focus_t *pFocus, steamcompmgr_win_t *pPreviousOverride, steamcompmgr_win_t *pPreviousUnderlay )
{
	pFocus->overrideUnderlayWindow = pPreviousUnderlay;
	if ( pFocus->focusWindow && pFocus->overrideWindow && pPreviousOverride &&
		 pFocus->overrideWindow != pPreviousOverride &&
		 pPreviousOverride != pFocus->focusWindow &&
		 pPreviousOverride->pid == pFocus->focusWindow->pid &&
		 is_good_override_candidate( pPreviousOverride, pFocus->focusWindow ) )
	{
		pFocus->overrideUnderlayWindow = pPreviousOverride;
		focus_log.debugf( "Override underlay set: %s (%x)",
			pFocus->overrideUnderlayWindow->debug_name(), pFocus->overrideUnderlayWindow->id() );
	}

	if ( pFocus->overrideUnderlayWindow )
	{
		steamcompmgr_win_t *underlay = pFocus->overrideUnderlayWindow;
		if ( !pFocus->overrideWindow || underlay == pFocus->overrideWindow ||
			 underlay->type != steamcompmgr_win_type_t::XWAYLAND ||
			 underlay->xwayland().a.map_state != IsViewable ||
			 !is_good_override_candidate( underlay, pFocus->focusWindow ) )
		{
			if ( underlay != pFocus->overrideWindow )
				focus_log.debugf( "Override underlay dropped: %s (%x)", underlay->debug_name(), underlay->id() );
			pFocus->overrideUnderlayWindow = nullptr;
		}
	}
}

static void
handle_desktop_window(steamcompmgr_win_t *w);

static bool
pick_primary_focus_and_override(
	focus_t *out,
	Window focusControlWindow,
	const std::vector<steamcompmgr_win_t*>& vecPossibleFocusWindows,
	bool globalFocus,
	const std::vector<uint32_t>& ctxFocusControlAppIDs,
	uint64_t ulVirtualFocusKey,
	gamescope::VirtualConnectorStrategy eStrategy )
{
	bool localGameFocused = false;
	steamcompmgr_win_t *focus = NULL, *override_focus = NULL;

	bool controlledFocus = eStrategy != gamescope::VirtualConnectorStrategies::SingleApplication || focusControlWindow != None || !ctxFocusControlAppIDs.empty();
	if ( controlledFocus )
	{
		if ( eStrategy == gamescope::VirtualConnectorStrategies::SteamControlled )
		{
			if ( focusControlWindow != None )
			{
				for ( steamcompmgr_win_t *focusable_window : vecPossibleFocusWindows )
				{
					if ( focusable_window->type != steamcompmgr_win_type_t::XWAYLAND )
						continue;

					if ( focusable_window->xwayland().id == focusControlWindow )
					{
						focus = focusable_window;
						localGameFocused = true;
						goto found;
					}
				}
			}

			for ( auto focusable_appid : ctxFocusControlAppIDs )
			{
				for ( steamcompmgr_win_t *focusable_window : vecPossibleFocusWindows )
				{
					if ( focusable_window->appID == focusable_appid )
					{
						focus = focusable_window;
						localGameFocused = true;
						goto found;
					}
				}
			}
		}
		else
		{
			for ( steamcompmgr_win_t *focusable_window : vecPossibleFocusWindows )
			{
				if ( focusable_window->GetVirtualConnectorKey( eStrategy ) == ulVirtualFocusKey )
				{
					focus = focusable_window;
					localGameFocused = true;
					goto found;
				}
			}
		}

found:;
	}

	if ( !focus && ( !globalFocus || !controlledFocus ) )
	{
		if ( !vecPossibleFocusWindows.empty() )
		{
			focus = vecPossibleFocusWindows[ 0 ];
			localGameFocused = focus->appID != 0;
		}
	}

	auto resolveTransientOverrides = [&](bool maybe)
	{
		if ( !focus || focus->type != steamcompmgr_win_type_t::XWAYLAND )
			return;

		// Do some searches to find transient links to override redirects too.
		while ( true )
		{
			bool bFoundTransient = false;

			for ( steamcompmgr_win_t *candidate : vecPossibleFocusWindows )
			{
				if ( candidate->type != steamcompmgr_win_type_t::XWAYLAND )
					continue;

				bool is_dropdown = maybe ? win_maybe_a_dropdown( candidate ) : win_is_override_redirect( candidate );
				if ( ( !override_focus || candidate != override_focus ) && candidate != focus &&
					( ( !override_focus && candidate->xwayland().transientFor == focus->xwayland().id ) || ( override_focus && candidate->xwayland().transientFor == override_focus->xwayland().id ) ) &&
					 is_dropdown)
				{
					bFoundTransient = true;
					override_focus = candidate;
					break;
				}
			}

			// Hopefully we can't have transient cycles or we'll have to maintain a list of visited windows here
			if ( bFoundTransient == false )
				break;
		}
	};

	if ( focus && focus->type == steamcompmgr_win_type_t::XWAYLAND )
	{
		if ( !focusControlWindow )
		{
			// Do some searches through game windows to follow transient links if needed
			while ( true )
			{
				bool bFoundTransient = false;

				for ( steamcompmgr_win_t *candidate : vecPossibleFocusWindows )
				{
					if ( candidate->type != steamcompmgr_win_type_t::XWAYLAND )
						continue;

					if ( candidate != focus && candidate->xwayland().transientFor == focus->xwayland().id && !win_maybe_a_dropdown( candidate ) )
					{
						bFoundTransient = true;
						focus = candidate;
						break;
					}
				}

				// Hopefully we can't have transient cycles or we'll have to maintain a list of visited windows here
				if ( bFoundTransient == false )
					break;
			}
		}

		if ( !override_focus )
		{
			if ( !ctxFocusControlAppIDs.empty() )
			{
				for ( steamcompmgr_win_t *override : vecPossibleFocusWindows )
				{
					if ( win_is_override_redirect(override) && is_good_override_candidate(override, focus) && override->appID == focus->appID ) {
						override_focus = override;
						break;
					}
				}
			}
			else if ( !vecPossibleFocusWindows.empty() )
			{
				for ( steamcompmgr_win_t *override : vecPossibleFocusWindows )
				{
					if ( win_is_override_redirect(override) && is_good_override_candidate(override, focus) ) {
						override_focus = override;
						break;
					}
				}
			}

			resolveTransientOverrides( false );
		}
	}

	if ( focus )
	{
		if ( window_has_commits( focus ) ) 
			out->focusWindow = focus;
		else
			focus->outdatedInteractiveFocus = true;

		// Always update X's idea of focus, but still dirty
		// the it being outdated so we can resolve that globally later.
		//
		// Only affecting X and not the WL idea of focus here,
		// we always want to think the window is focused.
		// but our real presenting focus and input focus can be elsewhere.
		if ( !globalFocus )
			out->focusWindow = focus;
	}

	if ( !override_focus && focus )
	{
		if ( controlledFocus )
		{
			for ( auto focusable_appid : ctxFocusControlAppIDs )
			{
				for ( steamcompmgr_win_t *fake_override : vecPossibleFocusWindows )
				{
					if ( fake_override->appID == focusable_appid )
					{
						if ( win_maybe_a_dropdown( fake_override ) && is_good_override_candidate( fake_override, focus ) && fake_override->appID == focus->appID )
						{
							override_focus = fake_override;
							goto found2;
						}
					}
				}
			}
		}
		else
		{
			for ( steamcompmgr_win_t *fake_override : vecPossibleFocusWindows )
			{
				if ( win_maybe_a_dropdown( fake_override ) && is_good_override_candidate( fake_override, focus ) )
				{
					override_focus = fake_override;
					goto found2;
				}
			}	
		}
		
		found2:;
		resolveTransientOverrides( true );
	}

	out->overrideWindow = override_focus;

	return localGameFocused;
}

 std::vector< steamcompmgr_win_t* > xwayland_ctx_t::GetPossibleFocusWindows()
 {
	std::vector<steamcompmgr_win_t*> vecPossibleFocusWindows;

	for (steamcompmgr_win_t *w = this->list; w; w = w->xwayland().next)
	{
		// Always skip system tray icons and overlays
		if ( w->isSysTrayIcon || w->isOverlay || w->isExternalOverlay )
		{
			continue;
		}

		// Skip overlay targets
		if ( w->oulTargetVROverlay && !cv_vr_show_forwarded_overlays )
		{
			continue;
		}

		// Skip streaming client video window
		if ( w->isSteamStreamingClientVideo )
		{
			continue;
		}

		if ( gamescope::cv_backend_virtual_connector_strategy == gamescope::VirtualConnectorStrategies::SteamControlled )
		{
			if ( !( win_has_game_id( w ) || window_is_steam( w ) || w->isSteamStreamingClient ) )	
				continue;
		}

		if ( w->xwayland().a.map_state == IsViewable && w->xwayland().a.c_class == InputOutput &&
			 (w->opacity > TRANSLUCENT || w->isSteamStreamingClient ) )
		{
			vecPossibleFocusWindows.push_back( w );
		}
	}

	std::stable_sort( vecPossibleFocusWindows.begin(), vecPossibleFocusWindows.end(), is_focus_priority_greater );

	return vecPossibleFocusWindows;
 }

static void set_wm_state( xwayland_ctx_t *ctx, Window win, uint32_t state )
{
	uint32_t wmState[] = { state, None };
	XChangeProperty(ctx->dpy, win, ctx->atoms.WMStateAtom, ctx->atoms.WMStateAtom, 32,
				PropModeReplace, (unsigned char *)wmState,
				sizeof(wmState) / sizeof(wmState[0]));
}

void xwayland_ctx_t::DetermineAndApplyFocus( const std::vector< steamcompmgr_win_t* > &vecPossibleFocusWindows )
{
	xwayland_ctx_t *ctx = this;

	steamcompmgr_win_t *inputFocus = NULL;

	steamcompmgr_win_t *prevFocusWindow = ctx->focus.focusWindow;
	ctx->focus.overlayWindow = nullptr;
	ctx->focus.notificationWindow = nullptr;
	ctx->focus.overrideWindow = nullptr;
	ctx->focus.externalOverlayWindow = nullptr;

	unsigned int maxOpacity = 0;
	unsigned int maxOpacityExternal = 0;
	for (steamcompmgr_win_t *w = ctx->list; w; w = w->xwayland().next)
	{
		if (w->isOverlay)
		{
			// The interactive overlay (Steam/QAM) spans the full root window width or asks for input.
			if ((w->GetGeometry().nWidth >= ctx->root_width || w->inputFocusMode) && w->opacity >= maxOpacity)
			{
				ctx->focus.overlayWindow = w;
				maxOpacity = w->opacity;
			}
			else
			{
				ctx->focus.notificationWindow = w;
			}
		}

		if (w->isExternalOverlay)
		{
			if (w->opacity > maxOpacityExternal)
			{
				ctx->focus.externalOverlayWindow = w;
				maxOpacityExternal = w->opacity;
			}
		}

		if ( gamescope::VirtualConnectorIsSingleOutput() )
		{
			if ( w->isOverlay && w->inputFocusMode )
			{
				inputFocus = w;
			}
		}
	}

	gamescope::VirtualConnectorStrategy eStrategy = gamescope::VirtualConnectorStrategies::PerWindow;
	gamescope::VirtualConnectorKey_t ulKey = 0;

	if ( ctx->xwayland_server->get_index() != 0 )
	{
		eStrategy = gamescope::VirtualConnectorStrategies::SteamControlled;
		ulKey = 0;
	}
	else if ( GetBackend() && GetBackend()->GetCurrentConnector() )
	{
		eStrategy = gamescope::cv_backend_virtual_connector_strategy;
		ulKey = GetBackend()->GetCurrentConnector()->GetVirtualConnectorKey();
	}

	pick_primary_focus_and_override( &ctx->focus, ctx->focusControlWindow, vecPossibleFocusWindows, false, vecFocuscontrolAppIDs, ulKey, eStrategy );

	// The VR mouse connector path below may pick a different mouse override.
	ctx->focus.overrideWindowMouse = ctx->focus.overrideWindow;

	if ( inputFocus == NULL )
	{
		inputFocus = ctx->focus.focusWindow;
	}

	if ( ctx->focus.focusWindow )
	{
		if ( prevFocusWindow != ctx->focus.focusWindow )
		{
			Window id = ctx->focus.focusWindow->xwayland().id;

			/* Some games (e.g. DOOM Eternal) don't react well to being put back as
			* iconic, so never do that. Only take them out of iconic. */
			set_wm_state( ctx, id, ICCCM_NORMAL_STATE );

			gpuvis_trace_printf( "determine_and_apply_focus focus %lu", id );

			if ( debugFocus == true )
			{
				xwm_log.debugf( "determine_and_apply_focus focus %lu", id );
				char buf[512];
				char *display = XDisplayString( ctx->dpy );
				sprintf( buf,  "xwininfo -d %s -id 0x%lx; xprop -d %s -id 0x%lx; xwininfo -d %s -root -tree", display, id, display, id, display );
				system( buf );
			}
		}
	}

	steamcompmgr_win_t *keyboardFocusWin = inputFocus;

	if ( gamescope::VirtualConnectorIsSingleOutput() )
	{
		if ( inputFocus && inputFocus->inputFocusMode == 2 )
			keyboardFocusWin = ctx->focus.focusWindow;
	}
	else
	{
		// Handle mouse focus being totally disjoint from KB in VR.
		if ( GetBackend() && GetBackend()->GetCurrentMouseConnector() )
		{
			gamescope::VirtualConnectorKey_t ulMouseKey = GetBackend()->GetCurrentMouseConnector()->GetVirtualConnectorKey();
			
			focus_t mouse_focus{};
			pick_primary_focus_and_override( &mouse_focus, ctx->focusControlWindow, vecPossibleFocusWindows, false, vecFocuscontrolAppIDs, ulMouseKey, eStrategy );

			if ( mouse_focus.overrideWindow || mouse_focus.focusWindow )
			{
				inputFocus = mouse_focus.overrideWindow ? mouse_focus.overrideWindow : mouse_focus.focusWindow;
				ctx->focus.overrideWindowMouse = mouse_focus.overrideWindow;
			}
		}

		uint64_t ulFocusedKeyboardOverlayVR = g_FocusedVROverlayKeyboard;
		uint64_t ulFocusedMouseOverlayVR = g_FocusedVROverlayMouse;

		if ( ulFocusedKeyboardOverlayVR || ulFocusedMouseOverlayVR )
		{
			for ( steamcompmgr_win_t *queryWindow = ctx->list; queryWindow; queryWindow = queryWindow->xwayland().next )
			{
				if ( queryWindow->oulTargetVROverlay && *queryWindow->oulTargetVROverlay == ulFocusedKeyboardOverlayVR )
				{
					focus_log.debugf( "[XWL] Overriding keyboard focus window with VR forwarder overlay! Overlay: 0x%lx XWindow: 0x%x Title: %s", ulFocusedKeyboardOverlayVR, queryWindow->id(), queryWindow->debug_name() );

					keyboardFocusWin = queryWindow;
					ctx->focus.focusWindow = queryWindow;

					// No support for overrides with this VR path!
					ctx->focus.overrideWindow = nullptr;
					ctx->focus.overrideWindowMouse = nullptr;
				}

				if ( queryWindow->oulTargetVROverlay && *queryWindow->oulTargetVROverlay == ulFocusedMouseOverlayVR )
				{
					// We don't want to do any mouse input for target VR overlays right now.
					// SteamWebHelper is handling this.

					if ( !inputFocus )
						inputFocus = queryWindow;

					// No support for overrides with this VR path!
					ctx->focus.overrideWindow = nullptr;
					ctx->focus.overrideWindowMouse = nullptr;
				}
			}
		}
	}

	if ( !ctx->focus.focusWindow )
	{
		return;
	}

	if ( !inputFocus )
	{
		inputFocus = ctx->focus.focusWindow;
	}

	Window keyboardFocusWindow = keyboardFocusWin ? keyboardFocusWin->xwayland().id : None;

	// If the top level parent of our current keyboard window is the same as our target (top level) input focus window
	// then keep focus on that and don't yank it away to the top level input focus window.
	// Fixes dropdowns in Steam CEF.
	if ( keyboardFocusWindow && ctx->currentKeyboardFocusWindow && find_win( ctx, ctx->currentKeyboardFocusWindow ) == keyboardFocusWin )
		keyboardFocusWindow = ctx->currentKeyboardFocusWindow;

	if ( ctx->focus.inputFocusWindow != inputFocus ||
		ctx->focus.inputFocusMode != inputFocus->inputFocusMode ||
		ctx->currentKeyboardFocusWindow != keyboardFocusWindow )
	{
		if ( debugFocus == true )
		{
			xwm_log.debugf( "determine_and_apply_focus inputFocus %lu", inputFocus->xwayland().id );
		}

		if ( !ctx->focus.overrideWindow || ctx->focus.overrideWindow != keyboardFocusWin )
		{
			// Retargeting the toplevel would unfocus CEF's browser subwindow.
			// A subwindow reverts to its parent so it can't strand focus on None.
			int nRevertMode = keyboardFocusWindow == keyboardFocusWin->xwayland().id ? RevertToNone : RevertToParent;
			XSetInputFocus(ctx->dpy, keyboardFocusWindow, nRevertMode, CurrentTime);

			// wine >= 10.0 treats _NET_ACTIVE_WINDOW as foreground, so it must track real keyboard focus.
			Window activeWindow = keyboardFocusWin->xwayland().id;
			XChangeProperty(ctx->dpy, ctx->root, ctx->atoms.netActiveWindowAtom,
							XA_WINDOW, 32, PropModeReplace, (unsigned char *)&activeWindow, 1);
		}

		if ( ctx->focus.inputFocusWindow != inputFocus ||
			 ctx->focus.inputFocusMode != inputFocus->inputFocusMode )
		{
			// If the window doesn't want focus when hidden, move it away
			// as we are going to hide it straight after.
			// otherwise, if we switch from wanting it to not
			// (steam -> game)
			// put us back in the centre of the screen.
			if (window_wants_no_focus_when_mouse_hidden(inputFocus))
				ctx->focus.bResetToCorner = true;
			else if ( window_wants_no_focus_when_mouse_hidden(inputFocus) != window_wants_no_focus_when_mouse_hidden(ctx->focus.inputFocusWindow) )
				ctx->focus.bResetToCenter = true;

			// cursor is likely not interactable anymore in its original context, hide
			// don't care if we change kb focus window due to that happening when
			// going from override -> focus and we don't want to hide then as it's probably a dropdown.
			ctx->cursor->hide();
		}

		ctx->focus.inputFocusWindow = inputFocus;
		ctx->focus.inputFocusMode = inputFocus->inputFocusMode;
		ctx->currentKeyboardFocusWindow = keyboardFocusWindow;
	}

	steamcompmgr_win_t *w;
	w = ctx->focus.focusWindow;

	if ( inputFocus == ctx->focus.focusWindow && ctx->focus.overrideWindowMouse )
		inputFocus = ctx->focus.overrideWindowMouse;

	if ( ctx->list[0].xwayland().id != inputFocus->xwayland().id )
		inputFocus->Raise();

	// X confines the pointer to the screen, so a screen-sized focus window only
	// sees all of it at the origin. Place it there once, a client that moves it
	// afterwards keeps its position. Oversized windows stay put, clients centre
	// those to keep the middle reachable.
	//
	// Force maximize nested window re-pins on every pass instead of once: the
	// user asked for the window to fill the canvas, so a client that moves its
	// root-sized window off the origin after we resized it (Minecraft/GLFW
	// restoring its own position) would otherwise leave part of the canvas
	// unreachable by the pointer. Size unchanged => `placed` stays set, so
	// the once-only rule alone never corrected it.
	const Rect rect = w->GetGeometry();

	if ( ( !w->placed || ctx->force_windows_fullscreen ) && rect.nWidth == ctx->root_width && rect.nHeight == ctx->root_height )
	{
		if ( rect.nX != 0 || rect.nY != 0 )
			XMoveWindow(ctx->dpy, w->xwayland().id, 0, 0);

		w->placed = true;
	}

	if ( win_has_game_id( w ) )
	{
		// A game window larger than the screen gets the fullscreen treatment
		// too (added 2026-09-08 -- "changing the resolution breaks the mouse
		// in Rust", superdoc/features/cursor-pipeline.md, "A window larger
		// than the screen"). X confines the pointer to the screen, so the part
		// of such a window past the root edge can be seen (we composite the
		// whole buffer) but never pointed at: the sprite stops at the root
		// edge while the host pointer, mapped onto the whole window, goes on.
		// Measured with a Wine client across a runtime nested-mode change:
		// the resize below lands, Wine puts its window back to its own size
		// and drops _NET_WM_STATE_FULLSCREEN, and from then on a host sample
		// at 95% of the output reached the game at the clamped root corner.
		// Wine accepts the second resize (verified; --force-windows-fullscreen
		// does exactly this every pass and converges), so the rule is simply
		// that the focused game window never exceeds the screen. A window
		// SMALLER than the root is left alone: it is fully reachable, and
		// forcing it up would hand a Wine game an X window bigger than the
		// surface it draws.
		//
		// Judged on the size the window is HEADING for -- its size hints when
		// it has them, its geometry otherwise -- not on its geometry alone:
		// a window we have just shrunk to the root still asks for its old size
		// through WM_NORMAL_HINTS, and judging the geometry would send it back
		// through the size-hints branch below, which would grow it again, and
		// so on at frame rate (measured: an SDL3 client flapped 1280x720 <->
		// 960x540 for the rest of the session).
		bool bWantsRootSize = window_is_fullscreen( ctx->focus.focusWindow ) || ctx->force_windows_fullscreen;
		if ( !bWantsRootSize )
		{
			const int nHeadingWidth  = ctx->focus.focusWindow->sizeHintsSpecified ? (int)ctx->focus.focusWindow->requestedWidth  : w->GetGeometry().nWidth;
			const int nHeadingHeight = ctx->focus.focusWindow->sizeHintsSpecified ? (int)ctx->focus.focusWindow->requestedHeight : w->GetGeometry().nHeight;
			bWantsRootSize = nHeadingWidth > ctx->root_width || nHeadingHeight > ctx->root_height;
		}

		if ( bWantsRootSize )
		{
			bool bIsSteam = window_is_steam( ctx->focus.focusWindow );
			int fs_width  = ctx->root_width;
			int fs_height = ctx->root_height;
			if ( bIsSteam && g_nSteamMaxHeight && ctx->root_height > g_nSteamMaxHeight )
			{
				float steam_height_scale = g_nSteamMaxHeight / (float)ctx->root_height;
				fs_height = g_nSteamMaxHeight;
				fs_width  = ctx->root_width * steam_height_scale;
			}

			if ( w->GetGeometry().nWidth != fs_width || w->GetGeometry().nHeight != fs_height || globalScaleRatio != 1.0f )
				XResizeWindow(ctx->dpy, ctx->focus.focusWindow->xwayland().id, fs_width, fs_height);
		}
		else
		{
			if (ctx->focus.focusWindow->sizeHintsSpecified &&
				((unsigned)ctx->focus.focusWindow->GetGeometry().nWidth != ctx->focus.focusWindow->requestedWidth ||
				(unsigned)ctx->focus.focusWindow->GetGeometry().nHeight != ctx->focus.focusWindow->requestedHeight))
			{
				XResizeWindow(ctx->dpy, ctx->focus.focusWindow->xwayland().id, ctx->focus.focusWindow->requestedWidth, ctx->focus.focusWindow->requestedHeight);
			}
		}
	}
	else
	{
		handle_desktop_window( w );
	}

	Window	    root_return = None, parent_return = None;
	Window	    *children = NULL;
	unsigned int    nchildren = 0;
	unsigned int    i = 0;

	XQueryTree(ctx->dpy, w->xwayland().id, &root_return, &parent_return, &children, &nchildren);

	while (i < nchildren)
	{
		XSelectInput( ctx->dpy, children[i], FocusChangeMask );
		i++;
	}

	XFree(children);

	ctx->focus.ulCurrentFocusSerial = GetFocusSerial();
}

wlr_surface *win_surface(steamcompmgr_win_t *window)
{
	if (!window)
		return nullptr;

	return window->main_surface();
}

const char *get_win_display_name(steamcompmgr_win_t *window)
{
	if ( window->type == steamcompmgr_win_type_t::XWAYLAND )
		return window->xwayland().ctx->xwayland_server->get_nested_display_name();
	else if ( window->type == steamcompmgr_win_type_t::XDG )
		return wlserver_get_wl_display_name();
	else
		return "";
}


static std::vector< steamcompmgr_win_t* >
steamcompmgr_xdg_get_possible_focus_windows()
{
	std::vector< steamcompmgr_win_t* > windows;
	for ( auto &win : g_steamcompmgr_xdg_wins )
	{
		// Always skip system tray icons and overlays
		if ( win->isSysTrayIcon || win->isOverlay || win->isExternalOverlay )
		{
			continue;
		}

		windows.emplace_back( win.get() );
	}
	return windows;
}

static std::vector< steamcompmgr_win_t* > GetGlobalPossibleFocusWindows()
{
	std::vector< steamcompmgr_win_t* > vecPossibleFocusWindows;

	{
		gamescope_xwayland_server_t *server = NULL;
		for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
		{
			std::vector< steamcompmgr_win_t* > vecLocalPossibleFocusWindows = server->ctx->GetPossibleFocusWindows();
			vecPossibleFocusWindows.insert( vecPossibleFocusWindows.end(), vecLocalPossibleFocusWindows.begin(), vecLocalPossibleFocusWindows.end() );
		}
	}

	{
		std::vector< steamcompmgr_win_t* > vecLocalPossibleFocusWindows = steamcompmgr_xdg_get_possible_focus_windows();
		vecPossibleFocusWindows.insert( vecPossibleFocusWindows.end(), vecLocalPossibleFocusWindows.begin(), vecLocalPossibleFocusWindows.end() );
	}

	// Determine global primary focus
	std::stable_sort( vecPossibleFocusWindows.begin(), vecPossibleFocusWindows.end(), is_focus_priority_greater );

	return vecPossibleFocusWindows;
}

static void
steamcompmgr_xdg_determine_and_apply_focus( const std::vector< steamcompmgr_win_t* > &vecPossibleFocusWindows )
{
	for ( auto &window : g_steamcompmgr_xdg_wins )
	{
		if (window->isOverlay)
			g_steamcompmgr_xdg_focus.overlayWindow = window.get();

		if (window->isExternalOverlay)
			g_steamcompmgr_xdg_focus.externalOverlayWindow = window.get();
	}

	gamescope::VirtualConnectorStrategy eStrategy = gamescope::cv_backend_virtual_connector_strategy == gamescope::VirtualConnectorStrategies::SteamControlled
		? gamescope::VirtualConnectorStrategies::SteamControlled
		: gamescope::VirtualConnectorStrategies::PerWindow;

	pick_primary_focus_and_override( &g_steamcompmgr_xdg_focus, None, vecPossibleFocusWindows, false, vecFocuscontrolAppIDs, 0, eStrategy );
}

uint32_t g_focusedBaseAppId = 0;

static void
DumpFocusInfo()
{
	global_focus_t *pFocus = GetCurrentFocus();
	if ( !pFocus )
		return;

	auto dump_win = []( const char *pszRole, steamcompmgr_win_t *w )
	{
		if ( w )
			focus_log.infof( "%s: 0x%x (%s) appID=%u", pszRole, w->id(), w->debug_name(), w->appID );
		else
			focus_log.infof( "%s: none", pszRole );
	};

	dump_win( "Global focus window", pFocus->focusWindow );
	dump_win( "Global input focus window", pFocus->inputFocusWindow );
	dump_win( "Global keyboard focus window", pFocus->keyboardFocusWindow );
	dump_win( "Global override window", pFocus->overrideWindow );
	dump_win( "Global overlay window", pFocus->overlayWindow );

	// Only the current connector's focus gets published to Steam, so dump
	// every connector's focus next to the current key.
	gamescope::IBackendConnector *pCurrentConnector = GetBackend()->GetCurrentConnector();
	gamescope::VirtualConnectorKey_t ulCurrentKey = pCurrentConnector ? pCurrentConnector->GetVirtualConnectorKey() : 0;
	std::string_view svStrategy = gamescope::VirtualConnectorStrategyToString( gamescope::cv_backend_virtual_connector_strategy );
	focus_log.infof( "Virtual connector strategy: %.*s, current key: 0x%" PRIx64,
		(int)svStrategy.size(), svStrategy.data(), ulCurrentKey );

	for ( auto &[ ulKey, focus ] : g_VirtualConnectorFocuses )
	{
		steamcompmgr_win_t *w = focus.focusWindow;
		focus_log.infof( "  Connector 0x%" PRIx64 "%s: focus window %s appID=%u", ulKey,
			ulKey == ulCurrentKey ? " (current)" : "",
			w ? w->debug_name() : "none", w ? w->appID : 0 );
	}

	xwayland_ctx_t *root_ctx = wlserver_get_xwayland_server( 0 )->ctx.get();
	focus_log.infof( "Focused app property: %u", get_prop( root_ctx, root_ctx->root, root_ctx->atoms.gamescopeFocusedAppAtom, 0 ) );
	focus_log.infof( "Focused window property: 0x%x", get_prop( root_ctx, root_ctx->root, root_ctx->atoms.gamescopeFocusedWindowAtom, 0 ) );

	gamescope_xwayland_server_t *server = NULL;
	for ( size_t i = 0; ( server = wlserver_get_xwayland_server( i ) ); i++ )
	{
		xwayland_ctx_t *ctx = server->ctx.get();
		Window realFocus = None;
		int nRevertMode = 0;
		XGetInputFocus( ctx->dpy, &realFocus, &nRevertMode );
		steamcompmgr_win_t *realWin = find_win( ctx, realFocus );
		focus_log.infof( "Server %zu keyboard focus: 0x%lx (%s) revert=%d wanted=0x%lx", i,
			realFocus, realWin ? realWin->debug_name() : "untracked", nRevertMode, ctx->currentKeyboardFocusWindow );
		dump_win( "  Focus window", ctx->focus.focusWindow );
		dump_win( "  Input focus window", ctx->focus.inputFocusWindow );
		dump_win( "  Override window", ctx->focus.overrideWindow );
	}
}

static void
determine_and_apply_focus( global_focus_t *pFocus )
{
	gamescope_xwayland_server_t *root_server = wlserver_get_xwayland_server(0);
	xwayland_ctx_t *root_ctx = root_server->ctx.get();
	global_focus_t previousLocalFocus = *pFocus;
	*pFocus = global_focus_t{};
	pFocus->focusWindow = previousLocalFocus.focusWindow;
	pFocus->cursor = root_ctx->cursor.get();
	pFocus->ulVirtualFocusKey = previousLocalFocus.ulVirtualFocusKey;
	pFocus->pVirtualConnector = previousLocalFocus.pVirtualConnector;
	gameFocused = false;

	focus_log.debugf( "Rerolling global focus..." );

	std::vector< unsigned long > focusable_appids;
	std::vector< unsigned long > focusable_windows;

	// Apply focus to the XWayland contexts.
	{
		gamescope_xwayland_server_t *server = NULL;
		for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
		{
			std::vector< steamcompmgr_win_t* > vecLocalPossibleFocusWindows = server->ctx->GetPossibleFocusWindows();
			if ( server->ctx->focus.IsDirty() )
				server->ctx->DetermineAndApplyFocus( vecLocalPossibleFocusWindows );
		}
	}

	// Apply focus to XDG contexts (TODO merge me with some nice abstraction of "environments")
	{
		std::vector< steamcompmgr_win_t* > vecLocalPossibleFocusWindows = steamcompmgr_xdg_get_possible_focus_windows();
		if ( g_steamcompmgr_xdg_focus.IsDirty() )
			steamcompmgr_xdg_determine_and_apply_focus( vecLocalPossibleFocusWindows );
	}

	// Determine local context focuses
	std::vector<steamcompmgr_win_t *> vecPossibleFocusWindows = GetGlobalPossibleFocusWindows();

	for ( steamcompmgr_win_t *focusable_window : vecPossibleFocusWindows )
	{
		if ( focusable_window->type != steamcompmgr_win_type_t::XWAYLAND )
			continue;

		// Exclude windows that are useless (1x1), skip taskbar + pager or override redirect windows
		// from the reported focusable windows to Steam.
		if ( win_is_useless( focusable_window ) ||
			win_skip_and_not_fullscreen( focusable_window ) ||
			focusable_window->xwayland().a.override_redirect )
			continue;

		unsigned int unAppID = focusable_window->appID;
		if ( unAppID != 0 )
		{
			unsigned long j;
			for( j = 0; j < focusable_appids.size(); j++ )
			{
				if ( focusable_appids[ j ] == unAppID )
				{
					break;
				}
			}
			if ( j == focusable_appids.size() )
			{
				focusable_appids.push_back( unAppID );
			}
		}

		// list of [window, appid, pid] triplets
		focusable_windows.push_back( focusable_window->xwayland().id );
		focusable_windows.push_back( focusable_window->appID );
		focusable_windows.push_back( focusable_window->pid );
	}

	XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusableAppsAtom, XA_CARDINAL, 32, PropModeReplace,
					 (unsigned char *)focusable_appids.data(), focusable_appids.size() );

	XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusableWindowsAtom, XA_CARDINAL, 32, PropModeReplace,
					 (unsigned char *)focusable_windows.data(), focusable_windows.size() );

	gameFocused = pick_primary_focus_and_override( pFocus, root_ctx->focusControlWindow, vecPossibleFocusWindows, true, vecFocuscontrolAppIDs,
		pFocus->ulVirtualFocusKey,
		gamescope::cv_backend_virtual_connector_strategy );

	if ( pFocus->overrideWindow != previousLocalFocus.overrideWindow )
	{
		if ( pFocus->overrideWindow )
			focus_log.debugf( "Override pick: %s (%x) override_redirect=%d pid=%d",
				pFocus->overrideWindow->debug_name(), pFocus->overrideWindow->id(),
				(int)win_is_override_redirect( pFocus->overrideWindow ), pFocus->overrideWindow->pid );
		else
			focus_log.debugf( "Override pick: none" );
	}

	carry_override_underlay( pFocus, previousLocalFocus.overrideWindow, previousLocalFocus.overrideUnderlayWindow );

	// Pick overlay/notifications from root ctx
	pFocus->overlayWindow = root_ctx->focus.overlayWindow;
	pFocus->externalOverlayWindow = root_ctx->focus.externalOverlayWindow;
	pFocus->notificationWindow = root_ctx->focus.notificationWindow;

	if ( !pFocus->overlayWindow )
	{
		pFocus->overlayWindow = g_steamcompmgr_xdg_focus.overlayWindow;
	}

	if ( !pFocus->externalOverlayWindow )
	{
		pFocus->externalOverlayWindow = g_steamcompmgr_xdg_focus.externalOverlayWindow;
	}

	pick_decoration_windows( pFocus );

	bool bUseOverlay = gamescope::VirtualConnectorIsSingleOutput() || gamescope::VirtualConnectorKeyIsSteam( pFocus->ulVirtualFocusKey );
	if ( !bUseOverlay )
	{
		pFocus->overlayWindow = nullptr;
		pFocus->notificationWindow = nullptr;
	}

	// Pick inputFocusWindow
	if ( gamescope::VirtualConnectorIsSingleOutput() &&
	     pFocus->overlayWindow && pFocus->overlayWindow->inputFocusMode )
	{
		pFocus->inputFocusWindow = pFocus->overlayWindow;
		pFocus->keyboardFocusWindow = pFocus->overlayWindow;
	}
	else
	{
		pFocus->inputFocusWindow = pFocus->focusWindow;
		pFocus->keyboardFocusWindow = pFocus->overrideWindow ? pFocus->overrideWindow : pFocus->focusWindow;
	}

	if ( !gamescope::VirtualConnectorIsSingleOutput() )
	{
		uint64_t ulFocusedKeyboardOverlayVR = g_FocusedVROverlayKeyboard;
		uint64_t ulFocusedMouseOverlayVR = g_FocusedVROverlayMouse;

		focus_log.debugf( "Current focus VR overlays: keyboard 0x%lx | mouse 0x%lx", ulFocusedKeyboardOverlayVR, ulFocusedMouseOverlayVR );

		if ( ulFocusedKeyboardOverlayVR || ulFocusedMouseOverlayVR )
		{
			for ( steamcompmgr_win_t *queryWindow = root_ctx->list; queryWindow; queryWindow = queryWindow->xwayland().next )
			{
				if ( queryWindow->oulTargetVROverlay && *queryWindow->oulTargetVROverlay == ulFocusedKeyboardOverlayVR )
				{
					focus_log.debugf( "[WL GLOBAL] Overriding keyboard focus window with VR forwarder overlay! Overlay: 0x%lx XWindow: 0x%x Title: %s", ulFocusedKeyboardOverlayVR, queryWindow->id(), queryWindow->debug_name() );
					pFocus->keyboardFocusWindow = queryWindow;

					pFocus->overrideWindow = nullptr;
					pFocus->overrideUnderlayWindow = nullptr;
					pFocus->decorationWindows.clear();
				}

				if ( queryWindow->oulTargetVROverlay && *queryWindow->oulTargetVROverlay == ulFocusedMouseOverlayVR )
				{
					// We don't want to do any mouse input for target VR overlays right now.
					// SteamWebHelper is handling this.

					//pFocus->inputFocusWindow = queryWindow;

					pFocus->overrideWindow = nullptr;
					pFocus->overrideUnderlayWindow = nullptr;
					pFocus->decorationWindows.clear();
				}
			}
		}
	}

	// After the VR forwarder has had its say, since it clears both.
	if ( pFocus->decorationWindows != previousLocalFocus.decorationWindows ||
		 pFocus->overrideUnderlayWindow != previousLocalFocus.overrideUnderlayWindow )
		hasRepaintNonBasePlane = true;

	// Pick cursor from our input focus window

	// Initially pick cursor from the ctx of our input focus.
	if (pFocus->inputFocusWindow)
	{
		if (pFocus->inputFocusWindow->type == steamcompmgr_win_type_t::XWAYLAND)
			pFocus->cursor = pFocus->inputFocusWindow->xwayland().ctx->cursor.get();
		else
		{
			// TODO XDG:
			// Implement cursor support.
			// Probably want some form of abstraction here for
			// wl cursor vs x11 cursor given we have virtual cursors.
			// wlserver should update wl cursor pos xy directly.
			static bool s_once = false;
			if (!s_once)
			{
				xwm_log.errorf("NO CURSOR IMPL XDG");
				s_once = true;
			}
		}
	}

	if (pFocus->inputFocusWindow)
		pFocus->inputFocusMode = pFocus->inputFocusWindow->inputFocusMode;

	if ( gamescope::VirtualConnectorIsSingleOutput() &&
	     pFocus->inputFocusMode == 2 )
	{
		pFocus->keyboardFocusWindow = pFocus->overrideWindow
			? pFocus->overrideWindow
			: pFocus->focusWindow;
	}

	// TODO(strategy): multi-seat on Wayland side
	if ( pFocus == GetCurrentFocus() )
	{
		static gamescope::VirtualConnectorKey_t s_ulPreviousGlobalFocusKey;

		// Tell wlserver about our keyboard/mouse focus.
		if (pFocus->keyboardFocusWindow != previousLocalFocus.keyboardFocusWindow ||
			pFocus->ulVirtualFocusKey   != s_ulPreviousGlobalFocusKey )
		{
			if ( win_surface(pFocus->inputFocusWindow)    != nullptr ||
				 win_surface(pFocus->keyboardFocusWindow) != nullptr )
			{
				wlserver_lock();

				if ( win_surface(pFocus->keyboardFocusWindow) != nullptr )
				{
					wlserver_keyboardfocus( pFocus->keyboardFocusWindow->main_surface() );
					focus_log.debugf( "Setting keyboard focus to: %s (%x)", pFocus->keyboardFocusWindow->debug_name(), pFocus->keyboardFocusWindow->id() );
				}

				wlserver_unlock();
			}
		}

		s_ulPreviousGlobalFocusKey = pFocus->ulVirtualFocusKey;
	}

	if ( pFocus == GetCurrentMouseFocus() )
	{
		static gamescope::VirtualConnectorKey_t s_ulPreviousGlobalFocusKey;

		// Tell wlserver about our keyboard/mouse focus.
		if ( pFocus->inputFocusWindow   != previousLocalFocus.inputFocusWindow ||
			pFocus->overrideWindow      != previousLocalFocus.overrideWindow ||
			pFocus->ulVirtualFocusKey   != s_ulPreviousGlobalFocusKey )
		{
			if ( win_surface(pFocus->inputFocusWindow) != nullptr )
			{
				wlserver_lock();

				wlserver_clear_dropdowns();
				if ( win_surface( pFocus->overrideWindow ) != nullptr )
				{
					// Relative to the focus window's origin, matching the cursor's coordinate space.
					int32_t nBaseX = pFocus->focusWindow ? pFocus->focusWindow->GetGeometry().nX : 0;
					int32_t nBaseY = pFocus->focusWindow ? pFocus->focusWindow->GetGeometry().nY : 0;
					wlserver_notify_dropdown( pFocus->overrideWindow->main_surface(),
											  pFocus->overrideWindow->xwayland().a.x - nBaseX,
											  pFocus->overrideWindow->xwayland().a.y - nBaseY );
				}

				if ( gamescope::VirtualConnectorInSteamPerAppState() && pFocus->inputFocusWindow )
				{
					if ( pFocus->inputFocusWindow->type == steamcompmgr_win_type_t::XWAYLAND )
					{
						xwayland_ctx_t *ctx = pFocus->inputFocusWindow->xwayland().ctx;
						bool bTouchPointerEmulation = gamescope::VirtualConnectorKeyIsNonSteamWindow( pFocus->ulVirtualFocusKey );

						if ( ctx->bTouchPointerEmulation != bTouchPointerEmulation )
						{
							xwm_log.infof( "Changing touch pointer emulation for display %u to %s\n", ctx->xwayland_server->get_index(), bTouchPointerEmulation ? "true" : "false" );

							uint32_t uValue = bTouchPointerEmulation ? 1 : 0;
							XChangeProperty( ctx->dpy, ctx->root, ctx->atoms.steamosTouchPointerEmulation, XA_CARDINAL, 32, PropModeReplace,
											(unsigned char *)&uValue, 1 );
							ctx->bTouchPointerEmulation = bTouchPointerEmulation;
						}
					}
				}

				if ( win_surface(pFocus->inputFocusWindow) != nullptr && pFocus->cursor )
				{
					wlserver_mousefocus( pFocus->inputFocusWindow->main_surface(), pFocus->cursor->x(), pFocus->cursor->y() );
					focus_log.debugf( "Setting mouse focus to: %s (%x)", pFocus->inputFocusWindow->debug_name(), pFocus->inputFocusWindow->id() );
				}

				wlserver_unlock();
			}

			// Hide cursor on transitioning between xwaylands
			// We already do this when transitioning input focus inside of an
			// xwayland ctx.
			// don't care if we change kb focus window due to that happening when
			// going from override -> focus and we don't want to hide then as it's probably a dropdown.
			if ( pFocus->cursor && pFocus->inputFocusWindow != previousLocalFocus.inputFocusWindow )
				pFocus->cursor->hide();
		}

		if ( pFocus->inputFocusWindow )
		{
			// Cannot simply XWarpPointer here as we immediately go on to
			// do wlserver_mousefocus and need to update m_x and m_y of the cursor.
			if ( pFocus->inputFocusWindow->GetFocus()->bResetToCorner )
			{
				wlserver_lock();
				wlserver_mousewarp( pFocus->inputFocusWindow->GetGeometry().nWidth / 2, pFocus->inputFocusWindow->GetGeometry().nHeight / 2, 0, true );
				wlserver_fake_mouse_pos( pFocus->inputFocusWindow->GetGeometry().nWidth - 1, pFocus->inputFocusWindow->GetGeometry().nHeight - 1 );
				wlserver_unlock();
			}
			else if ( pFocus->inputFocusWindow->GetFocus()->bResetToCenter )
			{
				wlserver_lock();
				wlserver_mousewarp( pFocus->inputFocusWindow->GetGeometry().nWidth / 2, pFocus->inputFocusWindow->GetGeometry().nHeight / 2, 0, true );
				wlserver_unlock();
			}

			pFocus->inputFocusWindow->GetFocus()->bResetToCorner = false;
			pFocus->inputFocusWindow->GetFocus()->bResetToCenter = false;
		}

		s_ulPreviousGlobalFocusKey = pFocus->ulVirtualFocusKey;
	}

	pid_t newFocusedWindowPID = pFocus->focusWindow ? pFocus->focusWindow->pid : 0;
	if (sdFocusWindow_pid != newFocusedWindowPID) {
		const char *unfocusedWindowCGroup = cgroupPathFromPID(sdFocusWindow_pid);
		const char *focusedWindowCGroup = cgroupPathFromPID(newFocusedWindowPID);
		bool sameUnit = unfocusedWindowCGroup && focusedWindowCGroup && !strcmp(unfocusedWindowCGroup, focusedWindowCGroup);

		if (unfocusedWindowCGroup && !sameUnit)
			setDMemMemoryLow(unfocusedWindowCGroup, false);
		if (focusedWindowCGroup && !sameUnit)
			setDMemMemoryLow(focusedWindowCGroup, true);
	}

	if ( pFocus->pVirtualConnector && pFocus->inputFocusWindow )
	{
		pFocus->pVirtualConnector->SetProperty( gamescope::ConnectorProperty::IsFileBrowser, pFocus->inputFocusWindow->bIsDolphin );
	}

	// Backchannel to Steam
	unsigned long focusedWindow = 0;
	unsigned long focusedAppId = 0;
	unsigned long focusedBaseAppId = 0;
	const char *focused_display = root_ctx->xwayland_server->get_nested_display_name();
	const char *focused_keyboard_display = root_ctx->xwayland_server->get_nested_display_name();
	const char *focused_mouse_display = root_ctx->xwayland_server->get_nested_display_name();

	if ( pFocus->focusWindow )
	{
		focusedWindow = (unsigned long)pFocus->focusWindow->id();
		focusedBaseAppId = pFocus->focusWindow->appID;
		// A focus window does not guarantee an input focus window.
		if ( pFocus->inputFocusWindow )
			focusedAppId = pFocus->inputFocusWindow->appID;
		focused_display = get_win_display_name(pFocus->focusWindow);
		sdFocusWindow_pid = pFocus->focusWindow->pid;
	}

	g_focusedBaseAppId = (uint32_t)focusedAppId;

	if ( pFocus->inputFocusWindow )
	{
		focused_mouse_display = get_win_display_name(pFocus->inputFocusWindow);
	}

	if ( pFocus->keyboardFocusWindow )
	{
		focused_keyboard_display = get_win_display_name(pFocus->keyboardFocusWindow);
	}

	if ( pFocus == GetCurrentFocus() )
	{
		if ( steamMode )
		{
			XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusedAppAtom, XA_CARDINAL, 32, PropModeReplace,
							(unsigned char *)&focusedAppId, focusedAppId != 0 ? 1 : 0 );

			XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusedAppGfxAtom, XA_CARDINAL, 32, PropModeReplace,
							(unsigned char *)&focusedBaseAppId, focusedBaseAppId != 0 ? 1 : 0 );
		}

		XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusedWindowAtom, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)&focusedWindow, focusedWindow != 0 ? 1 : 0 );

		XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFocusDisplay, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)focused_display, strlen(focused_display) + 1 );

		XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeMouseFocusDisplay, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)focused_mouse_display, strlen(focused_mouse_display) + 1 );

		XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeKeyboardFocusDisplay, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)focused_keyboard_display, strlen(focused_keyboard_display) + 1 );

		XFlush( root_ctx->dpy );
	}

	// Sort out fading.
	if (pFocus->focusWindow && previousLocalFocus.focusWindow != pFocus->focusWindow)
	{
		bool bDoFade = win_has_game_id( pFocus->focusWindow );

		if ( g_FadeOutDuration != 0 && !g_bFirstFrame && bDoFade )
		{
			if ( g_HeldCommits[ HELD_COMMIT_FADE ] == nullptr )
			{
				pFocus->fadeWindow = previousLocalFocus.focusWindow;
				g_HeldCommits[ HELD_COMMIT_FADE ] = g_HeldCommits[ HELD_COMMIT_BASE ];
				g_bPendingFade = true;
			}
			else
			{
				// If we end up fading back to what we were going to fade to, cancel the fade.
				if ( pFocus->fadeWindow != nullptr && pFocus->focusWindow == pFocus->fadeWindow )
				{
					g_HeldCommits[ HELD_COMMIT_FADE ] = nullptr;
					g_bPendingFade = false;
					fadeOutStartTime = 0;
					pFocus->fadeWindow = nullptr;
				}
			}
		}
	}

	if ( !cv_paint_debug_pause_base_plane )
	{
		// Update last focus commit
		if ( pFocus->focusWindow &&
			previousLocalFocus.focusWindow != pFocus->focusWindow &&
			!pFocus->focusWindow->isSteamStreamingClient )
		{
			get_window_last_done_commit( pFocus->focusWindow, g_HeldCommits[ HELD_COMMIT_BASE ] );
		}
	}

	// Set SDL window title
	if ( pFocus->GetNestedHints() )
	{
		if ( pFocus->focusWindow )
		{
			pFocus->GetNestedHints()->SetVisible( true );
			if ( previousLocalFocus.focusWindow != pFocus->focusWindow )
			{
				pFocus->GetNestedHints()->SetTitle( pFocus->focusWindow->title );
				pFocus->GetNestedHints()->SetIcon( pFocus->focusWindow->icon );
				// Profiles v2: the focused game's title is the display name a
				// game profile shows in the list ("[Game] Rust") -- see
				// Config/ConfigManager.h's NoteFocusedWindowTitle().
				if ( pFocus->focusWindow->title )
					gamescope::config::NoteFocusedWindowTitle( *pFocus->focusWindow->title );
			}
		}
		else
		{
			pFocus->GetNestedHints()->SetVisible( false );
		}
	}

	// Some games such as Disgaea PC (405900) don't take controller input until
	// the window is first clicked on despite it having focus.
	if ( pFocus->inputFocusWindow && pFocus->inputFocusWindow->appID == 405900 )
	{
		auto now = get_time_in_milliseconds();

		wlserver_lock();
		wlserver_touchdown( 0.5, 0.5, 0, now );
		wlserver_touchup( 0, now + 1 );
		wlserver_mousehide();
		wlserver_unlock();
	}

	pFocus->ulCurrentFocusSerial = GetFocusSerial();
}

static void
get_win_type(xwayland_ctx_t *ctx, steamcompmgr_win_t *w)
{
	w->is_dialog = !!w->xwayland().transientFor;

	std::vector<unsigned int> atoms;
	if ( get_prop( ctx, w->xwayland().id, ctx->atoms.winTypeAtom, atoms ) )
	{
		for ( unsigned int atom : atoms )
		{
			if ( atom == ctx->atoms.winDialogAtom )
			{
				w->is_dialog = true;
			}
			if ( atom == ctx->atoms.winNormalAtom )
			{
				w->is_dialog = false;
			}
		}
	}
}

static void
get_size_hints(xwayland_ctx_t *ctx, steamcompmgr_win_t *w)
{
	XSizeHints hints;
	long hintsSpecified = 0;

	XGetWMNormalHints(ctx->dpy, w->xwayland().id, &hints, &hintsSpecified);

	const bool bHasPositionAndGravityHints = ( hintsSpecified & ( PPosition | PWinGravity ) ) == ( PPosition | PWinGravity );
	if ( bHasPositionAndGravityHints &&
		 hints.x >= 0 && hints.y >= 0 && hints.win_gravity == StaticGravity )
	{
		w->maybe_a_dropdown = true;
	}
	else
	{
		w->maybe_a_dropdown = false;
	}

	if (hintsSpecified & (PMaxSize | PMinSize) &&
		hints.max_width && hints.max_height && hints.min_width && hints.min_height &&
		hints.max_width == hints.min_width && hints.min_height == hints.max_height)
	{
		w->requestedWidth = hints.max_width;
		w->requestedHeight = hints.max_height;

		w->sizeHintsSpecified = true;
	}
	else
	{
		w->sizeHintsSpecified = false;

		// Below block checks for a pattern that matches old SDL fullscreen applications;
		// SDL creates a fullscreen override-redirect window and reparents the game
		// window under it, centered. We get rid of the modeswitch and also want that
		// black border gone.
		if (w->xwayland().a.override_redirect)
		{
			Window	    root_return = None, parent_return = None;
			Window	    *children = NULL;
			unsigned int    nchildren = 0;

			XQueryTree(ctx->dpy, w->xwayland().id, &root_return, &parent_return, &children, &nchildren);

			if (nchildren == 1)
			{
				XWindowAttributes attribs;

				XGetWindowAttributes(ctx->dpy, children[0], &attribs);

				// If we have a unique children that isn't override-redirect that is
				// contained inside this fullscreen window, it's probably it.
				if (attribs.override_redirect == false &&
					attribs.width <= w->GetGeometry().nWidth &&
					attribs.height <= w->GetGeometry().nHeight)
				{
					w->sizeHintsSpecified = true;

					w->requestedWidth = attribs.width;
					w->requestedHeight = attribs.height;

					XMoveWindow(ctx->dpy, children[0], 0, 0);

					w->ignoreOverrideRedirect = true;
				}
			}

			XFree(children);
		}
	}
}

static void
get_win_title(xwayland_ctx_t *ctx, steamcompmgr_win_t *w, Atom atom)
{
	assert(atom == XA_WM_NAME || atom == ctx->atoms.netWMNameAtom);

	// Allocates a title we are meant to free,
	// let's re-use this allocation for w->title :)
	XTextProperty tp;
	XGetTextProperty( ctx->dpy, w->xwayland().id, &tp, atom );

	bool is_utf8;
	if (tp.encoding == ctx->atoms.utf8StringAtom) {
		is_utf8 = true;
	} else if (tp.encoding == XA_STRING) {
		is_utf8 = false;
	} else {
		return;
	}

	if (!is_utf8 && w->utf8_title) {
		/* Clients usually set both the non-UTF8 title and the UTF8 title
		 * properties. If the client has set the UTF8 title prop, ignore the
		 * non-UTF8 one. */
		return;
	}

	if (tp.nitems > 0) {
		// Ride off the allocation from XGetTextProperty.
		w->title = std::make_shared<std::string>((const char *)tp.value);
	} else {
		w->title = NULL;
	}
	w->utf8_title = is_utf8;
}

static void
get_net_wm_state(xwayland_ctx_t *ctx, steamcompmgr_win_t *w)
{
	Atom type;
	int format;
	unsigned long nitems;
	unsigned long bytesAfter;
	unsigned char *data;
	if (XGetWindowProperty(ctx->dpy, w->xwayland().id, ctx->atoms.netWMStateAtom, 0, 2048, false,
			AnyPropertyType, &type, &format, &nitems, &bytesAfter, &data) != Success) {
		return;
	}

	Atom *props = (Atom *)data;
	for (size_t i = 0; i < nitems; i++) {
		if (props[i] == ctx->atoms.netWMStateFullscreenAtom) {
			w->isFullscreen = true;
		} else if (props[i] == ctx->atoms.netWMStateSkipTaskbarAtom) {
			w->skipTaskbar = true;
		} else if (props[i] == ctx->atoms.netWMStateSkipPagerAtom) {
			w->skipPager = true;
		} else {
			xwm_log.debugf("Unhandled initial NET_WM_STATE property: %s", XGetAtomName(ctx->dpy, props[i]));
		}
	}

	XFree(data);
}

static void
get_win_icon(xwayland_ctx_t* ctx, steamcompmgr_win_t* w)
{
	w->icon = std::make_shared<std::vector<uint32_t>>();
	get_prop(ctx, w->xwayland().id, ctx->atoms.netWMIcon, *w->icon.get());
}

static void
handle_desktop_window(steamcompmgr_win_t *w)
{
	if ( !w )
		return;

	if ( win_has_game_id( w ) || w->bIsSteamPid || w->bIsSteamWebHelperPid || w->bIsVRWebHelperPid )
		return;

	if ( w->type != steamcompmgr_win_type_t::XWAYLAND )
		return;

	if ( w->xwayland().a.override_redirect || ( w->oulTargetVROverlay && !cv_vr_show_forwarded_overlays ) )
		return;

	if ( win_maybe_a_dropdown( w ) || win_is_useless( w ) )
		return;

	xwayland_ctx_t *ctx = w->xwayland().ctx;

	if ( w->sizeHintsSpecified && !(window_is_fullscreen( w ) || ctx->force_windows_fullscreen) )
	{
		if ((unsigned)w->GetGeometry().nWidth != w->requestedWidth || (unsigned)w->GetGeometry().nHeight != w->requestedHeight)
		{
			XResizeWindow(ctx->dpy, w->xwayland().id, w->requestedWidth, w->requestedHeight);
		}
	}
	else
	{
		int fs_width  = ctx->root_width;
		int fs_height = ctx->root_height;

		if ( w->GetGeometry().nWidth != fs_width || w->GetGeometry().nHeight != fs_height )
		{
			XResizeWindow(ctx->dpy, w->xwayland().id, fs_width, fs_height);
		}
	}
}

static void
map_win(xwayland_ctx_t* ctx, Window id, unsigned long sequence)
{
	steamcompmgr_win_t		*w = find_win(ctx, id);

	if (!w)
		return;

	w->xwayland().a.map_state = IsViewable;

	/* This needs to be here or else we lose transparency messages */
	XSelectInput(ctx->dpy, id, PropertyChangeMask | SubstructureNotifyMask |
		LeaveWindowMask | FocusChangeMask);

	XFlush(ctx->dpy);

	/* This needs to be here since we don't get PropertyNotify when unmapped */
	w->opacity = get_prop(ctx, w->xwayland().id, ctx->atoms.opacityAtom, OPAQUE);

	w->isSteamLegacyBigPicture = get_prop(ctx, w->xwayland().id, ctx->atoms.steamAtom, 0);

	/* First try to read the UTF8 title prop, then fallback to the non-UTF8 one */
	get_win_title( ctx, w, ctx->atoms.netWMNameAtom );
	get_win_title( ctx, w, XA_WM_NAME );
	get_win_icon( ctx, w );

	w->inputFocusMode = get_prop(ctx, w->xwayland().id, ctx->atoms.steamInputFocusAtom, 0);

	w->isSteamStreamingClient = get_prop(ctx, w->xwayland().id, ctx->atoms.steamStreamingClientAtom, 0);
	w->isSteamStreamingClientVideo = get_prop(ctx, w->xwayland().id, ctx->atoms.steamStreamingClientVideoAtom, 0);
	w->steamAppID = get_prop(ctx, w->xwayland().id, ctx->atoms.gameAtom, 0);

	if ( steamMode == true )
	{
		uint32_t appID = w->steamAppID;

		if ( w->appID != 0 && appID != 0 && w->appID != appID )
		{
			xwm_log.errorf( "appid clash was %u now %u", w->appID, appID );
		}
		// Let the appID property be authoritative for now
		if ( appID != 0 )
		{
			w->appID = appID;
		}
	}
	else
	{
		w->appID = w->xwayland().id;
	}

	if ( w->isSteamLegacyBigPicture )
		w->appID = 769;
	
	w->isOverlay = get_prop(ctx, w->xwayland().id, ctx->atoms.overlayAtom, 0);
	w->isExternalOverlay = get_prop(ctx, w->xwayland().id, ctx->atoms.externalOverlayAtom, 0);

	// misyl: Disable appID for overlay types, as parts of the code don't expect that focus-wise.
	// Fixes mangoapp usage when nested, and not in SteamOS.
	if ( w->isExternalOverlay )
		w->appID = 0;

	w->oulTargetVROverlay = get_u64_prop(ctx, w->xwayland().id, ctx->atoms.steamGamescopeVROverlayTarget);
	if ( w->oulTargetVROverlay )
	{
		g_bUpdateForwardedVROverlays = true;
		w->bNeedsForwarding = true;
	}
	w->pForwarderPlane = nullptr;

	get_size_hints(ctx, w);

	get_net_wm_state(ctx, w);

	XWMHints *wmHints = XGetWMHints( ctx->dpy, w->xwayland().id );

	if ( wmHints != nullptr )
	{
		if ( wmHints->flags & (InputHint | StateHint ) && wmHints->input == true && wmHints->initial_state == NormalState )
			w->Raise();

		XFree( wmHints );
	}

	Window transientFor = None;
	if ( XGetTransientForHint( ctx->dpy, w->xwayland().id, &transientFor ) )
	{
		w->xwayland().transientFor = transientFor;
	}
	else
	{
		w->xwayland().transientFor = None;
	}

	get_win_type( ctx, w );

	w->xwayland().damage_sequence = 0;
	w->xwayland().map_sequence = sequence;

	if ( w == ctx->focus.inputFocusWindow || w->xwayland().id == ctx->currentKeyboardFocusWindow )
	{
		XSetInputFocus(ctx->dpy, w->xwayland().id, RevertToNone, CurrentTime);
	}

	handle_desktop_window( w );

	MakeFocusDirty();

	set_wm_state( ctx, w->xwayland().id, ICCCM_NORMAL_STATE );
}

static void
finish_unmap_win(xwayland_ctx_t *ctx, steamcompmgr_win_t *w)
{
	// TODO clear done commits here?

	/* don't care about properties anymore */
	XSelectInput(ctx->dpy, w->xwayland().id, 0);

	ctx->clipChanged = true;
}

static void
unmap_win(xwayland_ctx_t *ctx, Window id, bool fade)
{
	steamcompmgr_win_t *w = find_win(ctx, id);
	if (!w)
		return;
	w->xwayland().a.map_state = IsUnmapped;

	MakeFocusDirty();

	finish_unmap_win(ctx, w);
	set_wm_state( ctx, w->xwayland().id, ICCCM_WITHDRAWN_STATE );
}

std::string
get_name_from_pid( pid_t pid )
{
	std::string procNameStr;

	char filename[256];

	snprintf( filename, sizeof( filename ), "/proc/%i/stat", pid );
	std::ifstream proc_stat_file( filename );

	if (!proc_stat_file.is_open() || proc_stat_file.bad())
		return "";

	std::string proc_stat;

	std::getline( proc_stat_file, proc_stat );

	char *procName = nullptr;
	char *lastParens = nullptr;

	for ( uint32_t i = 0; i < proc_stat.length(); i++ )
	{
		if ( procName == nullptr && proc_stat[ i ] == '(' )
		{
			procName = &proc_stat[ i + 1 ];
		}

		if ( proc_stat[ i ] == ')' )
		{
			lastParens = &proc_stat[ i ];
		}
	}

	if (!lastParens)
		return "";

	*lastParens = '\0';

	if ( procName )
		procNameStr = procName;

	return procNameStr;
}

uint32_t
get_appid_from_pid( pid_t pid )
{
	uint32_t unFoundAppId = 0;

	char filename[256];
	pid_t next_pid = pid;

	while ( 1 )
	{
		snprintf( filename, sizeof( filename ), "/proc/%i/stat", next_pid );
		std::ifstream proc_stat_file( filename );

		if (!proc_stat_file.is_open() || proc_stat_file.bad())
			break;

		std::string proc_stat;

		std::getline( proc_stat_file, proc_stat );

		char *procName = nullptr;
		char *lastParens = nullptr;

		for ( uint32_t i = 0; i < proc_stat.length(); i++ )
		{
			if ( procName == nullptr && proc_stat[ i ] == '(' )
			{
				procName = &proc_stat[ i + 1 ];
			}

			if ( proc_stat[ i ] == ')' )
			{
				lastParens = &proc_stat[ i ];
			}
		}

		if (!lastParens)
			break;

		*lastParens = '\0';
		char state;
		int parent_pid = -1;

		sscanf( lastParens + 1, " %c %d", &state, &parent_pid );

		if ( strcmp( "reaper", procName ) == 0 )
		{
			snprintf( filename, sizeof( filename ), "/proc/%i/cmdline", next_pid );
			std::ifstream proc_cmdline_file( filename );
			std::string proc_cmdline;

			bool bSteamLaunch = false;
			uint32_t unAppId = 0;

			std::getline( proc_cmdline_file, proc_cmdline );

			for ( uint32_t j = 0; j < proc_cmdline.length(); j++ )
			{
				if ( proc_cmdline[ j ] == '\0' && j + 1 < proc_cmdline.length() )
				{
					if ( strcmp( "SteamLaunch", &proc_cmdline[ j + 1 ] ) == 0 )
					{
						bSteamLaunch = true;
					}
					else if ( sscanf( &proc_cmdline[ j + 1 ], "AppId=%u", &unAppId ) == 1 && unAppId != 0 )
					{
						if ( bSteamLaunch == true )
						{
							unFoundAppId = unAppId;
						}
					}
					else if ( strcmp( "--", &proc_cmdline[ j + 1 ] ) == 0 )
					{
						break;
					}
				}
			}
		}

		if ( parent_pid == -1 || parent_pid == 0 )
		{
			break;
		}
		else
		{
			next_pid = parent_pid;
		}
	}

	return unFoundAppId;
}

static pid_t
get_win_pid(xwayland_ctx_t *ctx, Window id)
{
	XResClientIdSpec client_spec = {
		.client = id,
		.mask = XRES_CLIENT_ID_PID_MASK,
	};
	long num_ids = 0;
	XResClientIdValue *client_ids = NULL;
	XResQueryClientIds(ctx->dpy, 1, &client_spec, &num_ids, &client_ids);

	pid_t pid = -1;
	for (long i = 0; i < num_ids; i++) {
		pid = XResGetClientPid(&client_ids[i]);
		if (pid > 0)
			break;
	}
	XResClientIdsDestroy(num_ids, client_ids);
	if (pid <= 0)
		xwm_log.errorf("Failed to find PID for window 0x%lx", id);
	return pid;
}

static void
add_win(xwayland_ctx_t *ctx, Window id, Window prev, unsigned long sequence)
{
	steamcompmgr_win_t				*new_win = new steamcompmgr_win_t{};
	steamcompmgr_win_t				**p;

	if (!new_win)
		return;

	new_win->seq = ++g_lastWinSeq;
	new_win->type = steamcompmgr_win_type_t::XWAYLAND;
	new_win->_window_types.emplace<steamcompmgr_xwayland_win_t>();

	if (prev)
	{
		for (p = &ctx->list; *p; p = &(*p)->xwayland().next)
			if ((*p)->xwayland().id == prev)
				break;
	}
	else
		p = &ctx->list;
	new_win->xwayland().id = id;
	if (!XGetWindowAttributes(ctx->dpy, id, &new_win->xwayland().a))
	{
		delete new_win;
		return;
	}

	new_win->xwayland().ctx = ctx;
	new_win->xwayland().damage_sequence = 0;
	new_win->xwayland().map_sequence = 0;
	if (new_win->xwayland().a.c_class == InputOnly)
		new_win->xwayland().damage = None;
	else
	{
		new_win->xwayland().damage = XDamageCreate(ctx->dpy, id, XDamageReportRawRectangles);
	}
	new_win->opacity = OPAQUE;

	if ( useXRes == true )
	{
		new_win->pid = get_win_pid(ctx, id);
	}
	else
	{
		new_win->pid = -1;
	}

	new_win->isOverlay = false;
	new_win->isExternalOverlay = false;
	new_win->isSteamLegacyBigPicture = false;
	new_win->isSteamStreamingClient = false;
	new_win->isSteamStreamingClientVideo = false;
	new_win->inputFocusMode = 0;
	new_win->is_dialog = false;
	new_win->maybe_a_dropdown = false;

	new_win->hasHwndStyle = false;
	new_win->hwndStyle = 0;
	new_win->hasHwndStyleEx = false;
	new_win->hwndStyleEx = 0;

	if ( steamMode == true )
	{
		if ( new_win->pid != -1 )
		{
			new_win->appID = get_appid_from_pid( new_win->pid );
		}
		else
		{
			new_win->appID = 0;
		}
	}
	else
	{
		new_win->appID = id;
	}

	if ( new_win->isExternalOverlay )
		new_win->appID = 0;

	std::string pid_name = get_name_from_pid( new_win->pid );
	new_win->pid_name = pid_name;
	if ( pid_name == "steam" )
		new_win->bIsSteamPid = true;
	if ( pid_name == "steamwebhelper" )
		new_win->bIsSteamWebHelperPid = true;
	if ( pid_name == "vrwebhelper" )
		new_win->bIsVRWebHelperPid = true;
	if ( pid_name == "dolphin" )
		new_win->bIsDolphin = true;

	Window transientFor = None;
	if ( XGetTransientForHint( ctx->dpy, id, &transientFor ) )
	{
		new_win->xwayland().transientFor = transientFor;
	}
	else
	{
		new_win->xwayland().transientFor = None;
	}

	get_win_type( ctx, new_win );

	new_win->title = NULL;
	new_win->utf8_title = false;

	new_win->isFullscreen = false;
	new_win->isSysTrayIcon = false;
	new_win->sizeHintsSpecified = false;
	new_win->skipTaskbar = false;
	new_win->skipPager = false;
	new_win->requestedWidth = 0;
	new_win->requestedHeight = 0;
	new_win->placed = false;
	new_win->ignoreOverrideRedirect = false;

	wlserver_x11_surface_info_init( &new_win->xwayland().surface, ctx->xwayland_server, id );

	{
		std::unique_lock lock( ctx->list_mutex );
		new_win->xwayland().next = *p;
		*p = new_win;
	}
	if (new_win->xwayland().a.map_state == IsViewable)
		map_win(ctx, id, sequence);

	MakeFocusDirty();
}

static void
restack_win(xwayland_ctx_t *ctx, steamcompmgr_win_t *w, Window new_above)
{
	Window  old_above;

	if (w->xwayland().next)
		old_above = w->xwayland().next->xwayland().id;
	else
		old_above = None;
	if (old_above != new_above)
	{
		std::unique_lock lock( ctx->list_mutex );

		steamcompmgr_win_t **prev;

		/* unhook */
		for (prev = &ctx->list; *prev; prev = &(*prev)->xwayland().next)
		{
			if ((*prev) == w)
				break;
		}
		*prev = w->xwayland().next;

		/* rehook */
		for (prev = &ctx->list; *prev; prev = &(*prev)->xwayland().next)
		{
			if ((*prev)->xwayland().id == new_above)
				break;
		}

		w->xwayland().next = *prev;
		*prev = w;
		MakeFocusDirty();
	}
}

static void
configure_win(xwayland_ctx_t *ctx, XConfigureEvent *ce)
{
	steamcompmgr_win_t		    *w = find_win(ctx, ce->window);

	if (!w || w->xwayland().id != ce->window)
	{
		if (ce->window == ctx->root)
		{
			ctx->root_width = ce->width;
			ctx->root_height = ce->height;
			MakeFocusDirty();

			// Screen-sized is relative to the screen, re-arm every placement.
			for ( steamcompmgr_win_t *pWindow = ctx->list; pWindow; pWindow = pWindow->xwayland().next )
				pWindow->placed = false;

			gamescope_xwayland_server_t *root_server = wlserver_get_xwayland_server(0);
			xwayland_ctx_t *root_ctx = root_server->ctx.get();
			XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeXWaylandModeControl );
			XFlush( root_ctx->dpy );
		}
		return;
	}

	// Resizing re-arms the placement. Moving does not, so we never fight a
	// client that drags its window off.
	if ( ce->width != w->xwayland().a.width || ce->height != w->xwayland().a.height )
		w->placed = false;

	w->xwayland().a.x = ce->x;
	w->xwayland().a.y = ce->y;
	w->xwayland().a.width = ce->width;
	w->xwayland().a.height = ce->height;
	w->xwayland().a.border_width = ce->border_width;
	w->xwayland().a.override_redirect = ce->override_redirect;
	restack_win(ctx, w, ce->above);

	MakeFocusDirty();
}

static void
circulate_win(xwayland_ctx_t *ctx, XCirculateEvent *ce)
{
	steamcompmgr_win_t	    *w = find_win(ctx, ce->window);
	Window  new_above;

	if (!w || w->xwayland().id != ce->window)
		return;

	if (ce->place == PlaceOnTop)
		new_above = ctx->list->xwayland().id;
	else
		new_above = None;
	restack_win(ctx, w, new_above);
	ctx->clipChanged = true;
}

static void map_request(xwayland_ctx_t *ctx, XMapRequestEvent *mapRequest)
{
	XMapWindow( ctx->dpy, mapRequest->window );
}

static void configure_request(xwayland_ctx_t *ctx, XConfigureRequestEvent *configureRequest)
{
	XWindowChanges changes =
	{
		.x = configureRequest->x,
		.y = configureRequest->y,
		.width = configureRequest->width,
		.height = configureRequest->height,
		.border_width = configureRequest->border_width,
		.sibling = configureRequest->above,
		.stack_mode = configureRequest->detail
	};

	XConfigureWindow( ctx->dpy, configureRequest->window, configureRequest->value_mask, &changes );
}

static void circulate_request( xwayland_ctx_t *ctx, XCirculateRequestEvent *circulateRequest )
{
	XCirculateSubwindows( ctx->dpy, circulateRequest->window, circulateRequest->place );
}

static void
finish_destroy_win(xwayland_ctx_t *ctx, Window id, bool gone)
{
	steamcompmgr_win_t	**prev, *w;

	for (prev = &ctx->list; (w = *prev); prev = &w->xwayland().next)
		if (w->xwayland().id == id)
		{
			if (gone)
				finish_unmap_win (ctx, w);
			
			{
				std::unique_lock lock( ctx->list_mutex );
				*prev = w->xwayland().next;
			}
			if (w->xwayland().damage != None)
			{
				XDamageDestroy(ctx->dpy, w->xwayland().damage);
				w->xwayland().damage = None;
			}

			if (gone)
			{
				// release all commits now we are closed.
                w->commit_queue.clear();
			}

			wlserver_lock();
			wlserver_x11_surface_info_finish( &w->xwayland().surface );
			wlserver_unlock();
			delete w;
			break;
		}
}

static void
destroy_win(xwayland_ctx_t *ctx, Window id, bool gone, bool fade)
{
	// Context
	if (x11_win(ctx->focus.focusWindow) == id && gone)
		ctx->focus.focusWindow = nullptr;
	if (x11_win(ctx->focus.inputFocusWindow) == id && gone)
		ctx->focus.inputFocusWindow = nullptr;
	if (x11_win(ctx->focus.overlayWindow) == id && gone)
		ctx->focus.overlayWindow = nullptr;
	if (x11_win(ctx->focus.externalOverlayWindow) == id && gone)
		ctx->focus.externalOverlayWindow = nullptr;
	if (x11_win(ctx->focus.notificationWindow) == id && gone)
		ctx->focus.notificationWindow = nullptr;
	if (x11_win(ctx->focus.overrideWindow) == id && gone)
		ctx->focus.overrideWindow = nullptr;
	if (x11_win(ctx->focus.overrideWindowMouse) == id && gone)
		ctx->focus.overrideWindowMouse = nullptr;
	if (ctx->currentKeyboardFocusWindow == id && gone)
		ctx->currentKeyboardFocusWindow = None;

	for ( auto &iter : g_VirtualConnectorFocuses )
	{
		global_focus_t *pFocus = &iter.second;
		// Global Focus
		if (x11_win(pFocus->focusWindow) == id && gone)
			pFocus->focusWindow = nullptr;
		if (x11_win(pFocus->inputFocusWindow) == id && gone)
			pFocus->inputFocusWindow = nullptr;
		if (x11_win(pFocus->overlayWindow) == id && gone)
			pFocus->overlayWindow = nullptr;
		if (x11_win(pFocus->notificationWindow) == id && gone)
			pFocus->notificationWindow = nullptr;
		// These are dereferenced on a later focus pass, and finish_destroy_win frees the window
		// whether or not it is gone, so clear them either way.
		if (x11_win(pFocus->overrideWindow) == id)
			pFocus->overrideWindow = nullptr;
		if (x11_win(pFocus->overrideUnderlayWindow) == id)
			pFocus->overrideUnderlayWindow = nullptr;
		if (x11_win(pFocus->fadeWindow) == id && gone)
			pFocus->fadeWindow = nullptr;
		std::erase_if(pFocus->decorationWindows, [id](steamcompmgr_win_t *w) { return x11_win(w) == id; });
	}

#if HAVE_PIPEWIRE
	// The pipewire repick dereferences these when carrying the underlay.
	if (x11_win(s_PipewireFocus.overrideWindow) == id)
		s_PipewireFocus.overrideWindow = nullptr;
	if (x11_win(s_PipewireFocus.overrideUnderlayWindow) == id)
		s_PipewireFocus.overrideUnderlayWindow = nullptr;
#endif

	MakeFocusDirty();

	finish_destroy_win(ctx, id, gone);
}

static void
damage_win(xwayland_ctx_t *ctx, XDamageNotifyEvent *de)
{
	steamcompmgr_win_t	*w = find_win(ctx, de->drawable);
	steamcompmgr_win_t *focus = ctx->focus.focusWindow;

	if (!w)
		return;

	if (w->IsAnyOverlay() && !w->opacity)
		return;

	bool bHasAppID = w->appID != 0;

	if ( gamescope::cv_backend_virtual_connector_strategy != gamescope::VirtualConnectorStrategies::SteamControlled )
	{
		bHasAppID = true;
	}

	bool bCareAboutWindow = true;

	if ( win_is_useless( w ) || w->IsAnyOverlay() ||
	    ( w->oulTargetVROverlay && !cv_vr_show_forwarded_overlays ) || w->isSysTrayIcon ||
		w->xwayland().a.map_state != IsViewable )
	{
		bCareAboutWindow = false;
	}

	// First damage event we get, compute focus; we only want to focus damaged
	// windows to have meaningful frames.
	/// FIXME APPID FOCUS STRATERGY FOR 
	if (bHasAppID && bCareAboutWindow && w->xwayland().damage_sequence == 0)
		MakeFocusDirty();

	w->xwayland().damage_sequence = damageSequence++;

	// If we just passed the focused window, we might be eliglible to take over
	if ( focus && focus != w && bHasAppID && bCareAboutWindow &&
		w->xwayland().damage_sequence > focus->xwayland().damage_sequence)
		MakeFocusDirty();

	// Josh: This will sometimes cause a BadDamage error.
	// I looked around at different compositors to see what
	// they do here and they just seem to ignore it.
	if (w->xwayland().damage)
	{
		XDamageSubtract(ctx->dpy, w->xwayland().damage, None, None);
	}

	gpuvis_trace_printf( "damage_win win %lx appID %u", w->xwayland().id, w->appID );
}

static void
handle_wl_surface_id(xwayland_ctx_t *ctx, steamcompmgr_win_t *w, uint32_t surfaceID)
{
	struct wlr_surface *current_surface = NULL;
	struct wlr_surface *main_surface = NULL;

	wlserver_lock();

	ctx->xwayland_server->set_wl_id( &w->xwayland().surface, surfaceID );

	current_surface = w->xwayland().surface.current_surface();
	main_surface = w->xwayland().surface.main_surface;
	if ( current_surface == NULL )
	{
		wlserver_unlock();
		return;
	}

	global_focus_t *pCurrentFocus = GetCurrentFocus();
	if ( pCurrentFocus )
	{
		// If we already focused on our side and are handling this late,
		// let wayland know now.
		if ( w == pCurrentFocus->inputFocusWindow )
			wlserver_mousefocus( main_surface, INT32_MAX, INT32_MAX );

		steamcompmgr_win_t *keyboardFocusWindow = pCurrentFocus->inputFocusWindow;

		if ( gamescope::VirtualConnectorIsSingleOutput() &&
		     keyboardFocusWindow && keyboardFocusWindow->inputFocusMode == 2 )
			keyboardFocusWindow = pCurrentFocus->focusWindow;

		if ( w == keyboardFocusWindow )
			wlserver_keyboardfocus( main_surface );
	}

	// Pull the first buffer out of that window, if needed
	xwayland_surface_commit( current_surface );

	wlserver_unlock();
}

static void
update_net_wm_state(uint32_t action, bool *value)
{
	switch (action) {
	case NET_WM_STATE_REMOVE:
		*value = false;
		break;
	case NET_WM_STATE_ADD:
		*value = true;
		break;
	case NET_WM_STATE_TOGGLE:
		*value = !*value;
		break;
	default:
		xwm_log.debugf("Unknown NET_WM_STATE action: %" PRIu32, action);
	}
}

static void
handle_net_wm_state(xwayland_ctx_t *ctx, steamcompmgr_win_t *w, XClientMessageEvent *ev)
{
	uint32_t action = (uint32_t)ev->data.l[0];
	Atom *props = (Atom *)&ev->data.l[1];
	for (size_t i = 0; i < 2; i++) {
		if (props[i] == ctx->atoms.netWMStateFullscreenAtom) {
			update_net_wm_state(action, &w->isFullscreen);
			MakeFocusDirty();
		} else if (props[i] == ctx->atoms.netWMStateSkipTaskbarAtom) {
			update_net_wm_state(action, &w->skipTaskbar);
			MakeFocusDirty();
		} else if (props[i] == ctx->atoms.netWMStateSkipPagerAtom) {
			update_net_wm_state(action, &w->skipPager);
			MakeFocusDirty();
		} else if (props[i] != None) {
			xwm_log.debugf("Unhandled NET_WM_STATE property change: %s", XGetAtomName(ctx->dpy, props[i]));
		}
	}
}

bool g_bLowLatency = false;

static void
handle_system_tray_opcode(xwayland_ctx_t *ctx, XClientMessageEvent *ev)
{
	long opcode = ev->data.l[1];

	switch (opcode) {
		case SYSTEM_TRAY_REQUEST_DOCK: {
			Window embed_id = ev->data.l[2];

			/* At this point we're supposed to initiate the XEmbed lifecycle by
			 * sending XEMBED_EMBEDDED_NOTIFY. However we don't actually need to
			 * render the systray, we just want to recognize and blacklist these
			 * icons. So for now do nothing. */

			steamcompmgr_win_t *w = find_win(ctx, embed_id);
			if (w) {
				w->isSysTrayIcon = true;
			}
			break;
		}
		default:
			xwm_log.debugf("Unhandled _NET_SYSTEM_TRAY_OPCODE %ld", opcode);
	}
}

/* See http://tronche.com/gui/x/icccm/sec-4.html#s-4.1.4 */
static void
handle_wm_change_state(xwayland_ctx_t *ctx, steamcompmgr_win_t *w, XClientMessageEvent *ev)
{
	long state = ev->data.l[0];

	if (state == ICCCM_ICONIC_STATE) {
		xwm_log.debugf("Faking WM_CHANGE_STATE to ICONIC for window 0x%lx", w->xwayland().id);
		set_wm_state( ctx, w->xwayland().id, ICCCM_ICONIC_STATE );
	} else {
		xwm_log.debugf("Unhandled WM_CHANGE_STATE to %ld for window 0x%lx", state, w->xwayland().id);
	}
}

static void
handle_client_message(xwayland_ctx_t *ctx, XClientMessageEvent *ev)
{
	if (ev->window == ctx->ourWindow && ev->message_type == ctx->atoms.netSystemTrayOpcodeAtom)
	{
		handle_system_tray_opcode( ctx, ev );
		return;
	}

	steamcompmgr_win_t *w = find_win(ctx, ev->window);
	if (w)
	{
		if (ev->message_type == ctx->atoms.WLSurfaceIDAtom)
		{
			handle_wl_surface_id( ctx, w, uint32_t(ev->data.l[0]));
		}
		else if ( ev->message_type == ctx->atoms.netActiveWindowAtom )
		{
			w->Raise();
		}
		else if ( ev->message_type == ctx->atoms.netWMStateAtom )
		{
			handle_net_wm_state( ctx, w, ev );
		}
		else if ( ev->message_type == ctx->atoms.WMChangeStateAtom )
		{
			handle_wm_change_state( ctx, w, ev );
		}
		else if ( ev->message_type != 0 )
		{
			xwm_log.debugf( "Unhandled client message: %s", XGetAtomName( ctx->dpy, ev->message_type ) );
		}
	}
}

static void x11_set_selection_owner(xwayland_ctx_t *ctx, std::string contents, GamescopeSelection eSelectionTarget)
{
	Atom target;
	if (eSelectionTarget == GAMESCOPE_SELECTION_CLIPBOARD)
	{
		target = ctx->atoms.clipboard;
	}
	else if (eSelectionTarget == GAMESCOPE_SELECTION_PRIMARY)
	{
		target = ctx->atoms.primarySelection;
	}
	else
	{
		return;
	}

	XSetSelectionOwner(ctx->dpy, target, ctx->ourWindow, CurrentTime);
}

void gamescope_set_selection(std::string contents, GamescopeSelection eSelection)
{
	if (eSelection == GAMESCOPE_SELECTION_CLIPBOARD)
	{
		std::scoped_lock lock{ g_ClipboardMutex };
		clipboard = contents;
	}
	else if (eSelection == GAMESCOPE_SELECTION_PRIMARY)
	{
		primarySelection = contents;
	}

	gamescope_xwayland_server_t *server = NULL;
	for (int i = 0; (server = wlserver_get_xwayland_server(i)); i++)
	{
		xwayland_ctx_t *ctx = server->ctx.get();

		if (ctx)
			x11_set_selection_owner(ctx, contents, eSelection);
	}
}

std::string gamescope_clipboard_text()
{
	std::scoped_lock lock{ g_ClipboardMutex };
	return clipboard;
}

// Clipboard sync: the cross-thread inbox, drained once per steamcompmgr loop.
static std::mutex g_PendingSelectionMutex;
static std::optional<std::string> g_oPendingSelection;

void gamescope_post_selection( std::string contents )
{
	std::scoped_lock lock{ g_PendingSelectionMutex };
	g_oPendingSelection = std::move( contents );
}

// Publish szContents everywhere gamescope can hold a clipboard: every Xwayland
// server, our own native Wayland clients, and (when nested) the host
// compositor. Safe to call regardless of where the text came from -- each
// destination drops a value it already holds, so this cannot loop.
static void gamescope_broadcast_clipboard( const std::shared_ptr<std::string> &szContents )
{
	gamescope_set_selection( *szContents, GAMESCOPE_SELECTION_CLIPBOARD );

	{
		// Callers reach here both with and without the lock (an X11 selection
		// notify holds nothing; a wlserver-side path may already hold it).
		const bool bAlreadyHeld = wlserver_is_lock_held();
		if ( !bAlreadyHeld )
			wlserver_lock();
		wlserver_set_selection( szContents );
		if ( !bAlreadyHeld )
			wlserver_unlock();
	}

	gamescope::INestedHints *hints = nullptr;
	if ( auto connector = GetBackend()->GetCurrentConnector() )
		hints = connector->GetNestedHints();

	if ( hints )
		// System > Clipboard sync off: the host must not receive our text. This
		// is the outbound half of the switch; the inbound gates live in the
		// backends (DrainHostClipboard / SDL_CLIPBOARDUPDATE). Internal X<->X
		// and X<->wlserver distribution above is untouched -- that is not
		// "sync with the host".
		if ( gamescope::g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) )
			hints->SetSelection( szContents, GAMESCOPE_SELECTION_CLIPBOARD );
}

static void gamescope_drain_pending_selection()
{
	std::optional<std::string> osContents;
	{
		std::scoped_lock lock{ g_PendingSelectionMutex };
		osContents.swap( g_oPendingSelection );
	}

	if ( !osContents )
		return;

	gamescope_broadcast_clipboard( std::make_shared<std::string>( std::move( *osContents ) ) );
}

void gamescope_set_reshade_effect(std::string effect_path)
{
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server(0);
	set_string_prop(server->ctx.get(), server->ctx->atoms.gamescopeReshadeEffect, effect_path);
}

void gamescope_clear_reshade_effect() {
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server(0);
	clear_prop(server->ctx.get(), server->ctx->atoms.gamescopeReshadeEffect);
}

static void
handle_selection_request(xwayland_ctx_t *ctx, XSelectionRequestEvent *ev)
{
	// A copy, taken under the lock: the overlay thread reads `clipboard` too.
	std::string selectionCopy;
	if ( ev->selection == ctx->atoms.primarySelection )
	{
		selectionCopy = primarySelection;
	}
	else
	{
		std::scoped_lock lock{ g_ClipboardMutex };
		selectionCopy = clipboard;
	}
	std::string *selection = &selectionCopy;

	const char *targetString = XGetAtomName(ctx->dpy, ev->target);

	XEvent response;
	response.xselection.type = SelectionNotify;
	response.xselection.selection = ev->selection;
	response.xselection.requestor = ev->requestor;
	response.xselection.time = ev->time;
	response.xselection.property = None;
	response.xselection.target = None;

	if (ev->requestor == ctx->ourWindow)
	{
		return;
	}

	if (ev->target == ctx->atoms.targets)
	{
		Atom targetList[] = {
			ctx->atoms.targets,
			ctx->atoms.utf8StringAtom,
		};

		XChangeProperty(ctx->dpy, ev->requestor, ev->property, XA_ATOM, 32, PropModeReplace,
				(unsigned char *)&targetList, sizeof(targetList) / sizeof(targetList[0]));
		response.xselection.property = ev->property;
		response.xselection.target = ev->target;
	}
	else if (!strcmp(targetString, "text/plain;charset=utf-8") ||
		!strcmp(targetString, "text/plain") ||
		!strcmp(targetString, "TEXT") ||
		!strcmp(targetString, "UTF8_STRING") ||
		!strcmp(targetString, "STRING"))
	{

		XChangeProperty(ctx->dpy, ev->requestor, ev->property, ev->target, 8, PropModeReplace,
				(unsigned char *)selection->c_str(), selection->length());
		response.xselection.property = ev->property;
		response.xselection.target = ev->target;
	}
	else
	{
		xwm_log.debugf("Unsupported clipboard type: %s.  Ignoring", targetString);
	}

	XSendEvent(ctx->dpy, ev->requestor, False, NoEventMask, &response);
	XFlush(ctx->dpy);
}

static void
handle_selection_notify(xwayland_ctx_t *ctx, XSelectionEvent *ev)
{
	Atom actual_type;
	int actual_format;
	unsigned long nitems;
	unsigned long bytes_after;
	unsigned char *data = NULL;

	XGetWindowProperty(ctx->dpy, ev->requestor, ev->property, 0, 0, False, AnyPropertyType,
			&actual_type, &actual_format, &nitems, &bytes_after, &data);
	if (data) {
		XFree(data);
	}

	if (actual_type == ctx->atoms.utf8StringAtom && actual_format == 8) {
		XGetWindowProperty(ctx->dpy, ev->requestor, ev->property, 0, bytes_after, False, AnyPropertyType,
				&actual_type, &actual_format, &nitems, &bytes_after, &data);
		if (data) {
			const char *contents = (const char *) data;
			auto szContents = std::make_shared<std::string>(contents);
			defer( XFree( data ); );

			gamescope::INestedHints *hints = nullptr;
			if (auto connector = GetBackend()->GetCurrentConnector())
				hints = connector->GetNestedHints();

			if (ev->selection == ctx->atoms.clipboard)
			{
				// Always take ownership locally, then additionally push to the
				// host when nested. This used to be an either/or, which meant a
				// copy made in one Xwayland server was not pastable in another
				// (nor in a native Wayland client of ours) whenever a nested
				// backend was in use.
				//
				// x11_set_selection_owner() skips the server that already owns
				// it, and the XFixes handler ignores notifications about our own
				// window, so this does not feed back on itself.
				gamescope_broadcast_clipboard( szContents );
			}
			else if (ev->selection == ctx->atoms.primarySelection)
			{
				if ( hints )
				{
					hints->SetSelection( szContents, GAMESCOPE_SELECTION_PRIMARY );
				}
				else
				{
					gamescope_set_selection( contents, GAMESCOPE_SELECTION_PRIMARY );
				}
			}
			else
			{
				xwm_log.errorf( "Selection '%s' not supported.  Ignoring", XGetAtomName(ctx->dpy, ev->selection) );
			}
		}
	}
}

template<typename T, typename J>
T bit_cast(const J& src) {
	T dst;
	memcpy(&dst, &src, sizeof(T));
	return dst;
}

static void
update_runtime_info()
{
	if ( g_nRuntimeInfoFd < 0 )
		return;

	// Word 0 is what Mesa's own gamescope path reads too; see the layer for word 1.
	const uint32_t info[ 2 ] = { g_nSteamCompMgrTargetFPS != 0 ? 1u : 0u, g_uLimiterPaceFps };
	pwrite( g_nRuntimeInfoFd, info, sizeof( info ), 0 );
}

static void
init_runtime_info()
{
	const char *path = getenv( "GAMESCOPE_LIMITER_FILE" );
	if ( !path )
		return;

	g_nRuntimeInfoFd = open( path, O_CREAT | O_RDWR , 0644 );
	update_runtime_info();
}

static void
steamcompmgr_flush_frame_done( steamcompmgr_win_t *w )
{
	wlr_surface *current_surface = w->current_surface();
	if ( current_surface && w->unlockedForFrameCallback && w->receivedDoneCommit )
	{
		// TODO: Look into making this _RAW
		// wlroots, seems to just use normal MONOTONIC
		// all over so this may be problematic to just change.
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);

		wlr_surface *main_surface = w->main_surface();
		w->unlockedForFrameCallback = false;
		w->receivedDoneCommit = false;

		w->last_commit_first_latch_time = timespec_to_nanos(now);

		// Acknowledge commit once.
		wlserver_lock();

		if ( main_surface != nullptr )
		{
			wlserver_send_frame_done(main_surface, &now);
		}

		if ( current_surface != nullptr && main_surface != current_surface )
		{
			wlserver_send_frame_done(current_surface, &now);
		}

		wlserver_unlock();
	}
}

static std::optional<uint64_t> s_oLowestFPSLimitScheduleVRR;

static bool steamcompmgr_should_vblank_window( bool bShouldLimitFPS, uint64_t vblank_idx, steamcompmgr_win_t *w = nullptr, uint64_t now = 0 )
{
	bool bSendCallback = true;

	int nRefreshHz = gamescope::ConvertmHzToHz( g_nNestedRefresh ? g_nNestedRefresh : g_nOutputRefresh );
	int nTargetFPS = g_nSteamCompMgrTargetFPS;

	if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive() )
	{
		bool bCloseEnough = std::abs( g_nSteamCompMgrTargetFPS - nRefreshHz ) < 2;

		if ( g_nSteamCompMgrTargetFPS && bShouldLimitFPS && w && !bCloseEnough )
		{
			uint64_t schedule = w->last_commit_first_latch_time + g_SteamCompMgrLimitedAppRefreshCycle;

			static constexpr uint64_t k_ulVRRScheduleFudge = 200'000; // 0.2ms
			if ( now + k_ulVRRScheduleFudge < schedule )
			{
				bSendCallback = false;

				if ( !s_oLowestFPSLimitScheduleVRR )
					s_oLowestFPSLimitScheduleVRR = schedule;
				else
					s_oLowestFPSLimitScheduleVRR = std::min( *s_oLowestFPSLimitScheduleVRR, schedule );
			}
		}
	}
	else
	{
		if ( g_nSteamCompMgrTargetFPS && bShouldLimitFPS && nRefreshHz > nTargetFPS )
		{
			int nVblankDivisor = nRefreshHz / nTargetFPS;

			if ( vblank_idx % nVblankDivisor != 0 )
				bSendCallback = false;
		}
	}

	return bSendCallback;
}

static bool steamcompmgr_should_vblank_window( steamcompmgr_win_t *w, uint64_t vblank_idx, uint64_t now )
{
	return steamcompmgr_should_vblank_window( steamcompmgr_window_should_limit_fps( w ), vblank_idx, w, now );
}

static void
steamcompmgr_latch_frame_done( steamcompmgr_win_t *w, uint64_t vblank_idx, uint64_t now )
{
	if ( steamcompmgr_should_vblank_window( w, vblank_idx, now ) )
	{
		w->unlockedForFrameCallback = true;
	}
}

static inline float santitize_float( float f )
{
#ifndef __FAST_MATH__
	return ( std::isfinite( f ) ? f : 0.f );
#else
	return f;
#endif
}

static void
handle_property_notify(xwayland_ctx_t *ctx, XPropertyEvent *ev)
{
	/* check if Trans property was changed */
	if (ev->atom == ctx->atoms.opacityAtom)
	{
		/* reset mode and redraw window */
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if ( w != nullptr )
		{
			unsigned int newOpacity = get_prop(ctx, w->xwayland().id, ctx->atoms.opacityAtom, OPAQUE);

			if (newOpacity != w->opacity)
			{
				w->opacity = newOpacity;

				if ( gameFocused && ( w == ctx->focus.overlayWindow || w == ctx->focus.notificationWindow ) )
				{
					hasRepaintNonBasePlane = true;
				}
				if ( w == ctx->focus.externalOverlayWindow )
				{
					hasRepaint = true;
				}
			}

			unsigned int maxOpacity = 0;
			unsigned int maxOpacityExternal = 0;

			for (w = ctx->list; w; w = w->xwayland().next)
			{
				if (w->isOverlay)
				{
					if ((w->GetGeometry().nWidth >= ctx->root_width || w->inputFocusMode) && w->opacity >= maxOpacity)
					{
						ctx->focus.overlayWindow = w;
						maxOpacity = w->opacity;
					}
				}
				if (w->isExternalOverlay)
				{
					if (w->opacity >= maxOpacityExternal)
					{
						ctx->focus.externalOverlayWindow = w;
						maxOpacityExternal = w->opacity;
					}
				}
			}
		}
	}
	if (ev->atom == ctx->atoms.steamAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->isSteamLegacyBigPicture = get_prop(ctx, w->xwayland().id, ctx->atoms.steamAtom, 0);
			if ( w->isSteamLegacyBigPicture )
				w->appID = 769;
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.steamInputFocusAtom )
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->inputFocusMode = get_prop(ctx, w->xwayland().id, ctx->atoms.steamInputFocusAtom, 0);
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.steamTouchClickModeAtom )
	{
		gamescope::cv_touch_click_mode = (gamescope::TouchClickMode) get_prop(ctx, ctx->root, ctx->atoms.steamTouchClickModeAtom, 0u );
	}
	if (ev->atom == ctx->atoms.steamStreamingClientAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->isSteamStreamingClient = get_prop(ctx, w->xwayland().id, ctx->atoms.steamStreamingClientAtom, 0);
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.steamStreamingClientVideoAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->isSteamStreamingClientVideo = get_prop(ctx, w->xwayland().id, ctx->atoms.steamStreamingClientVideoAtom, 0);
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.steamGamescopeVROverlayTarget)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->oulTargetVROverlay = get_u64_prop(ctx, w->xwayland().id, ctx->atoms.steamGamescopeVROverlayTarget);
			w->pForwarderPlane = nullptr;
			MakeFocusDirty();
			hasRepaint = true;
			g_bUpdateForwardedVROverlays = true;
			w->bNeedsForwarding = true;
		}
	}
	if (ev->atom == ctx->atoms.gamescopeCtrlAppIDAtom )
	{
		get_prop( ctx, ctx->root, ctx->atoms.gamescopeCtrlAppIDAtom, vecFocuscontrolAppIDs );
		MakeFocusDirty();
	}
	if (ev->atom == ctx->atoms.gamescopeCtrlWindowAtom )
	{
		ctx->focusControlWindow = get_prop( ctx, ctx->root, ctx->atoms.gamescopeCtrlWindowAtom, None );
		MakeFocusDirty();
	}
	if ( ev->atom == ctx->atoms.gamescopeScreenShotAtom )
	{
		if ( ev->state == PropertyNewValue )
		{
			gamescope::CScreenshotManager::Get().TakeScreenshot( gamescope::GamescopeScreenshotInfo
			{
				.szScreenshotPath = "/tmp/gamescope.png",
				.eScreenshotType = (gamescope_control_screenshot_type) get_prop( ctx, ctx->root, ctx->atoms.gamescopeScreenShotAtom, None ),
				.uScreenshotFlags = 0,
				.bX11PropertyRequested = true,
			} );
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeDebugScreenShotAtom )
	{
		if ( ev->state == PropertyNewValue )
		{
			gamescope::CScreenshotManager::Get().TakeScreenshot( gamescope::GamescopeScreenshotInfo
			{
				.szScreenshotPath = "/tmp/gamescope.png",
				.eScreenshotType = (gamescope_control_screenshot_type) get_prop( ctx, ctx->root, ctx->atoms.gamescopeDebugScreenShotAtom, None ),
				.uScreenshotFlags = 0,
				.bX11PropertyRequested = true,
			} );
		}
	}
	if (ev->atom == ctx->atoms.gameAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			uint32_t appID = get_prop(ctx, w->xwayland().id, ctx->atoms.gameAtom, 0);
			w->steamAppID = appID;

			if ( w->appID != 0 && appID != 0 && w->appID != appID )
			{
				xwm_log.errorf( "appid clash was %u now %u", w->appID, appID );
			}
			w->appID = appID;
			if ( w->isExternalOverlay )
				w->appID = 0;

			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.overlayAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->isOverlay = get_prop(ctx, w->xwayland().id, ctx->atoms.overlayAtom, 0);
			if ( w->isExternalOverlay )
				w->appID = 0;
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.externalOverlayAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->isExternalOverlay = get_prop(ctx, w->xwayland().id, ctx->atoms.externalOverlayAtom, 0);
			if ( w->isExternalOverlay )
				w->appID = 0;
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.winTypeAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			get_win_type(ctx, w);
			MakeFocusDirty();
		}		
	}
	if (ev->atom == ctx->atoms.sizeHintsAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			get_size_hints(ctx, w);
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.gamesRunningAtom)
	{
		gamesRunningCount = get_prop(ctx, ctx->root, ctx->atoms.gamesRunningAtom, 0);

		MakeFocusDirty();
	}
	if (ev->atom == ctx->atoms.screenScaleAtom)
	{
		overscanScaleRatio = get_prop(ctx, ctx->root, ctx->atoms.screenScaleAtom, 0xFFFFFFFF) / (double)0xFFFFFFFF;

		globalScaleRatio = overscanScaleRatio * zoomScaleRatio;

		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pFocus = &iter.second;
			if (pFocus->focusWindow)
			{
				hasRepaint = true;
			}
		}

		MakeFocusDirty();
	}
	if (ev->atom == ctx->atoms.screenZoomAtom)
	{
		zoomScaleRatio = get_prop(ctx, ctx->root, ctx->atoms.screenZoomAtom, 0xFFFF) / (double)0xFFFF;

		globalScaleRatio = overscanScaleRatio * zoomScaleRatio;

		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pFocus = &iter.second;
			if (pFocus->focusWindow)
			{
				hasRepaint = true;
			}
		}

		MakeFocusDirty();
	}
	if (ev->atom == ctx->atoms.WMTransientForAtom)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			Window transientFor = None;
			if ( XGetTransientForHint( ctx->dpy, ev->window, &transientFor ) )
			{
				w->xwayland().transientFor = transientFor;
			}
			else
			{
				w->xwayland().transientFor = None;
			}
			get_win_type( ctx, w );

			MakeFocusDirty();
		}
	}
	if (ev->atom == XA_WM_NAME || ev->atom == ctx->atoms.netWMNameAtom)
	{
		steamcompmgr_win_t *w = find_win(ctx, ev->window);

		if (w)
		{
			get_win_title(ctx, w, ev->atom);

			for ( auto &iter : g_VirtualConnectorFocuses )
			{
				global_focus_t *pFocus = &iter.second;
				if (ev->window == x11_win(pFocus->focusWindow))
				{
					if ( pFocus->GetNestedHints() )
						pFocus->GetNestedHints()->SetTitle( w->title );
					if ( w->title )
						gamescope::config::NoteFocusedWindowTitle( *w->title );
				}
			}
		}
	}
	if (ev->atom == ctx->atoms.netWMIcon)
	{
		steamcompmgr_win_t *w = find_win(ctx, ev->window);

		if (w)
		{
			get_win_icon(ctx, w);

			for ( auto &iter : g_VirtualConnectorFocuses )
			{
				global_focus_t *pFocus = &iter.second;
				if (ev->window == x11_win(pFocus->focusWindow))
				{
					if ( pFocus->GetNestedHints() )
						pFocus->GetNestedHints()->SetIcon( w->icon );
				}
			}
		}
	}
#if 0
	if ( ev->atom == ctx->atoms.gamescopeTuneableVBlankRedZone )
	{
		g_uVblankDrawBufferRedZoneNS = (uint64_t)get_prop( ctx, ctx->root, ctx->atoms.gamescopeTuneableVBlankRedZone, g_uDefaultVBlankRedZone );
	}
	if ( ev->atom == ctx->atoms.gamescopeTuneableRateOfDecay )
	{
		g_uVBlankRateOfDecayPercentage = (uint64_t)get_prop( ctx, ctx->root, ctx->atoms.gamescopeTuneableRateOfDecay, g_uDefaultVBlankRateOfDecayPercentage );
	}
#endif
	if ( ev->atom == ctx->atoms.gamescopeScalingFilter )
	{
		int nScalingMode = get_prop( ctx, ctx->root, ctx->atoms.gamescopeScalingFilter, 0 );
		switch ( nScalingMode )
		{
		default:
		case 0:
			g_wantedUpscaleScaler = GamescopeUpscaleScaler::AUTO;
			g_wantedUpscaleFilter = GamescopeUpscaleFilter::LINEAR;
			break;
		case 1:
			g_wantedUpscaleScaler = GamescopeUpscaleScaler::AUTO;
			g_wantedUpscaleFilter = GamescopeUpscaleFilter::NEAREST;
			break;
		case 2:
			g_wantedUpscaleScaler = GamescopeUpscaleScaler::INTEGER;
			g_wantedUpscaleFilter = GamescopeUpscaleFilter::NEAREST;
			break;
		case 3:
			g_wantedUpscaleScaler = GamescopeUpscaleScaler::AUTO;
			g_wantedUpscaleFilter = GamescopeUpscaleFilter::FSR;
			break;
		case 4:
			g_wantedUpscaleScaler = GamescopeUpscaleScaler::AUTO;
			g_wantedUpscaleFilter = GamescopeUpscaleFilter::NIS;
			break;
		}
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeFSRSharpness || ev->atom == ctx->atoms.gamescopeSharpness )
	{
		g_upscaleFilterSharpness = (int)clamp( get_prop( ctx, ctx->root, ev->atom, 2 ), 0u, 20u );
		if ( g_upscaleFilter == GamescopeUpscaleFilter::FSR || g_upscaleFilter == GamescopeUpscaleFilter::NIS )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeXWaylandModeControl )
	{
		std::vector< uint32_t > xwayland_mode_ctl;
		bool hasModeCtrl = get_prop( ctx, ctx->root, ctx->atoms.gamescopeXWaylandModeControl, xwayland_mode_ctl );
		if ( hasModeCtrl && xwayland_mode_ctl.size() == 4 )
		{
			size_t server_idx = size_t{ xwayland_mode_ctl[ 0 ] };
			int width = xwayland_mode_ctl[ 1 ];
			int height = xwayland_mode_ctl[ 2 ];
			bool allowSuperRes = !!xwayland_mode_ctl[ 3 ];

			if ( !allowSuperRes )
			{
				width = std::min<int>(width, currentOutputWidth);
				height = std::min<int>(height, currentOutputHeight);
			}

			gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( server_idx );
			if ( server )
			{
				bool root_size_identical = server->ctx->root_width == width && server->ctx->root_height == height;

				wlserver_lock();
				wlserver_set_xwayland_server_mode( server_idx, width, height, g_nOutputRefresh );
				wlserver_unlock();

				if ( root_size_identical )
				{
					gamescope_xwayland_server_t *root_server = wlserver_get_xwayland_server(0);
					xwayland_ctx_t *root_ctx = root_server->ctx.get();
					XDeleteProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeXWaylandModeControl );
					XFlush( root_ctx->dpy );
				}
			}
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeFPSLimit )
	{
		g_nSteamCompMgrTargetFPS = get_prop( ctx, ctx->root, ctx->atoms.gamescopeFPSLimit, 0 );
		update_runtime_info();
	}
	for (int i = 0; i < gamescope::GAMESCOPE_SCREEN_TYPE_COUNT; i++)
	{
		if ( ev->atom == ctx->atoms.gamescopeDynamicRefresh[i] )
		{
			g_nDynamicRefreshRate[i] = get_prop( ctx, ctx->root, ctx->atoms.gamescopeDynamicRefresh[i], 0 );
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeLowLatency )
	{
		g_bLowLatency = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeLowLatency, 0 );
	}
	if ( ev->atom == ctx->atoms.gamescopeBlurMode )
	{
		BlurMode newBlur = (BlurMode)get_prop( ctx, ctx->root, ctx->atoms.gamescopeBlurMode, 0 );
		if (newBlur < BLUR_MODE_OFF || newBlur > BLUR_MODE_ALWAYS)
			newBlur = BLUR_MODE_OFF;

		if (newBlur != g_BlurMode) {
			g_BlurFadeStartTime = get_time_in_milliseconds();
			g_BlurModeOld = g_BlurMode;
			g_BlurMode = newBlur;
			hasRepaint = true;
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeBlurRadius )
	{
		unsigned int pixel = get_prop( ctx, ctx->root, ctx->atoms.gamescopeBlurRadius, 0 );
		g_BlurRadius = (int)clamp((pixel / 2) + 1, 1u, kMaxBlurRadius - 1);
		if ( g_BlurMode )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeBlurFadeDuration )
	{
		g_BlurFadeDuration = get_prop( ctx, ctx->root, ctx->atoms.gamescopeBlurFadeDuration, 0 );
	}
	if ( ev->atom == ctx->atoms.gamescopeCompositeForce )
	{
		cv_composite_force = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeCompositeForce, 0 );
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeCompositeDebug )
	{
		cv_composite_debug = get_prop( ctx, ctx->root, ctx->atoms.gamescopeCompositeDebug, 0 );

		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeAllowTearing )
	{
		cv_tearing_enabled = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeAllowTearing, 0 );
	}
	if ( ev->atom == ctx->atoms.gamescopeSteamMaxHeight )
	{
		g_nSteamMaxHeight = get_prop( ctx, ctx->root, ctx->atoms.gamescopeSteamMaxHeight, 0 );
		MakeFocusDirty();
	}
	if ( ev->atom == ctx->atoms.gamescopeVRREnabled )
	{
		bool enabled = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeVRREnabled, 0 );
		cv_adaptive_sync = enabled;
	}
	if ( ev->atom == ctx->atoms.gamescopeDisplayForceInternal )
	{
		g_bForceInternal = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeDisplayForceInternal, 0 );
		GetBackend()->DirtyState();
	}
	if ( ev->atom == ctx->atoms.gamescopeDisplayModeNudge )
	{
		GetBackend()->DirtyState( true );
		XDeleteProperty( ctx->dpy, ctx->root, ctx->atoms.gamescopeDisplayModeNudge );
	}
	if ( ev->atom == ctx->atoms.gamescopeNewScalingFilter )
	{
		GamescopeUpscaleFilter nScalingFilter = ( GamescopeUpscaleFilter ) get_prop( ctx, ctx->root, ctx->atoms.gamescopeNewScalingFilter, 0 );
		if (g_wantedUpscaleFilter != nScalingFilter)
		{
			g_wantedUpscaleFilter = nScalingFilter;
			hasRepaint = true;
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeNewScalingScaler )
	{
		GamescopeUpscaleScaler nScalingScaler = ( GamescopeUpscaleScaler ) get_prop( ctx, ctx->root, ctx->atoms.gamescopeNewScalingScaler, 0 );
		if (g_wantedUpscaleScaler != nScalingScaler)
		{
			g_wantedUpscaleScaler = nScalingScaler;
			hasRepaint = true;
		}
	}
	if ( ev->atom == ctx->atoms.gamescopeDisplayHDREnabled )
	{
		cv_hdr_enabled = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeDisplayHDREnabled, 0 );
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeDebugForceHDR10Output )
	{
		g_bForceHDR10OutputDebug = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeDebugForceHDR10Output, 0 );
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeDebugForceHDRSupport )
	{
		g_bForceHDRSupportDebug = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeDebugForceHDRSupport, 0 );
		GetBackend()->HackUpdatePatchedEdid();
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeDebugHDRHeatmap )
	{
		uint32_t heatmap = get_prop( ctx, ctx->root, ctx->atoms.gamescopeDebugHDRHeatmap, 0 );
		cv_composite_debug &= ~CompositeDebugFlag::Heatmap;
		cv_composite_debug &= ~CompositeDebugFlag::Heatmap_MSWCG;
		cv_composite_debug &= ~CompositeDebugFlag::Heatmap_Hard;
		if (heatmap != 0)
			cv_composite_debug |= CompositeDebugFlag::Heatmap;
		if (heatmap == 2)
			cv_composite_debug |= CompositeDebugFlag::Heatmap_MSWCG;
		if (heatmap == 3)
			cv_composite_debug |= CompositeDebugFlag::Heatmap_Hard;
		hasRepaint = true;
	}

	if ( ev->atom == ctx->atoms.gamescopeHDRTonemapOperator )
	{
		g_ColorMgmt.pending.hdrTonemapOperator = (ETonemapOperator) get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRTonemapOperator, 0 );
		hasRepaint = true;
	}

	if ( ev->atom == ctx->atoms.gamescopeHDRTonemapDisplayMetadata )
	{
		std::vector< uint32_t > user_vec;
		if ( get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRTonemapDisplayMetadata, user_vec ) && user_vec.size() >= 2 )
		{
			g_ColorMgmt.pending.hdrTonemapDisplayMetadata.flBlackPointNits = bit_cast<float>( user_vec[0] );
			g_ColorMgmt.pending.hdrTonemapDisplayMetadata.flWhitePointNits = bit_cast<float>( user_vec[1] );
		}
		else
		{
			g_ColorMgmt.pending.hdrTonemapDisplayMetadata.reset();
		}
		hasRepaint = true;
	}

	if ( ev->atom == ctx->atoms.gamescopeHDRTonemapSourceMetadata )
	{
		std::vector< uint32_t > user_vec;
		if ( get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRTonemapSourceMetadata, user_vec ) && user_vec.size() >= 2 )
		{
			g_ColorMgmt.pending.hdrTonemapSourceMetadata.flBlackPointNits = bit_cast<float>( user_vec[0] );
			g_ColorMgmt.pending.hdrTonemapSourceMetadata.flWhitePointNits = bit_cast<float>( user_vec[1] );
		}
		else
		{
			g_ColorMgmt.pending.hdrTonemapSourceMetadata.reset();
		}
		hasRepaint = true;
	}

	if ( ev->atom == ctx->atoms.gamescopeSDROnHDRContentBrightness )
	{
		uint32_t val = get_prop( ctx, ctx->root, ctx->atoms.gamescopeSDROnHDRContentBrightness, 0 );
		if ( set_sdr_on_hdr_brightness( bit_cast<float>(val) ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeHDRItmEnable )
	{
		g_bHDRItmEnable = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRItmEnable, 0 );
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeHDRItmSDRNits )
	{
		g_flHDRItmSdrNits = get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRItmSDRNits, 0 );
		if ( g_flHDRItmSdrNits < 1.f )
			g_flHDRItmSdrNits = 100.f;
		else if ( g_flHDRItmSdrNits > 1000.f)
			g_flHDRItmSdrNits = 1000.f;
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeHDRItmTargetNits )
	{
		g_flHDRItmTargetNits = get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRItmTargetNits, 0 );
		if ( g_flHDRItmTargetNits < 1.f )
			g_flHDRItmTargetNits = 1000.f;
		else if ( g_flHDRItmTargetNits > 10000.f)
			g_flHDRItmTargetNits = 10000.f;
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorLookPQ )
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeColorLookPQ );
		if ( set_color_look_pq( path.c_str() ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorLookG22 )
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeColorLookG22 );
		if ( set_color_look_g22( path.c_str() ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorOutputVirtualWhite )
	{
		std::vector< uint32_t > user_vec;
		if ( get_prop( ctx, ctx->root, ctx->atoms.gamescopeColorOutputVirtualWhite, user_vec ) && user_vec.size() >= 2 )
		{
			g_ColorMgmt.pending.outputVirtualWhite.x = santitize_float( bit_cast<float>( user_vec[0] ) );
			g_ColorMgmt.pending.outputVirtualWhite.y = santitize_float( bit_cast<float>( user_vec[1] ) );
		}
		else
		{
			g_ColorMgmt.pending.outputVirtualWhite.x = 0.f;
			g_ColorMgmt.pending.outputVirtualWhite.y = 0.f;
		}
		hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeHDRInputGain )
	{
		uint32_t val = get_prop( ctx, ctx->root, ctx->atoms.gamescopeHDRInputGain, 0 );
		if ( set_hdr_input_gain( bit_cast<float>(val) ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeSDRInputGain )
	{
		uint32_t val = get_prop( ctx, ctx->root, ctx->atoms.gamescopeSDRInputGain, 0 );
		if ( set_sdr_input_gain( bit_cast<float>(val) ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeForceWindowsFullscreen )
	{
		ctx->force_windows_fullscreen = !!get_prop( ctx, ctx->root, ctx->atoms.gamescopeForceWindowsFullscreen, 0 );
		MakeFocusDirty();
	}
	if ( ev->atom == ctx->atoms.gamescopeColorLut3DOverride )
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeColorLut3DOverride );
		if ( set_color_3dlut_override( path.c_str() ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorShaperLutOverride )
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeColorShaperLutOverride );
		if ( set_color_shaperlut_override( path.c_str() ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorSDRGamutWideness )
	{
		uint32_t val = get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorSDRGamutWideness, 0);
		if ( set_color_sdr_gamut_wideness( bit_cast<float>(val) ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorNightMode )
	{
		std::vector< uint32_t > user_vec;
		bool bHasVec = get_prop( ctx, ctx->root, ctx->atoms.gamescopeColorNightMode, user_vec );

		// identity
		float vec[3] = { 0.0f, 0.0f, 0.0f };
		if ( bHasVec && user_vec.size() == 3 )
		{
			for (int i = 0; i < 3; i++)
				vec[i] = bit_cast<float>( user_vec[i] );
		}

		nightmode_t nightmode;
		nightmode.amount = vec[0];
		nightmode.hue = vec[1];
		nightmode.saturation = vec[2];

		if ( set_color_nightmode( nightmode ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorManagementDisable )
	{
		uint32_t val = get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorManagementDisable, 0);
		if ( set_color_mgmt_enabled( !val ) )
			hasRepaint = true;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorSliderInUse )
	{
		uint32_t val = get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorSliderInUse, 0);
		g_bColorSliderInUse = !!val;
	}
	if ( ev->atom == ctx->atoms.gamescopeColorChromaticAdaptationMode )
	{
		uint32_t val = get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorChromaticAdaptationMode, 0);
		g_ColorMgmt.pending.chromaticAdaptationMode = ( EChromaticAdaptationMethod ) val;
	}
	// TODO: Hook up gamescopeColorMuraCorrectionImage for external.
	if ( ev->atom == ctx->atoms.gamescopeColorMuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] )
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeColorMuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] );
		if ( set_mura_overlay( path.c_str() ) )
			hasRepaint = true;
	}
	// TODO: Hook up gamescopeColorMuraScale for external.
	if ( ev->atom == ctx->atoms.gamescopeColorMuraScale[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] )
	{
		uint32_t val = get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorMuraScale[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL], 0);
		float new_scale = bit_cast<float>(val);
		if ( set_mura_scale( new_scale ) )
			hasRepaint = true;
	}
	// TODO: Hook up gamescopeColorMuraCorrectionDisabled for external.
	if ( ev->atom == ctx->atoms.gamescopeColorMuraCorrectionDisabled[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] )
	{
		bool disabled = !!get_prop(ctx, ctx->root, ctx->atoms.gamescopeColorMuraCorrectionDisabled[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL], 0);
		if ( g_bMuraCompensationDisabled != disabled ) {
			g_bMuraCompensationDisabled = disabled;
			hasRepaint = true;
		}
	}
	if (ev->atom == ctx->atoms.gamescopeCreateXWaylandServer)
	{
		uint32_t identifier = get_prop(ctx, ctx->root, ctx->atoms.gamescopeCreateXWaylandServer, 0);
		if (identifier)
		{
			wlserver_lock();
			uint32_t server_id = (uint32_t)wlserver_make_new_xwayland_server();
			assert(server_id != ~0u);
			gamescope_xwayland_server_t *server = wlserver_get_xwayland_server(server_id);
			init_xwayland_ctx(server_id, server);
			char propertyString[256];
			snprintf(propertyString, sizeof(propertyString), "%u %u %s", identifier, server_id, server->get_nested_display_name());
			XTextProperty text_property =
			{
				.value = (unsigned char *)propertyString,
				.encoding = ctx->atoms.utf8StringAtom,
				.format = 8,
				.nitems = strlen(propertyString),
			};
			g_SteamCompMgrWaiter.AddWaitable( server->ctx.get() );
			XSetTextProperty( ctx->dpy, ctx->root, &text_property, ctx->atoms.gamescopeCreateXWaylandServerFeedback );
			wlserver_unlock();
		}
	}
	if (ev->atom == ctx->atoms.gamescopeDestroyXWaylandServer)
	{
		uint32_t server_id = get_prop(ctx, ctx->root, ctx->atoms.gamescopeDestroyXWaylandServer, 0);

		gamescope_xwayland_server_t *server = wlserver_get_xwayland_server(server_id);
		if (server)
		{
			for ( auto &iter : g_VirtualConnectorFocuses )
			{
				global_focus_t *pFocus = &iter.second;
				if (pFocus->focusWindow &&
					pFocus->focusWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->focusWindow->xwayland().ctx == server->ctx.get())
					pFocus->focusWindow = nullptr;

				if (pFocus->inputFocusWindow &&
					pFocus->inputFocusWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->inputFocusWindow->xwayland().ctx == server->ctx.get())
					pFocus->inputFocusWindow = nullptr;

				if (pFocus->overlayWindow &&
					pFocus->overlayWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->overlayWindow->xwayland().ctx == server->ctx.get())
					pFocus->overlayWindow = nullptr;

				if (pFocus->externalOverlayWindow &&
					pFocus->externalOverlayWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->externalOverlayWindow->xwayland().ctx == server->ctx.get())
					pFocus->externalOverlayWindow = nullptr;

				if (pFocus->notificationWindow &&
					pFocus->notificationWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->notificationWindow->xwayland().ctx == server->ctx.get())
					pFocus->notificationWindow = nullptr;

				if (pFocus->overrideWindow &&
					pFocus->overrideWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->overrideWindow->xwayland().ctx == server->ctx.get())
					pFocus->overrideWindow = nullptr;

				if (pFocus->overrideUnderlayWindow &&
					pFocus->overrideUnderlayWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->overrideUnderlayWindow->xwayland().ctx == server->ctx.get())
					pFocus->overrideUnderlayWindow = nullptr;

				std::erase_if(pFocus->decorationWindows, [&](steamcompmgr_win_t *pDecoration)
				{
					return pDecoration->type == steamcompmgr_win_type_t::XWAYLAND &&
						pDecoration->xwayland().ctx == server->ctx.get();
				});

				if (pFocus->keyboardFocusWindow &&
					pFocus->keyboardFocusWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->keyboardFocusWindow->xwayland().ctx == server->ctx.get())
					pFocus->keyboardFocusWindow = nullptr;

				if (pFocus->fadeWindow &&
					pFocus->fadeWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
					pFocus->fadeWindow->xwayland().ctx == server->ctx.get())
					pFocus->fadeWindow = nullptr;

				if (pFocus->cursor &&
					pFocus->cursor->getCtx() == server->ctx.get())
					pFocus->cursor = nullptr;
			}

#if HAVE_PIPEWIRE
			if (s_PipewireFocus.overrideWindow &&
				s_PipewireFocus.overrideWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
				s_PipewireFocus.overrideWindow->xwayland().ctx == server->ctx.get())
				s_PipewireFocus.overrideWindow = nullptr;

			if (s_PipewireFocus.overrideUnderlayWindow &&
				s_PipewireFocus.overrideUnderlayWindow->type == steamcompmgr_win_type_t::XWAYLAND &&
				s_PipewireFocus.overrideUnderlayWindow->xwayland().ctx == server->ctx.get())
				s_PipewireFocus.overrideUnderlayWindow = nullptr;
#endif

			wlserver_lock();
			g_SteamCompMgrWaiter.RemoveWaitable( server->ctx.get() );
			wlserver_destroy_xwayland_server(server);
			wlserver_unlock();

			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.gamescopeReshadeTechniqueIdx)
	{
		uint32_t technique_idx = get_prop(ctx, ctx->root, ctx->atoms.gamescopeReshadeTechniqueIdx, 0);
		g_reshade_technique_idx = technique_idx;
	}
	if (ev->atom == ctx->atoms.gamescopeReshadeEffect)
	{
		std::string path = get_string_prop( ctx, ctx->root, ctx->atoms.gamescopeReshadeEffect );
		g_reshade_effect = path;
	}
	if (ev->atom == ctx->atoms.gamescopeDisplayDynamicRefreshBasedOnGamePresence)
	{
		g_bChangeDynamicRefreshBasedOnGameOpenRatherThanActive = !!get_prop(ctx, ctx->root, ctx->atoms.gamescopeDisplayDynamicRefreshBasedOnGamePresence, 0);
	}
	if (ev->atom == ctx->atoms.wineHwndStyle)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->hasHwndStyle = true;
			w->hwndStyle = get_prop(ctx, w->xwayland().id, ctx->atoms.wineHwndStyle, 0);
			MakeFocusDirty();
		}
	}
	if (ev->atom == ctx->atoms.wineHwndStyleEx)
	{
		steamcompmgr_win_t * w = find_win(ctx, ev->window);
		if (w)
		{
			w->hasHwndStyleEx = true;
			w->hwndStyleEx = get_prop(ctx, w->xwayland().id, ctx->atoms.wineHwndStyleEx, 0);
			MakeFocusDirty();
		}
	}
}

static int
error(Display *dpy, XErrorEvent *ev)
{
	// Do nothing. XErrors are usually benign.
	return 0;
}

extern void LogShutdownSignal();

static void
steamcompmgr_exit(void)
{
	// Teardown stage markers (2026-09-05, SIGTERM -> "Aborted" on the
	// laptop). Info-level so the last one printed before the abort names the
	// stage in a plain journal read, without a debugger attached. Cheap and
	// harmless to leave in; remove once the teardown is known clean.
	LogShutdownSignal();
	xwm_log.infof( "teardown: steamcompmgr_exit begin" );

	g_ImageWaiter.Shutdown();

	// Clean up any commits.
	{
		gamescope_xwayland_server_t *server = NULL;
		for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
		{
			for ( steamcompmgr_win_t *w = server->ctx->list; w; w = w->xwayland().next )
				w->commit_queue.clear();
		}
	}
	g_steamcompmgr_xdg_wins.clear();
	g_HeldCommits[ HELD_COMMIT_BASE ] = nullptr;
	g_HeldCommits[ HELD_COMMIT_FADE ] = nullptr;

	for ( auto &lut : g_ColorMgmtLuts ) lut.shutdown();
	for ( auto &lut : g_ColorMgmtLutsOverride ) lut.shutdown();
	for ( auto &lut : g_ScreenshotColorMgmtLuts ) lut.shutdown();
	for ( auto &lut : g_ScreenshotColorMgmtLutsHDR ) lut.shutdown();

	if ( statsThreadRun == true )
	{
		statsThreadRun = false;
		statsThreadSem.signal();
	}

	{
		g_ColorMgmt.pending.appHDRMetadata = nullptr;
		g_ColorMgmt.current.appHDRMetadata = nullptr;

		s_scRGB709To2020Matrix = nullptr;
		for (int i = 0; i < gamescope::GAMESCOPE_SCREEN_TYPE_COUNT; i++)
		{
			s_MuraCorrectionImage[i] = nullptr;
			s_MuraCTMBlob[i] = nullptr;
		}
	}

	g_VirtualConnectorFocuses.clear();

	xwm_log.infof( "teardown: destroying the backend" );
    gamescope::IBackend::Set( nullptr );
	xwm_log.infof( "teardown: backend destroyed; asking wlserver to shut down" );

    wlserver_lock();
    wlserver_shutdown();
    wlserver_unlock(false);
	xwm_log.infof( "teardown: steamcompmgr_exit end" );
}

[[noreturn]] static int
handle_io_error(Display *dpy)
{
	xwm_log.errorf("X11 I/O error! This is fatal. Aborting...");
	abort();
}

static bool
register_cm(xwayland_ctx_t *ctx)
{
	Window w;
	Atom a;
	static char net_wm_cm[] = "_NET_WM_CM_Sxx";

	snprintf(net_wm_cm, sizeof(net_wm_cm), "_NET_WM_CM_S%d", ctx->scr);
	a = XInternAtom(ctx->dpy, net_wm_cm, false);

	w = XGetSelectionOwner(ctx->dpy, a);
	if (w != None)
	{
		XTextProperty tp;
		char **strs;
		int count;
		Atom winNameAtom = XInternAtom(ctx->dpy, "_NET_WM_NAME", false);

		if (!XGetTextProperty(ctx->dpy, w, &tp, winNameAtom) &&
			!XGetTextProperty(ctx->dpy, w, &tp, XA_WM_NAME))
		{
			xwm_log.errorf("Another composite manager is already running (0x%lx)", (unsigned long) w);
			return false;
		}
		if (XmbTextPropertyToTextList(ctx->dpy, &tp, &strs, &count) == Success)
		{
			xwm_log.errorf("Another composite manager is already running (%s)", strs[0]);

			XFreeStringList(strs);
		}

		XFree(tp.value);

		return false;
	}

	w = XCreateSimpleWindow(ctx->dpy, RootWindow(ctx->dpy, ctx->scr), 0, 0, 1, 1, 0, None,
							 None);

	Xutf8SetWMProperties(ctx->dpy, w, "steamcompmgr", "steamcompmgr", NULL, 0, NULL, NULL,
						  NULL);

	Atom atomWmCheck = XInternAtom(ctx->dpy, "_NET_SUPPORTING_WM_CHECK", false);
	XChangeProperty(ctx->dpy, ctx->root, atomWmCheck,
					XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);
	XChangeProperty(ctx->dpy, w, atomWmCheck,
					XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);


	Atom supportedAtoms[] = {
		XInternAtom(ctx->dpy, "_NET_WM_STATE", false),
		XInternAtom(ctx->dpy, "_NET_WM_STATE_FULLSCREEN", false),
		XInternAtom(ctx->dpy, "_NET_WM_STATE_SKIP_TASKBAR", false),
		XInternAtom(ctx->dpy, "_NET_WM_STATE_SKIP_PAGER", false),
		XInternAtom(ctx->dpy, "_NET_ACTIVE_WINDOW", false),
	};

	XChangeProperty(ctx->dpy, ctx->root, XInternAtom(ctx->dpy, "_NET_SUPPORTED", false),
					XA_ATOM, 32, PropModeAppend, (unsigned char *)supportedAtoms,
					sizeof(supportedAtoms) / sizeof(supportedAtoms[0]));

	XSetSelectionOwner(ctx->dpy, a, w, 0);

	ctx->ourWindow = w;

	return true;
}

static void
register_systray(xwayland_ctx_t *ctx)
{
	static char net_system_tray_name[] = "_NET_SYSTEM_TRAY_Sxx";

	snprintf(net_system_tray_name, sizeof(net_system_tray_name),
			 "_NET_SYSTEM_TRAY_S%d", ctx->scr);
	Atom net_system_tray = XInternAtom(ctx->dpy, net_system_tray_name, false);

	XSetSelectionOwner(ctx->dpy, net_system_tray, ctx->ourWindow, 0);
}

// ---------------------------------------------------------------------------
//  Frame generation / motion blur pacing -- the steamcompmgr half (superdoc/
//  planning/fidelityfx-opticalflow-framegen.md 5.1/5.2). All the decisions live in
//  the FrameGen LIBRARY (frame-gen-ritz, gpu/pacing.h, namespace
//  framegen::pacing, header-only, with its own test suite); this is only the
//  plumbing -- gamescope keeps GUI and platform glue, no feature logic of its own:
//
//    arrival  handle_done_commit(): a real frame became the focused window's
//             newest usable commit -> s_FrameGen.pacer.OnArrival()
//    paint    main loop, right before paint_all(): FrameGen_PrePaint() asks the
//             pacer (whenever ANY of frame generation / motion blur is on) which
//             output frame this vblank shows -- the real frame, a generated one at
//             some t between two real frames, or either one blurred over a window
//             [t0, t1] -- for the content time (vblank time V - delay D) -- and
//             hands it to fghost::SetFrame(); paint_all() then builds layer 0 from
//             the same commit and vulkan_composite() substitutes the output
//    repeat   main loop, right after hasRepaint is cleared: FrameGen_PostPaint()
//             forces the repaint that the rest of the pair needs on the next
//             vblank. It MUST come after `hasRepaint = false`, or that clear
//             would eat the request; force_repaint() is vblank-gated, so it
//             lands on the next refresh, which is the next slot.
//
//  Every backend is paced off the vblank TIMER (the fixed-refresh vblank
//  sequence; CVBlankTimer ticks at g_nNestedRefresh, else g_nOutputRefresh).
//  Under VRR or for a tearing surface the main loop would paint on every commit
//  arrival; while FG is generating it paints on timer ticks only instead
//  (FrameGen_TimerPaced() / framegen::pacing::PaintTick() in the main loop, and a
//  normal sync flip), so the output frames keep their even spacing. VRR and
//  tearing stay enabled on the display -- FG never forces them off -- and while
//  FG passes real frames through they behave as they always did. V -- the time
//  a paint is presented at -- is the vblank timer's predicted target
//  (g_SteamCompMgrVBlankTime.schedule.ulTargetVBlank), the one place the
//  display's clock enters.
//
//  Beyond the refresh ("Pause at refresh rate" off, pacing.h's "BEYOND THE
//  REFRESH RATE"): when the pacer's output interval is shorter than a vblank
//  (Pacer::ExtraTimer()) the vblank timer cannot drive the output, so
//  g_FrameGenExtraTimer -- a timerfd on g_SteamCompMgrWaiter -- is armed for each
//  output frame's own time (previous target + o, never in the past) and ONLY its
//  ticks paint (framegen::pacing::PaintTick()); V for that paint is the timer's target.
//  The vblank timer keeps ticking for everything else. Only where a present
//  between vblanks is shown or discarded without blocking: the nested Wayland
//  backend (the host shows the newest buffer) and a tearing DRM flip
//  (FrameGen_CanExceedRefresh()); everywhere else Off behaves as On.
//
//  Off costs one relaxed atomic load per paint (fghost::Active()) and one plain
//  bool read per focused-window commit: no extra repaint, no SetFrame, no
//  status, no timer armed.
// ---------------------------------------------------------------------------
namespace
{
	namespace fgpacing = framegen::pacing;

	// fghost::PassReason and framegen::pacing::Reason are the same list; pacing.h
	// cannot include the host header, so the mapping is a cast and this keeps it
	// honest.
	static_assert( uint8_t( fghost::PassReason::Normal ) == uint8_t( fgpacing::Reason::Normal ) );
	static_assert( uint8_t( fghost::PassReason::Off ) == uint8_t( fgpacing::Reason::Off ) );
	static_assert( uint8_t( fghost::PassReason::WarmingUp ) == uint8_t( fgpacing::Reason::WarmingUp ) );
	static_assert( uint8_t( fghost::PassReason::CostGuard ) == uint8_t( fgpacing::Reason::CostGuard ) );
	static_assert( uint8_t( fghost::PassReason::GameTooFast ) == uint8_t( fgpacing::Reason::GameTooFast ) );
	static_assert( uint8_t( fghost::PassReason::GameStalled ) == uint8_t( fgpacing::Reason::GameStalled ) );
	static_assert( uint8_t( fghost::PassReason::RendererUnavailable ) == uint8_t( fgpacing::Reason::RendererUnavailable ) );
	static_assert( uint8_t( fghost::PassReason::WaitingForDecoder ) == uint8_t( fgpacing::Reason::WaitingForDecoder ) );
	static_assert( uint8_t( fghost::LagTest::Off ) == uint8_t( fgpacing::LagTestMode::Off ) );
	static_assert( uint8_t( fghost::LagTest::ForceMin ) == uint8_t( fgpacing::LagTestMode::ForceMin ) );
	static_assert( uint8_t( fghost::LagTest::ForceMax ) == uint8_t( fgpacing::LagTestMode::ForceMax ) );
	static_assert( uint8_t( fghost::Mode::Off ) == uint8_t( fgpacing::Mode::Off ) );
	static_assert( uint8_t( fghost::Mode::Fixed ) == uint8_t( fgpacing::Mode::Fixed ) );
	static_assert( uint8_t( fghost::Mode::Target ) == uint8_t( fgpacing::Mode::Target ) );
	static_assert( uint8_t( fghost::Priority::LowLatency ) == uint8_t( fgpacing::Priority::LowLatency ) );
	static_assert( uint8_t( fghost::Priority::Smoothness ) == uint8_t( fgpacing::Priority::Smoothness ) );
	static_assert( fghost::kMaxMultiplier == fgpacing::kMaxN );
	static_assert( uint8_t( fghost::BlurRel::Shown ) == uint8_t( fgpacing::BlurRelative::ShownFrame ) );
	static_assert( uint8_t( fghost::BlurRel::Game ) == uint8_t( fgpacing::BlurRelative::GameFrame ) );

	struct FrameGenPacing_t
	{
		fgpacing::Pacer pacer;
		// FrameGen was on at the last paint. Also gates the arrival hook, so the
		// off path never touches the pacer. steamcompmgr thread only.
		bool bActive = false;
		// Another output frame is due: FrameGen_PostPaint() forces the next vblank.
		bool bRepaintNext = false;

		// -- the extra-frame timer (Pause at refresh rate off) --
		// The backend could show a present between vblanks at the last paint.
		bool bCanExceed = false;
		// V of the last paint (the timer's target for an extra tick, else the
		// vblank's): the next extra frame is due one output interval after it.
		uint64_t ulLastV = 0;
		// g_FrameGenExtraTimer is armed for ulArmedTarget, when ulArmedNewest was the game's newest frame.
		bool bExtraArmed = false;
		uint64_t ulArmedTarget = 0;
		uint64_t ulArmedNewest = 0;
		// The timer has fired; its target is ulFiredTarget. Consumed by the main
		// loop (FrameGen_TakeExtraTick()).
		bool bExtraFired = false;
		uint64_t ulFiredTarget = 0;
		// A paint on the timer is due even though nothing else asked for one (the
		// rest of the pair in progress: what force_repaint() is on the vblank path).
		bool bExtraWantNext = false;
		// Costly paints start earlier (FrameGen/HeadStart.h): what the last paint was, its start and its end.
		fgheadstart::HeadStart headStart;
		fgheadstart::Kind ePaintKind = fgheadstart::Plain;
		uint64_t ulPaintStart = 0;      // 0 = not a paint of the extra timer
		uint64_t ulPaintEnd = 0;
		fgpacing::Pacer::Inputs lastIn; // the last paint's, for the look at the next one

		// -- cadence-skip vblanks (FrameGen_PrePaint() returns true) --
		// The last force_repaint() came from FrameGen_PostPaint() / a skip, not from
		// the UI: only then may a forced repaint be skipped over.
		bool bOwnForce = false;
		// A real frame arrived since the last paint: the hasRepaint that goes with it
		// is not a genuine (UI) repaint request.
		bool bArrivalRepaint = false;
		uint8_t uLastReason = 0;   // the last pacing status's pass reason (a framegen::pacing::Reason), for ritz_fg_capture's decision ring
		fghost::GameRate gameRate;   // the game's smoothed frame rate, for Mouse warp's Dynamic
	};
	FrameGenPacing_t s_FrameGen;

	// The nested-Wayland tearing hint's state (FrameGen/TearHint.h); main loop only.
	fgtear::Hint s_TearHint;

	// The timer that paces output frames shorter than a vblank. Created with the
	// process (one fd), registered on g_SteamCompMgrWaiter in steamcompmgr_main().
	// The callback only records that it fired: the main loop acts on it.
	gamescope::CTimerFunction g_FrameGenExtraTimer{ []
	{
		g_FrameGenExtraTimer.DisarmTimer();
		s_FrameGen.bExtraArmed = false;
		s_FrameGen.bExtraFired = true;
		s_FrameGen.ulFiredTarget = s_FrameGen.ulArmedTarget;
	}};

	// On-change logging state (FrameGen_LogStatus()). steamcompmgr thread only.
	struct FrameGenLog_t
	{
		bool bValid = false;
		int nMode = -1;
		int nMultiplier = -1;
		int nTarget = -1;
		int nPriority = -1;
		bool bPause = true;
		bool bExtra = false;
		bool bGenerating = false;
		fghost::PassReason ePass = fghost::PassReason::Off;
		fghost::Unavailable eUnavailable = fghost::Unavailable::Ok;
		uint64_t ulLastLine = 0;   // last line of either kind, for the 5 s periodic one
		bool bFg = false;          // frame generation switched on
		bool bBlur = false;        // motion blur switched on
		bool bBlurActive = false;
		int nBlurKey = 0;          // samples / amount / relative / weights
		bool bLag = false;         // lag spike buffer switched on
		int nLagKey = 0;           // look-back / max / test mode
		int nLagTarget = -1;       // the buffer's target, rounded to ms
		int nLagSpike = -1;        // the newest spike in the window, rounded to ms
		int nLagOutliers = -1;
		int nLagHistory = -1;      // real frames kept (HistoryDepth())
		bool bLagSettled = false;  // the live buffer has reached its target (within 1 ms)
		int nBlend = 0;            // V3 Hybrid's variant selected (0 = none)
		bool bBlendActive = false; // ... and the learned blend really runs (else the token reads `A(off)`)
		int nV35 = 0;              // V3.5 requested (0 = no, 1 = running, 2 = requested but not running)
		int nV4 = 0;               // V4 requested, the same three states
		int nMouse = 0;            // Mouse warp's state key (0 = off)
	};
	FrameGenLog_t s_FrameGenLog;

	// THE PAIR SPAN GUARD (FrameGen/PairSpanGuard.h; superdoc/features/frame-generation-renderer.md). The pacer
	// resets only after an arrival gap of 100 ms or more, so a shorter hitch leaves a pair whose two real frames
	// arrived many frame intervals apart; with fast motion its estimate fails, and with the library's fallbacks
	// off (Artifact safety Off) the failed estimate is shown as it is. Such a pair is not interpolated: the
	// paint shows the pair's later real frame instead. A test knob, no setting: `gamescopectl
	// ritz_fg_pair_span_limit 0` switches it off.
	gamescope::ConVar<float> cv_ritz_fg_pair_span_limit( "ritz_fg_pair_span_limit", 3.0f,
		"Frame generation: a pair of real frames that arrived more than this many game frame intervals apart is not interpolated, its later real frame is shown instead (0 = off)." );

	// The guard's arrival record, counters and rate-limited log. steamcompmgr thread only.
	struct FrameGenSpanGuard_t
	{
		// The newest arrival (FrameGen_OnArrival()): the frame the pacer takes as its newest at the next paint.
		uint64_t ulArrivalId = 0;
		uint64_t ulArrivalNs = 0;
		// Arrival time of every frame that was the newest at a paint, the last kSlots of them. The pacer's history
		// gets exactly these frames (one PushNewest per paint, its arrival = the last OnArrival's, which belongs
		// to the same id or the pacer resets), and a pair is two adjacent history entries, so both frames of any
		// pair are among the last kHistoryMax of them. `Why not the capture's Arrivals() table:` it keeps the
		// last 16 ARRIVALS, and while the compositor stalls (the game keeps delivering) more than 16 can pass
		// between the two frames of one pair, so the older one could be gone exactly when the span is longest.
		static constexpr int kSlots = fgpacing::kHistoryMax + 3;
		uint64_t ulPaintId[ kSlots ] = {};
		int64_t  nPaintNs[ kSlots ] = {};
		int      nNext = 0;
		int      nCount = 0;
		uint64_t ulPaints = 0;     // paints that showed a real frame instead of a pair's output
		uint64_t ulPairs = 0;       // distinct pairs guarded
		uint64_t ulLastPrev = 0;    // the last guarded pair: counts pairs, and keeps every later paint of it guarded
		uint64_t ulLastCurr = 0;
		uint64_t ulLastLogNs = 0;   // at most one line per second

		// The newest frame of this paint (layer 0): remember its arrival when it is the last arrival.
		void NotePaint( uint64_t ulNewestId )
		{
			const int nLast = ( nNext + kSlots - 1 ) % kSlots;
			if ( ulNewestId == 0 || ulNewestId != ulArrivalId || ulPaintId[ nLast ] == ulNewestId )
				return;
			ulPaintId[ nNext ] = ulNewestId;
			nPaintNs[ nNext ] = int64_t( ulArrivalNs );
			nNext = ( nNext + 1 ) % kSlots;
			nCount = std::min( nCount + 1, kSlots );
		}
		// The median of the last pair spans (fgspan::RecentSpanMs()), ms; 0 while there are too few.
		double RecentSpanMs() const
		{
			int64_t nNs[ fgspan::kRecentSpans + 1 ];
			const int n = std::min( nCount, fgspan::kRecentSpans + 1 );
			for ( int i = 0; i < n; i++ )
				nNs[ i ] = nPaintNs[ ( nNext - n + i + kSlots ) % kSlots ];
			return fgspan::RecentSpanMs( nNs, n );
		}
		// -1 when unknown (never the newest at a paint while frame generation was on, or too old).
		int64_t Find( uint64_t ulId ) const
		{
			for ( int i = 0; i < kSlots; i++ )
			{
				if ( ulPaintId[ i ] == ulId && ulId != 0 )
					return nPaintNs[ i ];
			}
			return -1;
		}
	};
	FrameGenSpanGuard_t s_FrameGenSpan;

	// Is the pacer planning right now, i.e. should the main loop pace its paints
	// on the vblank timer? True while frame generation or motion blur is on and the
	// pacer's last plan was to produce outputs (Planning(): frame generation,
	// or one output per real frame for blur -- NOT Generating(), which is false in
	// real-rate mode, where VRR arrival paints would otherwise leak through). Under
	// VRR and for a tearing surface the loop would otherwise paint on every commit
	// arrival (see framegen::pacing::PaintTick()); while planning, the output frames
	// are painted on timer ticks instead, exactly as on a fixed-refresh display.
	// VRR / tearing stay enabled on the display (D2: FG never forces them off); only
	// OUR paint cadence follows the timer. While passing through (the game already
	// reaches the output rate with blur off, HDR, the cost guard, still warming up)
	// this is false and the loop behaves as without frame generation. One relaxed
	// atomic load when both are off. steamcompmgr thread only.
	bool FrameGen_TimerPaced()
	{
		return fghost::Active() && s_FrameGen.bActive && s_FrameGen.pacer.Planning();
	}

	// The display tick in ms, as the vblank timer paces it (same refresh the pacer is given).
	double FrameGen_TickMs()
	{
		const double flHz = double( g_nNestedRefresh ? g_nNestedRefresh : g_nOutputRefresh ) / 1000.0;
		return 1000.0 / std::max( flHz, 1.0 );
	}

	bool FrameGen_AtRefreshExtra()
	{
		// The library's ExtraTimer() band stops short of o == tick; see FrameGen/AtRefreshExtra.h.
		return fgatrefresh::UseExtraTimer( s_FrameGen.bCanExceed, false, s_FrameGen.pacer.OutputMs(), FrameGen_TickMs() );
	}

	// Is the output paced on g_FrameGenExtraTimer instead of the vblank timer?
	// (Pause at refresh rate off, the output interval shorter than a vblank, the
	// backend able to show it.) The config is read fresh so that switching the
	// setting back on takes effect at once, without waiting for a paint that, in
	// this mode, only the extra timer would trigger.
	bool FrameGen_ExtraPaced()
	{
		if ( !FrameGen_TimerPaced() || fghost::GetConfig().pauseAtRefresh )
			return false;
		return s_FrameGen.pacer.ExtraTimer() || FrameGen_AtRefreshExtra();
	}

	// The extra timer fired since the last call: its target time, else 0.
	uint64_t FrameGen_TakeExtraTick()
	{
		if ( !s_FrameGen.bExtraFired )
			return 0;
		s_FrameGen.bExtraFired = false;
		return s_FrameGen.ulFiredTarget ? s_FrameGen.ulFiredTarget : 1;
	}

	// Can this backend show a present that is not on a vblank, without blocking
	// or queueing? Nested Wayland: yes -- gamescope commits at once and the host
	// shows the newest buffer, discarding the others (Wayland_PresentationFeedback_
	// Discarded). DRM: only a tearing (async) flip; a second atomic commit while a
	// flip is pending fails with EBUSY, so without tearing it is capped at the
	// refresh. SDL (Vulkan swapchain), OpenVR and headless: no. There is no
	// backend-type accessor (and Backends/ is not ours to extend), so Wayland is
	// recognised by its connector's name; every backend with SupportsTearing() is
	// DRM. bTearingNow = a tearing flip would be chosen for this paint.
	bool FrameGen_IsNestedWayland()
	{
		gamescope::IBackend *pBackend = GetBackend();
		gamescope::IBackendConnector *pConnector = pBackend ? pBackend->GetCurrentConnector() : nullptr;
		const char *pszName = pConnector ? pConnector->GetName() : nullptr;
		return pszName && strcmp( pszName, "Wayland" ) == 0;
	}

	// A nested host that shows our async-hinted commits on its vblank (HostShown.h,
	// VsyncVerdict) shows at most one buffer per refresh. Output faster than that
	// beats against its vblank: at 0.9 tick about one frame in nine is dropped, a
	// double content step some 30 times a second, which is visible as stutter in
	// motion. On such a host the output is capped at the refresh and paced by the
	// vblank timer, which the host's presentation feedback keeps on its vblanks, so
	// it gets exactly one new frame per refresh. 0 = the behaviour before (2026-11-21).
	// Since 2026-11-22 the cap also needs Auto V-Sync (ritz_auto_vsync); this ConVar stays as
	// the test switch ANDed in (autovsync::FrameGenCap).
	gamescope::ConVar<bool> cv_ritz_fg_host_vsync( "ritz_fg_host_vsync", true,
		"Test switch, only acts while Auto V-Sync is on. Nested Wayland: when the host shows the async-hinted "
		"output on its vblank (it does not tear), cap frame generation's output at the refresh and pace it on "
		"the vblank timer. 0 = always pace past the refresh." );

	gamescope::ConVar<int> cv_ritz_arrival_composite( "ritz_arrival_composite", 4,
		"Nested Wayland: a new game frame that gamescope composites (HUD, crosshair, filter, effects) is painted as soon "
		"as it is ready when the host tears (Allow tearing on, proven), at most this many times per refresh. "
		"0 = as before 2026-12-22: such frames wait for the refresh timer. VRR is not affected." );

	// Allow tearing is on but this output waits for the refresh: fgtear::WaitsForRefresh(). Nested
	// only: there the paint itself does not wait then.
	bool FrameGen_WaitsForRefresh()
	{
		gamescope::IBackendConnector *pConnector = GetBackend() ? GetBackend()->GetCurrentConnector() : nullptr;
		return cv_tearing_enabled && FrameGen_IsNestedWayland() && fgtear::WaitsForRefresh(
			FrameGen_TimerPaced() && fghost::GetConfig().enabled, pConnector && pConnector->IsVRRActive(),
			fghost::GetConfig().priority == fghost::Priority::Smoothness );
	}

	bool FrameGen_HostVsync()
	{
		return autovsync::FrameGenCap( cv_ritz_auto_vsync, cv_ritz_fg_host_vsync,
			FrameGen_WaitsForRefresh() || fghostshown::Get().bHostVsync.load( std::memory_order_relaxed ) );
	}

	bool FrameGen_CanExceedRefresh( bool bTearingNow )
	{
		gamescope::IBackend *pBackend = GetBackend();
		if ( !pBackend || !pBackend->GetCurrentConnector() )
			return false;
		if ( FrameGen_IsNestedWayland() )
			return !FrameGen_HostVsync();
		return pBackend->SupportsTearing() && bTearingNow;
	}

	gamescope::ConVar<bool> cv_ritz_fg_head_start( "ritz_fg_head_start", true,
		"Test switch. Frame generation: a paint that takes longer (a new game frame, a new pair's motion) starts earlier by "
		"that much, so that its picture is handed over on time. 0 = every paint starts at its target." );

	// What the paint for ulTarget will have to do, asked of a copy of the pacer. A wrong guess (the pair span guard's rare
	// pairs, a changed setting) only means that this one paint starts at another time.
	fgheadstart::Kind FrameGen_NextPaintKind( uint64_t ulTarget, uint64_t ulNewestId )
	{
		if ( !ulNewestId || !s_FrameGen.ulLastV )
			return fgheadstart::Plain;
		static fgpacing::Pacer s_Next;   // static: 37 KB
		s_Next = s_FrameGen.pacer;
		fgpacing::Pacer::Inputs in = s_FrameGen.lastIn;
		in.now = get_time_in_nanos();
		in.presentNs = ulTarget;
		const fgpacing::Pacer::Decision d = s_Next.OnPaint( in, ulNewestId, true );
		return s_FrameGen.headStart.KindOf( d.newestId, d.prevId, d.currId );
	}

	// After every main-loop iteration: arm the timer for the next output frame
	// when one is wanted (a new real frame, a UI repaint, the rest of the pair in
	// progress), disarm it when the extra mode has ended. Only the timer paints in
	// this mode, so without this nothing would ever wake the next paint.
	// ulNewestId: the game's newest frame, which that paint will show or use. One that comes
	// while the timer waits makes its paint a longer one: armed anew, for the same target.
	void FrameGen_ArmExtraTimer( bool bWantsPaint, uint64_t ulNewestId )
	{
		FrameGenPacing_t &F = s_FrameGen;
		if ( !FrameGen_ExtraPaced() )
		{
			if ( F.bExtraArmed )
			{
				g_FrameGenExtraTimer.DisarmTimer();
				F.bExtraArmed = false;
			}
			F.bExtraWantNext = false;
			return;
		}
		if ( F.bExtraArmed ? !cv_ritz_fg_head_start || ulNewestId == F.ulArmedNewest : !( bWantsPaint || F.bExtraWantNext ) )
			return;
		if ( !F.bExtraArmed )
		{
			const double flOutMs = fgatrefresh::TimerIntervalMs( F.pacer.OutputMs(), FrameGen_TickMs(), fghost::GetConfig().extraPictures );
			F.ulArmedTarget = fgpacing::NextExtraTargetNs( F.ulLastV, get_time_in_nanos(), flOutMs );
		}
		F.ulArmedNewest = ulNewestId;
		F.bExtraArmed = true;
		// The target stays the picture's time (V), whenever its paint starts: same pair, same t.
		g_FrameGenExtraTimer.ArmTimer( cv_ritz_fg_head_start
			? F.headStart.StartNs( F.ulArmedTarget, FrameGen_NextPaintKind( F.ulArmedTarget, ulNewestId ), F.ulPaintEnd ) : F.ulArmedTarget );
	}

	// "fixed 3x" / "target 240 fps" / "target display refresh", for the log.
	void FrameGen_ModeText( const fghost::Config &cfg, char *psz, size_t cb )
	{
		if ( cfg.mode == fghost::Mode::Fixed )
			snprintf( psz, cb, "fixed %dx", cfg.multiplier );
		else if ( cfg.mode == fghost::Mode::Target && cfg.targetFps > 0 )
			snprintf( psz, cb, "target %d fps", cfg.targetFps );
		else if ( cfg.mode == fghost::Mode::Target )
			snprintf( psz, cb, "target display refresh" );
		else
			snprintf( psz, cb, "off" );
	}

	// One line when the mode / multiplier / target / priority, whether it is
	// generating, motion blur's settings or whether it is applied, the pass reason
	// or the renderer's reason changes, plus (info) a compact one at most every 5 s
	// while FG or blur is on. Called where the pacing status
	// is published and when the renderer's reason moves, never per frame. (Not
	// keyed on the rounded multiplier: a game at a fractional ratio would flap
	// between two values and spam the log.)
	void FrameGen_LogStatus( const fghost::PacingStatus &status, fghost::Unavailable eUnavailable, uint64_t ulNow )
	{
		FrameGenLog_t &L = s_FrameGenLog;
		const fghost::Config cfg = fghost::GetConfig();
		const fghost::BlurConfig blur = fghost::GetBlurConfig();
		const bool bGenerating = status.fgActive;
		const bool bExtra = FrameGen_ExtraPaced();
		// V3 Hybrid: the learned blend's variant (0 = plain V3 or another version), named in the mode text below.
		const int nBlend = cfg.motion == fghost::Motion::V3 ? cfg.v3Blend : 0;
		const bool bBlendActive = nBlend != 0 && fghost::BlendActive();   // published by the render thread, see FrameGenHost.cpp
		const int nV35 = cfg.motion != fghost::Motion::V3 || cfg.v3Motion != 1 ? 0 : fghost::V35Active() ? 1 : 2;
		// 0 = not asked; else what runs (0 or 1 + its edge detection) and what was asked.
		const int nV4 = cfg.motion != fghost::Motion::V3 || !cfg.v4 ? 0 : 1 + ( fghost::V4Active() ? 1 + fghost::V4EdgesActive() : 0 ) + 8 * cfg.v4Edges;
		// Mouse warp's state (0 and no text while it is off): the words change the line at once, the numbers with the period.
		const fghost::MouseWarpState mouse = fghost::MouseState( cfg, status, fghost::MouseTurnActive() );
		const std::string sMouseState = fghost::MouseWarpStateText( mouse );   // without Dynamic's percentage
		const int nMouse = sMouseState.empty() ? 0 : int( std::hash<std::string>{}( sMouseState ) & 0x7FFFFFFF ) | 1;
		const int nBlurKey = blur.samples | ( blur.amountPercent << 4 ) | ( int( blur.relative ) << 11 ) | ( int( blur.weights ) << 12 );
		const fghost::LagBufferConfig lag = fghost::GetLagBufferConfig();
		const int nLagKey = lag.lookbackMin | ( lag.maxBufferMs << 4 ) | ( int( lag.testMode ) << 12 );
		const int nLagTarget = lag.enabled ? int( std::lround( status.bufferTargetMs ) ) : 0;
		const int nLagSpike = lag.enabled ? int( std::lround( status.lastSpikeMs ) ) : 0;
		const int nLagOutliers = lag.enabled ? status.outliersIgnored : 0;
		const int nLagHistory = lag.enabled ? status.historyFrames : 0;
		const bool bLagSettled = !lag.enabled || std::fabs( status.bufferDelayMs - status.bufferTargetMs ) < 1.0f;
		const bool bChanged = !L.bValid || int( cfg.mode ) != L.nMode || cfg.multiplier != L.nMultiplier ||
			cfg.targetFps != L.nTarget || int( cfg.priority ) != L.nPriority || cfg.pauseAtRefresh != L.bPause ||
			bExtra != L.bExtra || bGenerating != L.bGenerating ||
			status.reason != L.ePass || eUnavailable != L.eUnavailable ||
			cfg.enabled != L.bFg || blur.enabled != L.bBlur || status.blurActive != L.bBlurActive || nBlurKey != L.nBlurKey ||
			lag.enabled != L.bLag || nLagKey != L.nLagKey || nLagTarget != L.nLagTarget || nLagSpike != L.nLagSpike ||
			nLagOutliers != L.nLagOutliers || nLagHistory != L.nLagHistory || bLagSettled != L.bLagSettled || nBlend != L.nBlend || bBlendActive != L.bBlendActive || nV35 != L.nV35 || nV4 != L.nV4 || nMouse != L.nMouse;
		constexpr uint64_t kPeriodNs = 5ull * 1000ull * 1000ull * 1000ull;
		const bool bPeriodic = !bChanged && ulNow - L.ulLastLine >= kPeriodNs;
		if ( !bChanged && !bPeriodic )
			return;

		L = { true, int( cfg.mode ), cfg.multiplier, cfg.targetFps, int( cfg.priority ), cfg.pauseAtRefresh, bExtra, bGenerating, status.reason, eUnavailable, ulNow,
			cfg.enabled, blur.enabled, status.blurActive, nBlurKey,
			lag.enabled, nLagKey, nLagTarget, nLagSpike, nLagOutliers, nLagHistory, bLagSettled, nBlend, bBlendActive, nV35, nV4, nMouse };

		char szMode[ 320 ];
		FrameGen_ModeText( cfg, szMode, sizeof( szMode ) );
		if ( nBlend )
			snprintf( szMode + strlen( szMode ), sizeof( szMode ) - strlen( szMode ), ", blend=%s", fghost::BlendLabel( nBlend, bBlendActive ).c_str() );
		if ( nV35 )
			snprintf( szMode + strlen( szMode ), sizeof( szMode ) - strlen( szMode ), ", motion=%s", fghost::V35Label( 1, nV35 == 1 ).c_str() );
		if ( nV4 )
		{
			const int nRuns = ( nV4 - 1 ) % 8, nAsked = ( nV4 - 1 ) / 8;   // the factor of nV4 above
			snprintf( szMode + strlen( szMode ), sizeof( szMode ) - strlen( szMode ), ", motion=%s %s", fghost::V4Label( nRuns != 0 ).c_str(),
				fghost::V4EdgesLabel( nAsked, nRuns != 0 && nRuns - 1 != nAsked ).c_str() );
		}
		if ( nMouse )
			snprintf( szMode + strlen( szMode ), sizeof( szMode ) - strlen( szMode ), ", %s", fghost::MouseWarpLogText( mouse ).c_str() );
		const char *pszPriority = cfg.priority == fghost::Priority::Smoothness ? "smoothness" : "low latency";

		// "motion blur off" / "motion blur 4 samples, 50% shown frame, gaussian, window 8.3 ms"
		char szBlur[ 128 ];
		if ( !blur.enabled )
			snprintf( szBlur, sizeof( szBlur ), "motion blur off" );
		else if ( status.blurActive )
			snprintf( szBlur, sizeof( szBlur ), "motion blur %d samples, %d%% %s frame, %s, window %.1f ms", status.blurSamples,
				blur.amountPercent, blur.relative == fghost::BlurRel::Game ? "game" : "shown",
				blur.weights == fghost::BlurWeighting::Even ? "even" : "gaussian", status.blurWindowMs );
		else
			snprintf( szBlur, sizeof( szBlur ), "motion blur on, not applied" );

		// "lag buffer off" / "lag buffer 31.4 ms (target 32.0, max 50, look-back 5 min,
		// test max), last spike 28 ms, 3 in window, 1 outlier(s) ignored, 5 frames kept"
		char szLag[ 192 ];
		if ( !lag.enabled )
			snprintf( szLag, sizeof( szLag ), "lag buffer off, buffer %.1f ms", status.bufferDelayMs );
		else
			snprintf( szLag, sizeof( szLag ), "lag buffer %.1f ms (target %.1f, max %d, look-back %d min%s), last spike %.0f ms, %d in window, %d outlier(s) ignored, %d frames kept",
				status.bufferDelayMs, status.bufferTargetMs, lag.maxBufferMs, lag.lookbackMin,
				lag.testMode == fghost::LagTest::ForceMax ? ", test max" : "",
				status.lastSpikeMs, status.spikesInWindow, status.outliersIgnored, status.historyFrames );

		// "wake-up lead 1.9 ms (measured: max draw 1.1 ms of the last 60)" / "wake-up lead
		// 4.1 ms (default)": how long before its vblank the timer wakes to paint. It is
		// the part of the latency the library cannot see, so it is in every line.
		char szLead[ 112 ];
		// "draw mean 5.1 / max 9.7 ms, fg gpu: estimate 0.31 synth 0.42 pair 1.2 ui 0.05 ms,
		// missed 37/60 (>lead), 2/60 (>refresh)": where a paint's time goes. Draw = wake to end of Present over the
		// last 60 paints; missed = those that ran past their wake-up lead (ended after
		// their vblank) and, second, those longer than one whole refresh; fg gpu = the library's GPU timestamps (last values), n/a without.
		char szTiming[ 256 ];
		// "paint split: pair n=170 miss=160 cpu 0.3/0.9 exec 4.1/5.2 wait 0.2/6.8, other n=1000 ... ms" (mean/max; see vulkan_paint_split_*)
		char szSplit[ 400 ];
		{
			gamescope::CVBlankTimer &Timer = GetVBlankTimer();
			// What the timer actually used last: measured (non-VRR only), VRR's fixed
			// upstream lead, or upstream's non-VRR timing.
			const gamescope::CVBlankTimer::LeadKind eKind = Timer.GetLastLeadKind();
			if ( eKind == gamescope::CVBlankTimer::LeadKind::Measured )
				snprintf( szLead, sizeof( szLead ), "wake-up lead %.2f ms (measured, max draw %.2f ms)",
					Timer.GetLastLead() / 1e6, Timer.GetRecentMaxDrawTime() / 1e6 );
			else
				snprintf( szLead, sizeof( szLead ), "wake-up lead %.2f ms (%s)", Timer.GetLastLead() / 1e6,
					eKind == gamescope::CVBlankTimer::LeadKind::Vrr ? "vrr" : "default" );

			size_t nDraws = 0;
			const size_t nMissed = Timer.GetRecentDrawsOver( Timer.GetLastLead(), &nDraws );
			// Comparable across builds and VRR states: draws longer than one whole refresh.
			size_t nDrawsR = 0;
			const size_t nMissedRefresh = Timer.GetRecentDrawsOver(
				gamescope::mHzToRefreshCycle( Timer.GetRefresh() ), &nDrawsR );
			const fghost::RenderStatus rs = fghost::GetRenderStatus();
			char szGpu[ 80 ];
			auto Ms = []( float f, char *p, size_t cb ) { if ( f < 0.0f ) snprintf( p, cb, "n/a" ); else snprintf( p, cb, "%.2f", f ); };
			char szE[ 12 ], szS[ 12 ], szP[ 12 ], szU[ 12 ];
			Ms( rs.lastEstimateMs, szE, sizeof( szE ) );
			Ms( rs.lastSynthMs, szS, sizeof( szS ) );
			Ms( rs.lastPairGpuMs, szP, sizeof( szP ) );
			Ms( rs.lastUiMs, szU, sizeof( szU ) );
			snprintf( szGpu, sizeof( szGpu ), "estimate %s synth %s pair %s ui %s", szE, szS, szP, szU );
			snprintf( szTiming, sizeof( szTiming ), "draw mean %.2f / max %.2f ms, fg gpu: %s ms, missed %zu/%zu (>lead), %zu/%zu (>refresh)",
				Timer.GetRecentMeanDrawTime() / 1e6, Timer.GetRecentMaxDrawTime() / 1e6, szGpu, nMissed, nDraws, nMissedRefresh, nDrawsR );

			PaintSplitStats_t split;
			vulkan_paint_split_take( &split );
			auto Bucket = []( const char *pszName, const PaintSplitAgg_t &A, char *p, size_t cb )
			{
				const double d = A.n ? double( A.n ) : 1.0;
				snprintf( p, cb, "%s n=%u miss=%u cpu %.1f/%.1f exec %.1f/%.1f wait %.1f/%.1f", pszName, A.n, A.miss,
					A.cpuSum / d, A.cpuMax, A.execSum / d, A.execMax, A.waitSum / d, A.waitMax );
			};
			char szPair[ 128 ], szOther[ 128 ];
			Bucket( "pair", split.pair, szPair, sizeof( szPair ) );
			Bucket( "other", split.other, szOther, sizeof( szOther ) );
			snprintf( szSplit, sizeof( szSplit ), "paint split: %s, %s ms", szPair, szOther );
			// What the nested host showed of what was sent (Wayland only; see HostShown.h).
			const fghostshown::Rates shown = fghostshown::TakeRates( ulNow );
			if ( shown.bValid )
			{
				const size_t n = strlen( szSplit );
				// The raw verdict AND what gates the cap (FrameGen_HostVsync(): also needs ritz_fg_host_vsync),
				// so "host vsync yes" with the output past the refresh cannot mislead.
				snprintf( szSplit + n, sizeof( szSplit ) - n, ", host: sent %.0f/s shown %.0f/s discarded %.0f/s zero-copy %.0f/s torn %.0f/s no free image %.0f/s, %s, refresh cap %s",
					shown.flCommits, shown.flShown, shown.flDiscarded, shown.flZeroCopy, shown.flTorn, shown.flNoFreeImage,
					fghostshown::Get().bHostVsync.load( std::memory_order_relaxed ) ? "host vsync yes" : "host vsync no",
					FrameGen_HostVsync() ? "on" : "off" );
			}
		}

		// The periodic line is info too (it was debug): a steady-state shortfall (e.g.
		// 257-279 presented against a 280 target while still "generating") never
		// changes state, so it never appeared. One line per 5 s, only while active.
		if ( bChanged )
			fg_log.infof( "frame generation: %s%s, %s, pause at refresh %s%s, game %.1f fps, presented %.1f fps (%.2fx, %s), delay %.1f ms, %s, %s, %s, pacing: \"%s\" (%u), renderer: %s, %s, %s, pair span guard %llu pairs (%llu paints)",
				cfg.enabled ? "" : "off, ", szMode, pszPriority, cfg.pauseAtRefresh ? "on" : "off", bExtra ? " (output timer)" : "",
				status.gameFps, status.presentedFps, status.effectiveMultiplier,
				bGenerating ? "generating" : ( cfg.enabled ? "passing through" : "frame generation off" ), status.delayMs, szBlur, szLag, szLead,
				fghost::PassReasonText( status.reason ), (unsigned)status.reason, fghost::UnavailableText( eUnavailable ), szTiming, szSplit,
				(unsigned long long)s_FrameGenSpan.ulPairs, (unsigned long long)s_FrameGenSpan.ulPaints );
		else
			fg_log.infof( "frame generation status: %s, %s, game %.1f fps, presented %.1f fps (%.2fx), delay %.1f ms, %s, %s, %s, pacing: \"%s\", renderer: %s, %s, %s, pair span guard %llu pairs (%llu paints)",
				szMode, pszPriority, status.gameFps, status.presentedFps, status.effectiveMultiplier, status.delayMs, szBlur, szLag, szLead,
				fghost::PassReasonText( status.reason ), fghost::UnavailableText( eUnavailable ), szTiming, szSplit,
				(unsigned long long)s_FrameGenSpan.ulPairs, (unsigned long long)s_FrameGenSpan.ulPaints );
	}

	fghost::PacingStatus FrameGen_ToStatus( const fgpacing::Pacer::Report &r, bool bPointerCaptured, float flMouseFade )
	{
		fghost::PacingStatus status;
		status.valid = true;
		status.gameFps = r.gameFps;
		status.presentedFps = r.presentedFps;
		status.effectiveMultiplier = r.effectiveMultiplier;
		status.targetFps = r.targetFps;
		status.chosenN = r.chosenN;
		status.activeN = r.activeN;
		status.delayMs = r.delayMs;
		status.fgActive = r.fgActive;
		status.blurActive = r.blurActive;
		status.blurWindowMs = r.blurWindowMs;
		status.blurSamples = r.blurSamples;
		status.bufferDelayMs = r.bufferDelayMs;
		status.bufferTargetMs = r.bufferTargetMs;
		status.lastSpikeMs = r.lastSpikeMs;
		status.spikesInWindow = r.spikesInWindow;
		status.outliersIgnored = r.outliersIgnored;
		status.historyFrames = r.historyFrames;
		status.reason = fghost::PassReason( uint8_t( r.reason ) );
		status.steadyMultiplier = r.steadyMultiplier;
		status.generating = r.generating;
		status.pointerCaptured = bPointerCaptured;
		status.mouseReady = r.mouseReady;
		status.mouseStrength = r.mouseStrength;
		status.mouseGain = r.mouseGain;
		status.mouseLagMs = r.mouseLagMs;
		status.mouseMatch = r.mouseMatch;
		status.mouseTurnPx = r.mouseTurnPx;
		status.mouseFits = r.mouseFits;
		status.mouseFade = flMouseFade;
		return status;
	}

	// The pair span guard, applied to the pacer's Decision before it is recorded or handed to the renderer.
	// A Decision that would use a pair (prevId != 0: a generated frame, or a blurred real frame) whose two real
	// frames arrived more than ritz_fg_pair_span_limit x the game's frame interval apart becomes a plain real
	// frame: no pair, t = 1, showId = the pair's LATER frame currId. RecordBaseLayer() (FrameGenHost.cpp) then
	// still copies a new newestId into its ring and observes it (that happens before and independent of the
	// pair), skips the pair branch (no estimate, no synth, no cached output of the pair), and shows layer 0
	// when currId is the newest, else currId's ring copy -- the lag-spike buffer's path.
	// `Why currId, not newestId:` Smoothness may play the older pair (currId one behind the newest); showing
	// the newest there and then the next pair (currId, newest) at t < 1 would step back in time. currId is at
	// or after this paint's content time, and every later pair starts at it: monotonic.
	// `Why no floor (e.g. 25 ms):` a floor blinds the guard at high frame rates, where a 20 ms hitch is already
	// several frame intervals of camera motion. The pacer's interval is clamped to [1, 50] ms, and the 8-sample
	// median does not move on one hitch, so a single long interval cannot widen its own limit.
	// `Why no upper bound:` the pacer's 100 ms reset compares GAME arrivals; a stall of the compositor itself
	// (the game keeps delivering) is never reset, and the pair across it can be 200 ms long.
	// Every Decision with a pair is checked, a repeat of the same outId too, and once a pair is guarded every
	// later paint of it stays guarded (the median may move between its paints): no paint of a guarded pair
	// reaches the renderer's synth or its output cache. A blur window (t0 < t1) is dropped with the pair.
	// An unknown arrival time does not guard: both frames of a pair are always in the record (see
	// FrameGenSpanGuard_t), so unknown means the frame arrived while frame generation was off or not
	// routed to the pacer, not that it is old.
	void FrameGen_PairSpanGuard( fgpacing::Pacer::Decision &d, uint64_t ulNow )
	{
		if ( d.skip || d.inert || d.prevId == 0 || d.currId == 0 || d.prevId == d.currId )
			return;
		const float flK = cv_ritz_fg_pair_span_limit;
		if ( !( flK > 0.0f ) )
			return;   // off: not even the lookup
		FrameGenSpanGuard_t &G = s_FrameGenSpan;
		const bool bNewPair = d.prevId != G.ulLastPrev || d.currId != G.ulLastCurr;
		// The reference interval: the pacer's arrival median, or the median of the recent pair spans when that is
		// longer (after a burst of frames stamped together the arrival median drops towards 0, the pair spans do not).
		const double flIntervalMs = std::max( s_FrameGen.pacer.IntervalMs(), G.RecentSpanMs() );
		const fgspan::Verdict v = fgspan::Check( G.Find( d.prevId ), G.Find( d.currId ), flIntervalMs, double( flK ) );
		if ( bNewPair && !v.guard )
			return;

		G.ulPaints++;
		if ( bNewPair )
		{
			G.ulPairs++;
			G.ulLastPrev = d.prevId;
			G.ulLastCurr = d.currId;
			constexpr uint64_t kLogPeriodNs = 1000ull * 1000ull * 1000ull;
			if ( G.ulLastLogNs == 0 || ulNow - G.ulLastLogNs >= kLogPeriodNs )
			{
				G.ulLastLogNs = ulNow;
				fg_log.infof( "frame generation: pair of frames %.1f ms apart (limit %.1f ms = %.2f x %.2f ms, ids %llu-%llu): real frame shown; %llu pairs (%llu paints) so far",
					v.spanMs, v.limitMs, double( flK ), flIntervalMs, (unsigned long long)d.prevId, (unsigned long long)d.currId,
					(unsigned long long)G.ulPairs, (unsigned long long)G.ulPaints );
			}
		}

		d.showId = d.currId;
		d.prevId = 0;
		d.currId = 0;
		d.t = d.t0 = d.t1 = 1.0f;
		d.turnX = d.turnY = 0.0f;
		d.pairTurnX = d.pairTurnY = 0.0f;
	}
}

// Auto V-Sync (Display > General; AutoVsync.h): the limit in force, 0 = none. Written by
// the main loop, read by the overlay's summary.
static std::atomic<int> s_nAutoVsyncFps{ 0 };
static autovsync::Why s_eAutoVsyncWhy = autovsync::Why::Off;   // main loop only
static int s_nAutoVsyncUserLimit = 0;
static autovsync::Cause s_eAutoVsyncCause = autovsync::Cause::NoTearing;   // main loop only; meaningful while it limits
// Debounced "gamescope composites its paints" (AutoVsync.h): Note() after every paint.
static autovsync::CompositeGate s_AutoVsyncGate;

int steamcompmgr_auto_vsync_fps()
{
	return s_nAutoVsyncFps.load( std::memory_order_relaxed );
}

bool steamcompmgr_framegen_pace_counts()
{
	const fghost::Config c = fghost::GetConfig();
	return fgatrefresh::PaceCounts( c.mode == fghost::Mode::Target ? c.targetFps : 0, c.pauseAtRefresh, FrameGen_TickMs() )
		&& FrameGen_CanExceedRefresh( cv_tearing_enabled );
}

// The user's limit -> the limit to apply; logs each change of state (not per frame).
// The host verdict is the raw one (fghostshown), not FrameGen_HostVsync(): the
// ritz_fg_host_vsync switch is frame generation's own test switch, not this feature's.
static int AutoVsync_Apply( int nUserLimit )
{
	gamescope::IBackendConnector *pConnector = GetBackend()->GetCurrentConnector();
	const bool bOn = cv_ritz_auto_vsync;
	const bool bNested = FrameGen_IsNestedWayland();
	const bool bVRR = pConnector && pConnector->IsVRRActive();
	const bool bFrameGen = fghost::Active();
	const bool bTearReq = cv_tearing_enabled && GetBackend()->SupportsTearing();
	const bool bHostVsync = fghostshown::Get().bHostVsync.load( std::memory_order_relaxed );
	// gamescope composites its paints (debounced): they are sync flips, one per vblank-timer
	// tick, whatever the host would do with a torn frame -- the verdict is irrelevant then,
	// and never samples (the hint only goes async with the paint).
	const bool bComposites = s_AutoVsyncGate.Composites( get_time_in_nanos() );
	const int nRefreshHz = gamescope::ConvertmHzToHz( g_nNestedRefresh ? g_nNestedRefresh : g_nOutputRefresh );
	const int nLimit = autovsync::EffectiveLimit( bOn, bNested, bVRR, bFrameGen, bTearReq, bComposites, bHostVsync, nUserLimit, nRefreshHz );
	const int nAuto = nLimit != nUserLimit ? nLimit : 0;
	// For the `status:` line: what this very evaluation decided, from the same inputs.
	s_eAutoVsyncWhy = autovsync::Reason( bOn, bNested, bVRR, bFrameGen, bTearReq, bComposites, bHostVsync, nUserLimit, nRefreshHz );
	s_eAutoVsyncCause = autovsync::LimitCause( bTearReq, bHostVsync );
	s_nAutoVsyncUserLimit = nUserLimit;
	const int nWas = s_nAutoVsyncFps.load( std::memory_order_relaxed );
	if ( nAuto != nWas )
	{
		s_nAutoVsyncFps.store( nAuto, std::memory_order_relaxed );
		if ( nAuto )
			xwm_log.infof( "auto v-sync: limiting the game to %d fps (%s)", nAuto,
				autovsync::CauseText( s_eAutoVsyncCause ) );
		else
			xwm_log.infof( "auto v-sync: limit lifted (%s)",
				!bOn ? "switched off" : !bNested ? "not nested Wayland" : bVRR ? "VRR in use"
				: bFrameGen ? "frame generation or motion blur on"
				: bTearReq && !bComposites && !bHostVsync ? "the host tears and gamescope no longer draws every frame itself"
				: "the user's own limit applies" );
	}
	return nLimit;
}

// The `status:` line (2026-11-22): one diagnostic log line pair every N seconds that does not
// need frame generation -- what the game asks for, what is painted and how, what the nested
// host showed, the refresh / VRR / tearing state, the host verdict, the limiter, Auto V-Sync's
// reason, and the judder measure. Read-only. See superdoc/features/status-line.md.
gamescope::ConVar<int> cv_ritz_status( "ritz_status", 0,
	"Diagnostic: log a `status:` line every N seconds (pacing, tearing, VRR, limiter, host feedback, judder). 0 = off." );

static void StatusLine_Tick()
{
	static uint64_t s_ulLast = 0;
	// The host counters at the previous line: their own baseline, so fghostshown::TakeRates()
	// (frame generation's status line) keeps its interval.
	static uint64_t s_ulC = 0, s_ulS = 0, s_ulD = 0, s_ulZ = 0, s_ulT = 0, s_ulN = 0, s_ulV = 0;
	const int nSec = cv_ritz_status;
	fghostshown::Counters &H = fghostshown::Get();
	auto Load = []( const std::atomic<uint64_t> &a ) { return a.load( std::memory_order_relaxed ); };
	const uint64_t ulNow = get_time_in_nanos();
	if ( nSec <= 0 )
	{
		s_ulLast = 0;
		return;
	}
	if ( s_ulLast == 0 || ulNow - s_ulLast >= uint64_t( nSec ) * 1'000'000'000ull )
	{
		const bool bFirst = s_ulLast == 0;
		const double flSec = bFirst ? 1.0 : double( ulNow - s_ulLast ) / 1e9;
		s_ulLast = ulNow;
		const StatusCounters_t C = s_Status;
		s_Status = {};
		uint64_t ulHudDraws = 0, ulHudLate = 0;
		gamescope::FpsDisplay_TakeDrawStats( ulHudDraws, ulHudLate );
		const gamescope::MenuStats M = gamescope::SettingsOverlay_TakeStats();
		const uint64_t c = Load( H.ulCommits ), s = Load( H.ulShown ), d = Load( H.ulDiscarded ), z = Load( H.ulZeroCopy ),
			t = Load( H.ulTorn ), n = Load( H.ulNoFreeImage ), v = Load( H.ulVerdictSamples );
		fgjudder::Stats J;
		{
			fghostshown::JudderShared &JS = fghostshown::Judder();
			std::scoped_lock lock( JS.mutex );
			J = JS.meter.Take();
		}
		const uint64_t dc = c - s_ulC, ds = s - s_ulS, dd = d - s_ulD, dz = z - s_ulZ, dt = t - s_ulT, dn = n - s_ulN, dv = v - s_ulV;
		s_ulC = c; s_ulS = s; s_ulD = d; s_ulZ = z; s_ulT = t; s_ulN = n; s_ulV = v;
		const gamescope::VBlankTimerStats T = GetVBlankTimer().TakeStats();
		if ( bFirst )
			return;   // baseline only: the first interval would count from process start

		gamescope::IBackend *pBackend = GetBackend();
		gamescope::IBackendConnector *pConn = pBackend ? pBackend->GetCurrentConnector() : nullptr;
		const bool bVrrActive = pConn && pConn->IsVRRActive();
		gamescope::CVBlankTimer &Timer = GetVBlankTimer();
		const gamescope::CVBlankTimer::LeadKind eLead = Timer.GetLastLeadKind();
		const char *pszLead = eLead == gamescope::CVBlankTimer::LeadKind::Measured ? "measured"
			: eLead == gamescope::CVBlankTimer::LeadKind::Vrr ? "vrr" : "default";
		const uint32_t uFbRefreshNs = H.uFeedbackRefreshNs.load( std::memory_order_relaxed );
		const bool bWantsAsyncNow = g_HeldCommits[ HELD_COMMIT_BASE ] != nullptr && g_HeldCommits[ HELD_COMMIT_BASE ]->async;
		const bool bFifoNow = g_HeldCommits[ HELD_COMMIT_BASE ] != nullptr && g_HeldCommits[ HELD_COMMIT_BASE ]->fifo;
		const fghost::Config fgCfg = fghost::GetConfig();
		const fghost::BlurConfig blurCfg = fghost::GetBlurConfig();
		const char *pszLimiter = !g_nSteamCompMgrTargetFPS ? "off" : g_uLimiterPaceFps ? "layer" : "grid";
		char szAuto[ 96 ];
		if ( s_nAutoVsyncFps.load( std::memory_order_relaxed ) )
			snprintf( szAuto, sizeof( szAuto ), "limit %d: %s", s_nAutoVsyncFps.load( std::memory_order_relaxed ),
				autovsync::CauseText( s_eAutoVsyncCause ) );
		else
			snprintf( szAuto, sizeof( szAuto ), "no limit: %s", s_eAutoVsyncWhy == autovsync::Why::FrameGen
				? autovsync::FrameGenText( cv_ritz_fg_host_vsync, FrameGen_HostVsync() ) : autovsync::Text( s_eAutoVsyncWhy ) );
		auto Pct = [&]( uint64_t x ) { return C.ulPaints ? 100.0 * double( x ) / double( C.ulPaints ) : 0.0; };

		fg_log.infof( "status: game %.1f fps fifo %.0f%% wants-async %.0f%% (now fifo %d async %d) | paints %.1f/s async %.1f/s composite %.0f%% gate %d no-free-image %.1f/s"
			" | ready-at-import %.1f/s tick-pass %.1f taken-later %.1f"
			" | overlay draws %.1f/s late %.1f | menu frames %.1f draws %.1f /s, %.2f max %.2f ms a draw"
			" | host sent %.1f shown %.1f discarded %.1f zero-copy %.1f torn %.1f /s, feedback refresh %.3f Hz"
			" | refresh timer %.1f/s nested %.3f output %.3f Hz | vrr adaptive_sync %d host-vrr %d active %d lead %s %.2f ms"
			" | tearing enabled %d supported %d hint %s | verdict host-vsync %d samples %llu (total %llu) test %d fg_host_vsync %d fg-cap %d host-tears %d"
			" | limiter user %d target %d file %d,%u %s | auto-vsync %s %s | fg %s%s blur %s",
			double( C.ulGameFrames ) / flSec, Pct( C.ulFifoPaints ), Pct( C.ulWantsAsyncPaints ), int( bFifoNow ), int( bWantsAsyncNow ),
			double( C.ulPaints ) / flSec, double( C.ulAsyncPaints ) / flSec, Pct( C.ulCompositePaints ), int( s_AutoVsyncGate.bOn ), double( dn ) / flSec,
			double( C.ulReadyAtImport ) / flSec, double( C.ulReadyInTickPass ) / flSec, double( C.ulReadyTakenLater ) / flSec,
			double( ulHudDraws ) / flSec, double( ulHudLate ) / flSec,
			double( M.ulFrames ) / flSec, double( M.ulDraws ) / flSec, M.ulDraws ? double( M.ulDrawNs ) / double( M.ulDraws ) / 1e6 : 0.0, double( M.ulDrawMaxNs ) / 1e6,
			double( dc ) / flSec, double( ds ) / flSec, double( dd ) / flSec, double( dz ) / flSec, double( dt ) / flSec,
			uFbRefreshNs ? 1e9 / double( uFbRefreshNs ) : 0.0,   // 0: no `presented` yet, or the host reported none (VRR)
			double( C.ulTimerTicks ) / flSec, g_nNestedRefresh / 1000.0, g_nOutputRefresh / 1000.0,
			int( bool( cv_adaptive_sync ) ), int( H.bHostVrr.load( std::memory_order_relaxed ) ), int( bVrrActive ), pszLead, Timer.GetLastLead() / 1e6,
			int( bool( cv_tearing_enabled ) ), int( pBackend && pBackend->SupportsTearing() ), H.bAsyncHint.load( std::memory_order_relaxed ) ? "async" : "vsync",
			int( H.bHostVsync.load( std::memory_order_relaxed ) ), (unsigned long long)dv, (unsigned long long)v,
			H.nVsyncTestHook.load( std::memory_order_relaxed ), int( bool( cv_ritz_fg_host_vsync ) ), int( FrameGen_HostVsync() ), int( H.bHostTears.load( std::memory_order_relaxed ) ),
			s_nAutoVsyncUserLimit, g_nSteamCompMgrTargetFPS, g_nSteamCompMgrTargetFPS != 0 ? 1 : 0, g_uLimiterPaceFps, pszLimiter,
			cv_ritz_auto_vsync ? "on" : "off", szAuto,
			fgCfg.enabled ? "on" : "off", !fghost::Active() ? "" : fghost::GetPacingStatus().fgActive ? " generating" : " passing through",
			blurCfg.enabled ? "on" : "off" );
		fg_log.infof( "status: judder shown %llu (%.1f/s) repeat %llu unknown %llu judged %llu, step err mean %.2f p99 %.2f max %.2f ms, uneven %.1f/s, gap %.1f/s",
			(unsigned long long)J.shown, double( J.shown ) / flSec, (unsigned long long)J.repeat, (unsigned long long)J.unknown,
			(unsigned long long)J.judged, J.errMeanMs, J.errP99Ms, J.errMaxMs, double( J.uneven ) / flSec, double( J.gap ) / flSec );
		// The refresh timer against the host (2026-11-23; superdoc/features/status-line.md).
		// Rates per second.
		auto R = [&]( uint64_t x ) { return double( x ) / flSec; };
		fg_log.infof( "status: timer ticks %.1f wakeups %.1f short-gap %.1f min-gap %.2f ms target-short %.1f missed %.1f"
			" | paints tick %.1f extra %.1f other %.1f"
			" | lead %s %.2f ms ring-max %.2f max-draw %.2f ms, draws %.1f non-tick %.1f (max %.2f ms) skipped %.1f"
			" | feedback %.1f close %.1f off-grid %.1f phase mean %+.3f abs %.3f ms rearm %.1f ignored %.1f"
			" | rearms %.1f shift mean %+.3f ms earlier %.1f later %.1f overdue %.1f kept %.1f | retarget %.1f | refresh %.3f Hz"
			" | latency min %.2f mean %.2f max %.2f ms early %.1f same-buffer %.1f | mark host %.1f present-wait %.1f drm %.1f openvr %.1f"
			" | host commits %.1f no-new-buffer %.1f | game commits new %.1f same-buffer %.1f recommit %.1f dropped %.1f"
			" | arrivals new %.1f recommit %.1f same-as-last %.1f | switches draw_per_tick %d feedback_anchor %d grid_tolerance %d%% one_per_vblank %d"
			" | head start %s new frame %.2f new pair %.2f both %.2f ms, pace %.3f",
			R( C.ulTimerTicks ), R( T.ulWakeups ), R( T.ulShortGaps ), T.ulMinGap / 1e6, R( T.ulTargetShort ), R( T.ulMissed ),
			R( C.ulPaintsTick ), R( C.ulPaintsExtra ), R( C.ulPaintsOther ),
			pszLead, Timer.GetLastLead() / 1e6, Timer.GetRecentMaxDrawTime() / 1e6, T.ulMaxDraw / 1e6,
			R( T.ulDrawSamples ), R( T.ulDrawNonWake ), T.ulMaxDrawNonWake / 1e6, R( T.ulDrawSkipped ),
			R( T.ulMark[ size_t( gamescope::VBlankSource::HostFeedback ) ] ), R( T.ulFbClose ), R( T.ulFbOffGrid ),
			T.ulPhaseN ? double( T.lPhaseSum ) / double( T.ulPhaseN ) / 1e6 : 0.0, T.ulPhaseN ? double( T.ulPhaseAbsSum ) / double( T.ulPhaseN ) / 1e6 : 0.0,
			R( T.ulFbRearm ), R( T.ulFbIgnored ),
			R( T.ulRearmN ), T.ulRearmN ? double( T.lRearmShiftSum ) / double( T.ulRearmN ) / 1e6 : 0.0,
			R( T.ulRearmEarlier ), R( T.ulRearmLater ), R( T.ulRearmOverdue ), R( T.ulRearmKept ), R( T.ulRetarget ),
			uFbRefreshNs ? 1e9 / double( uFbRefreshNs ) : 0.0,
			T.lLatMin / 1e6, T.ulLatN ? double( T.lLatSum ) / double( T.ulLatN ) / 1e6 : 0.0, T.lLatMax / 1e6, R( T.ulLatEarly ), R( T.ulFbSameBuffer ),
			R( T.ulMark[ size_t( gamescope::VBlankSource::HostFeedback ) ] ), R( T.ulMark[ size_t( gamescope::VBlankSource::Other ) ] ),
			R( T.ulMark[ size_t( gamescope::VBlankSource::Drm ) ] ), R( T.ulMark[ size_t( gamescope::VBlankSource::OpenVR ) ] ),
			R( T.ulHostCommits ), R( T.ulHostSameBuffer ),
			R( C.ulGameCommitsNew ), R( C.ulGameCommitsSameBuf ), R( C.ulGameCommitsRecommit ), R( C.ulGameCommitsDropped ),
			R( C.ulArrivalsNew ), R( C.ulArrivalsRecommit ), R( C.ulArrivalsSameBuf ),
			int( bool( gamescope::cv_ritz_timer_draw_per_tick ) ), int( gamescope::cv_ritz_timer_feedback_anchor ),
			int( gamescope::cv_ritz_timer_grid_tolerance ), int( bool( gamescope::cv_ritz_timer_one_per_vblank ) ),
			cv_ritz_fg_head_start ? "on" : "off", s_FrameGen.headStart.ExtraMs( fgheadstart::NewFrame ), s_FrameGen.headStart.ExtraMs( fgheadstart::NewPair ),
			s_FrameGen.headStart.ExtraMs( fgheadstart::Both ), fgatrefresh::Pace( fghost::GetConfig().extraPictures ) );
		// The delay profiler's numbers as the menu shows them: of play, and while the menu is open those
		// worked out for play. "-1" = no value. superdoc/features/delay-profiler.md, "Checking it".
		const delayprofile::Snapshot Play = delayprofile::Global().Read();
		const auto Report = [ & ]( const char *pszWhat, const delayprofile::Snapshot &D )
		{
			using delayprofile::Id;
			if ( !D.bPlayed )
				return;
			const delayprofile::Breakdown B = delayprofile::Explain( D );
			const fghost::PacingStatus P = fghost::GetPacingStatus();
			const auto &W = B.aSavings[ 0 ], &O = B.aSavings[ 1 ];
			std::string sSteps;
			delayprofile::Step aSteps[ delayprofile::kSteps ];
			const size_t nSteps = delayprofile::Steps( B, D, Id::Draw, aSteps );
			for ( size_t n = 0; n < nSteps; n++ )
				sSteps += ( n ? ", " : "" ) + std::string( aSteps[ n ].szLabel ) + " " + std::to_string( aSteps[ n ].flMs ).substr( 0, 5 );
			fg_log.infof( "status: %s now %.2f line %.2f framegen %.2f blur %.2f wait %.2f draw %.2f head %.2f ms | without %.2f | ultra saves %.2f | desktop %.2f | lead %.2f"
				" | wake-up %s %+.2f (%s) | output %s %.2f%s (%s) | late %.0f%% vsync %.0f%% arrival %.0f%% | hold %.2f, pacer %.2f | menu %.2f | drawing: %s",
				pszWhat, B.flTotal, B[ Id::Line ].flMs, B[ Id::FrameGen ].flMs, B[ Id::MotionBlur ].flMs, B[ Id::Wait ].flMs, B[ Id::Draw ].flMs, B[ Id::HeadStart ].flMs,
				B.flWithout, delayprofile::UltraSaves( D ), D.flHost, D.flLead,
				W.bOn ? "on" : "off", D.flWakeSaves, W.szWhy, O.bOn ? "on" : "off", D.flOutputSaves, O.bAtLeast ? "+" : "", O.szWhy,
				D.flLateShare * 100.0, D.flVsyncShare * 100.0, D.flArrivalShare * 100.0,
				D.flHold, P.valid && P.fgActive ? P.delayMs : -1.0f, D.flMenu, sSteps.c_str() );
		};
		Report( "delay", Play );
		if ( gamescope::SettingsOverlay_Shows() )
			Report( "delay behind the menu", delayprofile::InMenu().Live( Play ) );
	}
}

// A real frame of the focused window became its newest usable commit.
//
// "Arrival" = commit_t::present_time, stamped by commit_t::Signal() the moment
// the commit's acquire fence signals (or, for a buffer that was already ready,
// when it was imported): the earliest point at which the frame could be
// displayed. NOT the time of this call, which is the main loop noticing it, and
// not the vblank that latches it -- those are quantised to the refresh (+-7 ms
// at 60 fps on 144 Hz), arrival is not.
static void FrameGen_OnArrival( steamcompmgr_win_t *w, commit_t *pCommit )
{
	fgpacing::FrameFormat layer;
	if ( pCommit->vulkanTex )
	{
		layer.width = pCommit->vulkanTex->width();
		layer.height = pCommit->vulkanTex->height();
		layer.format = pCommit->vulkanTex->drmFormat();
	}
	s_FrameGen.pacer.OnArrival( pCommit->commitID, pCommit->present_time, w->seq, layer );
	s_FrameGen.gameRate.Arrive( pCommit->present_time, w->seq );
	s_FrameGenSpan.ulArrivalId = pCommit->commitID;   // the pair span guard's record (NotePaint() at the paint)
	s_FrameGenSpan.ulArrivalNs = pCommit->present_time;
	fghost::capture::Arrivals().Note( pCommit->commitID, pCommit->present_time );   // ritz_fg_capture's table: one small write
	s_FrameGen.bArrivalRepaint = true;
}

// The commit paint_all() will take as layer 0 (paint_window(): the window's last done commit); 0 when
// layer 0 is not a plain game frame (a fade, the Steam UI, a streaming client, no commit yet).
// Shared with ritz_mouse_log's `p` line.
static uint64_t FrameGen_Layer0Id( global_focus_t *pPaintFocus )
{
	steamcompmgr_win_t *pFocusWindow = pPaintFocus ? pPaintFocus->focusWindow : nullptr;
	if ( pFocusWindow && !pFocusWindow->isSteamStreamingClient &&
		 !window_is_steam( pFocusWindow ) && !is_fading_out() )
		return (uint64_t)window_last_done_commit_id( pFocusWindow );
	return 0;
}

// V of a paint: when it is presented (see FrameGen_PrePaint(), which explains the choice).
// Shared with ritz_mouse_log's `p` line.
static uint64_t FrameGen_PresentTarget( bool bVblank, uint64_t ulNow, uint64_t ulExtraTarget )
{
	const uint64_t ulTarget = g_SteamCompMgrVBlankTime.schedule.ulTargetVBlank;
	constexpr uint64_t kPlausibleNs = 1000ull * 1000ull * 1000ull;
	const bool bPlausible = bVblank && ulTarget != 0 && ulTarget < ulNow + kPlausibleNs && ulTarget + kPlausibleNs > ulNow;
	uint64_t ulPresent = bPlausible ? std::max( ulTarget, ulNow ) : ulNow;
	// An extra-timer tick is presented at the time the timer was armed for.
	if ( ulExtraTarget > 1 )
		ulPresent = ulExtraTarget;
	return ulPresent;
}

// Right before paint_all(): decide what this vblank shows and tell the renderer.
// ulExtraTarget: the extra timer's target when this paint is one of its ticks
// (V for it), else 0. bCanExceed: the backend could show a present between
// vblanks for this paint (FrameGen_CanExceedRefresh()). bGenuineRepaint: a UI /
// cursor / fade / unknown repaint wants this paint, so it must not be skipped.
// Returns true when this vblank is a cadence skip (no new output is due): the
// caller must NOT paint -- the display keeps the last buffer.
static bool FrameGen_PrePaint( global_focus_t *pPaintFocus, bool bVblank, uint64_t ulExtraTarget, bool bCanExceed, bool bGenuineRepaint )
{
	// The pacer runs whenever ANY feature is on (frame generation OR motion blur):
	// with frame generation off, blur alone still wants one planned output per real
	// frame (Inputs::frameGen false = real-rate planning).
	if ( !fghost::Active() )
	{
		if ( s_FrameGen.bActive )
		{
			// Switched off: stop paying for it and say so once.
			s_FrameGen.bActive = false;
			s_FrameGen.bRepaintNext = false;
			s_FrameGen.bExtraWantNext = false;
			s_FrameGen.pacer.Reset();
			s_FrameGen.gameRate.Reset();
			fgmouse::Get().SetWanted( false );   // Mouse warp: stop storing mouse events
			fghost::SetFrame( fghost::FrameRequest{} );

			fghost::PacingStatus status;
			status.valid = false;
			status.reason = fghost::PassReason::Off;
			fghost::PublishPacingStatus( status );
			s_FrameGenLog = FrameGenLog_t();
			fg_log.infof( "frame generation, motion blur and lag spike buffer: off" );
		}
		return false;
	}
	const fghost::Config cfg = fghost::GetConfig();
	const fghost::BlurConfig blurCfg = fghost::GetBlurConfig();
	const fghost::LagBufferConfig lagCfg = fghost::GetLagBufferConfig();
	if ( !s_FrameGen.bActive )
	{
		char szMode[ 64 ];
		FrameGen_ModeText( cfg, szMode, sizeof( szMode ) );
		fg_log.infof( "frame generation: %s%s, %s, motion blur %s, lag spike buffer %s", cfg.enabled ? "on, " : "off", cfg.enabled ? szMode : "",
			cfg.priority == fghost::Priority::Smoothness ? "smoothness" : "low latency", blurCfg.enabled ? "on" : "off", lagCfg.enabled ? "on" : "off" );
	}
	s_FrameGen.bActive = true;

	// Only the connector the user is looking at takes part: the pacer's one
	// sequence belongs to it. Another connector's paint leaves it alone.
	if ( pPaintFocus != GetCurrentFocus() )
	{
		fghost::SetFrame( fghost::FrameRequest{} );
		return false;
	}

	const uint64_t ulLayer0Id = FrameGen_Layer0Id( pPaintFocus );

	if ( ulLayer0Id == 0 )
	{
		// Layer 0 is not a plain game frame (a fade, the Steam UI, a streaming
		// client, no commit yet): the renderer stays inert and the next game frame
		// starts a fresh sequence.
		s_FrameGen.pacer.Discontinuity();
		fgmouse::Get().SetWanted( false );   // Mouse warp: nothing is paced, drop the stored events
		s_FrameGen.bRepaintNext = false;
		s_FrameGen.bExtraWantNext = false;
		fghost::SetFrame( fghost::FrameRequest{} );
		{
			fghost::capture::DecisionRec rec;   // ritz_fg_capture's always-on ring: no Decision was made
			rec.ns = get_time_in_nanos();
			rec.inert = true;
			rec.discontinuity = true;
			rec.reason = s_FrameGen.uLastReason;
			fghost::capture::Decisions().Push( rec );
		}
		return false;
	}

	const fghost::RenderStatus renderStatus = fghost::GetRenderStatus();
	const uint64_t ulNow = get_time_in_nanos();

	fgpacing::Pacer::Inputs in;
	in.now = ulNow;
	// V: when this composite is presented. The vblank timer's predicted target for
	// the vblank this paint is for; a paint that is not a vblank, or a target that
	// is missing or implausible (the first frames, a stale value), falls back to
	// now. A paint that woke after its target is presented at the next one, so V is
	// never in the past. `now` is the wake-up lead (the vblank timer's draw-time
	// red zone, vblankmanager.cpp) EARLIER than V, and the library's Low latency no
	// longer pads its delay for that gap (frame-gen-ritz PR #8: D = max(0, i - o) +
	// a p75 jitter, no paint-lead term): the host keeps the lead no longer than
	// drawing needs instead (the Low-latency wake-up setting, CVBlankTimer::MeasuredLead()).
	in.presentNs = FrameGen_PresentTarget( bVblank, ulNow, ulExtraTarget );
	in.mode = fgpacing::Mode( uint8_t( cfg.mode ) );
	in.multiplier = cfg.multiplier;
	in.targetFps = cfg.targetFps;
	in.priority = fgpacing::Priority( uint8_t( cfg.priority ) );
	in.pauseAtRefresh = cfg.pauseAtRefresh;
	in.costGuard = cfg.gpuLimit;
	in.canExceedRefresh = bCanExceed;
	s_FrameGen.bCanExceed = bCanExceed;
	// The refresh the vblank timer paces against (vblankmanager.cpp GetRefresh()):
	// that is the rate at which output frames tick.
	in.refreshHz = double( g_nNestedRefresh ? g_nNestedRefresh : g_nOutputRefresh ) / 1000.0;
	in.estimateMs = renderStatus.lastEstimateMs;
	in.synthMs = renderStatus.lastSynthMs;
	in.costSeq = renderStatus.costSeq;
	in.rendererOk = renderStatus.reason == fghost::Unavailable::Ok;
	// The three features, each its own switch (the library composes them): frame
	// generation (the cadence), motion blur (the shutter window), the lag spike
	// buffer (the delay, sized by the library from the game's own spikes). With
	// frame generation off the pacer plans real-rate: the buffer then fills gaps
	// only. extraDelayNs (a fixed manual delay) stays 0.
	// "Pause while cursor visible": the same signal as the Crosshair's hide (cursor
	// image set and the pointer not locked), read here on the steamcompmgr thread
	// where bCursorHasImage is written. Real-rate planning, nothing else changes.
	const bool bCursorShown = wlserver.bCursorHasImage &&
		!wlserver.bMouseConstraintLocked.load( std::memory_order_relaxed );
	const bool bCursorPause = cfg.pauseWhenCursorVisible && bCursorShown;
	in.frameGen = cfg.enabled && !bCursorPause;
	in.extraDelayNs = 0;
	in.lagBuffer.enabled = lagCfg.enabled;
	in.lagBuffer.lookbackSec = double( lagCfg.lookbackMin ) * 60.0;
	in.lagBuffer.maxBufferMs = double( lagCfg.maxBufferMs );
	in.lagBuffer.testMode = fgpacing::LagTestMode( uint8_t( lagCfg.testMode ) );
	in.blur = blurCfg.enabled && !( blurCfg.pauseWhenCursorVisible && bCursorShown );
	in.blurSamples = blurCfg.samples;
	in.blurAmount = double( blurCfg.amountPercent ) / 100.0;
	in.blurRelative = fgpacing::BlurRelative( uint8_t( blurCfg.relative ) );

	// Mouse warp (superdoc/features/frame-generation-mouse-warp.md): on only while the setting is on, Frame generation's
	// V4 is in force and the library can turn. Off: every new Inputs field keeps its default and nothing is stored;
	// the one thing paid is SetWanted( false ), a compare of a relaxed flag.
	const bool bBlurOwn = blurCfg.enabled && blurCfg.useOwnInterp;
	in.mouseTurn = !bBlurOwn && fghost::MouseWarpInForce( cfg ) && fghost::MouseTurnActive();
	fgmouse::Get().SetWanted( in.mouseTurn );
	bool bPointerCaptured = false;
	const float flMouseFade = fghost::MouseFade( s_FrameGen.gameRate.Fps() );   // Dynamic
	if ( in.mouseTurn )
	{
		bPointerCaptured = fghost::PointerCaptured( wlserver.bCursorHasImage,
			wlserver.bMouseConstraintLocked.load( std::memory_order_relaxed ), gamescope::SettingsOverlay_IsCapturingInput() );
		in.pointerCaptured = bPointerCaptured;
		const fghost::MouseStrengths strengths = fghost::ApplyMouseDynamic( cfg.mouseDynamic, cfg.mouseCatchUp, flMouseFade );
		in.mouseCatchUp = strengths.flCatchUp;
		in.mouseAmount = strengths.flAmount;

		// Camera fits of finished estimates, oldest first, BEFORE OnPaint.
		fghost::CameraFitMsg fit;
		while ( fghost::TakeCameraFit( &fit ) )
			s_FrameGen.pacer.OnCameraFit( fit.prevId, fit.currId, fit.shiftX, fit.shiftY, fit.valid );

		// The motion the game was sent since the last paint, each with the time it was received; valid for this
		// OnPaint() call only.
		static fgmouse::Event s_aMouseRaw[ fgmouse::kCap ];
		static fgpacing::MouseEvent s_aMouse[ fgmouse::kCap ];
		const int nMouse = fgmouse::Get().Drain( s_aMouseRaw );
		for ( int i = 0; i < nMouse; i++ )
			s_aMouse[ i ] = fgpacing::MouseEvent{ fgpacing::Ns( s_aMouseRaw[ i ].ns ), s_aMouseRaw[ i ].dx, s_aMouseRaw[ i ].dy };
		in.mouse = s_aMouse;
		in.mouseCount = nMouse;
	}

	s_FrameGenSpan.NotePaint( ulLayer0Id );   // the frame OnPaint() pushes as its newest, with its arrival
	fgpacing::Pacer::Decision d = s_FrameGen.pacer.OnPaint( in, ulLayer0Id, bVblank, !bGenuineRepaint );
	FrameGen_PairSpanGuard( d, ulNow );   // before the capture records it and the renderer gets it
	{
		// ritz_fg_capture's always-on ring: one POD per decision, no allocation. The Decision has no pass reason;
		// the last pacing status's is stored (up to ~250 ms old).
		fghost::capture::DecisionRec rec;
		rec.ns = ulNow;
		rec.newestId = d.newestId;
		rec.prevId = d.prevId;
		rec.currId = d.currId;
		rec.outId = d.outId;
		rec.showId = d.showId;
		rec.t = d.t;
		rec.t0 = d.t0;
		rec.t1 = d.t1;
		rec.inert = d.inert;
		rec.skip = d.skip;
		rec.reset = d.reset;
		rec.repaintNext = d.repaintNext;
		rec.newOutput = d.newOutput;
		rec.reason = s_FrameGen.uLastReason;
		rec.turnX = d.turnX;
		rec.turnY = d.turnY;
		fghost::capture::Decisions().Push( rec );
	}
	if ( d.skip )
	{
		// Nothing is due: leave the renderer's request and the pacing status alone
		// (the previous output is still the one on screen) and ask for the next vblank.
		// Mouse warp on and nothing more known to show (repaintNext false): go idle instead of skipping every
		// tick; the next arrival wakes the loop. With Mouse warp off a skip asks for the next tick as before.
		if ( in.mouseTurn && !d.repaintNext )
			s_FrameGen.bExtraWantNext = false;
		else
		{
			s_FrameGen.bOwnForce = true;
			force_repaint();
		}
		return true;
	}
	s_FrameGen.bArrivalRepaint = false;
	s_FrameGen.ePaintKind = s_FrameGen.headStart.Paint( d.newestId, d.prevId, d.currId );
	s_FrameGen.ulPaintStart = ulExtraTarget ? ulNow : 0;
	s_FrameGen.lastIn = in;
	s_FrameGen.lastIn.mouse = nullptr;   // valid for that OnPaint() only
	s_FrameGen.lastIn.mouseCount = 0;

	if ( d.reset )
		fghost::Reset();
	fghost::FrameRequest request;
	request.newestId = d.newestId;
	request.prevId = d.prevId;
	request.currId = d.currId;
	request.outId = d.outId;
	request.t = d.inert ? -1.0f : d.t;
	// The pacer's decision, applied as it says (the renderer's one rule, see
	// fghost::FrameRequest): prevId != 0 -> recordSynthBlur( prev, curr, out, t0, t1 );
	// else the real frame showId. t0/t1/showId pass straight through.
	request.t0 = d.t0;
	request.t1 = d.t1;
	request.showId = d.showId;
	request.historyDepth = s_FrameGen.pacer.HistoryDepth();
	request.turnX = d.turnX;
	request.turnY = d.turnY;
	request.pairTurnX = d.pairTurnX;   // with prevId / currId: the estimate of this pair
	request.pairTurnY = d.pairTurnY;
	fghost::SetFrame( request );
	s_FrameGen.bRepaintNext = d.repaintNext;
	s_FrameGen.bExtraWantNext = false;   // this paint answered it; PostPaint sets it again if more is due

	// The content time this decision shows, for the judder measure (paint_all()): a pair at t
	// between its two arrivals, else the real frame shown. Inert = layer 0 (the native time).
	// An id no longer in the capture's arrival table = unknown (0).
	s_bFGPaintNew = !d.inert && d.newOutput;
	s_flFGPaintBlurMs = 0.0f;
	if ( !d.inert )
	{
		auto Arrival = []( uint64_t ulId ) -> int64_t { return ulId ? fghost::capture::Arrivals().Find( ulId ) : -1; };
		int64_t nContent = -1;
		if ( d.prevId != 0 && d.currId != 0 )
		{
			const int64_t nPrev = Arrival( d.prevId ), nCurr = Arrival( d.currId );
			if ( nPrev > 0 && nCurr > 0 )
				nContent = nPrev + int64_t( double( nCurr - nPrev ) * double( d.t ) );
			s_flFGPaintBlurMs = float( double( nCurr - nPrev ) * double( d.t1 - d.t0 ) / 2e6 );
		}
		else
			nContent = Arrival( d.showId ? d.showId : d.newestId );
		s_bFGPaintContentSet = true;
		s_ulFGPaintContentNs = nContent > 0 ? uint64_t( nContent ) : 0;
	}

	s_FrameGen.ulLastV = in.presentNs;

	if ( s_FrameGen.pacer.StatusDue( in.now ) )
	{
		const fghost::PacingStatus status = FrameGen_ToStatus( s_FrameGen.pacer.TakeStatus( in, in.now ), bPointerCaptured, flMouseFade );
		s_FrameGen.uLastReason = uint8_t( status.reason );
		fghost::PublishPacingStatus( status );
		FrameGen_LogStatus( status, renderStatus.reason, in.now );
	}
	else if ( renderStatus.reason != s_FrameGenLog.eUnavailable )
	{
		// The renderer's own reason (RecordFailed, Hdr, ...) moved between status
		// periods: log it now, against the last published pacing status.
		FrameGen_LogStatus( fghost::GetPacingStatus(), renderStatus.reason, in.now );
	}
	return false;
}

// Right after hasRepaint was cleared (see the block comment above).
static void FrameGen_PostPaint()
{
	if ( s_FrameGen.bRepaintNext )
	{
		s_FrameGen.bRepaintNext = false;
		// Paced on the extra timer, the next output frame is that timer's business
		// (FrameGen_ArmExtraTimer()); force_repaint() would wake the vblank path,
		// which does not paint in this mode.
		if ( FrameGen_ExtraPaced() )
			s_FrameGen.bExtraWantNext = true;
		else
		{
			s_FrameGen.bOwnForce = true;
			force_repaint();
		}
	}
}

bool handle_done_commit( steamcompmgr_win_t *w, xwayland_ctx_t *ctx, uint64_t commitID, uint64_t earliestPresentTime, uint64_t earliestLatchTime )
{
	bool bFoundWindow = false;
	uint32_t j;
	for ( j = 0; j < w->commit_queue.size(); j++ )
	{
		if (w->commit_queue[ j ]->feedback.has_value())
			w->engineName = w->commit_queue[ j ]->feedback->vk_engine_name;

		if ( w->commit_queue[ j ]->commitID == commitID )
		{
			gpuvis_trace_printf( "commit %lu done", w->commit_queue[ j ]->commitID );
			w->commit_queue[ j ]->done = true;
			w->commit_queue[ j ]->ulDoneNs = get_time_in_nanos();   // this fork: FrameGen_CommitFacts()
			// FIFO commits wait for their tick by design, so only the others count.
			if ( w->commit_queue[ j ]->ulReadyPass && !w->commit_queue[ j ]->fifo && w->commit_queue[ j ]->ulReadyPass != s_ulLoopPass )
				s_Status.ulReadyTakenLater++;
			w->commit_queue[ j ]->earliest_present_time = earliestPresentTime;
			w->commit_queue[ j ]->present_margin = earliestPresentTime - earliestLatchTime;
			bFoundWindow = true;

			// Window just got a new available commit, determine if that's worth a repaint

			// If this is a forwarded vr plane, repaint
			if ( w->oulTargetVROverlay )
			{
				g_bUpdateForwardedVROverlays = true;
				w->bNeedsForwarding = true;
			}

			for ( auto &iter : g_VirtualConnectorFocuses )
			{
				global_focus_t *pFocus = &iter.second;

				// If this is an overlay that we're presenting, repaint
				if ( w == pFocus->overlayWindow && w->opacity != TRANSLUCENT )
				{
					hasRepaintNonBasePlane = true;
				}

				if ( w == pFocus->notificationWindow && w->opacity != TRANSLUCENT )
				{
					hasRepaintNonBasePlane = true;
				}

				// matt: the performance overlay in Steam will interfere with VRR if we let this repaint.
				// This has been broken since the logic for external overlay repaints was moved out of
				// outdatedInteractiveFocus. It can cause displays to jump between the focused app's
				// refresh rate and the maximum panel refresh rate when presenting any type of overlay,
				// creating noticeable VRR flicker in the process.
				// TODO: fix this properly for all overlays, including Steam notifications and QAM
				// HACK: If VRR is active, prevent external overlays, i.e. mangoapp, from repainting the base plane
				if ( ( w == pFocus->externalOverlayWindow && w->opacity != TRANSLUCENT ) &&
				     ( GetBackend()->GetCurrentConnector() && !GetBackend()->GetCurrentConnector()->IsVRRActive() ) )
				{
					hasRepaintNonBasePlane = true;
				}

				// If this is the main plane, repaint
				if ( w == pFocus->focusWindow && !w->isSteamStreamingClient )
				{
					if ( !cv_paint_debug_pause_base_plane )
						g_HeldCommits[ HELD_COMMIT_BASE ] = w->commit_queue[ j ];
					hasRepaint = true;

					if ( pFocus == GetCurrentFocus() )
					{
						commit_t *pArrived = w->commit_queue[ j ].get();
						// `status: timer`: arrivals by kind (counted with frame generation off too).
						static wlr_buffer *s_pLastArrivalBuf = nullptr;
						if ( pArrived->buf == s_pLastArrivalBuf )
							s_Status.ulArrivalsSameBuf++;
						s_pLastArrivalBuf = pArrived->buf;
						if ( pArrived->bRecommit )
							s_Status.ulArrivalsRecommit++;
						else
							s_Status.ulArrivalsNew++;
						s_DelayArrivals.Add( pArrived->present_time );
						if ( s_FrameGen.bActive )
							FrameGen_OnArrival( w, pArrived );
						// ritz_mouse_log: the same focused-window condition, with frame generation on or off.
						if ( mouselog::On() )
							mouselog::LogFrame( pArrived->present_time, pArrived->commitID, pArrived->ulReceivedNs );
					}

					focusWindow_engine = w->engineName;
					focusWindow_pid = w->pid;
				}

				if ( w == pFocus->overrideWindow || w == pFocus->overrideUnderlayWindow ||
					 std::find( pFocus->decorationWindows.begin(), pFocus->decorationWindows.end(), w ) != pFocus->decorationWindows.end() )
				{
					hasRepaintNonBasePlane = true;
				}

				if ( w->isSteamStreamingClientVideo && pFocus->focusWindow && pFocus->focusWindow->isSteamStreamingClient )
				{
					if ( !cv_paint_debug_pause_base_plane )
						g_HeldCommits[ HELD_COMMIT_BASE ] = w->commit_queue[ j ];
					hasRepaint = true;
				}
			}

			if ( w->outdatedInteractiveFocus )
			{
				MakeFocusDirty();
				w->outdatedInteractiveFocus = false;
			}

			break;
		}
	}

	if ( bFoundWindow == true )
	{
		if ( j > 0 )
			w->commit_queue.erase( w->commit_queue.begin(), w->commit_queue.begin() + j );
		w->receivedDoneCommit = true;
		return true;
	}

	return false;
}

// TODO: Merge these two functions.
void handle_done_commits_xwayland( xwayland_ctx_t *ctx, bool vblank, uint64_t vblank_idx )
{
	std::lock_guard<std::mutex> lock( ctx->doneCommits.listCommitsDoneLock );

	uint64_t next_refresh_time = g_SteamCompMgrVBlankTime.schedule.ulTargetVBlank;

	// commits that were not ready to be presented based on their display timing.
	static std::vector< CommitDoneEntry_t > commits_before_their_time;
	commits_before_their_time.clear();
	commits_before_their_time.reserve( 32 );

	// windows in FIFO mode we got a new frame to present for this vblank
	static std::unordered_set< uint64_t > fifo_win_seqs;
	fifo_win_seqs.clear();
	fifo_win_seqs.reserve( 32 );

	uint64_t now = get_time_in_nanos();

	// very fast loop yes
	for ( auto& entry : ctx->doneCommits.listCommitsDone )
	{
		bool entry_vblank = vblank;

		if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive() )
		{
			for ( steamcompmgr_win_t *w = ctx->list; w; w = w->xwayland().next )
			{
				if (w->seq != entry.winSeq)
					continue;

				entry_vblank = entry_vblank && steamcompmgr_should_vblank_window( true, vblank_idx, w, now );
			}
		}
		else
		{
			entry_vblank = entry_vblank && steamcompmgr_should_vblank_window( true, vblank_idx );
		}

		if (entry.fifo && (!entry_vblank || fifo_win_seqs.count(entry.winSeq) > 0))
		{
			commits_before_their_time.push_back( entry );
			continue;
		}

		if (!entry.earliestPresentTime)
		{
			entry.earliestPresentTime = next_refresh_time;
			entry.earliestLatchTime = now;
		}

		if ( entry.desiredPresentTime > next_refresh_time )
		{
			commits_before_their_time.push_back( entry );
			continue;
		}

		for ( steamcompmgr_win_t *w = ctx->list; w; w = w->xwayland().next )
		{
			if (w->seq != entry.winSeq)
				continue;
			if (handle_done_commit(w, ctx, entry.commitID, entry.earliestPresentTime, entry.earliestLatchTime))
			{
				if (entry.fifo)
					fifo_win_seqs.insert(entry.winSeq);
				break;
			}
		}
	}

	ctx->doneCommits.listCommitsDone.swap( commits_before_their_time );
}

void handle_done_commits_xdg( bool vblank, uint64_t vblank_idx )
{
	std::lock_guard<std::mutex> lock( g_steamcompmgr_xdg_done_commits.listCommitsDoneLock );

	uint64_t next_refresh_time = g_SteamCompMgrVBlankTime.schedule.ulTargetVBlank;

	// commits that were not ready to be presented based on their display timing.
	static std::vector< CommitDoneEntry_t > commits_before_their_time;
	commits_before_their_time.clear();
	commits_before_their_time.reserve( 32 );

	// windows in FIFO mode we got a new frame to present for this vblank
	static std::unordered_set< uint64_t > fifo_win_seqs;
	fifo_win_seqs.clear();
	fifo_win_seqs.reserve( 32 );

	uint64_t now = get_time_in_nanos();

	vblank = vblank && steamcompmgr_should_vblank_window( true, vblank_idx );

	// very fast loop yes
	for ( auto& entry : g_steamcompmgr_xdg_done_commits.listCommitsDone )
	{
		if (entry.fifo && (!vblank || fifo_win_seqs.count(entry.winSeq) > 0))
		{
			commits_before_their_time.push_back( entry );
			continue;
		}
		
		if (!entry.earliestPresentTime)
		{
			entry.earliestPresentTime = next_refresh_time;
			entry.earliestLatchTime = now;
		}

		if ( entry.desiredPresentTime > next_refresh_time )
		{
			commits_before_their_time.push_back( entry );
			break;
		}

		for (const auto& xdg_win : g_steamcompmgr_xdg_wins)
		{
			if (xdg_win->seq != entry.winSeq)
				continue;
			if (handle_done_commit(xdg_win.get(), nullptr, entry.commitID, entry.earliestPresentTime, entry.earliestLatchTime))
			{
				if (entry.fifo)
					fifo_win_seqs.insert(entry.winSeq);
				break;
			}
		}
	}

	g_steamcompmgr_xdg_done_commits.listCommitsDone.swap( commits_before_their_time );
}

gamescope::ConVar<bool> cv_mangoapp_use_output_timing{ "mangoapp_use_output_timing", true };

void handle_presented_for_window( steamcompmgr_win_t* w )
{
	// wlserver_lock is held.

	uint64_t next_refresh_time = g_SteamCompMgrVBlankTime.schedule.ulTargetVBlank;

	uint64_t refresh_cycle = g_nSteamCompMgrTargetFPS && steamcompmgr_window_should_limit_fps( w )
		? g_SteamCompMgrLimitedAppRefreshCycle
		: g_SteamCompMgrAppRefreshCycle;

	commit_t *lastCommit = get_window_last_done_commit_peek(w);
	if (lastCommit)
	{
		if ( !cv_mangoapp_use_output_timing )
		{
			// We might present the same commit multiple times. In these cases
			// there will be no frametime delta as the last frame was just re-used.
			uint64_t frametime_ns = lastCommit->present_time - w->last_commit_present_time;
			if ( frametime_ns > 0 )
			{
				if ( w->appID > 0 )
					wlserver_app_presented( w->appID, frametime_ns );

				w->last_commit_present_time = lastCommit->present_time;
			}
		}

		if (!lastCommit->presentation_feedbacks.empty() || lastCommit->present_id)
		{
			if (!lastCommit->presentation_feedbacks.empty())
			{
				wlserver_presentation_feedback_presented(
					lastCommit->surf,
					lastCommit->presentation_feedbacks,
					next_refresh_time,
					refresh_cycle);
			}

			if (lastCommit->present_id)
			{
				wlserver_past_present_timing(
					lastCommit->surf,
					*lastCommit->present_id,
					lastCommit->desired_present_time,
					next_refresh_time,
					lastCommit->earliest_present_time,
					lastCommit->present_margin);
				lastCommit->present_id = std::nullopt;
			}
		}
	}

	if (struct wlr_surface *surface = w->current_surface())
	{
		auto info = get_wl_surface_info(surface);
		if (info != nullptr && info->last_refresh_cycle != refresh_cycle)
		{
			// Could have got the override set in this bubble.
			surface = w->current_surface();

			if  (info->last_refresh_cycle != refresh_cycle)
			{
				info->last_refresh_cycle = refresh_cycle;
				wlserver_refresh_cycle(surface, refresh_cycle);
			}
		}
	}
}

void handle_presented_xwayland( xwayland_ctx_t *ctx )
{
	for ( steamcompmgr_win_t *w = ctx->list; w; w = w->xwayland().next )
	{
		handle_presented_for_window(w);
	}
}

void handle_presented_xdg()
{
	for (const auto& xdg_win : g_steamcompmgr_xdg_wins)
	{
		handle_presented_for_window(xdg_win.get());
	}
}

void nudge_steamcompmgr( void )
{
	g_SteamCompMgrWaiter.Nudge();
}

void force_repaint( void )
{
	g_bForceRepaint = true;
	nudge_steamcompmgr();
}

struct TempUpscaleImage_t
{
	gamescope::OwningRc<CVulkanTexture> pTexture;
	// Timeline of upscale -> release, to be used as acquire for the commit.
	std::shared_ptr<gamescope::CTimeline> pReleaseTimeline;
	uint64_t ulLastPoint = 0ul;
};

static std::vector<TempUpscaleImage_t> g_pUpscaleImages;
void ClearUpscaleImages()
{
	g_pUpscaleImages.clear();
}

static TempUpscaleImage_t *GetTempUpscaleImage( uint32_t uWidth, uint32_t uHeight, uint32_t uDrmFormat )
{
	if ( g_pUpscaleImages.size() )
	{
		// Mixing and matching sizes to only do the min required would be nice
		// but massively complicates caching.
		if ( g_pUpscaleImages[0].pTexture->width() != uWidth ||
			 g_pUpscaleImages[0].pTexture->height() != uHeight ||
			 g_pUpscaleImages[0].pTexture->drmFormat() != uDrmFormat )
		{
			g_pUpscaleImages.clear();
		}
	}

	for ( TempUpscaleImage_t &image : g_pUpscaleImages )
	{
		if ( !image.pTexture->IsInUse() )
			return &image;
	}

	if ( g_pUpscaleImages.size() > 8 )
	{
		xwm_log.warnf( "No upscale images free!\n" );
		return {};
	}

	gamescope::OwningRc<CVulkanTexture> pTexture = new CVulkanTexture();

	std::shared_ptr<gamescope::CTimeline> pTimeline = gamescope::CTimeline::Create();
	if ( !pTimeline )
		return nullptr;

	CVulkanTexture::createFlags imageFlags;
	imageFlags.bSampled = true;
	imageFlags.bStorage = true;
	imageFlags.bFlippable = true;
	pTexture->BInit( g_nOutputWidth, g_nOutputHeight, 1, uDrmFormat, imageFlags );
	TempUpscaleImage_t &image = g_pUpscaleImages.emplace_back( std::move( pTexture ), std::move( pTimeline ) );

	return &image;
}

gamescope::ConVar<bool> cv_surface_update_force_only_current_surface( "surface_update_force_only_current_surface", false, "Force updates to apply only to the current surface, ignoring commits for other surfaces." );

// ---- This fork: a commit WITHOUT a new buffer must not hand the held buffer back to its client ----
// (superdoc/features/frame-generation-stale-frames.md, "The early hand-back".)
// Every wl_surface.commit reaches update_wayland_res(), also one that attaches no new buffer: it
// "commits the same buffer again" (xwayland_surface_commit()). The linux-drm-syncobj surface state is
// never cleared after a commit (LinuxDrmSyncobj.h: Extract*TimelinePoint() is const), so such a commit
// arrives with a NEW release point object carrying the SAME timeline and value as the commit that attached
// the buffer. That object signals its point when its last owner lets go (~CTimelinePoint): dropped with a
// discarded commit, or replacing the backend fb's own object in SetReleasePoint() (which destroys the
// original), it signals the release point of a buffer gamescope still holds and has maybe not even read
// yet. The client then draws its next frame into that buffer: a frame taken from it later holds a FUTURE
// picture, or changes while it is being read. Here the duplicate object is PARKED instead, with the texture,
// and destroyed only once nothing uses the buffer any more (the fb's own release point has fired by then).
// `ritz_recommit_keep_release 0` restores the old behaviour, to compare.
gamescope::ConVar<bool> cv_ritz_recommit_keep_release( "ritz_recommit_keep_release", true,
	"A commit that re-commits a held buffer without new sync points keeps that buffer's release point until gamescope is done with the buffer (0 = upstream behaviour: it is signalled at once)." );

struct ParkedReleasePoint_t
{
	gamescope::OwningRc<CVulkanTexture> pTex;   // a private reference: it keeps the object, not the buffer, alive
	std::shared_ptr<gamescope::CReleaseTimelinePoint> pPoint;
};
// Leaked on purpose (like the frame generation host): no ~CVulkanTexture after the device is gone at exit.
static std::vector<ParkedReleasePoint_t> &s_ParkedReleasePoints = *new std::vector<ParkedReleasePoint_t>();
static std::atomic<uint64_t> s_ulRecommits{ 0 };       // commits without a new buffer whose release point was a duplicate
static std::atomic<uint64_t> s_ulRecommitsKept{ 0 };   // ... of those, parked (the fix on)
static std::atomic<uint64_t> s_ulParkedNow{ 0 };      // parked duplicates not released yet (should stay small)
static uint64_t s_ulRecommitLastLogNs = 0;
static uint64_t s_ulRecommitsAtLog = 0;

// Destroys (= signals) every parked duplicate whose buffer nothing uses any more. Called before every
// commit is taken and once per main loop iteration, so a parked point fires before the client can be handed
// a newer release point of the same buffer (which only gamescope signals, after its commit was taken).
static void ReleaseParkedReleasePoints()
{
	if ( s_ParkedReleasePoints.empty() )
		return;
	std::erase_if( s_ParkedReleasePoints, []( const ParkedReleasePoint_t &p ) { return !p.pTex || !p.pTex->IsInUse(); } );
	s_ulParkedNow.store( s_ParkedReleasePoints.size(), std::memory_order_relaxed );
}

// Read by FrameGenHost.cpp (ritz_fg_stale_stats; console thread, hence the atomics).
uint64_t FrameGen_RecommitCount( uint64_t *pulKept, uint64_t *pulParkedNow )
{
	if ( pulKept )
		*pulKept = s_ulRecommitsKept.load( std::memory_order_relaxed );
	if ( pulParkedNow )
		*pulParkedNow = s_ulParkedNow.load( std::memory_order_relaxed );
	return s_ulRecommits.load( std::memory_order_relaxed );
}

void update_wayland_res(CommitDoneList_t *doneCommits, steamcompmgr_win_t *w, ResListEntry_t& reslistentry)
{
	struct wlr_buffer *buf = reslistentry.buf;

	ReleaseParkedReleasePoints();

	// A commit without a new buffer (see above): the same buffer and the same release point as a commit still
	// queued. Its release point is a duplicate of that commit's, which the backend fb already owns.
	commit_t *pRecommitOf = nullptr;
	if ( w != nullptr && reslistentry.pReleasePoint )
	{
		for ( auto it = w->commit_queue.rbegin(); it != w->commit_queue.rend(); ++it )
		{
			commit_t *pOld = it->get();
			if ( pOld->buf == buf && pOld->pReleaseTimeline && pOld->pReleaseTimeline == reslistentry.pReleasePoint->GetTimeline()
				&& pOld->ulReleasePoint == reslistentry.pReleasePoint->GetPoint() )
			{
				pRecommitOf = pOld;
				break;
			}
		}
	}
	std::shared_ptr<gamescope::CTimeline> pRecommitTimeline;
	uint64_t ulRecommitPoint = 0;
	if ( pRecommitOf )
	{
		pRecommitTimeline = pRecommitOf->pReleaseTimeline;
		ulRecommitPoint = pRecommitOf->ulReleasePoint;
		const uint64_t ulCount = s_ulRecommits.fetch_add( 1, std::memory_order_relaxed ) + 1;
		const bool bKeep = cv_ritz_recommit_keep_release && pRecommitOf->vulkanTex != nullptr;
		if ( bKeep )
		{
			s_ulRecommitsKept.fetch_add( 1, std::memory_order_relaxed );
			s_ParkedReleasePoints.push_back( ParkedReleasePoint_t{ pRecommitOf->vulkanTex, std::move( reslistentry.pReleasePoint ) } );
			reslistentry.pReleasePoint = nullptr;
			s_ulParkedNow.store( s_ParkedReleasePoints.size(), std::memory_order_relaxed );
		}
		const uint64_t ulNow = get_time_in_nanos();
		if ( ulNow - s_ulRecommitLastLogNs >= 5ull * 1000000000ull )
		{
			xwm_log.infof( "a commit without a new buffer re-committed the buffer of commit %lu (release point %lu): %s (%lu so far, %lu since the last line)",
				(unsigned long)pRecommitOf->commitID, (unsigned long)ulRecommitPoint,
				bKeep ? "its release point is kept until the buffer is no longer used" : "its release point is signalled now (ritz_recommit_keep_release 0)",
				(unsigned long)ulCount, (unsigned long)( ulCount - s_ulRecommitsAtLog ) );
			s_ulRecommitLastLogNs = ulNow;
			s_ulRecommitsAtLog = ulCount;
		}
	}
	const bool bKeepFbRelease = pRecommitOf && !reslistentry.pReleasePoint;

	if ( w == nullptr )
	{
		wlserver_lock();
		wlr_buffer_unlock( buf );
		wlserver_unlock();

		// Make sure to send the discarded event if we hit this
		// to ensure forward progress.
		if (!reslistentry.presentation_feedbacks.empty())
		{
			wlserver_presentation_feedback_discard( reslistentry.surf, reslistentry.presentation_feedbacks );
			// presentation_feedbacks cleared by wlserver_presentation_feedback_discard
		}

		xwm_log.errorf( "waylandres but no win" );
		return;
	}

	// If we ever use HDR on the surface, only ever accept flip commits from the WSI layer.
	if ( reslistentry.feedback && reslistentry.feedback->vk_colorspace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
	{
		w->bHasHadNonSRGBColorSpace = true;
	}

	// If there are random commits that are really thin/small when we have the WSI layer active ever,
	// let's just ignore these as they are probably bogus commits from glamor.
	bool bPossiblyBogus = reslistentry.buf->width <= 2 || reslistentry.buf->height <= 2;

	// If the buffer has no damage, always prefer our override surface.
	bool bHasDamage = ( reslistentry.surf->buffer_damage.extents.x2 - reslistentry.surf->buffer_damage.extents.x1 ) > 2 &&
					  ( reslistentry.surf->buffer_damage.extents.y2 - reslistentry.surf->buffer_damage.extents.y1 ) > 2;

	// If we have an override surface, make sure this commit is for the current surface
	// or if the commit is probably bogus.
	bool bOnlyCurrentSurface = w->bHasHadNonSRGBColorSpace || bPossiblyBogus || !bHasDamage || cv_surface_update_force_only_current_surface;

	bool for_current_surface = !w->override_surface() || w->current_surface() == reslistentry.surf;

	if ( !for_current_surface )
	{
		xwm_log.debugf( "Got commit not for current surface." );
	}

	if ( bOnlyCurrentSurface && !for_current_surface )
	{
		wlserver_lock();
		wlr_buffer_unlock( buf );
		wlserver_unlock();
		w->receivedDoneCommit = true;
		return;
	}

	bool already_exists = false;
	for ( const auto& existing_commit : w->commit_queue )
	{
		if (existing_commit->buf == buf)
			already_exists = true;
	}

	// `status: timer`: the focused game's commits by kind (the re-commit split is counted below).
	const bool bStatusGameWin = GetCurrentFocus() && w == GetCurrentFocus()->focusWindow;

	if ( already_exists && !reslistentry.feedback && reslistentry.presentation_feedbacks.empty() )
	{
		if ( bStatusGameWin )
			s_Status.ulGameCommitsDropped++;
		wlserver_lock();
		wlr_buffer_unlock( buf );
		wlserver_unlock();
		xwm_log.debugf( "got the same buffer committed twice, ignoring." );

		// If we have a duplicated commit + frame callback, ensure that is signalled.
		// This matches Mutter and Weston behavior, so it's plausible that some application relies on forward progress.
		// We're essentially discarding the commit here, so consider it complete right away.
		w->receivedDoneCommit = true;
		return;
	}

	gamescope::Rc<commit_t> newCommit = import_commit(
		w,
		reslistentry.surf,
		buf,
		reslistentry.async,
		std::move(reslistentry.feedback),
		std::move(reslistentry.presentation_feedbacks),
		reslistentry.present_id,
		reslistentry.desired_present_time,
		reslistentry.fifo );


	if ( newCommit == nullptr )
	{
		// Import failed to import, early exit.
		return;
	}

	int fence = -1;
	global_focus_t *pCurrentFocus = GetCurrentFocus();

	static bool bMangoappSocketDisable = env_to_bool( getenv( "GAMESCOPE_MANGOAPP_SOCKET_DISABLE" ));

	// Whether or not to nudge mango app when this commit is done.
	const bool mango_nudge = pCurrentFocus && ( ( w == pCurrentFocus->focusWindow && !w->isSteamStreamingClient ) ||
								( pCurrentFocus->focusWindow && pCurrentFocus->focusWindow->isSteamStreamingClient && w->isSteamStreamingClientVideo ) )
								&& !bMangoappSocketDisable;

	bool bValidPreemptiveScale = reslistentry.pAcquirePoint && pCurrentFocus && w == pCurrentFocus->focusWindow && cv_upscale_preemptive;
	// Frame generation / motion blur substitute layer 0 BEFORE the upscaler (FSR/NIS then run in
	// the present composite, on the generated frame), and its hook skips a layer
	// that arrives already upscaled -- so no pre-emptive upscale while it is on.
	// Left "valid" on purpose: the !bPreemptiveUpscale branch below then also
	// frees the temp upscale images.
	bool bPreemptiveUpscale = bValidPreemptiveScale && !fghost::Active() && newCommit->ShouldPreemptivelyUpscale();

	bool bKnownReady = false;

	std::pair<int32_t, bool> eventFd = gamescope::CAcquireTimelinePoint::k_InvalidEvent;

	if ( bPreemptiveUpscale )
	{
		FrameInfo_t upscaledFrameInfo{};
		upscaledFrameInfo.applyOutputColorMgmt = true;
		upscaledFrameInfo.outputEncodingEOTF = ( newCommit->colorspace() == GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR || newCommit->colorspace() == GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB )
			? EOTF_Gamma22
			: EOTF_PQ;

		float flOldGlobalScale = globalScaleRatio;
		float flOldZoomScale = zoomScaleRatio;
		float flOldOverscanScale = overscanScaleRatio;
		overscanScaleRatio = 1.0f;
		zoomScaleRatio = 1.0f;
		globalScaleRatio = 1.0f;
		paint_window_commit( newCommit, w, w, &upscaledFrameInfo, nullptr );
		const bool bFilterPassApplies = upscaledFrameInfo.layers.count() > 0 &&
			FilterPassApplies( upscaledFrameInfo.layers.get( 0 ).scale.x, upscaledFrameInfo.layers.get( 0 ).scale.y,
				upscaledFrameInfo.layers.get( 0 ).colorspace, upscaledFrameInfo.layers.get( 0 ).isYcbcr() );
		upscaledFrameInfo.useFSRLayer0 = g_upscaleFilter == GamescopeUpscaleFilter::FSR && bFilterPassApplies;
		upscaledFrameInfo.useNISLayer0 = g_upscaleFilter == GamescopeUpscaleFilter::NIS && bFilterPassApplies;
		globalScaleRatio = flOldGlobalScale;
		zoomScaleRatio = flOldZoomScale;
		overscanScaleRatio = flOldOverscanScale;

		TempUpscaleImage_t *pTempImage = GetTempUpscaleImage( g_nOutputWidth, g_nOutputHeight, g_output.uOutputFormat );
		if ( pTempImage )
		{
			const uint64_t ulNextReleasePoint = ++pTempImage->ulLastPoint;

			std::unique_ptr<CVulkanCmdBuffer> pCommandBuffer = g_device.commandBuffer();
			
			pCommandBuffer->AddDependency( reslistentry.pAcquirePoint->GetTimeline()->ToVkSemaphore(), reslistentry.pAcquirePoint->GetPoint() );
			pCommandBuffer->AddSignal( pTempImage->pReleaseTimeline->ToVkSemaphore(), ulNextReleasePoint );

			static std::optional<uint64_t> s_ulLastPreemptiveUpscaleSeqNo;

			if ( s_ulLastPreemptiveUpscaleSeqNo )
			{
				vulkan_wait( *s_ulLastPreemptiveUpscaleSeqNo, true );
			}

			std::optional<uint64_t> seqNo = vulkan_composite( &upscaledFrameInfo, nullptr, false, pTempImage->pTexture, false, std::move( pCommandBuffer ) );

			if ( cv_upscale_preemptive_debug_force_sync )
			{
				vulkan_wait( *seqNo, true );
			}

			s_ulLastPreemptiveUpscaleSeqNo = seqNo;

			newCommit->upscaledTexture = std::optional<UpscaledTexture_t>
			{
				std::in_place_t{},
				g_upscaleFilter,
				g_upscaleScaler,
				g_nOutputWidth,
				g_nOutputHeight,
				pTempImage->pTexture,
				upscaledFrameInfo.outputEncodingEOTF == EOTF_Gamma22 ? VK_COLOR_SPACE_SRGB_NONLINEAR_KHR : VK_COLOR_SPACE_HDR10_ST2084_EXT,
				g_upscaleFilterSharpness,
			};

			// Manifest a new acquire timeline point with this inline work.
			eventFd = gamescope::CAcquireTimelinePoint( pTempImage->pReleaseTimeline, ulNextReleasePoint ).CreateEventFd();

			//xwm_log.infof( "Pre-emptively upscaling!" );
		}
		else
		{
			bPreemptiveUpscale = false;
		}
	}
	
	if ( !bPreemptiveUpscale )
	{
		if ( bValidPreemptiveScale )
		{
			ClearUpscaleImages();
		}

		if ( reslistentry.pAcquirePoint )
		{
			eventFd = reslistentry.pAcquirePoint->CreateEventFd();
		}
	}

	if ( gamescope::IBackendFb *pBackendFb = newCommit->vulkanTex->GetBackendFb() )
	{
		// A parked duplicate (see ReleaseParkedReleasePoints()): the fb keeps the release point it owns. Neither
		// call below may run: SetReleasePoint() would destroy that one (signal it), SetBuffer() drops it too.
		if ( bKeepFbRelease )
			;
		else if ( reslistentry.pReleasePoint )
			pBackendFb->SetReleasePoint( reslistentry.pReleasePoint );
		else
			pBackendFb->SetBuffer( buf );
	}

	// The commit's own sync facts (commit.h): diagnostics and the duplicate check above.
	newCommit->ulReceivedNs = get_time_in_nanos();
	newCommit->bExplicitSync = reslistentry.pAcquirePoint != nullptr;
	newCommit->bRecommit = pRecommitOf != nullptr;
	if ( bStatusGameWin )
	{
		if ( newCommit->bRecommit )
			s_Status.ulGameCommitsRecommit++;
		else if ( already_exists )
			s_Status.ulGameCommitsSameBuf++;
		else
			s_Status.ulGameCommitsNew++;
	}
	if ( pRecommitOf )
	{
		newCommit->pReleaseTimeline = pRecommitTimeline;
		newCommit->ulReleasePoint = ulRecommitPoint;
	}
	else if ( reslistentry.pReleasePoint )
	{
		newCommit->pReleaseTimeline = reslistentry.pReleasePoint->GetTimeline();
		newCommit->ulReleasePoint = reslistentry.pReleasePoint->GetPoint();
	}

	if ( eventFd != gamescope::CAcquireTimelinePoint::k_InvalidEvent )
	{
		fence = eventFd.first;
		bKnownReady = eventFd.second;
	}
	else
	{
		struct wlr_dmabuf_attributes dmabuf = {0};
		if ( wlr_buffer_get_dmabuf( buf, &dmabuf ) )
		{
			fence = dup( dmabuf.fd[0] );
		}
		else
		{
			fence = newCommit->vulkanTex->memoryFence();
		}
	}

	newCommit->bReadyAtCommit = newCommit->bExplicitSync && bKnownReady;
	if ( bKnownReady && bStatusGameWin )
	{
		s_Status.ulReadyAtImport++;
		if ( s_bTickPass )
			s_Status.ulReadyInTickPass++;
		newCommit->ulReadyPass = s_ulLoopPass;
		newCommit->bReadyInTick = s_bTickPass;
	}

	gpuvis_trace_printf( "pushing wait for commit %lu win %lx", newCommit->commitID, w->type == steamcompmgr_win_type_t::XWAYLAND ? w->xwayland().id : 0 );
	{
		newCommit->SetFence( fence, mango_nudge, doneCommits );
		if ( bKnownReady )
			newCommit->Signal();
		else
			g_ImageWaiter.AddWaitable( newCommit.get() );
	}

	w->commit_queue.push_back( std::move(newCommit) );
}

// Frame generation's stale-frame guard (FrameGenHost.cpp StaleGuard()): what is known about the commit a new
// real frame came from, at the moment it is first taken. Render path = this thread.
bool FrameGen_CommitFacts( uint64_t ulCommitId, fghost::stale::CommitFacts *pOut )
{
	*pOut = fghost::stale::CommitFacts{};
	global_focus_t *pFocus = GetCurrentFocus();
	steamcompmgr_win_t *w = pFocus ? pFocus->focusWindow : nullptr;
	commit_t *pCommit = nullptr;
	if ( w )
	{
		for ( const auto &c : w->commit_queue )
		{
			if ( c->commitID == ulCommitId )
				pCommit = c.get();
		}
	}
	if ( !pCommit && g_HeldCommits[ HELD_COMMIT_BASE ] && g_HeldCommits[ HELD_COMMIT_BASE ]->commitID == ulCommitId )
		pCommit = g_HeldCommits[ HELD_COMMIT_BASE ].get();
	if ( !pCommit )
		return false;

	const uint64_t ulNow = get_time_in_nanos();
	auto Ms = []( uint64_t a, uint64_t b ) { return ( a && b && b >= a ) ? double( b - a ) * 1e-6 : -1.0; };
	pOut->bFound = true;
	pOut->bExplicitSync = pCommit->bExplicitSync;
	pOut->bReadyAtCommit = pCommit->bReadyAtCommit;
	pOut->bRecommit = pCommit->bRecommit;
	pOut->flReceivedToDoneMs = Ms( pCommit->ulReceivedNs, pCommit->present_time );
	pOut->flDoneToTakenMs = Ms( pCommit->present_time, pCommit->ulDoneNs );
	pOut->flTakenToProbeMs = Ms( pCommit->ulDoneNs, ulNow );
	if ( pCommit->vulkanTex )
	{
		pOut->uTexRefs = pCommit->vulkanTex->GetRefCount();
		if ( gamescope::IBackendFb *pFb = pCommit->vulkanTex->GetBackendFb() )
			pOut->uFbRefs = pFb->GetRefCount();
	}
	if ( pCommit->pReleaseTimeline && pCommit->ulReleasePoint )
	{
		uint32_t uHandle = pCommit->pReleaseTimeline->GetSyncobjHandle();
		uint64_t ulSignalled = 0;
		if ( uHandle && drmSyncobjQuery( g_device.drmRenderFd(), &uHandle, &ulSignalled, 1u ) == 0 )
			pOut->nReleased = fghost::stale::HandedBack( true, ulSignalled, pCommit->ulReleasePoint ) ? 1 : 0;
	}
	return true;
}

// Test of the duplicate release point fix (update_wayland_res()) where no client sends a commit without a new
// buffer: after every n-th explicit-sync commit, the commit such a client would produce is injected (the same
// buffer, new point objects with the SAME acquire and release values, as PrepareCommit() creates them).
gamescope::ConVar<int> cv_ritz_debug_recommit( "ritz_debug_recommit", 0,
	"Test: after every n-th commit with explicit sync, inject a commit without a new buffer, as a client's frame-callback-only commit arrives (0 = off)." );

static void DebugInjectRecommit( CommitDoneList_t *doneCommits, steamcompmgr_win_t *w, const ResListEntry_t &e )
{
	static uint64_t s_ulCommits = 0;
	const int nEvery = cv_ritz_debug_recommit;
	if ( nEvery <= 0 || !w || !e.buf || !e.pAcquirePoint || !e.pReleasePoint || ++s_ulCommits % uint64_t( nEvery ) != 0 )
		return;
	wlserver_lock();
	wlr_buffer_lock( e.buf );
	wlserver_unlock();
	ResListEntry_t dup{ e.surf, e.buf, e.async, e.fifo, e.feedback, {}, std::nullopt, 0,
		std::make_shared<gamescope::CAcquireTimelinePoint>( e.pAcquirePoint->GetTimeline(), e.pAcquirePoint->GetPoint() ),
		std::make_shared<gamescope::CReleaseTimelinePoint>( e.pReleasePoint->GetTimeline(), e.pReleasePoint->GetPoint() ) };
	update_wayland_res( doneCommits, w, dup );
}

void check_new_xwayland_res(xwayland_ctx_t *ctx)
{
	// When importing buffer, we'll potentially need to perform operations with
	// a wlserver lock (e.g. wlr_buffer_lock). We can't do this with a
	// wayland_commit_queue lock because that causes deadlocks.
	std::vector<ResListEntry_t>& tmp_queue = ctx->xwayland_server->retrieve_commits();

	for ( uint32_t i = 0; i < tmp_queue.size(); i++ )
	{
		steamcompmgr_win_t	*w = find_win( ctx, tmp_queue[ i ].surf );
		update_wayland_res( &ctx->doneCommits, w, tmp_queue[ i ]);
		DebugInjectRecommit( &ctx->doneCommits, w, tmp_queue[ i ] );
	}
}

void check_new_xdg_res()
{
	std::vector<ResListEntry_t> tmp_queue = wlserver_xdg_commit_queue();
	for ( uint32_t i = 0; i < tmp_queue.size(); i++ )
	{
		for ( const auto& xdg_win : g_steamcompmgr_xdg_wins )
		{
			if ( xdg_win->xdg().surface.main_surface == tmp_queue[ i ].surf )
			{
				update_wayland_res( &g_steamcompmgr_xdg_done_commits, xdg_win.get(), tmp_queue[ i ] );
				break;
			}
		}
	}
}


static void
handle_xfixes_selection_notify( xwayland_ctx_t *ctx, XFixesSelectionNotifyEvent *event )
{
	if (event->owner == ctx->ourWindow)
	{
		return;
	}

	XConvertSelection(ctx->dpy, event->selection, ctx->atoms.utf8StringAtom, event->selection, ctx->ourWindow, CurrentTime);
	XFlush(ctx->dpy);
}

void xwayland_ctx_t::Dispatch()
{
	xwayland_ctx_t *ctx = this;

	MouseCursor *cursor = ctx->cursor.get();
	bool bSetFocus = false;

	while (XPending(ctx->dpy))
	{
		XEvent ev;
		int ret = XNextEvent(ctx->dpy, &ev);
		if (ret != 0)
		{
			xwm_log.errorf("XNextEvent failed");
			break;
		}
		if (debugEvents)
		{
			gpuvis_trace_printf("event %d", ev.type);
			printf("event %d\n", ev.type);
		}
		switch (ev.type) {
			case CreateNotify:
				if (ev.xcreatewindow.parent == ctx->root)
					add_win(ctx, ev.xcreatewindow.window, 0, ev.xcreatewindow.serial);
				break;
			case ConfigureNotify:
				configure_win(ctx, &ev.xconfigure);
				break;
			case DestroyNotify:
			{
				steamcompmgr_win_t * w = find_win(ctx, ev.xdestroywindow.window);

				if (w && w->xwayland().id == ev.xdestroywindow.window)
					destroy_win(ctx, ev.xdestroywindow.window, true, true);
				break;
			}
			case MapNotify:
			{
				steamcompmgr_win_t * w = find_win(ctx, ev.xmap.window);

				if (w && w->xwayland().id == ev.xmap.window)
					map_win(ctx, ev.xmap.window, ev.xmap.serial);
				break;
			}
			case UnmapNotify:
			{
				steamcompmgr_win_t * w = find_win(ctx, ev.xunmap.window);

				if (w && w->xwayland().id == ev.xunmap.window)
					unmap_win(ctx, ev.xunmap.window, true);
				break;
			}
			case FocusOut:
			{
				steamcompmgr_win_t * w = find_win( ctx, ev.xfocus.window );

				// If focus escaped the current desired keyboard focus window, check where it went.
				// The desired window may be a preserved subwindow, so also match it directly.
				if ( w && ( ev.xfocus.window == ctx->currentKeyboardFocusWindow || w->xwayland().id == ctx->currentKeyboardFocusWindow ) )
				{
					Window newKeyboardFocus = None;
					int nRevertMode = 0;
					XGetInputFocus( ctx->dpy, &newKeyboardFocus, &nRevertMode );

					// Find window or its toplevel parent
					steamcompmgr_win_t *kbw = find_win( ctx, newKeyboardFocus );

					if ( kbw )
					{
						if ( kbw == find_win( ctx, ctx->currentKeyboardFocusWindow ) )
						{
							// focus stayed within the same toplevel, keep track of it
							ctx->currentKeyboardFocusWindow = newKeyboardFocus;
						}
						else
						{
							// focus went elsewhere, correct it
							bSetFocus = true;
						}
					}
					else if ( newKeyboardFocus == None )
					{
						// focus dropped to None, take it back
						bSetFocus = true;
					}
				}

				break;
			}
			case ReparentNotify:
				if (ev.xreparent.parent == ctx->root)
					add_win(ctx, ev.xreparent.window, 0, ev.xreparent.serial);
				else
				{
					steamcompmgr_win_t * w = find_win(ctx, ev.xreparent.window);

					if (w && w->xwayland().id == ev.xreparent.window)
					{
						destroy_win(ctx, ev.xreparent.window, false, true);
					}
					else
					{
						// If something got reparented _to_ a toplevel window,
						// go check for the fullscreen workaround again.
						w = find_win(ctx, ev.xreparent.parent);
						if (w)
						{
							get_size_hints(ctx, w);
							MakeFocusDirty();
						}
					}
				}
				break;
			case CirculateNotify:
				circulate_win(ctx, &ev.xcirculate);
				break;
			case MapRequest:
				map_request(ctx, &ev.xmaprequest);
				break;
			case ConfigureRequest:
				configure_request(ctx, &ev.xconfigurerequest);
				break;
			case CirculateRequest:
				circulate_request(ctx, &ev.xcirculaterequest);
				break;
			case Expose:
				break;
			case PropertyNotify:
				handle_property_notify(ctx, &ev.xproperty);
				break;
			case ClientMessage:
				handle_client_message(ctx, &ev.xclient);
				break;
			case LeaveNotify:
				break;
			case SelectionNotify:
				handle_selection_notify(ctx, &ev.xselection);
				break;
			case SelectionRequest:
				handle_selection_request(ctx, &ev.xselectionrequest);
				break;

			default:
				if (ev.type == ctx->damage_event + XDamageNotify)
				{
					damage_win(ctx, (XDamageNotifyEvent *) &ev);
				}
				else if (ev.type == ctx->xfixes_event + XFixesCursorNotify)
				{
					cursor->setDirty();
				}
				else if (ev.type == ctx->xfixes_event + XFixesSelectionNotify)
				{
					handle_xfixes_selection_notify(ctx, (XFixesSelectionNotifyEvent *) &ev);
				}
				break;
		}
		XFlush(ctx->dpy);
	}

	if ( bSetFocus )
	{
		// A subwindow reverts to its parent so it can't strand focus on None.
		bool bToplevel = find_win( ctx, ctx->currentKeyboardFocusWindow, false ) != nullptr;
		XSetInputFocus(ctx->dpy, ctx->currentKeyboardFocusWindow, bToplevel ? RevertToNone : RevertToParent, CurrentTime);
	}
}

struct rgba_t
{
	uint8_t r,g,b,a;
};

static bool
load_mouse_cursor( MouseCursor *cursor, const char *path, int hx, int hy )
{
	int w, h, channels;
	rgba_t *data = (rgba_t *) stbi_load(path, &w, &h, &channels, STBI_rgb_alpha);
	if (!data)
	{
		xwm_log.errorf("Failed to open/load cursor file");
		return false;
	}

	std::transform(data, data + w * h, data, [](rgba_t x) {
		if (x.a == 0)
			return rgba_t{};
		return rgba_t{
			uint8_t((x.b * x.a) / 255),
			uint8_t((x.g * x.a) / 255),
			uint8_t((x.r * x.a) / 255),
			x.a };
	});

	// Data is freed by XDestroyImage in setCursorImage.
	return cursor->setCursorImage((char *)data, w, h, hx, hy);
}

const char* g_customCursorPath = nullptr;
int g_customCursorHotspotX = 0;
int g_customCursorHotspotY = 0;

// The fallback cursor for an Xwayland ctx -- what's shown on the root window
// before (and whenever) no client window has defined its own cursor. A
// window that later calls XDefineCursor always wins over whatever this sets
// on the root, per X11 cursor inheritance -- so this never overrides a
// game's own cursor, only what's shown in its absence.
//
// bUseOwnCursor is the Cursor tab's "Use everywhere" toggle
// (CursorAppearance::bEverywhere, PanelCursor.cpp):
//   false (default, today's behaviour): in nested mode, a live snapshot of
//     the actual host desktop cursor (GetX11HostCursor(), re-fetched from
//     the outer X11 display each call); in embedded mode, or when there's no
//     host display to snapshot, X11's own left_ptr via libXcursor. Exactly
//     upstream's fallback -- gamescope never touches the game-side cursor
//     while this option is off.
//   true: gamescope's own pointer, rasterised from the same geometry (and
//     the same Cursor-tab scale/outline/colour fields) the settings overlay
//     draws with (Overlay/CursorArt.cpp), so the two look identical whether
//     the overlay is open or closed, grabbed or not, nested or embedded.
static void SetDefaultCursorImage( MouseCursor *cursor, bool bUseOwnCursor )
{
	if (g_customCursorPath)
	{
		if (!load_mouse_cursor(cursor, g_customCursorPath, g_customCursorHotspotX, g_customCursorHotspotY))
			xwm_log.errorf("Failed to load mouse cursor: %s", g_customCursorPath);
		return;
	}

	if ( !bUseOwnCursor )
	{
		if ( std::shared_ptr<gamescope::INestedHints::CursorInfo> pHostCursor = gamescope::GetX11HostCursor() )
		{
			cursor->setCursorImage(
				reinterpret_cast<char *>( pHostCursor->pPixels.data() ),
				pHostCursor->uWidth,
				pHostCursor->uHeight,
				pHostCursor->uXHotspot,
				pHostCursor->uYHotspot );
			return;
		}

		xwm_log.infof( "Embedded, no cursor set. Using left_ptr by default." );
		if ( !cursor->setCursorImageByName( "left_ptr" ) )
			xwm_log.errorf( "Failed to load mouse cursor: left_ptr" );
		return;
	}

	std::vector<uint32_t> vecPixels;
	int nWidth = 0, nHeight = 0, nHotX = 0, nHotY = 0;
	if ( gamescope::overlay::CursorArt_Rasterise( vecPixels, &nWidth, &nHeight, &nHotX, &nHotY ) )
	{
		// setCursorImage() hands the buffer to XCreateImage, whose error path
		// calls XDestroyImage and therefore free() on it -- so this has to be
		// malloc'd memory, not a std::vector's.
		const size_t uBytes = vecPixels.size() * sizeof( uint32_t );
		if ( void *pBits = malloc( uBytes ) )
		{
			memcpy( pBits, vecPixels.data(), uBytes );
			if ( cursor->setCursorImage( reinterpret_cast<char *>( pBits ), nWidth, nHeight, nHotX, nHotY ) )
				return;
			// setCursorImage() already freed pBits on its way out.
		}
	}

	// Last resort. Only reachable if the rasteriser or the X11 upload failed;
	// X11's own built-in arrow is not pretty but it is never blank, and a
	// blank pointer is the one outcome with no way back for the user.
	xwm_log.errorf( "Failed to build gamescope's own cursor; falling back to left_ptr" );
	if ( !cursor->setCursorImageByName( "left_ptr" ) )
		xwm_log.errorf( "Failed to load mouse cursor: left_ptr" );
}

// SetDefaultCursorImage() above is only ever called from the steamcompmgr
// thread (init_xwayland_ctx(), always called from there, and
// ProcessPendingCursorFallbackPolicy() below) -- it touches a MouseCursor's
// X11 Cursor resource, and every other write to that state (its Vulkan
// texture, its plain non-atomic m_dirty/m_imageEmpty bookkeeping) already
// only ever happens on that thread. steamcompmgr_notify_cursor_appearance_changed()
// (steamcompmgr.hpp) is the ONLY entry point this option's live-toggle path
// reaches, and it can run on a different thread -- PanelCursor.cpp's Switch
// and Composite setters run on the steamcompmgr thread when moved with the
// mouse, but the exact same setters are also reachable through
// `overlay_e2_set`, which runs on the CONSOLE thread. Calling
// SetDefaultCursorImage() directly from there would be a genuine cross-
// thread data race on MouseCursor's plain fields, not merely a style
// concern -- see superdoc/features/cursor-pipeline.md's account of the
// first draft of this feature, which made exactly that mistake with
// g_bForceRelativeMouse. So the notify function only flips this flag; the
// actual work happens once per frame from the steamcompmgr loop itself,
// mirroring steamcompmgr_set_force_relative_mouse()'s own cross-thread
// handoff (via ApplyDefaultCursorPolicy()/MakeFocusDirty()'s shape).
static std::atomic<bool> g_bCursorFallbackPolicyDirty{ false };

static void ApplyDefaultCursorPolicy()
{
	g_bCursorFallbackPolicyDirty.store( true, std::memory_order_release );
}

void steamcompmgr_notify_cursor_appearance_changed()
{
	ApplyDefaultCursorPolicy();
}

// Called once per frame from the steamcompmgr thread's own loop (see below).
// Cheap no-op check when nothing changed since the last frame.
static void ProcessPendingCursorFallbackPolicy()
{
	// The outline colour this option's rasterised cursor uses can be set to
	// follow the live accent hue (PanelCursor.cpp's default), which changes
	// from a slider in a completely different area (PanelConfig.cpp) that
	// has no reason to know this option exists and so never calls the
	// notify function above. Polling the resolved appearance once per frame
	// -- cheap: GetCursorAppearance() is a load-once, cached accessor, see
	// its own header comment -- catches that drift the same way the dirty
	// flag catches an explicit setting change, so the two are ORed together
	// below rather than one replacing the other.
	const gamescope::CursorAppearance appearance = gamescope::GetCursorAppearance();
	static gamescope::CursorAppearance s_LastAppearance{};
	static bool s_bHaveLastAppearance = false;
	const bool bAppearanceChanged = !s_bHaveLastAppearance ||
		appearance.bEverywhere != s_LastAppearance.bEverywhere ||
		appearance.flScale != s_LastAppearance.flScale ||
		appearance.flOutlineWidth != s_LastAppearance.flOutlineWidth ||
		appearance.uOutlineRgb != s_LastAppearance.uOutlineRgb ||
		appearance.uInlayRgb != s_LastAppearance.uInlayRgb;

	if ( !g_bCursorFallbackPolicyDirty.exchange( false, std::memory_order_acq_rel ) &&
	     !bAppearanceChanged )
		return;

	s_LastAppearance = appearance;
	s_bHaveLastAppearance = true;

	gamescope_xwayland_server_t *server = NULL;
	for ( size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++ )
	{
		if ( server->ctx && server->ctx->cursor )
			SetDefaultCursorImage( server->ctx->cursor.get(), appearance.bEverywhere );
	}
}

xwayland_ctx_t g_ctx;

static bool setup_error_handlers = false;

void init_xwayland_ctx(uint32_t serverId, gamescope_xwayland_server_t *xwayland_server)
{
	assert(!xwayland_server->ctx);
	xwayland_server->ctx = std::make_unique<xwayland_ctx_t>();
	xwayland_ctx_t *ctx = xwayland_server->ctx.get();

	int	composite_major, composite_minor;
	int	xres_major, xres_minor;

	ctx->xwayland_server = xwayland_server;
	ctx->dpy = xwayland_server->get_xdisplay();
	if (!ctx->dpy)
	{
		xwm_log.errorf("Can't open display");
		exit(1);
	}

	if (!setup_error_handlers)
	{
		XSetErrorHandler(error);
		XSetIOErrorHandler(handle_io_error);
		setup_error_handlers = true;
	}

	if (synchronize)
		XSynchronize(ctx->dpy, 1);

	ctx->scr = DefaultScreen(ctx->dpy);
	ctx->root = RootWindow(ctx->dpy, ctx->scr);

	if (!XRenderQueryExtension(ctx->dpy, &ctx->render_event, &ctx->render_error))
	{
		xwm_log.errorf("No render extension");
		exit(1);
	}
	if (!XQueryExtension(ctx->dpy, COMPOSITE_NAME, &ctx->composite_opcode,
		&ctx->composite_event, &ctx->composite_error))
	{
		xwm_log.errorf("No composite extension");
		exit(1);
	}
	XCompositeQueryVersion(ctx->dpy, &composite_major, &composite_minor);

	if (!XDamageQueryExtension(ctx->dpy, &ctx->damage_event, &ctx->damage_error))
	{
		xwm_log.errorf("No damage extension");
		exit(1);
	}
	if (!XFixesQueryExtension(ctx->dpy, &ctx->xfixes_event, &ctx->xfixes_error))
	{
		xwm_log.errorf("No XFixes extension");
		exit(1);
	}
	if (!XShapeQueryExtension(ctx->dpy, &ctx->xshape_event, &ctx->xshape_error))
	{
		xwm_log.errorf("No XShape extension");
		exit(1);
	}
	if (!XFixesQueryExtension(ctx->dpy, &ctx->xfixes_event, &ctx->xfixes_error))
	{
		xwm_log.errorf("No XFixes extension");
		exit(1);
	}
	if (!XResQueryVersion(ctx->dpy, &xres_major, &xres_minor))
	{
		xwm_log.errorf("No XRes extension");
		exit(1);
	}
	if (xres_major != 1 || xres_minor < 2)
	{
		xwm_log.errorf("Unsupported XRes version: have %d.%d, want 1.2", xres_major, xres_minor);
		exit(1);
	}
    if (!XQueryExtension(ctx->dpy,
                        "XInputExtension",
                        &ctx->xinput_opcode,
                        &ctx->xinput_event,
                        &ctx->xinput_error))
	{
		xwm_log.errorf("No XInput extension");
		exit(1);
	}
	int xi_major = 2;
	int xi_minor = 0;
	XIQueryVersion(ctx->dpy, &xi_major, &xi_minor);

	if (!register_cm(ctx))
	{
		exit(1);
	}

	register_systray(ctx);

	/* get atoms */
	ctx->atoms.steamAtom = XInternAtom(ctx->dpy, STEAM_PROP, false);
	ctx->atoms.steamInputFocusAtom = XInternAtom(ctx->dpy, "STEAM_INPUT_FOCUS", false);
	ctx->atoms.steamTouchClickModeAtom = XInternAtom(ctx->dpy, "STEAM_TOUCH_CLICK_MODE", false);
	ctx->atoms.gameAtom = XInternAtom(ctx->dpy, GAME_PROP, false);
	ctx->atoms.overlayAtom = XInternAtom(ctx->dpy, OVERLAY_PROP, false);
	ctx->atoms.externalOverlayAtom = XInternAtom(ctx->dpy, EXTERNAL_OVERLAY_PROP, false);
	ctx->atoms.opacityAtom = XInternAtom(ctx->dpy, OPACITY_PROP, false);
	ctx->atoms.gamesRunningAtom = XInternAtom(ctx->dpy, GAMES_RUNNING_PROP, false);
	ctx->atoms.screenScaleAtom = XInternAtom(ctx->dpy, SCREEN_SCALE_PROP, false);
	ctx->atoms.screenZoomAtom = XInternAtom(ctx->dpy, SCREEN_MAGNIFICATION_PROP, false);
	ctx->atoms.winTypeAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE", false);
	ctx->atoms.winDesktopAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", false);
	ctx->atoms.winDockAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_DOCK", false);
	ctx->atoms.winToolbarAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_TOOLBAR", false);
	ctx->atoms.winMenuAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_MENU", false);
	ctx->atoms.winUtilAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_UTILITY", false);
	ctx->atoms.winSplashAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_SPLASH", false);
	ctx->atoms.winDialogAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_DIALOG", false);
	ctx->atoms.winNormalAtom = XInternAtom(ctx->dpy, "_NET_WM_WINDOW_TYPE_NORMAL", false);
	ctx->atoms.sizeHintsAtom = XInternAtom(ctx->dpy, "WM_NORMAL_HINTS", false);
	ctx->atoms.netWMStateFullscreenAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE_FULLSCREEN", false);
	ctx->atoms.netActiveWindowAtom = XInternAtom(ctx->dpy, "_NET_ACTIVE_WINDOW", false);
	ctx->atoms.netWMStateAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE", false);
	ctx->atoms.WMTransientForAtom = XInternAtom(ctx->dpy, "WM_TRANSIENT_FOR", false);
	ctx->atoms.netWMStateHiddenAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE_HIDDEN", false);
	ctx->atoms.netWMStateFocusedAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE_FOCUSED", false);
	ctx->atoms.netWMStateSkipTaskbarAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE_SKIP_TASKBAR", false);
	ctx->atoms.netWMStateSkipPagerAtom = XInternAtom(ctx->dpy, "_NET_WM_STATE_SKIP_PAGER", false);
	ctx->atoms.WLSurfaceIDAtom = XInternAtom(ctx->dpy, "WL_SURFACE_ID", false);
	ctx->atoms.WMStateAtom = XInternAtom(ctx->dpy, "WM_STATE", false);
	ctx->atoms.utf8StringAtom = XInternAtom(ctx->dpy, "UTF8_STRING", false);
	ctx->atoms.netWMNameAtom = XInternAtom(ctx->dpy, "_NET_WM_NAME", false);
	ctx->atoms.netWMIcon = XInternAtom(ctx->dpy, "_NET_WM_ICON", false);
	ctx->atoms.netSystemTrayOpcodeAtom = XInternAtom(ctx->dpy, "_NET_SYSTEM_TRAY_OPCODE", false);
	ctx->atoms.steamStreamingClientAtom = XInternAtom(ctx->dpy, "STEAM_STREAMING_CLIENT", false);
	ctx->atoms.steamStreamingClientVideoAtom = XInternAtom(ctx->dpy, "STEAM_STREAMING_CLIENT_VIDEO", false);
	ctx->atoms.steamGamescopeVROverlayTarget = XInternAtom(ctx->dpy, "STEAM_GAMESCOPE_VROVERLAY_TARGET", false);
	ctx->atoms.gamescopePid = XInternAtom(ctx->dpy, "GAMESCOPE_PID", false);
	ctx->atoms.gamescopeVROverlayForwarding = XInternAtom(ctx->dpy, "GAMESCOPE_VROVERLAY_FORWARDING", false);
	ctx->atoms.gamescopeFocusableAppsAtom = XInternAtom(ctx->dpy, "GAMESCOPE_FOCUSABLE_APPS", false);
	ctx->atoms.gamescopeFocusableWindowsAtom = XInternAtom(ctx->dpy, "GAMESCOPE_FOCUSABLE_WINDOWS", false);
	ctx->atoms.gamescopeFocusedAppAtom = XInternAtom( ctx->dpy, "GAMESCOPE_FOCUSED_APP", false );
	ctx->atoms.gamescopeFocusedAppGfxAtom = XInternAtom( ctx->dpy, "GAMESCOPE_FOCUSED_APP_GFX", false );
	ctx->atoms.gamescopeFocusedWindowAtom = XInternAtom( ctx->dpy, "GAMESCOPE_FOCUSED_WINDOW", false );
	ctx->atoms.gamescopeCtrlAppIDAtom = XInternAtom(ctx->dpy, "GAMESCOPECTRL_BASELAYER_APPID", false);
	ctx->atoms.gamescopeCtrlWindowAtom = XInternAtom(ctx->dpy, "GAMESCOPECTRL_BASELAYER_WINDOW", false);
	ctx->atoms.WMChangeStateAtom = XInternAtom(ctx->dpy, "WM_CHANGE_STATE", false);
	ctx->atoms.gamescopeInputCounterAtom = XInternAtom(ctx->dpy, "GAMESCOPE_INPUT_COUNTER", false);
	ctx->atoms.gamescopeScreenShotAtom = XInternAtom( ctx->dpy, "GAMESCOPECTRL_REQUEST_SCREENSHOT", false );
	ctx->atoms.gamescopeDebugScreenShotAtom = XInternAtom( ctx->dpy, "GAMESCOPECTRL_DEBUG_REQUEST_SCREENSHOT", false );

	ctx->atoms.gamescopeFocusDisplay = XInternAtom(ctx->dpy, "GAMESCOPE_FOCUS_DISPLAY", false);
	ctx->atoms.gamescopeMouseFocusDisplay = XInternAtom(ctx->dpy, "GAMESCOPE_MOUSE_FOCUS_DISPLAY", false);
	ctx->atoms.gamescopeKeyboardFocusDisplay = XInternAtom( ctx->dpy, "GAMESCOPE_KEYBOARD_FOCUS_DISPLAY", false );

	// In nanoseconds...
	ctx->atoms.gamescopeTuneableVBlankRedZone = XInternAtom( ctx->dpy, "GAMESCOPE_TUNEABLE_VBLANK_REDZONE", false );
	ctx->atoms.gamescopeTuneableRateOfDecay = XInternAtom( ctx->dpy, "GAMESCOPE_TUNEABLE_VBLANK_RATE_OF_DECAY_PERCENTAGE", false );

	ctx->atoms.gamescopeScalingFilter = XInternAtom( ctx->dpy, "GAMESCOPE_SCALING_FILTER", false );
	ctx->atoms.gamescopeFSRSharpness = XInternAtom( ctx->dpy, "GAMESCOPE_FSR_SHARPNESS", false );
	ctx->atoms.gamescopeSharpness = XInternAtom( ctx->dpy, "GAMESCOPE_SHARPNESS", false );

	ctx->atoms.gamescopeXWaylandModeControl = XInternAtom( ctx->dpy, "GAMESCOPE_XWAYLAND_MODE_CONTROL", false );
	ctx->atoms.gamescopeFPSLimit = XInternAtom( ctx->dpy, "GAMESCOPE_FPS_LIMIT", false );
	ctx->atoms.gamescopeDynamicRefresh[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_DYNAMIC_REFRESH", false );
	ctx->atoms.gamescopeDynamicRefresh[gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_DYNAMIC_REFRESH_EXTERNAL", false );
	ctx->atoms.gamescopeLowLatency = XInternAtom( ctx->dpy, "GAMESCOPE_LOW_LATENCY", false );

	ctx->atoms.gamescopeFSRFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_FSR_FEEDBACK", false );

	ctx->atoms.gamescopeBlurMode = XInternAtom( ctx->dpy, "GAMESCOPE_BLUR_MODE", false );
	ctx->atoms.gamescopeBlurRadius = XInternAtom( ctx->dpy, "GAMESCOPE_BLUR_RADIUS", false );
	ctx->atoms.gamescopeBlurFadeDuration = XInternAtom( ctx->dpy, "GAMESCOPE_BLUR_FADE_DURATION", false );

	ctx->atoms.gamescopeCompositeForce = XInternAtom( ctx->dpy, "GAMESCOPE_COMPOSITE_FORCE", false );
	ctx->atoms.gamescopeCompositeDebug = XInternAtom( ctx->dpy, "GAMESCOPE_COMPOSITE_DEBUG", false );

	ctx->atoms.gamescopeAllowTearing = XInternAtom( ctx->dpy, "GAMESCOPE_ALLOW_TEARING", false );

	ctx->atoms.gamescopeDisplayForceInternal = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_FORCE_INTERNAL", false );
	ctx->atoms.gamescopeDisplayModeNudge = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_MODE_NUDGE", false );

	ctx->atoms.gamescopeDisplayIsExternal = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_IS_EXTERNAL", false );
	ctx->atoms.gamescopeDisplayModeListExternal = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_MODE_LIST_EXTERNAL", false );

	ctx->atoms.gamescopeCursorVisibleFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_CURSOR_VISIBLE_FEEDBACK", false );

	ctx->atoms.gamescopeSteamMaxHeight = XInternAtom( ctx->dpy, "GAMESCOPE_STEAM_MAX_HEIGHT", false );
	ctx->atoms.gamescopeVRREnabled = XInternAtom( ctx->dpy, "GAMESCOPE_VRR_ENABLED", false );
	ctx->atoms.gamescopeVRRCapable = XInternAtom( ctx->dpy, "GAMESCOPE_VRR_CAPABLE", false );
	ctx->atoms.gamescopeVRRInUse = XInternAtom( ctx->dpy, "GAMESCOPE_VRR_FEEDBACK", false );

	ctx->atoms.gamescopeNewScalingFilter = XInternAtom( ctx->dpy, "GAMESCOPE_NEW_SCALING_FILTER", false );
	ctx->atoms.gamescopeNewScalingScaler = XInternAtom( ctx->dpy, "GAMESCOPE_NEW_SCALING_SCALER", false );

	ctx->atoms.gamescopeDisplayEdidPath = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_EDID_PATH", false );
	ctx->atoms.gamescopeXwaylandServerId = XInternAtom( ctx->dpy, "GAMESCOPE_XWAYLAND_SERVER_ID", false );

	ctx->atoms.gamescopeDisplaySupportsHDR = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_SUPPORTS_HDR", false );
	ctx->atoms.gamescopeDisplayHDREnabled = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_HDR_ENABLED", false );
	ctx->atoms.gamescopeDebugForceHDR10Output = XInternAtom( ctx->dpy, "GAMESCOPE_DEBUG_FORCE_HDR10_PQ_OUTPUT", false );
	ctx->atoms.gamescopeDebugForceHDRSupport = XInternAtom( ctx->dpy, "GAMESCOPE_DEBUG_FORCE_HDR_SUPPORT", false );
	ctx->atoms.gamescopeDebugHDRHeatmap = XInternAtom( ctx->dpy, "GAMESCOPE_DEBUG_HDR_HEATMAP", false );
	ctx->atoms.gamescopeHDROutputFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_OUTPUT_FEEDBACK", false );
	ctx->atoms.gamescopeSDROnHDRContentBrightness = XInternAtom( ctx->dpy, "GAMESCOPE_SDR_ON_HDR_CONTENT_BRIGHTNESS", false );
	ctx->atoms.gamescopeHDRInputGain = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_INPUT_GAIN", false );
	ctx->atoms.gamescopeSDRInputGain = XInternAtom( ctx->dpy, "GAMESCOPE_SDR_INPUT_GAIN", false );
	ctx->atoms.gamescopeHDRItmEnable = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_ITM_ENABLE", false );
	ctx->atoms.gamescopeHDRItmSDRNits = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_ITM_SDR_NITS", false );
	ctx->atoms.gamescopeHDRItmTargetNits = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_ITM_TARGET_NITS", false );
	ctx->atoms.gamescopeColorLookPQ = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_LOOK_PQ", false );
	ctx->atoms.gamescopeColorLookG22 = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_LOOK_G22", false );
	ctx->atoms.gamescopeColorOutputVirtualWhite = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_VIRTUAL_WHITE", false );
	ctx->atoms.gamescopeHDRTonemapDisplayMetadata = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_TONEMAP_DISPLAY_METADATA", false );
	ctx->atoms.gamescopeHDRTonemapSourceMetadata = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_TONEMAP_SOURCE_METADATA", false );
	ctx->atoms.gamescopeHDRTonemapOperator = XInternAtom( ctx->dpy, "GAMESCOPE_HDR_TONEMAP_OPERATOR", false );

	ctx->atoms.gamescopeForceWindowsFullscreen = XInternAtom( ctx->dpy, "GAMESCOPE_FORCE_WINDOWS_FULLSCREEN", false );

	ctx->atoms.gamescopeColorLut3DOverride = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_3DLUT_OVERRIDE", false );
	ctx->atoms.gamescopeColorShaperLutOverride = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_SHAPERLUT_OVERRIDE", false );
	ctx->atoms.gamescopeColorSDRGamutWideness = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_SDR_GAMUT_WIDENESS", false );
	ctx->atoms.gamescopeColorNightMode = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_NIGHT_MODE", false );
	ctx->atoms.gamescopeColorManagementDisable = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MANAGEMENT_DISABLE", false );
	ctx->atoms.gamescopeColorAppWantsHDRFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_APP_WANTS_HDR_FEEDBACK", false );
	ctx->atoms.gamescopeColorAppHDRMetadataFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_APP_HDR_METADATA_FEEDBACK", false );
	ctx->atoms.gamescopeColorSliderInUse = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MANAGEMENT_CHANGING_HINT", false );
	ctx->atoms.gamescopeColorChromaticAdaptationMode = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_CHROMATIC_ADAPTATION_MODE", false );
	ctx->atoms.gamescopeColorMuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_CORRECTION_IMAGE", false );
	ctx->atoms.gamescopeColorMuraCorrectionImage[gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_CORRECTION_IMAGE_EXTERNAL", false );
	ctx->atoms.gamescopeColorMuraScale[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_SCALE", false );
	ctx->atoms.gamescopeColorMuraScale[gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_SCALE_EXTERNAL", false );
	ctx->atoms.gamescopeColorMuraCorrectionDisabled[gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_CORRECTION_DISABLED", false );
	ctx->atoms.gamescopeColorMuraCorrectionDisabled[gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL] = XInternAtom( ctx->dpy, "GAMESCOPE_COLOR_MURA_CORRECTION_DISABLED_EXTERNAL", false );

	ctx->atoms.gamescopeCreateXWaylandServer = XInternAtom( ctx->dpy, "GAMESCOPE_CREATE_XWAYLAND_SERVER", false );
	ctx->atoms.gamescopeCreateXWaylandServerFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_CREATE_XWAYLAND_SERVER_FEEDBACK", false );
	ctx->atoms.gamescopeDestroyXWaylandServer = XInternAtom( ctx->dpy, "GAMESCOPE_DESTROY_XWAYLAND_SERVER", false );

	ctx->atoms.gamescopeReshadeEffect = XInternAtom( ctx->dpy, "GAMESCOPE_RESHADE_EFFECT", false );
	ctx->atoms.gamescopeReshadeTechniqueIdx = XInternAtom( ctx->dpy, "GAMESCOPE_RESHADE_TECHNIQUE_IDX", false );

	ctx->atoms.gamescopeDisplayRefreshRateFeedback = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_REFRESH_RATE_FEEDBACK", false );
	ctx->atoms.gamescopeDisplayDynamicRefreshBasedOnGamePresence = XInternAtom( ctx->dpy, "GAMESCOPE_DISPLAY_DYNAMIC_REFRESH_BASED_ON_GAME_PRESENCE", false );

	ctx->atoms.gamescopeMainSteamVROverlay = XInternAtom( ctx->dpy, "GAMESCOPE_MAIN_STEAMVR_OVERLAY", false );
	ctx->atoms.steamosTouchPointerEmulation = XInternAtom( ctx->dpy, "_STEAMOS_TOUCH_POINTER_EMULATION", false );

	ctx->atoms.wineHwndStyle = XInternAtom( ctx->dpy, "_WINE_HWND_STYLE", false );
	ctx->atoms.wineHwndStyleEx = XInternAtom( ctx->dpy, "_WINE_HWND_EXSTYLE", false );

	ctx->atoms.clipboard = XInternAtom(ctx->dpy, "CLIPBOARD", false);
	ctx->atoms.primarySelection = XInternAtom(ctx->dpy, "PRIMARY", false);
	ctx->atoms.targets = XInternAtom(ctx->dpy, "TARGETS", false);

	ctx->atoms.wm_protocols = XInternAtom(ctx->dpy, "WM_PROTOCOLS", false);
	ctx->atoms.wm_delete_window = XInternAtom(ctx->dpy, "WM_DELETE_WINDOW", false);

	ctx->root_width = DisplayWidth(ctx->dpy, ctx->scr);
	ctx->root_height = DisplayHeight(ctx->dpy, ctx->scr);

	ctx->allDamage = None;
	ctx->clipChanged = true;

	XChangeProperty(ctx->dpy, ctx->root, ctx->atoms.gamescopeXwaylandServerId, XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&serverId, 1 );

	uint32_t unPid = getpid();
	XChangeProperty(ctx->dpy, ctx->root, ctx->atoms.gamescopePid, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&unPid, 1 );

	uint32_t unVROverlayForwardingSupported = GetBackend()->SupportsVROverlayForwarding() ? 2 : 0;
	XChangeProperty(ctx->dpy, ctx->root, ctx->atoms.gamescopeVROverlayForwarding, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&unVROverlayForwardingSupported, 1 );

	XGrabServer(ctx->dpy);

	XCompositeRedirectSubwindows(ctx->dpy, ctx->root, CompositeRedirectManual);

	Window			root_return, parent_return;
	Window			*children;
	unsigned int	nchildren;

	XSelectInput(ctx->dpy, ctx->root,
				  SubstructureNotifyMask|
				  ExposureMask|
				  StructureNotifyMask|
				  SubstructureRedirectMask|
				  FocusChangeMask|
				  PointerMotionMask|
				  LeaveWindowMask|
				  PropertyChangeMask);
	XShapeSelectInput(ctx->dpy, ctx->root, ShapeNotifyMask);
	XFixesSelectCursorInput(ctx->dpy, ctx->root, XFixesDisplayCursorNotifyMask);
	XFixesSelectSelectionInput(ctx->dpy, ctx->root, ctx->atoms.clipboard, XFixesSetSelectionOwnerNotifyMask);
	XFixesSelectSelectionInput(ctx->dpy, ctx->root, ctx->atoms.primarySelection, XFixesSetSelectionOwnerNotifyMask);
	XQueryTree(ctx->dpy, ctx->root, &root_return, &parent_return, &children, &nchildren);
	for (uint32_t i = 0; i < nchildren; i++)
		add_win(ctx, children[i], i ? children[i-1] : None, 0);
	XFree(children);

	XUngrabServer(ctx->dpy);

	XF86VidModeLockModeSwitch(ctx->dpy, ctx->scr, true);

	ctx->cursor = std::make_unique<MouseCursor>(ctx);
	SetDefaultCursorImage( ctx->cursor.get(), gamescope::GetCursorAppearance().bEverywhere );

	ctx->cursor->undirty();

	XFlush(ctx->dpy);
}

void update_vrr_atoms(xwayland_ctx_t *root_ctx, bool force, bool* needs_flush = nullptr)
{
	bool capable = GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->SupportsVRR();
	if ( capable != g_bVRRCapable_CachedValue || force )
	{
		uint32_t capable_value = capable ? 1 : 0;
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeVRRCapable, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&capable_value, 1 );
		g_bVRRCapable_CachedValue = capable;
		if (needs_flush)
			*needs_flush = true;
	}

	bool HDR = GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->SupportsHDR();
	if ( HDR != g_bSupportsHDR_CachedValue || force )
	{
		uint32_t hdr_value = HDR ? 1 : 0;
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplaySupportsHDR, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&hdr_value, 1 );
		g_bSupportsHDR_CachedValue = HDR;
		if (needs_flush)
			*needs_flush = true;
	}

	bool in_use = GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive();
	if ( in_use != g_bVRRInUse_CachedValue || force )
	{
		uint32_t in_use_value = in_use ? 1 : 0;
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeVRRInUse, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&in_use_value, 1 );
		g_bVRRInUse_CachedValue = in_use;
		if (needs_flush)
			*needs_flush = true;
	}

	if ( g_nOutputRefresh != g_nCurrentRefreshRate_CachedValue || force )
	{
		int32_t nRefresh = gamescope::ConvertmHzToHz( g_nOutputRefresh );
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplayRefreshRateFeedback, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&nRefresh, 1 );
		g_nCurrentRefreshRate_CachedValue = g_nOutputRefresh;
		if (needs_flush)
			*needs_flush = true;
	}

	// Don't update this in-sync with DRM vrr usage.
	// Keep this as a preference, starting with off.
	if ( force )
	{
        bool wants_vrr = cv_adaptive_sync;
		uint32_t enabled_value = wants_vrr ? 1 : 0;
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeVRREnabled, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&enabled_value, 1 );
		if (needs_flush)
			*needs_flush = true;
	}
}

void update_mode_atoms(xwayland_ctx_t *root_ctx, bool* needs_flush = nullptr)
{
	if (needs_flush)
		*needs_flush = true;

	if ( GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->GetScreenType() == gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL )
	{
		XDeleteProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplayModeListExternal);

		uint32_t zero = 0;
		XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplayIsExternal, XA_CARDINAL, 32, PropModeReplace,
			(unsigned char *)&zero, 1 );
		return;
	}

	if ( !GetBackend()->GetCurrentConnector() )
		return;

	auto connectorModes = GetBackend()->GetCurrentConnector()->GetModes();

	char modes[4096] = "";
	int remaining_size = sizeof(modes) - 1;
	int len = 0;
	for (int i = 0; remaining_size > 0 && i < (int)connectorModes.size(); i++)
	{
		const auto& mode = connectorModes[i];
		int mode_len = snprintf(&modes[len], remaining_size, "%s%dx%d@%d",
			i == 0 ? "" : " ",
			int(mode.uWidth), int(mode.uHeight), int(mode.uRefresh));
		len += mode_len;
		remaining_size -= mode_len;
	}
	XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplayModeListExternal, XA_STRING, 8, PropModeReplace,
		(unsigned char *)modes, strlen(modes) + 1 );
	
	uint32_t one = 1;
	XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeDisplayIsExternal, XA_CARDINAL, 32, PropModeReplace,
		(unsigned char *)&one, 1 );
}

extern int g_nPreferredOutputWidth;
extern int g_nPreferredOutputHeight;

static bool g_bWasFSRActive = false;

bool g_bAppWantsHDRCached = false;

void steamcompmgr_check_xdg(bool vblank, uint64_t vblank_idx)
{
	if (wlserver_xdg_dirty())
	{
		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pFocus = &iter.second;
			if (pFocus->focusWindow && pFocus->focusWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->focusWindow = nullptr;
			if (pFocus->inputFocusWindow && pFocus->inputFocusWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->inputFocusWindow = nullptr;
			if (pFocus->overlayWindow && pFocus->overlayWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->overlayWindow = nullptr;
			if (pFocus->notificationWindow && pFocus->notificationWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->notificationWindow = nullptr;
			if (pFocus->overrideWindow && pFocus->overrideWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->overrideWindow = nullptr;
			if (pFocus->overrideUnderlayWindow && pFocus->overrideUnderlayWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->overrideUnderlayWindow = nullptr;
			if (pFocus->fadeWindow && pFocus->fadeWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->fadeWindow = nullptr;
			if (pFocus->keyboardFocusWindow && pFocus->keyboardFocusWindow->type == steamcompmgr_win_type_t::XDG)
				pFocus->keyboardFocusWindow = nullptr;
		}
		g_steamcompmgr_xdg_wins = wlserver_get_xdg_shell_windows();
		MakeFocusDirty();
	}

	// Before the handling, or after everything with Low-latency output off: see the
	// Xwayland import in the main loop.
	const bool bImportFirst = cv_ritz_low_latency_output;
	if ( bImportFirst )
		check_new_xdg_res();
	handle_done_commits_xdg( vblank, vblank_idx );

	// When we have observed both a complete commit and a VBlank, we should request a new frame.
	if (vblank)
	{
		for ( const auto& xdg_win : g_steamcompmgr_xdg_wins )
		{
			steamcompmgr_flush_frame_done(xdg_win.get());
		}

		wlserver_lock();
		handle_presented_xdg();
		wlserver_unlock();
	}

	if ( !bImportFirst )
		check_new_xdg_res();
}

void update_edid_prop()
{
	const char *filename = gamescope::GetPatchedEdidPath();
	if (!filename)
		return;

	gamescope_xwayland_server_t *server = NULL;
	for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
	{
		XTextProperty text_property =
		{
			.value = (unsigned char *)filename,
			.encoding = server->ctx->atoms.utf8StringAtom,
			.format = 8,
			.nitems = strlen(filename),
		};

		XSetTextProperty( server->ctx->dpy, server->ctx->root, &text_property, server->ctx->atoms.gamescopeDisplayEdidPath );
	}
}

extern bool g_bLaunchMangoapp;

extern void ShutdownGamescope();

gamescope::ConVar<bool> cv_shutdown_on_primary_child_death( "shutdown_on_primary_child_death", true, "Should gamescope shutdown when the primary application launched in it was shut down?" );
static LogScope s_LaunchLogScope( "launch" );

static std::vector<uint32_t> s_uRelativeMouseFilteredAppids;
static gamescope::ConVar<std::string> cv_mouse_relative_filter_appids( "mouse_relative_filter_appids",
"8400" /* Geometry Wars: Retro Evolved */,
"Comma separated appids to filter out using relative mouse mode for.",
[]( gamescope::ConVar<std::string> &cvar )
{
	std::vector<std::string_view> sFilterAppids = gamescope::Split( cvar, "," );
	std::vector<uint32_t> uFilterAppids;
	uFilterAppids.reserve( sFilterAppids.size() );
	for ( auto &sFilterAppid : sFilterAppids )
	{
		std::optional<uint32_t> ouFilterAppid = gamescope::Parse<uint32_t>( sFilterAppid );
		uFilterAppids.push_back( *ouFilterAppid );
	}

	s_uRelativeMouseFilteredAppids = std::move( uFilterAppids );
}, true);

// The dummy window's start/stop. The overlay preload we were launched with is taken
// from its stash once, in LaunchNestedChildren, and kept here for later (re)starts.
static std::optional<std::string> s_oDummyOverlayStash;
static pid_t s_nSteamOverlayDummyPid = 0;
static LogScope s_SteamOverlayLog( "steam_overlay" );

// The helper next to our own executable (an installed gamescope-ritz is a symlink into
// <clone>/build/, where install.sh puts it; a build tree has it beside src/gamescope), else
// the bare name, looked up in PATH.
static std::string FindSteamOverlayHelper()
{
	static const char *k_pszDummyExe = "gamescopesteamoverlay";
	char szExe[PATH_MAX];
	ssize_t nLen = readlink( "/proc/self/exe", szExe, sizeof( szExe ) - 1 );
	if ( nLen > 0 )
	{
		szExe[nLen] = '\0';
		std::string sPath( szExe );
		size_t nSlash = sPath.rfind( '/' );
		if ( nSlash != std::string::npos )
		{
			sPath.resize( nSlash + 1 );
			sPath += k_pszDummyExe;
			if ( gamescope::Process::ExecutableExists( sPath ) )
				return sPath;
		}
	}
	return k_pszDummyExe;
}

void StartSteamOverlayDummy()
{
	if ( !gamescope::Process::SteamOverlayDummyActive() || s_nSteamOverlayDummyPid > 0 )
		return;

	const std::string sDummyExe = FindSteamOverlayHelper();
	if ( !gamescope::Process::ExecutableExists( sDummyExe ) )
	{
		s_SteamOverlayLog.warnf( "\"%s\" not found beside the gamescope executable or in PATH, the Steam overlay dummy window is not started.", sDummyExe.c_str() );
		return;
	}

	// Gamescope's own environment is the game's (no overlay); only the dummy window
	// gets the overlay entries back. The fallback lookup covers a launcher wrapper
	// that cleared LD_PRELOAD.
	const char *pszPreload = getenv( "LD_PRELOAD" );
	gamescope::Process::SteamOverlayEnv_t env = gamescope::Process::ComputeDummyOverlayEnv(
		pszPreload ? std::optional<std::string>( pszPreload ) : std::nullopt, s_oDummyOverlayStash,
		gamescope::Process::FindSteamOverlayRenderer( gamescope::Process::SteamRootCandidates() ) );

	// The overlay values go to the helper in private variables, NOT in LD_PRELOAD and the
	// Vulkan-layer pair: gamescopereaper sits between us and the helper and would otherwise
	// load the overlay too (a second hooked process of the same game). The helper moves
	// them into place and re-execs itself once. Our own environment, inherited by the
	// reaper, stays the game's (no overlay). The fork's WSI layer is not enabled for the
	// helper: plain Xwayland is the one measured path.
	char *ppArgv[] = { (char *)sDummyExe.c_str(), NULL };
	s_nSteamOverlayDummyPid = gamescope::Process::SpawnProcessInWatchdog( ppArgv, false, [ env ]()
	{
		setenv( "GS_RITZ_STEAM_OVERLAY_HANDOVER", "1", 1 );
		if ( env.oLdPreload )
			setenv( "GS_RITZ_STEAM_OVERLAY_PRELOAD", env.oLdPreload->c_str(), 1 );
		else
			unsetenv( "GS_RITZ_STEAM_OVERLAY_PRELOAD" );
#ifdef GAMESCOPE_RITZ_WSI_LAYER_JSON
		unsetenv( GAMESCOPE_RITZ_WSI_ENABLE_ENV );
#endif
		unsetenv( "ENABLE_GAMESCOPE_WSI" );
	});
	s_SteamOverlayLog.infof( "Started the Steam overlay dummy window \"%s\" (pid %d, overlay preload %s).",
		sDummyExe.c_str(), (int)s_nSteamOverlayDummyPid, env.oLdPreload ? env.oLdPreload->c_str() : "none" );
}

void StopSteamOverlayDummy()
{
	if ( s_nSteamOverlayDummyPid <= 0 )
		return;
	// The reaper forwards SIGTERM to the helper, then exits. Nobody else waits for it
	// (no SIGCHLD reaping here), so a detached thread collects it: no zombie, and the
	// main loop never blocks. A reaper that already exited (the helper died on its own)
	// is only a zombie until this wait.
	const pid_t nPid = s_nSteamOverlayDummyPid;
	s_nSteamOverlayDummyPid = 0;
	kill( nPid, SIGTERM );
	std::thread( [ nPid ]()
	{
		pthread_setname_np( pthread_self(), "gamescope-ovrly" );
		gamescope::Process::WaitForChild( nPid );
		s_SteamOverlayLog.infof( "The Steam overlay dummy window (pid %d) is gone.", (int)nPid );
	}).detach();
}

// Called once from LaunchNestedChildren and then every steamcompmgr loop pass: starts or
// stops the helper when "Enable Steam Overlay" (any thread, SteamOverlay_SetEnabled()
// nudges us) no longer matches what runs. Edge-triggered on purpose: a helper that exited
// by itself is NOT restarted (no loop), a later Off -> On starts a fresh one. Only this
// thread forks, kills and touches s_nSteamOverlayDummyPid.
static bool s_bSteamOverlayDummyLaunched = false;
static bool s_bSteamOverlayDummyApplied = false;
static void ReconcileSteamOverlayDummy( bool bLaunched )
{
	if ( bLaunched )
		s_bSteamOverlayDummyLaunched = true;
	if ( !s_bSteamOverlayDummyLaunched || !gamescope::Process::SteamOverlayDummyActive() )
		return;

	const bool bWant = gamescope::steamoverlay::HelperShouldRun(
		gamescope::SteamOverlay_ControlAtLaunch(), gamescope::SteamOverlay_Enabled() );
	if ( bWant == s_bSteamOverlayDummyApplied )
		return;
	s_bSteamOverlayDummyApplied = bWant;
	if ( bWant )
		StartSteamOverlayDummy();
	else
		StopSteamOverlayDummy();
}

void LaunchNestedChildren( char **ppPrimaryChildArgv )
{
	// We could just run this inside the child process,
	// but we might as well just run it here at this point.
	// and affect all future child processes.
	{
		if ( gamescope::Process::SteamOverlayDummyActive() )
		{
			// The dummy route (main() already stripped our environment, which is the
			// game's): the stash is for the dummy window alone, never the game.
			s_oDummyOverlayStash = gamescope::Process::TakeStashedOverlayPreload();
		}
		// We draw the overlay ourselves when we present with a swapchain, otherwise the game does.
		else if ( !gamescope::Process::RestoreSteamOverlayPreload() && GetBackend()->UsesVulkanSwapchain() )
			gamescope::Process::RemoveSteamOverlayFromPreload();

		unsetenv( "ENABLE_VKBASALT" );
		// Enable Gamescope WSI by default for nested.
		//
		// WHICH layer, though. This fork builds and installs its own, under
		// its own name and its own enable var (layer/meson.build), because
		// sharing upstream's name with the distro's gamescope package meant
		// the Vulkan loader picked one of the two by search order -- and an
		// older distro layer talking to this compositor is a protocol error
		// that kills every Vulkan client on the machine (the Nobara/Fedora 44
		// report; see superdoc/features/build-and-tooling.md).
		//
		// Setting ONLY our enable var leaves the distro's layer dormant for
		// our children (its own enable var is never set) and completely
		// untouched for the packaged gamescope. If our layer is not installed
		// we fall back to upstream's var so the system layer is still used --
		// no layer at all would be worse than the skew this avoids.
		//
		// GAMESCOPE_RITZ_USE_SYSTEM_WSI=1 forces the fallback by hand. It
		// exists because a bad layer cannot be worked around from inside a
		// game: the layer is loaded into the game's process, so the only
		// place to turn it off is out here, before the game starts.
#ifdef GAMESCOPE_RITZ_WSI_LAYER_JSON
		const char *pszForceSystemWsi = getenv( "GAMESCOPE_RITZ_USE_SYSTEM_WSI" );
		const bool bForceSystemWsi = pszForceSystemWsi && *pszForceSystemWsi && strcmp( pszForceSystemWsi, "0" ) != 0;

		if ( !bForceSystemWsi && access( GAMESCOPE_RITZ_WSI_LAYER_JSON, R_OK ) == 0 )
			setenv( GAMESCOPE_RITZ_WSI_ENABLE_ENV, "1", 0 );
		else
			setenv( "ENABLE_GAMESCOPE_WSI", "1", 0 );
#else
		setenv( "ENABLE_GAMESCOPE_WSI", "1", 0 );
#endif

		// Unset this to avoid it leaking to Proton apps, etc.
		unsetenv( "SDL_VIDEODRIVER" );
		// SDL3...
		unsetenv( "SDL_VIDEO_DRIVER" );
	}

	// Gamescope itself does not set itself as a subreaper anymore.
	// It launches direct children that do, and manage that they kill themselves
	// when Gamescope dies.
	// This allows us to launch stuff alongside Gamescope if we ever wanted -- rather
	// than being under it. (eg. if we wanted a drm janitor or something.)

	// M5: start the volume backend's polling thread now, unconditionally --
	// harmless (and a no-op past the first call) even when there's no
	// primary child yet, so the Audio panel has a live state to read as
	// soon as the overlay itself can open. See src/Audio/Volume.h.
	gamescope::Audio::Init();

	// Game audio capture (superdoc/features/audio-capture.md): tag the game's
	// environment with this session (always: it is inert, and lets capture be
	// switched on live later), and bring the private sink up BEFORE the game
	// is spawned so it exists when the game's first stream appears. Only when
	// there is a game to host: with no child, nothing would play into it and a
	// stray sink would sit in the user's device list for nothing.
	if ( ppPrimaryChildArgv && *ppPrimaryChildArgv )
	{
		// The saved Game volume is per GAME (games.<key>.game_volume): the key is
		// the app id, else this command's executable basename, and is only known
		// here. Recorded as the volume wish BEFORE Start() so it is in place
		// before the first sample flows; no key = nothing saved, stays at 100%.
		gamescope::config::NoteLaunchCommand( *ppPrimaryChildArgv );
		if ( const std::optional<std::string> oVolumeKey = gamescope::config::SessionGameVolumeKey() )
			gamescope::Audio::Capture::SetVolume( gamescope::config::GetGameVolume( *oVolumeKey ) );

		gamescope::Audio::Capture::ApplyGameEnvironment( gamescope::Audio::Capture::GetWanted() );
		gamescope::Audio::Capture::Start();
	}

	// Issue #39: LOG panel's Gamescope tab -- registers the global
	// LogScope listener. Harmless if the overlay never opens the panel;
	// the ring buffer just sits there capped at LogCapture.cpp's
	// kMaxLines. Started here, not lazily from the panel's own draw call,
	// so nothing logged before the overlay's first frame is missed.
	gamescope::LogCapture::InitGamescopeCapture();

	if ( ppPrimaryChildArgv && *ppPrimaryChildArgv )
	{
		// Issue #39: LOG panel's Game tab -- best-effort capture of the
		// primary child's stdout/stderr. See LogCapture.h's file comment
		// for the full pipe lifecycle; StartGameCapture() itself already
		// starts the reader threads draining before the child can write.
		gamescope::LogCapture::GameCaptureHandles logCapture = gamescope::LogCapture::StartGameCapture();

		pid_t nPrimaryChildPid = gamescope::Process::SpawnProcessInWatchdog( ppPrimaryChildArgv, false,
			logCapture.fnPreambleInChild, logCapture.vecExtraKeepFds );

		// Must run right after SpawnProcess returns, in this (gamescope's
		// own) process -- see StartGameCapture()'s comment on why leaving
		// these open here would mean the reader threads never see EOF.
		if ( logCapture.fnCloseParentWriteEnds )
			logCapture.fnCloseParentWriteEnds();

		// M5: point the volume backend at the game's process tree so it can
		// find its PipeWire stream node -- see src/Audio/Volume.h.
		gamescope::Audio::SetTargetPid( nPrimaryChildPid );
		gamescope::ForceQuit_SetGamePid( nPrimaryChildPid );

		std::thread waitThread([ nPrimaryChildPid ]()
		{
			pthread_setname_np( pthread_self(), "gamescope-wait" );

			std::optional<int> oStatus = gamescope::Process::WaitForChild( nPrimaryChildPid );
			s_LaunchLogScope.infof( "Primary child shut down!" );

			if ( cv_shutdown_on_primary_child_death )
			{
				if ( oStatus && WIFEXITED( *oStatus ) )
					s_LaunchLogScope.warnf( "shutdown: primary child exited (status %d)", WEXITSTATUS( *oStatus ) );
				else if ( oStatus && WIFSIGNALED( *oStatus ) )
					s_LaunchLogScope.warnf( "shutdown: primary child exited (killed by signal %d)", WTERMSIG( *oStatus ) );
				else
					s_LaunchLogScope.warnf( "shutdown: primary child exited (status unknown)" );
				ShutdownGamescope();
			}
		});
		waitThread.detach();
	}

	if ( g_bLaunchMangoapp )
	{
		char *ppMangoappArgv[] = { (char *)"mangoapp", NULL };
		// The Steam overlay would latch onto mangoapp's own swapchain as if it were the game.
		gamescope::Process::SpawnProcessInWatchdog( ppMangoappArgv, true, gamescope::Process::RemoveSteamOverlayFromPreload );
	}

	// Not at shutdown: KillAllChildren() in main() already takes it down with the rest.
	ReconcileSteamOverlayDummy( true );
}

static gamescope::CTimerFunction g_FPSLimitVRRTimer{ []
{
	g_FPSLimitVRRTimer.DisarmTimer();
}};

void
steamcompmgr_main(int argc, char **argv)
{
	int	readyPipeFD = -1;

	// Reset getopt() state
	optind = 1;

	int o;
	int opt_index = -1;
	// Seeded from config (see main.cpp's apply_ritz_config_to_startup_state(),
	// which runs before this getopt parse) so --force-windows-fullscreen's
	// absence doesn't silently override the config's "on" -- an explicit CLI
	// flag below still forces this true unconditionally either way, so it
	// still wins over config, same guarantee as -w/-h/-r.
	bool bForceWindowsFullscreen = g_bForceWindowsFullscreenStartup;
	while ((o = getopt_long(argc, argv, gamescope_optstring, gamescope_options, &opt_index)) != -1)
	{
		const char *opt_name;
		switch (o) {
			case 'R':
				readyPipeFD = open( optarg, O_WRONLY | O_CLOEXEC );
				break;
			case 'T':
				statsThreadPath = optarg;
				{
					statsThreadRun = true;
					std::thread statsThreads( statsThreadMain );
					statsThreads.detach();
				}
				break;
			case 'C':
				cursorHideTime = uint64_t( atoi( optarg ) ) * 1'000'000ul;
				break;
			case 'v':
				drawDebugInfo = true;
				break;
			case 'c':
				cv_composite_force = true;
				break;
			case 'x':
				useXRes = false;
				break;
			case 0: // long options without a short option
				opt_name = gamescope_options[opt_index].name;
				if (strcmp(opt_name, "debug-focus") == 0) {
					debugFocus = true;
				} else if (strcmp(opt_name, "synchronous-x11") == 0) {
					synchronize = true;
				} else if (strcmp(opt_name, "debug-events") == 0) {
					debugEvents = true;
				} else if (strcmp(opt_name, "cursor") == 0) {
					g_customCursorPath = optarg;
				} else if (strcmp(opt_name, "cursor-hotspot") == 0) {
					sscanf(optarg, "%d,%d", &g_customCursorHotspotX, &g_customCursorHotspotY);
				} else if (strcmp(opt_name, "fade-out-duration") == 0) {
					g_FadeOutDuration = atoi(optarg);
				} else if (strcmp(opt_name, "force-windows-fullscreen") == 0) {
					bForceWindowsFullscreen = true;
					gamescope::LaunchOptions::MarkGiven( gamescope::LaunchOptions::Opt::ForceWindowsFullscreen, "--force-windows-fullscreen" );
				} else if (strcmp(opt_name, "hdr-enabled") == 0 || strcmp(opt_name, "hdr-enable") == 0) {
					cv_hdr_enabled = true;
					gamescope::LaunchOptions::MarkGiven( gamescope::LaunchOptions::Opt::HdrEnabled, ( std::string("--") + opt_name ).c_str() );
				} else if (strcmp(opt_name, "hdr-debug-force-support") == 0) {
					g_bForceHDRSupportDebug = true;
 				} else if (strcmp(opt_name, "hdr-debug-force-output") == 0) {
					g_bForceHDR10OutputDebug = true;
				} else if (strcmp(opt_name, "hdr-itm-enabled") == 0 || strcmp(opt_name, "hdr-itm-enable") == 0) {
					g_bHDRItmEnable = true;
				} else if (strcmp(opt_name, "sdr-gamut-wideness") == 0) {
					g_ColorMgmt.pending.sdrGamutWideness = atof(optarg);
				} else if (strcmp(opt_name, "hdr-sdr-content-nits") == 0) {
					g_ColorMgmt.pending.flSDROnHDRBrightness = atof(optarg);
				} else if (strcmp(opt_name, "hdr-itm-sdr-nits") == 0) {
					g_flHDRItmSdrNits = atof(optarg);
				} else if (strcmp(opt_name, "hdr-itm-target-nits") == 0) {
					g_flHDRItmTargetNits = atof(optarg);
				} else if (strcmp(opt_name, "framerate-limit") == 0) {
					g_nSteamCompMgrTargetFPS = atoi(optarg);
					gamescope::LaunchOptions::MarkGiven( gamescope::LaunchOptions::Opt::FramerateLimit, "--framerate-limit" );
				} else if (strcmp(opt_name, "reshade-effect") == 0) {
					g_reshade_effect = optarg;
				} else if (strcmp(opt_name, "reshade-technique-idx") == 0) {
					g_reshade_technique_idx = atoi(optarg);
				} else if (strcmp(opt_name, "mura-map") == 0) {
					set_mura_overlay(optarg);
				}
				break;
			case '?':
				assert(false); // unreachable
		}
	}

	int subCommandArg = -1;
	if ( optind < argc )
	{
		subCommandArg = optind;
	}

	const char *pchEnableVkBasalt = getenv( "ENABLE_VKBASALT" );
	if ( pchEnableVkBasalt != nullptr && pchEnableVkBasalt[0] == '1' )
	{
		cv_composite_force = true;
	}

	// Enable color mgmt by default.
	g_ColorMgmt.pending.enabled = true;

	currentOutputWidth = g_nPreferredOutputWidth;
	currentOutputHeight = g_nPreferredOutputHeight;

	init_runtime_info();

	std::unique_lock<std::mutex> xwayland_server_guard(g_SteamCompMgrXWaylandServerMutex);

	// Initialize any xwayland ctxs we have
	{
		gamescope_xwayland_server_t *server = NULL;
		for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
			init_xwayland_ctx(i, server);
	}

	gamescope_xwayland_server_t *root_server = wlserver_get_xwayland_server(0);
	xwayland_ctx_t *root_ctx = root_server->ctx.get();

	// The Frame limiter's startup apply: the saved value (or an explicit
	// --framerate-limit, which wins) must be in force before the game's first frame.
	if ( gamescope::LaunchOptions::Given( gamescope::LaunchOptions::Opt::FramerateLimit ) )
		gamescope::PanelDisplay_ApplyLaunchFpsLimit( g_nSteamCompMgrTargetFPS );
	else
		gamescope::PanelDisplay_ApplyConfigFpsLimit( gamescope::config::ResolvedSettings(), /*bStartup*/ true );

	gamesRunningCount = get_prop(root_ctx, root_ctx->root, root_ctx->atoms.gamesRunningAtom, 0);
	overscanScaleRatio = get_prop(root_ctx, root_ctx->root, root_ctx->atoms.screenScaleAtom, 0xFFFFFFFF) / (double)0xFFFFFFFF;
	zoomScaleRatio = get_prop(root_ctx, root_ctx->root, root_ctx->atoms.screenZoomAtom, 0xFFFF) / (double)0xFFFF;

	globalScaleRatio = overscanScaleRatio * zoomScaleRatio;

	static constexpr uint64_t k_unSingleOutputVirtualConnectorKey = 0;
	g_VirtualConnectorFocuses[ k_unSingleOutputVirtualConnectorKey ] = global_focus_t
	{
		.ulVirtualFocusKey = k_unSingleOutputVirtualConnectorKey,
		.pVirtualConnector = GetBackend()->UsesVirtualConnectors() ? GetBackend()->CreateVirtualConnector( k_unSingleOutputVirtualConnectorKey ) : nullptr,
	};

	for ( auto &iter : g_VirtualConnectorFocuses )
	{
		global_focus_t *pFocus = &iter.second;
		if ( pFocus->IsDirty() )
			determine_and_apply_focus( pFocus );
	}

	if ( readyPipeFD != -1 )
	{
		dprintf( readyPipeFD, "%s %s\n", root_ctx->xwayland_server->get_nested_display_name(), wlserver_get_wl_display_name() );
		close( readyPipeFD );
		readyPipeFD = -1;
	}

	g_SteamCompMgrWaiter.AddWaitable( &GetVBlankTimer() );
	g_SteamCompMgrWaiter.AddWaitable( &g_FPSLimitVRRTimer );
	g_SteamCompMgrWaiter.AddWaitable( &g_FrameGenExtraTimer );
	GetVBlankTimer().ArmNextVBlank( true );

	{
		gamescope_xwayland_server_t *pServer = NULL;
		for (size_t i = 0; (pServer = wlserver_get_xwayland_server(i)); i++)
		{
			xwayland_ctx_t *pXWaylandCtx = pServer->ctx.get();
			g_SteamCompMgrWaiter.AddWaitable( pXWaylandCtx );

			pServer->ctx->force_windows_fullscreen = bForceWindowsFullscreen;
		}
	}

	update_vrr_atoms(root_ctx, true);
	update_mode_atoms(root_ctx);
	XFlush(root_ctx->dpy);

	if ( !GetBackend()->PostInit() )
		return;

	if ( g_pVROverlayKey )
	{
		set_string_prop( root_ctx, root_ctx->atoms.gamescopeMainSteamVROverlay, *g_pVROverlayKey );
	}

	update_edid_prop();

	update_screenshot_color_mgmt();

	LaunchNestedChildren( subCommandArg >= 0 ? &argv[ subCommandArg ] : nullptr );

	// Transpose to get this 3x3 matrix into the right state for applying as a 3x4
	// on DRM + the Vulkan side.
	// ie. color.rgb = color.rgba * u_ctm[offsetLayerIdx];
	s_scRGB709To2020Matrix = GetBackend()->CreateBackendBlob( glm::mat3x4( glm::transpose( k_2020_from_709 ) ) );

	FILE *sysfs_caps = fopen("/sys/fs/cgroup/dmem.capacity", "r");
	if (sysfs_caps != nullptr) {
		char *line = NULL;
		size_t size = 0;
		while (getline(&line, &size, sysfs_caps) >= 0) {
			char *capacity = strstr(line, " ");
			if (capacity)
				++capacity;
			else
				continue;
			uint64_t vramSize = strtoull(capacity, NULL, 10);
			std::string idString = std::string(line, (capacity - 1) - line);
			g_vramCapacities.emplace(idString, vramSize);
		}
	}

	for (;;)
	{
		{
			gamescope_xwayland_server_t *server = NULL;
			for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
			{
				assert(server->ctx);
				if (server->ctx->HasQueuedEvents())
					server->ctx->Dispatch();
			}
		}

		const uint64_t ulDelaySleep = s_bDelayPending ? get_time_in_nanos() : 0;
		g_SteamCompMgrWaiter.PollEvents();
		if ( s_bDelayPending )
		{
			// An event that was already waiting came during the paint, nobody knows when: no saving then.
			const uint64_t ulAwake = get_time_in_nanos();
			s_DelayPending.facts.ulNextPass = ulAwake - ulDelaySleep > 20'000 ? ulAwake : 0;
			s_bDelayPending = false;
			DelayProfile_Play( s_DelayPending );
		}

		gamescope_drain_pending_selection();

		bool vblank = false;
		if ( std::optional<gamescope::VBlankTime> pendingVBlank = GetVBlankTimer().ProcessVBlank() )
		{
			g_SteamCompMgrVBlankTime = *pendingVBlank;
			vblank = true;
		}

		// Frame generation's own output timer (Pause at refresh rate off): 0 when it
		// did not fire, else the time it was armed for.
		const uint64_t ulFGExtraTarget = FrameGen_TakeExtraTick();
		// The draw-time feedback (CWaylandConnector::Present() and the backends) is
		// measured from the wakeup that started the frame, and an extra tick is not a
		// vblank wakeup: without this it would measure back to the last vblank.
		if ( ulFGExtraTarget && !vblank )
			g_SteamCompMgrVBlankTime.ulWakeupTime = get_time_in_nanos();
		// The first paint of this iteration may report a draw time measured from a fresh
		// wake-up (ritz_timer_draw_per_tick); disarmed again after the paint below.
		if ( vblank || ulFGExtraTarget )
			GetVBlankTimer().ArmDrawSample();

		if ( g_bRun == false )
		{
			break;
		}

		// If this is from the timer or not.
		// Consider this to also be "is this vblank, the fastest refresh cycle after our last commit?"
		// as a question.
		const bool bIsVBlankFromTimer = vblank;
		s_ulLoopPass++;
		s_bTickPass = bIsVBlankFromTimer;

		// We can always vblank if VRR.
		const bool bVRR = GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive();
		if ( bVRR )
			vblank = true;

		bool flush_root = false;

		if ( inputCounter != lastPublishedInputCounter )
		{
			XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeInputCounterAtom, XA_CARDINAL, 32, PropModeReplace,
							 (unsigned char *)&inputCounter, 1 );

			lastPublishedInputCounter = inputCounter;
			flush_root = true;
		}

		if ( g_bFSRActive != g_bWasFSRActive )
		{
			uint32_t active = g_bFSRActive ? 1 : 0;
			XChangeProperty( root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeFSRFeedback, XA_CARDINAL, 32, PropModeReplace,
					(unsigned char *)&active, 1 );

			g_bWasFSRActive = g_bFSRActive;
			flush_root = true;
		}

		bool bBackendJustInitted = GetBackend()->NewlyInitted();

		static gamescope::VirtualConnectorStrategy s_eLastVirtualConnectorStrategy = gamescope::cv_backend_virtual_connector_strategy;
		gamescope::VirtualConnectorStrategy eVirtualConnectorStrategy = gamescope::cv_backend_virtual_connector_strategy;

		if ( eVirtualConnectorStrategy != s_eLastVirtualConnectorStrategy || bBackendJustInitted )
		{
			// If our virtual connector strategy changes, clear out our virtual connector
			// global focuses.
			g_VirtualConnectorFocuses.clear();
			s_eLastVirtualConnectorStrategy = eVirtualConnectorStrategy;

			xwm_log.infof( "Late init of virtual connector stuff." );

			// misyl: Make the virtual connector up-front if we are in a single-output mode.
			// So we don't delay in getting display/output info to the game
			static constexpr uint64_t k_unSingleOutputVirtualConnectorKey = 0;

			g_VirtualConnectorFocuses[ k_unSingleOutputVirtualConnectorKey ] = global_focus_t
			{
				.ulVirtualFocusKey = k_unSingleOutputVirtualConnectorKey,
				.pVirtualConnector = GetBackend()->UsesVirtualConnectors() ? GetBackend()->CreateVirtualConnector( k_unSingleOutputVirtualConnectorKey ) : nullptr,
			};

			hasRepaint = true;
		}

#if 0
		bool bDirtyFocuses = false;
		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pFocus = &iter.second;
			if ( pFocus->IsDirty() )
			{
				bDirtyFocuses = true;
				break;
			}
		}
#endif

		std::vector<gamescope::VirtualConnectorKey_t> keysToClose;
		{
			std::unique_lock lock{ s_KeysToCloseMutex };
			keysToClose = std::move( s_KeysToClose );
			s_KeysToClose.clear();
		}

		// XXX: Need to look into why this doesn't work.
		//	if ( bDirtyFocuses )
		{
			// TODO(misyl): Improve this situation, it's kind of a mess.
			// We could/should make this event driven rather than solving
			// per-frame.

			if ( !gamescope::VirtualConnectorIsSingleOutput() )
			{
				std::vector<gamescope::VirtualConnectorKey_t> newKeys;

				auto focusWindows = GetGlobalPossibleFocusWindows();
				for ( steamcompmgr_win_t *pWindow : focusWindows )
				{
					// Exclude windows that are useless (1x1), or override redirect windows
					if ( win_is_useless( pWindow ) ||
						( pWindow->type == steamcompmgr_win_type_t::XWAYLAND && pWindow->xwayland().a.override_redirect &&
						 !pWindow->isSteamLegacyBigPicture ) ) // bootstrapper is override redirect :(
					{
						continue;
					}

					gamescope::VirtualConnectorKey_t ulKey = pWindow->GetVirtualConnectorKey( eVirtualConnectorStrategy );

					if ( gamescope::Algorithm::Contains( keysToClose, ulKey ) )
					{
						if ( pWindow->type == steamcompmgr_win_type_t::XWAYLAND )
						{
							XEvent event = {0};
							event.xclient.type = ClientMessage;
							event.xclient.window = pWindow->xwayland().id;
							event.xclient.message_type = pWindow->xwayland().ctx->atoms.wm_protocols;
							event.xclient.format = 32;
							event.xclient.data.l[0] = pWindow->xwayland().ctx->atoms.wm_delete_window;
							event.xclient.data.l[1] = CurrentTime;

							XSendEvent(pWindow->xwayland().ctx->dpy, pWindow->xwayland().id, False, NoEventMask, &event);
						}
						else
						{
							xwm_log.errorf( "Closing Wayland windows not supported yet." );
						}
					}

					if ( !gamescope::Algorithm::Contains( newKeys, ulKey ) )
						newKeys.emplace_back( ulKey );
				}
				std::sort( newKeys.begin(), newKeys.end() );

				std::vector<gamescope::VirtualConnectorKey_t> oldKeys;
				for ( const auto &iter : g_VirtualConnectorFocuses )
					oldKeys.emplace_back( iter.first );
				std::sort( oldKeys.begin(), oldKeys.end() );

				std::vector<gamescope::VirtualConnectorKey_t> diffKeys;

				std::set_symmetric_difference(oldKeys.begin(), oldKeys.end(),
									newKeys.begin(), newKeys.end(),
									std::back_inserter(diffKeys),
									[](auto& a, auto& b) { return a < b; });

				for ( gamescope::VirtualConnectorKey_t ulKey : diffKeys )	
				{
					bool bIsSteam = gamescope::VirtualConnectorKeyIsSteam( ulKey );
					bool bIsBaseKey = ulKey == 0;

					if ( gamescope::Algorithm::Contains( newKeys, ulKey ) )
					{
						g_VirtualConnectorFocuses[ulKey] = global_focus_t
						{
							.ulVirtualFocusKey = ulKey,
							.pVirtualConnector = GetBackend()->UsesVirtualConnectors() ? GetBackend()->CreateVirtualConnector( ulKey ) : nullptr,
						};
					}
					else if ( !bIsSteam && !bIsBaseKey ) // Never remove Steam's virtual connector or the 0th connector.
					{
						g_VirtualConnectorFocuses.erase( ulKey );
					}
				}
			}

			for ( auto &iter : g_VirtualConnectorFocuses )
			{
				global_focus_t *pFocus = &iter.second;
				if ( pFocus->IsDirty() )
				{
					determine_and_apply_focus( pFocus );
					hasRepaint = true;
				}
			}
		}

		// If our DRM state is out-of-date, refresh it. This might update
		// the output size.
		if ( GetBackend()->PollState() )
		{
			hasRepaint = true;

			update_mode_atoms(root_ctx, &flush_root);
		}

		g_uCompositeDebug = cv_composite_debug;

		g_bOutputHDREnabled = (g_bSupportsHDR_CachedValue || g_bForceHDR10OutputDebug) && cv_hdr_enabled;

		// Pick our width/height for this potential frame, regardless of how it might change later
		// At some point we might even add proper locking so we get real updates atomically instead
		// of whatever jumble of races the below might cause over a couple of frames
		if ( currentOutputWidth != g_nOutputWidth ||
			 currentOutputHeight != g_nOutputHeight ||
			 currentOutputRefresh != g_nOutputRefresh ||
			 currentOutputRotation != g_uOutputRotation ||
			 currentHDROutput != g_bOutputHDREnabled ||
			 currentHDRForce != g_bForceHDRSupportDebug )
		{
			if ( g_nXWaylandCount > 1 )
			{
				g_nNestedHeight = ( g_nNestedWidth * g_nOutputHeight ) / g_nOutputWidth;
				wlserver_lock();
				// Update only Steam, the root ctx, with the new output size for now
				wlserver_set_xwayland_server_mode( 0, g_nOutputWidth, g_nOutputHeight, g_nOutputRefresh );
				wlserver_unlock();
			}

			// XXX(JoshA): Remake this. It sucks.
			if ( GetBackend()->UsesVulkanSwapchain() )
			{
				vulkan_remake_swapchain();

				while ( !acquire_next_image() )
					vulkan_remake_swapchain();
			}
			else
			{
				vulkan_remake_output_images();
			}


			{
				gamescope_xwayland_server_t *server = NULL;
				for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
				{
					uint32_t hdr_value = ( g_bOutputHDREnabled || g_bForceHDRSupportDebug ) ? 1 : 0;
					XChangeProperty(server->ctx->dpy, server->ctx->root, server->ctx->atoms.gamescopeHDROutputFeedback, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)&hdr_value, 1 );

					server->ctx->cursor->setDirty();

					if (server->ctx.get() == root_ctx)
					{
						flush_root = true;
					}
					else
					{
						XFlush(server->ctx->dpy);
					}
				}
			}

			currentOutputWidth = g_nOutputWidth;
			currentOutputHeight = g_nOutputHeight;
			currentOutputRefresh = g_nOutputRefresh;
			currentOutputRotation = g_uOutputRotation;
			currentHDROutput = g_bOutputHDREnabled;
			currentHDRForce = g_bForceHDRSupportDebug;

#if HAVE_PIPEWIRE
			nudge_pipewire();
#endif
		}

		// Ask for a new surface every vblank
		// When we observe a new commit being complete for a surface, we ask for a new frame.
		// This ensures that FIFO works properly, since otherwise we might ask for a new frame
		// application can commit a new frame that completes before we ever displayed
		// the current pending commit.
		static uint64_t vblank_idx = 0;
		if ( vblank )
		{
			{
				uint64_t now = get_time_in_nanos();

				gamescope_xwayland_server_t *server = NULL;
				for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
				{
					for (steamcompmgr_win_t *w = server->ctx->list; w; w = w->xwayland().next)
					{
						steamcompmgr_latch_frame_done( w, vblank_idx, now );
					}
				}

				for ( const auto& xdg_win : g_steamcompmgr_xdg_wins )
				{
					steamcompmgr_latch_frame_done( xdg_win.get(), vblank_idx, now );
				}
			}
		}

		// Import the new commits BEFORE the done ones are taken. A commit whose fence had
		// already signalled is put on the done list here, with no nudge to wake the loop
		// again: imported after the handling below it would miss this pass' paint and wait
		// for the next wake-up, up to a refresh. One handling call per pass keeps the
		// one-FIFO-commit-per-tick rule. With Low-latency output off the import stays after
		// the handling, further down; read once so a live switch cannot skip it in a pass.
		const bool bImportFirst = cv_ritz_low_latency_output;
		auto ImportXwaylandCommits = []
		{
			gamescope_xwayland_server_t *server = NULL;
			for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
				check_new_xwayland_res(server->ctx.get());
		};
		if ( bImportFirst )
			ImportXwaylandCommits();

		{
			gamescope_xwayland_server_t *server = NULL;
			for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
			{
				handle_done_commits_xwayland(server->ctx.get(), vblank, vblank_idx);

				// When we have observed both a complete commit and a VBlank, we should request a new frame.
				if (vblank)
				{
					for (steamcompmgr_win_t *w = server->ctx->list; w; w = w->xwayland().next)
					{
						steamcompmgr_flush_frame_done(w);
					}
				}
			}
		}

		steamcompmgr_check_xdg(vblank, vblank_idx);

		if ( s_oLowestFPSLimitScheduleVRR )
		{
			g_FPSLimitVRRTimer.ArmTimer( *s_oLowestFPSLimitScheduleVRR );
			s_oLowestFPSLimitScheduleVRR = std::nullopt;
		}

		if ( vblank )
		{
			vblank_idx++;

			int nRealRefreshmHz = g_nNestedRefresh ? g_nNestedRefresh : g_nOutputRefresh;
			g_SteamCompMgrAppRefreshCycle = gamescope::mHzToRefreshCycle( nRealRefreshmHz );
			g_SteamCompMgrLimitedAppRefreshCycle = g_SteamCompMgrAppRefreshCycle;
			uint32_t uPaceFps = 0;
			s_bLimitFreed = s_bLimitQueues = false;
			update_app_target_refresh_cycle();   // Auto V-Sync follows the host verdict also while nothing paints
			if ( g_nSteamCompMgrTargetFPS )
			{
				int nRealRefreshHz = gamescope::ConvertmHzToHz( nRealRefreshmHz );
				int nTargetFPS = g_nSteamCompMgrTargetFPS;
				nTargetFPS = std::min<int>( nTargetFPS, nRealRefreshHz );

				const bool bVRR = GetBackend()->GetCurrentConnector() && GetBackend()->GetCurrentConnector()->IsVRRActive();
				const bool bOutputMatters = !limiterpace::LayerPaces( bVRR, fghost::Active(), false, nRealRefreshHz, nTargetFPS )
					&& limiterpace::LayerPaces( bVRR, fghost::Active(), true, nRealRefreshHz, nTargetFPS );
				s_bLimitFreed = bOutputMatters && cv_ritz_low_latency_output;
				s_bLimitQueues = bOutputMatters && !cv_ritz_low_latency_output;
				if ( limiterpace::LayerPaces( bVRR, fghost::Active(), cv_ritz_low_latency_output, nRealRefreshHz, nTargetFPS ) )
				{
					uPaceFps = uint32_t( g_nSteamCompMgrTargetFPS );
					g_SteamCompMgrLimitedAppRefreshCycle = gamescope::mHzToRefreshCycle( gamescope::ConvertHztomHz( nTargetFPS ) );
				}
				else
				{
					int nVblankDivisor = nRealRefreshHz / nTargetFPS;

					g_SteamCompMgrLimitedAppRefreshCycle = g_SteamCompMgrAppRefreshCycle * nVblankDivisor;
				}
			}
			if ( uPaceFps != g_uLimiterPaceFps )
			{
				g_uLimiterPaceFps = uPaceFps;
				update_runtime_info();
			}
		}

		// Handle presentation-time stuff
		//
		// Notes:
		//
		// We send the presented event just after the latest latch time possible so PresentWait in Vulkan
		// still returns pretty optimally. The extra 2ms or so can be "display latency"
		// We still provide the predicted TTL refresh time in the presented event though.
		//
		// We ignore or lie most of the flags because they aren't particularly useful for a client
		// to know anyway and it would delay us sending this at an optimal time.
		// (particularly for DXGI frame latency handles under Proton.)
		//
		// The boat is still out as to whether we should do latest latch or pageflip/ttl for the event.
		// For now, going to keep this, and if we change our minds later, it's no big deal.
		//
		// It's a little strange, but we return `presented` for any window not visible
		// and `presented` for anything visible. It's a little disingenuous because we didn't
		// actually show a window if it wasn't visible, but we could! And that is the first
		// opportunity it had. It's confusing but we need this for forward progress.

		if ( vblank )
		{
			wlserver_lock();
			gamescope_xwayland_server_t *server = NULL;
			for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
				handle_presented_xwayland( server->ctx.get() );
			wlserver_unlock();
		}

		//

		if ( !bImportFirst )
			ImportXwaylandCommits();

		{
			GamescopeAppTextureColorspace current_app_colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
			std::shared_ptr<gamescope::BackendBlob> app_hdr_metadata = nullptr;
			if ( g_HeldCommits[HELD_COMMIT_BASE] != nullptr )
			{
				current_app_colorspace = g_HeldCommits[HELD_COMMIT_BASE]->colorspace();
				if (g_HeldCommits[HELD_COMMIT_BASE]->feedback)
					app_hdr_metadata = g_HeldCommits[HELD_COMMIT_BASE]->feedback->hdr_metadata_blob;
			}

			bool app_wants_hdr = ColorspaceIsHDR( current_app_colorspace );

			if ( app_wants_hdr != g_bAppWantsHDRCached )
			{
				uint32_t app_wants_hdr_prop = app_wants_hdr ? 1 : 0;

				XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeColorAppWantsHDRFeedback, XA_CARDINAL, 32, PropModeReplace,
						(unsigned char *)&app_wants_hdr_prop, 1 );

				g_bAppWantsHDRCached = app_wants_hdr;
				flush_root = true;
			}

			if ( app_hdr_metadata != g_ColorMgmt.pending.appHDRMetadata )
			{
				if ( app_hdr_metadata )
				{
					std::vector<uint32_t> app_hdr_metadata_blob;
					app_hdr_metadata_blob.resize((sizeof(hdr_metadata_infoframe) + (sizeof(uint32_t) - 1)) / sizeof(uint32_t));
					memset(app_hdr_metadata_blob.data(), 0, sizeof(uint32_t) * app_hdr_metadata_blob.size());
					memcpy(app_hdr_metadata_blob.data(), &app_hdr_metadata->View<hdr_output_metadata>().hdmi_metadata_type1, sizeof(hdr_metadata_infoframe));

					XChangeProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeColorAppHDRMetadataFeedback, XA_CARDINAL, 32, PropModeReplace,
							(unsigned char *)app_hdr_metadata_blob.data(), (int)app_hdr_metadata_blob.size() );
				}
				else
				{
					XDeleteProperty(root_ctx->dpy, root_ctx->root, root_ctx->atoms.gamescopeColorAppHDRMetadataFeedback);
				}

				g_ColorMgmt.pending.appHDRMetadata	 = app_hdr_metadata;
				flush_root = true;
			}
		}

		// Handles if we got a commit for the window we want to focus
		// to switch to it for painting (outdatedInteractiveFocus)
		// Doesn't realllly matter but avoids an extra frame of being on the wrong window.
		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pFocus = &iter.second;
			if ( pFocus->IsDirty() )
			{
				determine_and_apply_focus( pFocus );
				hasRepaint = true;
			}
		}

		if ( g_bPendingFocusInfo.exchange( false ) )
			DumpFocusInfo();

		// XXX(misyl): This is bad! We shouldnt change the upscaler like this at all!!!
		// We should move this to business logic in paint_window or something!
		if ( GetCurrentFocus() && window_is_steam( GetCurrentFocus()->focusWindow ) )
		{
			g_bSteamIsActiveWindow = true;
			g_upscaleScaler = GamescopeUpscaleScaler::FIT;
			g_upscaleFilter = GamescopeUpscaleFilter::LINEAR;
		}
		else
		{
			g_bSteamIsActiveWindow = false;
			g_upscaleScaler = g_wantedUpscaleScaler;
			g_upscaleFilter = UpscaleFilterInForce( g_wantedUpscaleFilter, gamescope::config::UltraLowLatency() );
		}

		// If we're in the middle of a fade, then keep us
		// as needing a repaint.
		if ( is_fading_out() )
			hasRepaint = true;

		bool bPainted = false;

		static int nIgnoredOverlayRepaints = 0;

		if ( !hasRepaintNonBasePlane )
			nIgnoredOverlayRepaints = 0;

		if ( cv_adaptive_sync_ignore_overlay )
			nIgnoredOverlayRepaints = 0;

		if ( s_bForceGrabDirty.exchange( false ) )
			push_force_grabs();

		for ( auto &iter : g_VirtualConnectorFocuses )
		{
			global_focus_t *pPaintFocus = &iter.second;

			if ( vblank )
			{
				if ( pPaintFocus->cursor )
					pPaintFocus->cursor->UpdatePosition();
			}

			if ( pPaintFocus->GetNestedHints() && !g_bForceRelativeMouse )
			{
				const bool bImageEmpty =
					( pPaintFocus->cursor && pPaintFocus->cursor->imageEmpty() ) &&
					( !window_is_steam( pPaintFocus->inputFocusWindow ) );

				const bool bHasPointerConstraint = pPaintFocus->cursor && pPaintFocus->cursor->IsConstrained();

				uint32_t uAppId = pPaintFocus->inputFocusWindow
					? pPaintFocus->inputFocusWindow->appID
					: 0;

				const bool bExcludedAppId = uAppId && gamescope::Algorithm::Contains( s_uRelativeMouseFilteredAppids, uAppId );

				const bool bRelativeMouseMode = bImageEmpty && bHasPointerConstraint && !bExcludedAppId;

				pPaintFocus->GetNestedHints()->SetRelativeMouseMode( bRelativeMouseMode );
			}

			// HACK: Disable tearing if we have an overlay to avoid stutters right now
			// TODO: Fix properly.
			const bool bHasOverlay = ( pPaintFocus->overlayWindow && pPaintFocus->overlayWindow->opacity ) ||
									( pPaintFocus->externalOverlayWindow && pPaintFocus->externalOverlayWindow->opacity ) ||
									( pPaintFocus->overrideWindow  && pPaintFocus->focusWindow && !pPaintFocus->focusWindow->isSteamStreamingClient && pPaintFocus->overrideWindow->opacity );
			// Nor during the start animation: its window's edge sweeps over the whole screen, which shows a
			// tear in every refresh. The game goes on as it is: only the pictures wait for the refresh.
			const bool bNoTear = bHasOverlay || gamescope::LoadedEvent_Running();

			// If we are running behind, allow tearing.

			// A false vblank value means bShouldPaint will resolve to false below, effectively ignoring this flag and losing any request
			// to force a repaint. Don't clear g_bForceRepaint unless vblank is true.
			//
			// Frame generation: while it is generating, only vblank-TIMER ticks paint,
			// even under VRR (where `vblank` is true on every iteration) or for a
			// tearing surface -- see fgpacing::PaintTick(). Without frame generation
			// bPaintTick == vblank, so nothing here changes.
			const bool bFGTimerPaced = FrameGen_TimerPaced();
			const bool bFGExtraPaced = bFGTimerPaced && FrameGen_ExtraPaced();
			const bool bPaintTick = fgpacing::PaintTick( bFGTimerPaced, bIsVBlankFromTimer, vblank, bFGExtraPaced, ulFGExtraTarget != 0 );
			// A tick of the output timer paints when the pair in progress needs its
			// next output frame; a UI / new-frame repaint is hasRepaint / forced.
			const bool bFGExtraDue = bFGExtraPaced && ulFGExtraTarget != 0 && s_FrameGen.bExtraWantNext;
			const bool bForceRepaint = bPaintTick && g_bForceRepaint.exchange(false);
			// A forced repaint that frame generation asked for itself (the rest of the
			// pair in progress, or a skipped vblank asking for the next one) is not a
			// genuine repaint request: it may be skipped over (FrameGen_PrePaint()).
			// Anything else that forced one while it was pending makes it genuine only
			// if the flag was not ours -- the two are indistinguishable once merged, so
			// a UI repaint landing in the same instant waits one more vblank at most.
			const bool bFGOwnForce = bForceRepaint && s_FrameGen.bOwnForce;
			if ( bForceRepaint )
				s_FrameGen.bOwnForce = false;
			const bool bForceSyncFlip = bForceRepaint || is_fading_out();

			// If we are compositing, always force sync flips because we currently wait
			// for composition to finish before submitting.
			// If we want to do async + composite, we should set up syncfile stuff and have DRM wait on it.
			const bool bSurfaceWantsAsync = (g_HeldCommits[HELD_COMMIT_BASE] != nullptr && g_HeldCommits[HELD_COMMIT_BASE]->async);
			const bool bTearing = cv_tearing_enabled && GetBackend()->SupportsTearing() && bSurfaceWantsAsync;

			// Composited paints go on arrival too once the host has proven that it tears
			// (ArrivalPaint.h; nested Wayland only). Not with frame generation or motion blur
			// on: their paints stay paced as they are, generating or not.
			const bool bNestedWayland = FrameGen_IsNestedWayland();
			// Low-latency output off acts as ritz_arrival_composite 0.
			const int nArrivalComposite = cv_ritz_low_latency_output ? cv_ritz_arrival_composite.Get() : 0;
			const bool bArrivalOn = nArrivalComposite > 0;
			const bool bHostTears = bArrivalOn && bNestedWayland && !fghost::RenderWanted() &&
				fghostshown::Get().bHostTears.load( std::memory_order_relaxed );

			enum class FlipType
			{
				Normal,
				Async,
				VRR,
			};

			FlipType eFlipType = FlipType::Normal;

			if ( bForceSyncFlip )
				eFlipType = FlipType::Normal;
			else if ( bFGExtraPaced && ulFGExtraTarget != 0 && bTearing && !bNoTear && !nIgnoredOverlayRepaints )
				eFlipType = FlipType::Async;    // output frames shorter than a vblank on a tearing display: an immediate flip
			else if ( bFGTimerPaced )
				eFlipType = FlipType::Normal;   // frame generation is generating: paint on timer ticks (decided as a Normal flip, even under VRR or tearing); bFGTearPresent below only changes HOW it is presented
			else if ( bVRR )
				eFlipType = FlipType::VRR;
			else if ( bTearing )
			{
				eFlipType = FlipType::Async;

				if ( nIgnoredOverlayRepaints )
					eFlipType = FlipType::Normal;
				// Don't tear if the Steam or perf overlay is up atm. A composited paint waits
				// for the tick unless the host tears: composition is waited for before the
				// frame is handed on, so on a tearing host there is nothing left to wait for.
				if ( !arrivalpaint::PaintOnArrival( bNoTear, GetVBlankTimer().WasCompositing(), bHostTears ) )
					eFlipType = FlipType::Normal;
			}
			else
				eFlipType = FlipType::Normal;

			// Tearing for generated frames. The paint is still decided on the timer tick
			// (the Normal case below), but when tearing is active -- the predicate the
			// real frames use, minus WasCompositing -- it is PRESENTED as an async flip,
			// so a generated frame tears like a real one instead of waiting for the
			// vblank. Not under VRR without tearing (bTearing false), not over an
			// overlay (same rule as real frames), not on a fade or a genuine forced
			// repaint (a sync flip, as before). FG's own "rest of the pair" forces
			// (bFGOwnForce) are the ones that DO tear: without that the second and third
			// output of every pair would always be sync.
			// WasCompositing is deliberately not consulted: with FG generating, every
			// paint is a full composite (RenderWanted()), so honouring it would turn
			// this off for good; the DRM backend waits for the composite before it
			// commits (vulkan_wait() in CDRMBackend::Present()), which is the condition
			// that comment ("we currently wait for composition to finish") protects, and
			// the existing output-timer Async branch above already presents composites
			// async. A kernel that refuses the async commit takes the same retry path as
			// any failed drm_prepare().
			// Nested Wayland: SupportsTearing() is true when the host offers
			// wp_tearing_control, so this triggers there as well -- see
			// superdoc/features/frame-generation.md.
			//
			// Nested Wayland, output timer: the output frames come BETWEEN vblanks, and a
			// host that is not told to tear shows only the newest buffer per refresh and
			// discards the rest, so the extra frames never reach the screen. The hint
			// must therefore not depend on the GAME's own present mode (bTearing needs
			// the base commit to be IMMEDIATE/MAILBOX, which a vsynced game is not):
			// "Allow tearing" + the host offering the protocol is enough.
			//
			// The hint is a STATE (fgtear::Hint, FrameGen/TearHint.h), not a per-paint
			// value: async from the first loop iteration the output timer paces the
			// output until it has been off for 250 ms, vblank-driven paints in between
			// included; an overlay or a fade is an immediate exception. The per-paint
			// predicate it replaces (timer-paced && !forced repaint && ...) flipped
			// the hint 22,995 times in 44 minutes whenever one paint in a few was a
			// forced repaint or a pass-through. A genuine forced repaint is therefore
			// NOT an exclusion here: on this backend the hint only tells the host how it
			// may schedule the buffer, it does not make the commit wait for anything
			// (see superdoc/features/backend-wayland.md, Tearing).
			const bool bHostTearOk = cv_tearing_enabled && GetBackend()->SupportsTearing() && bNestedWayland;
			const bool bFGWaits = FrameGen_WaitsForRefresh();
			const bool bFGHostAsync = bHostTearOk &&
				s_TearHint.Update( get_time_in_nanos(),
					// On a host found not to tear (FrameGen_HostVsync()) the output timer is
					// off, but the hint stays async so its feedback keeps telling whether the
					// host still ignores it (it does nothing there); otherwise the verdict
					// could never notice the host starting to tear (e.g. made fullscreen).
					bFGExtraPaced || ( bFGTimerPaced && FrameGen_HostVsync() && !fghost::GetConfig().pauseAtRefresh ),
					bNoTear || is_fading_out() || bFGWaits );
			// Real-frame tearing (the game's own async request) while frame generation
			// paces on the vblank timer: unchanged, per paint.
			const bool bFGTearPresent = bFGHostAsync ||
				( bFGTimerPaced && !bFGExtraPaced && bTearing &&
				!bNoTear && !bFGWaits && !nIgnoredOverlayRepaints && !is_fading_out() &&
				( !bForceRepaint || bFGOwnForce ) );
			// Auto V-Sync holds the game to the refresh on a host found not to tear despite the
			// tearing hint: the limited game reports FIFO, so bTearing is false, but the hint
			// must stay async or the verdict stops sampling and the limit could never lift when
			// the host starts to tear (e.g. made fullscreen). On such a host the hint does nothing.
			// Also for a limit held because gamescope composites its paints: a host that turns out
			// to tear lifts it (the proof below). Not for "tearing is not requested".
			const bool bAutoVsyncAsync = bHostTearOk && steamcompmgr_auto_vsync_fps() != 0 &&
				( s_eAutoVsyncCause == autovsync::Cause::HostVsync ||
				  ( bArrivalOn && s_eAutoVsyncCause == autovsync::Cause::Composites ) ) &&
				!bNoTear && !bFGWaits && !is_fading_out();
			// The hint for a game that asks for async, composited or not, whenever it paints (the
			// tick and forced repaints included): a state, so that it does not change with the
			// paint path, and the feedback of composited paints proves or disproves tearing.
			// It never makes a commit wait, and does nothing on a host that does not tear.
			const bool bGameAsync = bHostTearOk && bArrivalOn && !bVRR && !bFGTimerPaced &&
				bSurfaceWantsAsync && !bNoTear && !is_fading_out();

			bool bShouldPaint = false;

			//if ( GetBackend()->IsVisible() )
			if ( true )
			{
				switch ( eFlipType )
				{
					case FlipType::Normal:
					{
						bShouldPaint = bPaintTick && ( hasRepaint || hasRepaintNonBasePlane || bForceSyncFlip || bFGExtraDue );
						break;
					}

					case FlipType::Async:
					{
						bShouldPaint = hasRepaint || bFGExtraDue;

						if ( vblank && !bShouldPaint && hasRepaintNonBasePlane )
							nIgnoredOverlayRepaints++;

						break;
					}

					case FlipType::VRR:
					{
						bShouldPaint = hasRepaint;

						if ( bIsVBlankFromTimer )
						{
							if ( hasRepaintNonBasePlane )
							{
								if ( nIgnoredOverlayRepaints >= cv_adaptive_sync_overlay_cycles )
								{
									// If we hit vblank and we previously punted on drawing an overlay
									// we should go ahead and draw now.
									bShouldPaint = true;
								}
								else if ( !bShouldPaint )
								{
									// If we hit vblank (ie. fastest refresh cycle since last commit),
									// and we aren't painting and we have a pending overlay, then:
									// defer it until the next game update or next true vblank.
									if ( !cv_adaptive_sync_ignore_overlay )
										nIgnoredOverlayRepaints++;
								}
							}
						}

						// If we have a pending page flip and doing VRR, lets not do another...
						if ( GetBackend()->GetCurrentConnector() &&
							 GetBackend()->GetCurrentConnector()->PresentationFeedback().CurrentPresentsInFlight() != 0 )
							bShouldPaint = false;

						break;
					}
				}
			}
			else
			{
				bShouldPaint = false;
			}

			// Composited paints on arrival under tearing are bounded per refresh, nested only (VRR,
			// which always painted them on arrival, is left as it was);
			// tick and forced paints are not held back, so a held commit is never lost.
			static uint64_t s_ulLastPaint = 0;
			if ( bShouldPaint && bArrivalOn && bNestedWayland && !bFGTimerPaced && !bIsVBlankFromTimer && !bForceRepaint &&
			     eFlipType == FlipType::Async && GetVBlankTimer().WasCompositing() &&
			     g_nOutputRefresh > 0 &&
			     arrivalpaint::TooSoon( get_time_in_nanos(), s_ulLastPaint,
			                            gamescope::mHzToRefreshCycle( g_nOutputRefresh ), nArrivalComposite ) )
				bShouldPaint = false;

			if ( bShouldPaint )
			{
				// Genuine = something other than frame generation wants this paint.
				const bool bGenuineRepaint = hasRepaintNonBasePlane || is_fading_out() ||
					( bForceRepaint && !bFGOwnForce ) ||
					( hasRepaint && !s_FrameGen.bArrivalRepaint ) ||
					ulFGExtraTarget != 0;
				s_bFGPaintContentSet = false;   // FrameGen_PrePaint() sets it when it decides this paint
				const bool bFGSkip = FrameGen_PrePaint( pPaintFocus, bPaintTick, ulFGExtraTarget,
					FrameGen_CanExceedRefresh( bTearing && !bNoTear && !nIgnoredOverlayRepaints ),
					bGenuineRepaint );

				if ( !bFGSkip )
				{
					if ( mouselog::On() && pPaintFocus == GetCurrentFocus() )   // ritz_mouse_log `p`, frame generation on or off
					{
						const uint64_t ulLogNow = get_time_in_nanos();
						mouselog::LogPaint( ulLogNow, FrameGen_Layer0Id( pPaintFocus ), FrameGen_PresentTarget( bPaintTick, ulLogNow, ulFGExtraTarget ) );
					}
					s_ePaintCause = bIsVBlankFromTimer ? PaintCause_t::Tick : ulFGExtraTarget ? PaintCause_t::Extra : PaintCause_t::Other;
					// A paint without a timer wake-up: its draw time starts now, not at the last
					// wake-up, or the wake-up lead learns up to a whole refresh from it.
					if ( bArrivalOn && bNestedWayland && !bVRR && !bFGTimerPaced && !bIsVBlankFromTimer && !ulFGExtraTarget )
						g_SteamCompMgrVBlankTime.ulWakeupTime = get_time_in_nanos();
					s_ulLastPaint = get_time_in_nanos();
					{
						// The delay profiler's facts, before the paint changes them.
						const gamescope::VBlankScheduleTime &tick = g_SteamCompMgrVBlankTime.schedule;
						const bool bGameLayer = g_HeldCommits[ HELD_COMMIT_BASE ] != nullptr && g_HeldCommits[ HELD_COMMIT_BASE ]->feedback.has_value();
						const bool bTears = ( fghostshown::Get().bHostTears.load( std::memory_order_relaxed ) && !bFGWaits ) || fghostshown::Get().bTearsUnasked.load( std::memory_order_relaxed );
						const bool bTick = s_ePaintCause == PaintCause_t::Tick;
						const bool bMidway = fghost::RenderWanted();
						const int nRefresh = GetVBlankTimer().GetRefresh();
						s_DelayFacts = delaysave::FrameFacts{
							.eCause = bTick ? delaysave::Cause::Tick : ulFGExtraTarget ? delaysave::Cause::Extra : delaysave::Cause::Arrival,
							.bWakeOn = gamescope::vblank_measured_lead, .bOutputOn = cv_ritz_low_latency_output,
							.bVrr = bVRR,
							.bFrameGen = bMidway && fghost::GetConfig().enabled, .bBlur = bMidway && fghost::GetBlurConfig().enabled,
							.bWasComposited = GetVBlankTimer().WasCompositing(),
							.bTearing = cv_tearing_enabled && GetBackend()->SupportsTearing(),
							.bNested = bNestedWayland, .bAsyncGame = bSurfaceWantsAsync,
							.bOverlayUp = bHasOverlay || nIgnoredOverlayRepaints != 0,
							// Verdict samples: pictures sent with the tearing hint. Enough of them without a proof is a no.
							.eTears = bTears ? delaysave::Tears::Yes
								: fghostshown::Get().ulVerdictSamples.load( std::memory_order_relaxed ) >= 32 ? delaysave::Tears::No : delaysave::Tears::Unknown,
							.bTorn = !bNestedWayland && GetBackend()->SupportsTearing() && ( eFlipType == FlipType::Async || bFGTearPresent ),
							.bLimitFreed = s_bLimitFreed && bGameLayer, .bLimitQueues = s_bLimitQueues && bGameLayer,
							.ulWake = tick.ulScheduledWakeupPoint,
							.ulTarget = bTick && !bVRR ? tick.ulTargetVBlank : 0,
							.ulNextWake = GetVBlankTimer().NextArmedWake(),
							.ulRefresh = nRefresh > 0 ? gamescope::mHzToRefreshCycle( nRefresh ) : 0,
							.ulLead = tick.ulTargetVBlank - tick.ulScheduledWakeupPoint, .ulOtherLead = tick.ulOtherLead,
						};
					}
					paint_all( pPaintFocus, ( eFlipType == FlipType::Async && !bFGWaits ) || bFGTearPresent || bAutoVsyncAsync || bGameAsync );
					// How long this kind of paint takes, from its start to the hand-over (paint_all() waits for the GPU).
					s_FrameGen.ulPaintEnd = get_time_in_nanos();
					if ( const uint64_t ulStart = std::exchange( s_FrameGen.ulPaintStart, 0 ) )
						s_FrameGen.headStart.Took( s_FrameGen.ePaintKind, double( s_FrameGen.ulPaintEnd - ulStart ) / 1e6 );
					// Auto V-Sync: was this paint one the loop never flips async, whatever the
					// game asks (composited, or an overlay window up)? See AutoVsync.h.
					s_AutoVsyncGate.Note( get_time_in_nanos(), bHasOverlay || ( GetVBlankTimer().WasCompositing() && !bHostTears ) );

					bPainted = true;
				}
			}
		}

		if ( vblank && g_bUpdateForwardedVROverlays )
		{
			ForwardVROverlayTargets();

			g_bUpdateForwardedVROverlays = false;

			bPainted = true;
		}

		if ( bPainted )
		{
			GetBackend()->OnEndFrame();

			hasRepaint = false;
			hasRepaintNonBasePlane = false;
			nIgnoredOverlayRepaints = 0;

			// After the clear above, never before: see FrameGen_PostPaint().
			FrameGen_PostPaint();

			{
				gamescope::CScriptScopedLock script;
				script.Manager().CallHook( "OnPostPaint" );
			}
		}

		// Frame generation's output timer, if it paces the output right now (a
		// no-op, and no timer armed, otherwise).
		FrameGen_ArmExtraTimer( hasRepaint || hasRepaintNonBasePlane || g_bForceRepaint.load() || is_fading_out(),
			fghost::Active() ? FrameGen_Layer0Id( GetCurrentFocus() ) : 0 );

		GetVBlankTimer().DisarmDrawSample();   // a later paint is not the first after a wake-up
		s_ePaintCause = PaintCause_t::Other;

		StatusLine_Tick();   // ritz_status: no-op while 0

		if ( bIsVBlankFromTimer )
		{
			s_Status.ulTimerTicks++;
			// Pre-emptively re-arm the vblank timer if it
			// isn't already re-armed.
			//
			// Juuust in case pageflip handler doesn't happen
			// so we don't stop vblanking forever.
			GetVBlankTimer().ArmNextVBlank( true );
		}

#if HAVE_PIPEWIRE
		// Drive on vblank, not the timer: under VRR the timer starves (page flips re-arm it).
		if ( vblank && pipewire_is_streaming() )
			paint_pipewire();
#endif

		update_vrr_atoms(root_ctx, false, &flush_root);

		// See ApplyDefaultCursorPolicy()'s comment: this is the deferred
		// half of the "Use everywhere" toggle, and this is the one place on
		// the steamcompmgr thread that's guaranteed to run every frame
		// regardless of which ctx (if any) currently has focus.
		ProcessPendingCursorFallbackPolicy();
		ReconcileSteamOverlayDummy( false );

		if (GetCurrentFocus() && GetCurrentFocus()->cursor)
		{
			GetCurrentFocus()->cursor->checkSuspension();

			if (GetCurrentFocus()->cursor->needs_server_flush())
			{
				flush_root = true;
				GetCurrentFocus()->cursor->inform_flush();
			}
		}

		if (flush_root)
		{
			XFlush(root_ctx->dpy);
		}

		vulkan_garbage_collect();

		// Duplicate release points of commits without a new buffer whose buffer is no longer in use.
		ReleaseParkedReleasePoints();

		vblank = false;
	}

	steamcompmgr_exit();
}

struct wlr_surface *steamcompmgr_get_server_input_surface( size_t idx )
{
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( idx );
	if ( server && server->ctx && server->ctx->focus.inputFocusWindow && server->ctx->focus.inputFocusWindow->xwayland().surface.main_surface )
		return server->ctx->focus.inputFocusWindow->xwayland().surface.main_surface;
	return NULL;
}

struct wlserver_x11_surface_info *lookup_x11_surface_info_from_xid( gamescope_xwayland_server_t *xwayland_server, uint32_t xid )
{
	if ( !xwayland_server )
		return nullptr;

	if ( !xwayland_server->ctx )
		return nullptr;

	// Lookup children too so we can get the window
	// and go back to it's top-level parent.
	// The xwayland bypass layer does this as we can have child windows
	// that cover the whole parent.
	std::unique_lock lock( xwayland_server->ctx->list_mutex );
	steamcompmgr_win_t *w = find_win( xwayland_server->ctx.get(), xid, true );
	if ( !w )
		return nullptr;

	return &w->xwayland().surface;
}

MouseCursor *steamcompmgr_get_current_cursor()
{
	global_focus_t *pFocus = GetCurrentFocus();
	if ( !pFocus )
		return nullptr;

	return pFocus->cursor;
}

MouseCursor *steamcompmgr_get_server_cursor(uint32_t idx)
{
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( idx );
	if ( server && server->ctx )
		return  server->ctx->cursor.get();
	return nullptr;
}
