#include "DelayProfile.h"
#include "backend.h"
#include "ArrivalPaint.h"
#include "rendervulkan.hpp"
#include "wlserver.hpp"
#include "vblankmanager.hpp"
#include "steamcompmgr.hpp"
#include "ForceGrab.h"
#include "edid.h"
#include "Utils/Defer.h"
#include "Utils/TaskbarIcon.h"
#include "Utils/Algorithm.h"
#include "convar.h"
#include "refresh_rate.h"
#include "waitable.h"
#include "Utils/TempFiles.h"
#include "Clipboard/ClipboardSync.h"
#include "Clipboard/WaylandDataControl.h"
#include "Config/ConfigManager.h"
#include "FrameGen/FrameGenHost.h"
namespace gamescope::overlay { bool LiveView_Wanted(); }   // Overlay/LiveViewRecord.h
#include "FrameGen/HostShown.h"
#include "Overlay/Diagnostics.h"

#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <csignal>
#include <sys/mman.h>
#include <poll.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <libdecor.h>

#include "wlr_begin.hpp"
#include <wayland-client.h>
#include <xdg-shell-client-protocol.h>
#include <linux-dmabuf-v1-client-protocol.h>
#include <viewporter-client-protocol.h>
#include <single-pixel-buffer-v1-client-protocol.h>
#include <presentation-time-client-protocol.h>
#include <frog-color-management-v1-client-protocol.h>
#include <color-management-v1-client-protocol.h>
#include <pointer-constraints-unstable-v1-client-protocol.h>
#include <relative-pointer-unstable-v1-client-protocol.h>
#include <keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h>
#include <primary-selection-unstable-v1-client-protocol.h>
#include <fractional-scale-v1-client-protocol.h>
#include <tearing-control-v1-client-protocol.h>
#include <xdg-toplevel-icon-v1-client-protocol.h>
#include <ext-data-control-v1-client-protocol.h>
#include <wlr-data-control-unstable-v1-client-protocol.h>
#include "wlr_end.hpp"

#include "drm_include.h"

#define WL_FRACTIONAL_SCALE_DENOMINATOR 120

extern int g_nPreferredOutputWidth;
extern int g_nPreferredOutputHeight;
extern uint32_t g_nScreenWidth;
extern uint32_t g_nScreenHeight;
extern bool g_bForceHDR10OutputDebug;
extern bool g_bBorderlessOutputWindow;
extern gamescope::ConVar<bool> cv_adaptive_sync;

extern gamescope::ConVar<bool> cv_composite_force;
extern bool g_bColorSliderInUse;
extern bool fadingOut;
bool vulkan_user_effect_active(); // rendervulkan.hpp

using namespace std::literals;

static LogScope xdg_log( "xdg_backend" );

static const char *GAMESCOPE_proxy_tag = "gamescope-proxy";
static const char *GAMESCOPE_plane_tag = "gamescope-plane";
static const char *GAMESCOPE_toplevel_tag = "gamescope-toplevel";

template <typename Func, typename... Args>
auto CallWithAllButLast(Func pFunc, Args&&... args)
{
    auto Forwarder = [&] <typename Tuple, size_t... idx> (Tuple&& tuple, std::index_sequence<idx...>)
    {
        return pFunc(std::get<idx>(std::forward<Tuple>(tuple))...);
    };
    return Forwarder(std::forward_as_tuple(args...), std::make_index_sequence<sizeof...(Args) - 1>());
}

static inline uint32_t WaylandScaleToPhysical( uint32_t pValue, uint32_t pFactor ) {
    return pValue * pFactor / WL_FRACTIONAL_SCALE_DENOMINATOR;
}
static inline uint32_t WaylandScaleToLogical( uint32_t pValue, uint32_t pFactor ) {
    return div_roundup( pValue * WL_FRACTIONAL_SCALE_DENOMINATOR, pFactor );
}

[[maybe_unused]] static bool IsGamescopeProxy( void *pProxy ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	if ( !pProxy )
		return false;

	const char* const* pTag = wl_proxy_get_tag( (wl_proxy *)pProxy );

	return pTag == &GAMESCOPE_proxy_tag ||
		pTag == &GAMESCOPE_plane_tag ||
		pTag == &GAMESCOPE_toplevel_tag;
}

[[maybe_unused]] static bool IsGamescopePlane( wl_surface *pSurface ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	if ( !pSurface )
		return false;
	const char* const* pTag = wl_proxy_get_tag( (wl_proxy *)pSurface );

	return pTag == &GAMESCOPE_plane_tag ||
		pTag == &GAMESCOPE_toplevel_tag;
}

static bool IsGamescopeToplevel( wl_surface *pSurface ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	return pSurface && (wl_proxy_get_tag( (wl_proxy *)pSurface ) == &GAMESCOPE_toplevel_tag);
}

#define WAYLAND_NULL() []<typename... Args> ( void *pData, Args... args ) { }
#define WAYLAND_USERDATA_TO_THIS(type, name) []<typename... Args> ( void *pData, Args... args ) { type *pThing = (type *)pData; pThing->name( std::forward<Args>(args)... ); }

// Libdecor puts its userdata ptr at the end... how fun! I shouldn't have spent so long writing this total atrocity to mankind.
#define LIBDECOR_USERDATA_TO_THIS(type, name) []<typename... Args> ( Args... args ) { type *pThing = (type *)std::get<sizeof...(Args)-1>(std::forward_as_tuple(args...)); CallWithAllButLast([&]<typename... Args2>(Args2... args2){ pThing->name(std::forward<Args2>(args2)...); }, std::forward<Args>(args)...); }

extern gamescope::ConVar<bool> cv_hdr_enabled;

namespace gamescope
{
    extern std::shared_ptr<INestedHints::CursorInfo> GetX11HostCursor();

    gamescope::ConVar<bool> cv_wayland_mouse_warp_without_keyboard_focus( "wayland_mouse_warp_without_keyboard_focus", true, "Should we only forward mouse warps to the app when we have keyboard focus?" );
    gamescope::ConVar<bool> cv_wayland_mouse_relmotion_without_keyboard_focus( "wayland_mouse_relmotion_without_keyboard_focus", false, "Should we only forward mouse relative motion to the app when we have keyboard focus?" );
    gamescope::ConVar<bool> cv_wayland_use_modifiers( "wayland_use_modifiers", true, "Use DMA-BUF modifiers?" );
    // Test hook for the host-vsync verdict (HostShown.h): headless sway never reports the VSYNC kind flag.
    gamescope::ConVar<int> cv_ritz_host_vsync_test( "ritz_host_vsync_test", -1,
        "Test only: -1 measure the host (default); 0 / 1 report a tearing / vsync host while the tearing hint is async." );

    gamescope::ConVar<float> cv_wayland_hdr10_saturation_scale( "wayland_hdr10_saturation_scale", 1.0, "Saturation scale for HDR10 content by gamut expansion. 1.0 - 1.2 is a good range to play with." );

    class CWaylandConnector;
    class CWaylandPlane;
    class CWaylandBackend;
    class CWaylandFb;

    struct WaylandPlaneState
    {
        wl_buffer *pBuffer;
        // The Fb that owns pBuffer, so CWaylandPlane::Present() can take and
        // hold a reference for exactly as long as THIS surface has the buffer
        // attached. See the comment there.
        CWaylandFb *pFb = nullptr;
        int32_t nDestX;
        int32_t nDestY;
        double flSrcX;
        double flSrcY;
        double flSrcWidth;
        double flSrcHeight;
        int32_t nDstWidth;
        int32_t nDstHeight;
        GamescopeAppTextureColorspace eColorspace;
        std::shared_ptr<gamescope::BackendBlob> pHDRMetadata;
        bool bOpaque;
        uint32_t uFractionalScale;
    };

    inline std::optional<WaylandPlaneState> ClipPlane( const WaylandPlaneState &state )
    {
        int32_t nClippedDstWidth  = std::min<int32_t>( g_nOutputWidth,  state.nDstWidth  + state.nDestX ) - state.nDestX;
        int32_t nClippedDstHeight = std::min<int32_t>( g_nOutputHeight, state.nDstHeight + state.nDestY ) - state.nDestY;

        // A plane that starts past the edge of the output clips away to nothing.
        // Viewport source and destination sizes must be positive, so present no buffer at all.
        if ( nClippedDstWidth <= 0 || nClippedDstHeight <= 0 )
            return std::nullopt;

        double flClippedSrcWidth  = state.flSrcWidth  * ( nClippedDstWidth  / double( state.nDstWidth ) );
        double flClippedSrcHeight = state.flSrcHeight * ( nClippedDstHeight / double( state.nDstHeight ) );

        WaylandPlaneState outState = state;
        outState.nDstWidth   = nClippedDstWidth;
        outState.nDstHeight  = nClippedDstHeight;
        outState.flSrcWidth  = flClippedSrcWidth;
        outState.flSrcHeight = flClippedSrcHeight;
        return outState;
    }

    static int CreateShmBuffer( uint32_t uSize, void *pData )
    {
        char szShmBufferPath[ PATH_MAX ];
        int nFd = MakeTempFile( szShmBufferPath, k_szGamescopeTempShmTemplate );
        if ( nFd < 0 )
            return -1;

        if ( ftruncate( nFd, uSize ) < 0 )
        {
            close( nFd );
            return -1;
        }

        if ( pData )
        {
            void *pMappedData = mmap( nullptr, uSize, PROT_READ | PROT_WRITE, MAP_SHARED, nFd, 0 );
            if ( pMappedData == MAP_FAILED )
            {
                close( nFd );
                return -1;
            }
            defer( munmap( pMappedData, uSize ) );

            memcpy( pMappedData, pData, uSize );
        }

        return nFd;
    }

    struct WaylandPlaneColorState
    {
        GamescopeAppTextureColorspace eColorspace;
        std::shared_ptr<gamescope::BackendBlob> pHDRMetadata;

        bool operator ==( const WaylandPlaneColorState &other ) const = default;
        bool operator !=( const WaylandPlaneColorState &other ) const = default;
    };

    class CWaylandPlane
    {
    public:
        CWaylandPlane( CWaylandConnector *pBackend );
        ~CWaylandPlane();

        bool Init( CWaylandPlane *pParent, CWaylandPlane *pSiblingBelow );

        uint32_t GetScale() const;

        void Present( std::optional<WaylandPlaneState> oState );
        void Present( const FrameInfo_t::Layer_t *pLayer );

        void CommitLibDecor( libdecor_configuration *pConfiguration );
        void Commit();
        // wp_tearing_control_v1: the NEXT Commit() of this surface asks the
        // host to show the buffer without waiting for a refresh (bAsync) or on
        // the next one. Sent only when it changes. A no-op when the host does
        // not offer the protocol. Toplevel only -- see SupportsTearing().
        void SetPresentationHint( bool bAsync );
        // INestedHints::RequestOutputSize(): make the next Commit() send a
        // libdecor state carrying the (already updated) g_nOutputWidth/Height,
        // the same way LibDecor_Frame_Commit() re-arms one.
        void RequestDecorCommit() { m_bNeedsDecorCommit = true; }

        wl_surface *GetSurface() const { return m_pSurface; }
        libdecor_frame *GetFrame() const { return m_pFrame; }
        xdg_toplevel *GetXdgToplevel() const;

        std::optional<WaylandPlaneState> GetCurrentState() { std::unique_lock lock( m_PlaneStateLock ); return m_oCurrentPlaneState; }

        void UpdateVRRRefreshRate();

    private:

        void Wayland_Surface_Enter( wl_surface *pSurface, wl_output *pOutput );
        void Wayland_Surface_Leave( wl_surface *pSurface, wl_output *pOutput );
        static const wl_surface_listener s_SurfaceListener;

        void LibDecor_Frame_Configure( libdecor_frame *pFrame, libdecor_configuration *pConfiguration );
        void LibDecor_Frame_Close( libdecor_frame *pFrame );
        void LibDecor_Frame_Commit( libdecor_frame *pFrame );
        void LibDecor_Frame_DismissPopup( libdecor_frame *pFrame, const char *pSeatName );
        static libdecor_frame_interface s_LibDecorFrameInterface;

        void Wayland_PresentationFeedback_SyncOutput( struct wp_presentation_feedback *pFeedback, wl_output *pOutput );
        void Wayland_PresentationFeedback_Presented( struct wp_presentation_feedback *pFeedback, uint32_t uTVSecHi, uint32_t uTVSecLo, uint32_t uTVNSec, uint32_t uRefresh, uint32_t uSeqHi, uint32_t uSeqLo, uint32_t uFlags );
        void Wayland_PresentationFeedback_Discarded( struct wp_presentation_feedback *pFeedback );
        static const wp_presentation_feedback_listener s_PresentationFeedbackListener;

        void Wayland_FrogColorManagedSurface_PreferredMetadata(
            frog_color_managed_surface *pFrogSurface,
            uint32_t uTransferFunction,
            uint32_t uOutputDisplayPrimaryRedX,
            uint32_t uOutputDisplayPrimaryRedY,
            uint32_t uOutputDisplayPrimaryGreenX,
            uint32_t uOutputDisplayPrimaryGreenY,
            uint32_t uOutputDisplayPrimaryBlueX,
            uint32_t uOutputDisplayPrimaryBlueY,
            uint32_t uOutputWhitePointX,
            uint32_t uOutputWhitePointY,
            uint32_t uMaxLuminance,
            uint32_t uMinLuminance,
            uint32_t uMaxFullFrameLuminance );
        static const frog_color_managed_surface_listener s_FrogColorManagedSurfaceListener;

        void Wayland_WPColorManagementSurfaceFeedback_PreferredChanged( wp_color_management_surface_feedback_v1 *pColorManagementSurface, unsigned int data );
        static const wp_color_management_surface_feedback_v1_listener s_WPColorManagementSurfaceListener;
        void UpdateWPPreferredColorManagement();

        void Wayland_WPImageDescriptionInfo_Done( wp_image_description_info_v1 *pImageDescInfo );
        void Wayland_WPImageDescriptionInfo_ICCFile( wp_image_description_info_v1 *pImageDescInfo, int32_t nICCFd, uint32_t uICCSize );
        void Wayland_WPImageDescriptionInfo_Primaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY );
        void Wayland_WPImageDescriptionInfo_PrimariesNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uPrimaries );
        void Wayland_WPImageDescriptionInfo_TFPower( wp_image_description_info_v1 *pImageDescInfo, uint32_t uExp);
        void Wayland_WPImageDescriptionInfo_TFNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uTF);
        void Wayland_WPImageDescriptionInfo_Luminances( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum, uint32_t uRefLum );
        void Wayland_WPImageDescriptionInfo_TargetPrimaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY );
        void Wayland_WPImageDescriptionInfo_TargetLuminance( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum );
        void Wayland_WPImageDescriptionInfo_Target_MaxCLL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxCLL );
        void Wayland_WPImageDescriptionInfo_Target_MaxFALL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxFALL );
        static const wp_image_description_info_v1_listener s_ImageDescriptionInfoListener;

        void Wayland_FractionalScale_PreferredScale( wp_fractional_scale_v1 *pFractionalScale, uint32_t uScale );
        static const wp_fractional_scale_v1_listener s_FractionalScaleListener;

        CWaylandConnector *m_pConnector = nullptr;
        CWaylandBackend *m_pBackend = nullptr;

        CWaylandPlane *m_pParent = nullptr;
        wl_surface *m_pSurface = nullptr;
        wp_viewport *m_pViewport = nullptr;
        frog_color_managed_surface *m_pFrogColorManagedSurface = nullptr;
        wp_color_management_surface_v1 *m_pWPColorManagedSurface = nullptr;
        wp_color_management_surface_feedback_v1 *m_pWPColorManagedSurfaceFeedback = nullptr;
        wp_fractional_scale_v1 *m_pFractionalScale = nullptr;
        wp_tearing_control_v1 *m_pTearingControl = nullptr;
        // Last hint sent. The protocol's own default (until set) is vsync.
        bool m_bSentAsyncHint = false;
        fghostshown::VsyncVerdict m_VsyncVerdict;
        arrivalpaint::TearProof m_TearProof;
        arrivalpaint::TearProof m_TearProofUnasked;   // commits without the async hint (fghostshown::bTearsUnasked)
        // Content time of each commit with a feedback object, in commit order (the judder
        // measure, FrameGen/Judder.h). Presented and discarded both consume their entry.
        std::mutex m_FeedbackContentMutex;
        std::deque<std::pair<struct wp_presentation_feedback *, uint64_t>> m_FeedbackContent;
        uint64_t TakeFeedbackContent( struct wp_presentation_feedback *pFeedback );
        // The same commits' send time and whether they attached no new buffer (the
        // `status: timer` line's latency and same-buffer counts), whether they show a new game frame
        // and the refresh they were painted for (the delay profiler), under the same mutex.
        struct FeedbackCommit_t { struct wp_presentation_feedback *pFeedback; uint64_t ulCommitNs; bool bNoNewBuffer; bool bAsync; bool bNewFrame; uint64_t ulTargetNs; };
        std::deque<FeedbackCommit_t> m_FeedbackCommit;
        std::optional<FeedbackCommit_t> TakeFeedbackCommit( struct wp_presentation_feedback *pFeedback );
        wl_subsurface *m_pSubsurface = nullptr;
        libdecor_frame *m_pFrame = nullptr;
        libdecor_window_state m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;
        std::vector<wl_output *> m_pOutputs;
        bool m_bNeedsDecorCommit = false;
        uint32_t m_uFractionalScale = 120;
        bool m_bHasRecievedScale = false;

        std::optional<WaylandPlaneColorState> m_ColorState{};
        float m_flPreviousSaturationScale = 1.0f;
        wp_image_description_v1 *m_pCurrentImageDescription = nullptr;

        std::mutex m_PlaneStateLock;
        std::optional<WaylandPlaneState> m_oCurrentPlaneState;
        // The buffer wl_surface_attach() last put on m_pSurface, maintained at
        // the attach call sites themselves rather than inferred from
        // m_oCurrentPlaneState. See Present()'s comment.
        wl_buffer *m_pAttachedBuffer = nullptr;
    };
    const wl_surface_listener CWaylandPlane::s_SurfaceListener =
    {
        .enter = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_Surface_Enter ),
        .leave = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_Surface_Leave ),
        .preferred_buffer_scale = WAYLAND_NULL(),
        .preferred_buffer_transform = WAYLAND_NULL(),
    };
    // Can't be const, libdecor api bad...
    libdecor_frame_interface CWaylandPlane::s_LibDecorFrameInterface =
    {
	    .configure     = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Configure ),
        .close         = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Close ),
        .commit        = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Commit ),
        .dismiss_popup = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_DismissPopup ),
    };
    const wp_presentation_feedback_listener CWaylandPlane::s_PresentationFeedbackListener =
    {
        .sync_output = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_PresentationFeedback_SyncOutput ),
        .presented   = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_PresentationFeedback_Presented ),
        .discarded   = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_PresentationFeedback_Discarded ),
    };
    const frog_color_managed_surface_listener CWaylandPlane::s_FrogColorManagedSurfaceListener =
    {
        .preferred_metadata = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_FrogColorManagedSurface_PreferredMetadata ),
    };
    const wp_color_management_surface_feedback_v1_listener CWaylandPlane::s_WPColorManagementSurfaceListener =
    {
        .preferred_changed = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPColorManagementSurfaceFeedback_PreferredChanged ),
    };
    const wp_image_description_info_v1_listener CWaylandPlane::s_ImageDescriptionInfoListener =
    {
        .done = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Done ),
        .icc_file = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_ICCFile ),
        .primaries = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Primaries ),
        .primaries_named = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_PrimariesNamed ),
        .tf_power = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TFPower ),
        .tf_named = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TFNamed ),
        .luminances = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Luminances ),
        .target_primaries = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TargetPrimaries ),
        .target_luminance = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TargetLuminance ),
        .target_max_cll = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Target_MaxCLL ),
        .target_max_fall = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Target_MaxFALL ),
    };
    const wp_fractional_scale_v1_listener CWaylandPlane::s_FractionalScaleListener =
    {
        .preferred_scale = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_FractionalScale_PreferredScale ),
    };

    enum WaylandModifierIndex
    {
        GAMESCOPE_WAYLAND_MOD_CTRL,
        GAMESCOPE_WAYLAND_MOD_SHIFT,
        GAMESCOPE_WAYLAND_MOD_ALT,
        GAMESCOPE_WAYLAND_MOD_META, // Super
        GAMESCOPE_WAYLAND_MOD_NUM,
        GAMESCOPE_WAYLAND_MOD_CAPS,

        GAMESCOPE_WAYLAND_MOD_COUNT,
    };

    constexpr const char *WaylandModifierToXkbModifierName( WaylandModifierIndex eIndex )
    {
        switch ( eIndex )
        {
            case GAMESCOPE_WAYLAND_MOD_CTRL:
                return XKB_MOD_NAME_CTRL;
            case GAMESCOPE_WAYLAND_MOD_SHIFT:
                return XKB_MOD_NAME_SHIFT;
            case GAMESCOPE_WAYLAND_MOD_ALT:
                return XKB_MOD_NAME_ALT;
            case GAMESCOPE_WAYLAND_MOD_META:
                return XKB_MOD_NAME_LOGO;
            case GAMESCOPE_WAYLAND_MOD_NUM:
                return XKB_MOD_NAME_NUM;
            case GAMESCOPE_WAYLAND_MOD_CAPS:
                return XKB_MOD_NAME_CAPS;
            default:
                return "Unknown";
        }
    }

    struct WaylandOutputInfo
    {
        int32_t nRefresh = 60;
        int32_t nScale = 1;
        // The output's current mode (WL_OUTPUT_MODE_CURRENT) in physical pixels,
        // before its transform; 0 until the compositor has said.
        int32_t nWidth = 0;
        int32_t nHeight = 0;
        int32_t nTransform = 0;
    };


    class CWaylandConnector final : public CBaseBackendConnector, public INestedHints
    {
    public:
        CWaylandConnector( CWaylandBackend *pBackend, uint64_t ulVirtualConnectorKey );
        virtual ~CWaylandConnector();

        bool UpdateEdid();
        bool Init();
        void SetFullscreen( bool bFullscreen ); // Thread safe, can be called from the input thread.
        void UpdateFullscreenState();


        bool HostCompositorIsCurrentlyVRR() const { return m_bHostCompositorIsCurrentlyVRR; }
        void SetHostCompositorIsCurrentlyVRR( bool bActive )
        {
            m_bHostCompositorIsCurrentlyVRR = bActive;
            fghostshown::Get().bHostVrr.store( bActive, std::memory_order_relaxed );   // the `status:` line
        }
        bool CurrentDisplaySupportsVRR() const { return HostCompositorIsCurrentlyVRR(); }
        CWaylandBackend *GetBackend() const { return m_pBackend; }

        /////////////////////
        // IBackendConnector
        /////////////////////

        virtual int Present( const FrameInfo_t *pFrameInfo, bool bAsync ) override;
        bool ScanoutBlockWanted() const;
        void PresentScanoutBlocker( CWaylandPlane &plane );

        virtual gamescope::GamescopeScreenType GetScreenType() const override;
        virtual GamescopePanelOrientation GetCurrentOrientation() const override;
        virtual bool SupportsHDR() const override;
        virtual bool IsHDRActive() const override;
        virtual const BackendConnectorHDRInfo &GetHDRInfo() const override;
        virtual bool IsVRRActive() const override;
        virtual std::span<const BackendMode> GetModes() const override;

        virtual bool SupportsVRR() const override;

        virtual std::span<const uint8_t> GetRawEDID() const override;
        virtual std::span<const uint32_t> GetValidDynamicRefreshRates() const override;

        virtual void GetNativeColorimetry(
            bool bHDR10,
            displaycolorimetry_t *displayColorimetry, EOTF *displayEOTF,
            displaycolorimetry_t *outputEncodingColorimetry, EOTF *outputEncodingEOTF ) const override;

        virtual const char *GetName() const override
        {
            return "Wayland";
        }
        virtual const char *GetMake() const override
        {
            return "Gamescope";
        }
        virtual const char *GetModel() const override
        {
            return "Virtual Display";
        }

        virtual INestedHints *GetNestedHints() override
        {
            return this;
        }

        ///////////////////
        // INestedHints
        ///////////////////

        virtual void SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info ) override;
        virtual void SetRelativeMouseMode( bool bRelative ) override;
        virtual void SetVisible( bool bVisible ) override;
        virtual bool PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere ) override;
        virtual void SetTitle( std::shared_ptr<std::string> szTitle ) override;
        virtual void SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels ) override;
        virtual void SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection ) override;
        virtual const char *GetClipboardSyncStatus() const override;
        virtual void RequestOutputSize( uint32_t uWidth, uint32_t uHeight ) override;

        // input.general's "Force grab keyboard" row (PanelInput.cpp) -- not
        // an INestedHints override (that interface has no keyboard-grab
        // hook), just a plain method this connector's own surface + the
        // backend's seat implement the request with. Called from Init()
        // (startup) and from WaylandBackend_SetKeyboardGrabbed() (live,
        // main.cpp's ritz_apply_config_live() and PanelInput.cpp). No-op if
        // the host compositor never advertised
        // zwp_keyboard_shortcuts_inhibit_manager_v1 -- see
        // GetKeyboardGrabStatus() and superdoc/features/input-general.md.
        void SetKeyboardGrabbed( bool bGrabbed );
    private:

        friend CWaylandPlane;

        BackendConnectorHDRInfo m_HDRInfo{};
        uint32_t m_uReferenceLuminance = 203;
        uint32_t m_uMaxTargetLuminance = 203;
        displaycolorimetry_t m_DisplayColorimetry = displaycolorimetry_709;
        std::vector<uint8_t> m_FakeEdid;

        CWaylandBackend *m_pBackend = nullptr;

        CWaylandPlane m_Planes[8];
        bool m_bVisible = true;
        std::atomic<bool> m_bDesiredFullscreenState = { false };

        bool m_bHostCompositorIsCurrentlyVRR = false;

        // The toplevel's current app_id (see SetIcon()).
        std::string m_szAppId = "gamescope";
        // Last non-empty game title SetTitle() saw; a null title never clears it.
        std::string m_szLastTitle;
    };

    class CWaylandFb final : public CBaseBackendFb
    {
    public:
        CWaylandFb( CWaylandBackend *pBackend, wl_buffer *pHostBuffer );
        ~CWaylandFb();

        void OnCompositorAcquire();
        void OnCompositorRelease();

        wl_buffer *GetHostBuffer() const { return m_pHostBuffer; }
        wlr_buffer *GetClientBuffer() const { return m_pClientBuffer; }

        void Wayland_Buffer_Release( wl_buffer *pBuffer );
        static const wl_buffer_listener s_BufferListener;

    private:
        CWaylandBackend *m_pBackend = nullptr;
        wl_buffer *m_pHostBuffer = nullptr;
        wlr_buffer *m_pClientBuffer = nullptr;
        // How many times this buffer is currently attached-and-committed to a host
        // surface. The host sends one wl_buffer.release per attach+commit, and
        // gamescope can have the same buffer live on several planes (or re-present it
        // on the same plane) at once, so this has to be a count -- see the comment on
        // OnCompositorAcquire().
        uint32_t m_uCompositorAcquisitions = 0;
    };
    const wl_buffer_listener CWaylandFb::s_BufferListener =
    {
        .release = WAYLAND_USERDATA_TO_THIS( CWaylandFb, Wayland_Buffer_Release ),
    };

    class CWaylandInputThread
    {
    public:
        CWaylandInputThread();
        ~CWaylandInputThread();

        bool Init( CWaylandBackend *pBackend );

        void ThreadFunc();

        // This is only shared_ptr because it works nicely
        // with std::atomic, std::any and such and makes it very easy.
        //
        // It could be a std::unique_ptr if you added a mutex,
        // but I didn't seem it worth it.
        template <typename T>
        std::shared_ptr<T> QueueLaunder( T* pObject );

        void SetRelativePointer( bool bRelative );

    private:

        void HandleKey( uint32_t uKey, bool bPressed );

        CWaylandBackend *m_pBackend = nullptr;

        CWaiter<4> m_Waiter;

        std::thread m_Thread;
        std::atomic<bool> m_bInitted = { false };

        uint32_t m_uPointerEnterSerial = 0;
        bool m_bMouseEntered = false;
        bool m_bKeyboardEntered = false;

        wl_event_queue *m_pQueue = nullptr;
        std::shared_ptr<wl_display> m_pDisplayWrapper;

        wl_seat *m_pSeat = nullptr;
        wl_keyboard *m_pKeyboard = nullptr;
        wl_pointer *m_pPointer = nullptr;
        wl_touch *m_pTouch = nullptr;
        zwp_relative_pointer_manager_v1 *m_pRelativePointerManager = nullptr;

        uint32_t m_uFakeTimestamp = 0;

        xkb_context *m_pXkbContext = nullptr;
        xkb_keymap *m_pXkbKeymap = nullptr;

        uint32_t m_uKeyModifiers = 0;
        uint32_t m_uModMask[ GAMESCOPE_WAYLAND_MOD_COUNT ];

        double m_flScrollAccum[2] = { 0.0, 0.0 };
        uint32_t m_uAxisSource = WL_POINTER_AXIS_SOURCE_WHEEL;

		wl_surface *m_pCurrentCursorSurface = nullptr;

        std::optional<wl_fixed_t> m_ofPendingCursorX;
        std::optional<wl_fixed_t> m_ofPendingCursorY;

        std::atomic<std::shared_ptr<zwp_relative_pointer_v1>> m_pRelativePointer = nullptr;
        std::unordered_set<uint32_t> m_uScancodesHeld;

        void Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion );
        static const wl_registry_listener s_RegistryListener;

        void Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities );
        void Wayland_Seat_Name( wl_seat *pSeat, const char *pName );
        static const wl_seat_listener s_SeatListener;

        void Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface );
        void Wayland_Pointer_Motion( wl_pointer *pPointer, uint32_t uTime, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Button( wl_pointer *pPointer, uint32_t uSerial, uint32_t uTime, uint32_t uButton, uint32_t uState );
        void Wayland_Pointer_Axis( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis, wl_fixed_t fValue );
        void Wayland_Pointer_Axis_Source( wl_pointer *pPointer, uint32_t uAxisSource );
        void Wayland_Pointer_Axis_Stop( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis );
        void Wayland_Pointer_Axis_Discrete( wl_pointer *pPointer, uint32_t uAxis, int32_t nDiscrete );
        void Wayland_Pointer_Axis_Value120( wl_pointer *pPointer, uint32_t uAxis, int32_t nValue120 );
        void Wayland_Pointer_Frame( wl_pointer *pPointer );
        static const wl_pointer_listener s_PointerListener;

        void Wayland_Keyboard_Keymap( wl_keyboard *pKeyboard, uint32_t uFormat, int32_t nFd, uint32_t uSize );
        void Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys );
        void Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface );
        void Wayland_Keyboard_Key( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uTime, uint32_t uKey, uint32_t uState );
        void Wayland_Keyboard_Modifiers( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uModsDepressed, uint32_t uModsLatched, uint32_t uModsLocked, uint32_t uGroup );
        void Wayland_Keyboard_RepeatInfo( wl_keyboard *pKeyboard, int32_t nRate, int32_t nDelay );
        static const wl_keyboard_listener s_KeyboardListener;

	    void Wayland_RelativePointer_RelativeMotion( zwp_relative_pointer_v1 *pRelativePointer, uint32_t uTimeHi, uint32_t uTimeLo, wl_fixed_t fDx, wl_fixed_t fDy, wl_fixed_t fDxUnaccel, wl_fixed_t fDyUnaccel );
        static const zwp_relative_pointer_v1_listener s_RelativePointerListener;
    };
    const wl_registry_listener CWaylandInputThread::s_RegistryListener =
    {
        .global        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Registry_Global ),
        .global_remove = WAYLAND_NULL(),
    };
    const wl_seat_listener CWaylandInputThread::s_SeatListener =
    {
        .capabilities = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Seat_Capabilities ),
        .name         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Seat_Name ),
    };
    const wl_pointer_listener CWaylandInputThread::s_PointerListener =
    {
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Leave ),
        .motion        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Motion ),
        .button        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Button ),
        .axis          = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis ),
        .frame         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Frame ),
        .axis_source   = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Source ),
        .axis_stop     = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Stop ),
        .axis_discrete = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Discrete ),
        .axis_value120 = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Value120 ),
    };
    const wl_keyboard_listener CWaylandInputThread::s_KeyboardListener =
    {
        .keymap        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Keymap ),
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Leave ),
        .key           = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Key ),
        .modifiers     = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Modifiers ),
        .repeat_info   = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_RepeatInfo ),
    };
    const zwp_relative_pointer_v1_listener CWaylandInputThread::s_RelativePointerListener =
    {
        .relative_motion = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_RelativePointer_RelativeMotion ),
    };

    class CWaylandBackend : public CBaseBackend
    {
    public:
        CWaylandBackend();

        /////////////
        // IBackend
        /////////////

        virtual bool Init() override;
        virtual bool PostInit() override;
        virtual std::span<const char *const> GetInstanceExtensions() const override;
        virtual std::span<const char *const> GetDeviceExtensions( VkPhysicalDevice pVkPhysicalDevice ) const override;
        virtual VkImageLayout GetPresentLayout() const override;
        virtual void GetPreferredOutputFormat( uint32_t *pPrimaryPlaneFormat, uint32_t *pOverlayPlaneFormat ) const override;
        virtual bool ValidPhysicalDevice( VkPhysicalDevice pVkPhysicalDevice ) const override;

        virtual void DirtyState( bool bForce = false, bool bForceModeset = false ) override;
        virtual bool PollState() override;

        virtual std::shared_ptr<BackendBlob> CreateBackendBlob( const std::type_info &type, std::span<const uint8_t> data ) override;

        virtual OwningRc<IBackendFb> ImportDmabufToBackend( wlr_dmabuf_attributes *pDmaBuf ) override;
        virtual bool UsesModifiers() const override;
        virtual std::span<const uint64_t> GetSupportedModifiers( uint32_t uDrmFormat ) const override;

        virtual IBackendConnector *GetCurrentConnector() override;
        virtual IBackendConnector *GetConnector( GamescopeScreenType eScreenType ) override;

        virtual bool SupportsPlaneHardwareCursor() const override;

        virtual bool SupportsTearing() const override;
        virtual bool UsesVulkanSwapchain() const override;
        virtual bool HostMayScanOutOutputImages() const override { return true; }

        virtual bool IsSessionBased() const override;
        virtual bool SupportsExplicitSync() const override;

        virtual bool IsPaused() const override;
        virtual bool IsVisible() const override;

        virtual glm::uvec2 CursorSurfaceSize( glm::uvec2 uvecSize ) const override;
        virtual void HackUpdatePatchedEdid() override;

        virtual bool UsesVirtualConnectors() override;
        virtual std::shared_ptr<IBackendConnector> CreateVirtualConnector( uint64_t ulVirtualConnectorKey ) override;

        // input.general's "Force grab keyboard" -- read by
        // WaylandBackend_GetKeyboardGrabStatus() below (PanelInput.cpp's
        // input.backend_grab_support Diagnostics fact), so public rather
        // than protected like SetKeyboardGrabbed() below: never "applies at
        // next launch" here the way it used to before this row had a real
        // Wayland implementation -- this backend's grab is either live now,
        // declined by the compositor, unsupported outright, or simply not
        // requested.
        enum class KeyboardGrabStatus
        {
            NotRequested,
            Unsupported, // No zwp_keyboard_shortcuts_inhibit_manager_v1 global.
            Requested,   // Inhibitor created, no `active` event yet (or a compositor that never sends one).
            Active,      // Inhibitor confirmed active by the compositor.
            Inactive,    // Compositor sent `inactive` -- shortcuts restored, e.g. user override.
        };
        KeyboardGrabStatus GetKeyboardGrabStatus() const;
    protected:
        virtual void OnBackendBlobDestroyed( BackendBlob *pBlob ) override;

        wl_surface *CursorInfoToSurface( const std::shared_ptr<INestedHints::CursorInfo> &info );

        bool SupportsColorManagement() const;

        void SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info );
        void SetRelativeMouseMode( wl_surface *pSurface, bool bRelative );
        bool PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere );
        bool HasUsableHostCursor() const;
        void UpdateCursor();

        // input.general's "Force grab keyboard" row -- see
        // CWaylandConnector::SetKeyboardGrabbed()'s own comment for the
        // call chain. Creates/destroys a zwp_keyboard_shortcuts_inhibit_v1
        // for pSurface against m_pSeat; a no-op (host-shortcut inhibition
        // stays off) when m_pKeyboardShortcutsInhibitManager or m_pSeat is
        // null, which GetKeyboardGrabStatus() reports as "unsupported".
        void SetKeyboardGrabbed( wl_surface *pSurface, bool bGrabbed );

        friend CWaylandConnector;
        friend CWaylandPlane;
        friend CWaylandInputThread;
        friend CWaylandFb;

        wl_display *GetDisplay() const { return m_pDisplay; }
        wl_shm *GetShm() const { return m_pShm; }
        wl_compositor *GetCompositor() const { return m_pCompositor; }
        wp_single_pixel_buffer_manager_v1 *GetSinglePixelBufferManager() const { return m_pSinglePixelBufferManager; }
        wl_subcompositor *GetSubcompositor() const { return m_pSubcompositor; }
        zwp_linux_dmabuf_v1 *GetLinuxDmabuf() const { return m_pLinuxDmabuf; }
        xdg_wm_base *GetXDGWMBase() const { return m_pXdgWmBase; }
        wp_viewporter *GetViewporter() const { return m_pViewporter; }
        wp_presentation *GetPresentation() const { return m_pPresentation; }
        frog_color_management_factory_v1 *GetFrogColorManagementFactory() const { return m_pFrogColorMgmtFactory; }
        wp_color_manager_v1 *GetWPColorManager() const { return m_pWPColorManager; }
        wp_image_description_v1 *GetWPImageDescription( GamescopeAppTextureColorspace eColorspace ) const { return m_pWPImageDescriptions[ (uint32_t)eColorspace ]; }
        wp_fractional_scale_manager_v1 *GetFractionalScaleManager() const { return m_pFractionalScaleManager; }
        wp_tearing_control_manager_v1 *GetTearingControlManager() const { return m_pTearingControlManager; }
        xdg_toplevel_icon_manager_v1 *GetToplevelIconManager() const { return m_pToplevelIconManager; }
        libdecor *GetLibDecor() const { return m_pLibDecor; }

        void UpdateFullscreenState();

        WaylandOutputInfo *GetOutputInfo( wl_output *pOutput )
        {
            auto iter = m_pOutputs.find( pOutput );
            if ( iter == m_pOutputs.end() )
                return nullptr;

            return &iter->second;
        }

		wl_region *GetEmptyRegion() const { return m_pEmptyRegion; }
        wl_region *GetFullRegion() const { return m_pFullRegion; }
        CWaylandFb *GetBlackFb() const { return m_BlackFb.get(); }
        // A 1x1 fully transparent single-pixel buffer, or null when the host has no
        // wp_single_pixel_buffer_manager_v1. Only used by "Block direct scanout".
        CWaylandFb *GetTransparentFb() const { return m_pOwnedTransparentFb.get(); }

        void OnConnectorDestroyed( CWaylandConnector *pConnector )
        {
            m_pFocusConnector.compare_exchange_strong( pConnector, nullptr );
        }

    private:

        void Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion );
        static const wl_registry_listener s_RegistryListener;

        void Wayland_Modifier( zwp_linux_dmabuf_v1 *pDmabuf, uint32_t uFormat, uint32_t uModifierHi, uint32_t uModifierLo );

        void Wayland_Output_Geometry( wl_output *pOutput, int32_t nX, int32_t nY, int32_t nPhysicalWidth, int32_t nPhysicalHeight, int32_t nSubpixel, const char *pMake, const char *pModel, int32_t nTransform );
        void Wayland_Output_Mode( wl_output *pOutput, uint32_t uFlags, int32_t nWidth, int32_t nHeight, int32_t nRefresh );
        void Wayland_Output_Done( wl_output *pOutput );
        void Wayland_Output_Scale( wl_output *pOutput, int32_t nFactor );
        void Wayland_Output_Name( wl_output *pOutput, const char *pName );
        void Wayland_Output_Description( wl_output *pOutput, const char *pDescription );
        static const wl_output_listener s_OutputListener;

        void Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities );
        static const wl_seat_listener s_SeatListener;

        void Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface );
        static const wl_pointer_listener s_PointerListener;

        void Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys );
        void Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface );
        static const wl_keyboard_listener s_KeyboardListener;

		void Wayland_LockedPointer_Locked( zwp_locked_pointer_v1 *pLockedPointer );
		void Wayland_LockedPointer_Unlocked( zwp_locked_pointer_v1 *pLockedPointer );
		static const zwp_locked_pointer_v1_listener s_LockedPointerListener;

		// input.general's "Force grab keyboard" -- see SetKeyboardGrabbed()
		// above. `active`/`inactive` are how the compositor tells us
		// whether it's actually honouring the inhibitor right now (a user
		// can disable it live via whatever mechanism the compositor offers,
		// e.g. Hyprland's own bypass bind -- see
		// superdoc/features/input-general.md's Hyprland section); logged at
		// minimum, and folded into GetKeyboardGrabStatus() for the
		// Diagnostics fact.
		void Wayland_KeyboardShortcutsInhibitor_Active( zwp_keyboard_shortcuts_inhibitor_v1 *pInhibitor );
		void Wayland_KeyboardShortcutsInhibitor_Inactive( zwp_keyboard_shortcuts_inhibitor_v1 *pInhibitor );
		static const zwp_keyboard_shortcuts_inhibitor_v1_listener s_KeyboardShortcutsInhibitorListener;

        void Wayland_WPColorManager_SupportedIntent( wp_color_manager_v1 *pWPColorManager, uint32_t uRenderIntent );
        void Wayland_WPColorManager_SupportedFeature( wp_color_manager_v1 *pWPColorManager, uint32_t uFeature );
        void Wayland_WPColorManager_SupportedTFNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uTF );
        void Wayland_WPColorManager_SupportedPrimariesNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uPrimaries );
        void Wayland_WPColorManager_ColorManagerDone( wp_color_manager_v1 *pWPColorManager );
        static const wp_color_manager_v1_listener s_WPColorManagerListener;

        void Wayland_DataSource_Send( struct wl_data_source *pSource, const char *pMime, int nFd );
        void Wayland_DataSource_Cancelled( struct wl_data_source *pSource );
        static const wl_data_source_listener s_DataSourceListener;

        // Clipboard sync -- see superdoc/features/clipboard-sync.md.
        void InitClipboard();
        void PushClipboardToHost( const std::string &sText );
        void OnHostClipboardText( std::string sText );   // any thread
        void DrainHostClipboard();                       // compositor thread

        // Layer 2: the wl_data_device fallback, for hosts with no
        // data-control protocol at all (GNOME/Mutter). Its selection event
        // only arrives while we hold keyboard focus, which is exactly the
        // "sync on focus gain" fallback -- delivered by the protocol rather
        // than polled for.
        void Wayland_DataDevice_DataOffer( struct wl_data_device *pDevice, struct wl_data_offer *pOffer );
        void Wayland_DataDevice_Selection( struct wl_data_device *pDevice, struct wl_data_offer *pOffer );
        void Wayland_DataOffer_Offer( struct wl_data_offer *pOffer, const char *pMime );
        static const wl_data_device_listener s_DataDeviceListener;
        static const wl_data_offer_listener s_DataOfferListener;

        void Wayland_PrimarySelectionSource_Send( struct zwp_primary_selection_source_v1 *pSource, const char *pMime, int nFd );
        void Wayland_PrimarySelectionSource_Cancelled( struct zwp_primary_selection_source_v1 *pSource );
        static const zwp_primary_selection_source_v1_listener s_PrimarySelectionSourceListener;

        CWaylandInputThread m_InputThread;

        wl_display *m_pDisplay = nullptr;
        wl_shm *m_pShm = nullptr;
        wl_compositor *m_pCompositor = nullptr;
        wp_single_pixel_buffer_manager_v1 *m_pSinglePixelBufferManager = nullptr;
        wl_subcompositor *m_pSubcompositor = nullptr;
        zwp_linux_dmabuf_v1 *m_pLinuxDmabuf = nullptr;
        xdg_wm_base *m_pXdgWmBase = nullptr;
        wp_viewporter *m_pViewporter = nullptr;
		wl_region *m_pEmptyRegion = nullptr;
        wl_region *m_pFullRegion = nullptr;
        Rc<CWaylandFb> m_BlackFb;
        OwningRc<CWaylandFb> m_pOwnedBlackFb;
        OwningRc<CWaylandFb> m_pOwnedTransparentFb;
        OwningRc<CVulkanTexture> m_pBlackTexture;
        wp_presentation *m_pPresentation = nullptr;
        frog_color_management_factory_v1 *m_pFrogColorMgmtFactory = nullptr;
        wp_color_manager_v1 *m_pWPColorManager = nullptr;
        wp_image_description_v1 *m_pWPImageDescriptions[ GamescopeAppTextureColorspace_Count ]{};
        zwp_pointer_constraints_v1 *m_pPointerConstraints = nullptr;
        zwp_relative_pointer_manager_v1 *m_pRelativePointerManager = nullptr;
        // input.general's "Force grab keyboard" -- null on a host compositor
        // that never advertises this global (GetKeyboardGrabStatus() reads
        // this to report Unsupported rather than silently doing nothing).
        zwp_keyboard_shortcuts_inhibit_manager_v1 *m_pKeyboardShortcutsInhibitManager = nullptr;
        wp_fractional_scale_manager_v1 *m_pFractionalScaleManager = nullptr;
        // Null on a host that never advertises wp_tearing_control_manager_v1;
        // SupportsTearing() is exactly "this is non-null".
        wp_tearing_control_manager_v1 *m_pTearingControlManager = nullptr;
        xdg_toplevel_icon_manager_v1 *m_pToplevelIconManager = nullptr;

        // TODO: Restructure and remove the need for this.
        std::atomic<CWaylandConnector *> m_pFocusConnector;

        wl_data_device_manager *m_pDataDeviceManager = nullptr;
        wl_data_device *m_pDataDevice = nullptr;
        std::shared_ptr<std::string> m_pClipboard = nullptr;

        // Clipboard sync state.
        ext_data_control_manager_v1  *m_pExtDataControlManager = nullptr;
        zwlr_data_control_manager_v1 *m_pWlrDataControlManager = nullptr;
        CDataControlDevice<CExtDataControlTraits> m_ExtDataControl;
        CDataControlDevice<CWlrDataControlTraits> m_WlrDataControl;
        bool m_bHaveDataControl = false;

        CClipboardLoopGuard m_ClipboardGuard;
        // Mailbox: filled by a transfer worker thread, drained by PollState on
        // the compositor thread. gamescope_set_selection() talks to every
        // Xwayland server, so it has to run there and nowhere else.
        std::mutex m_HostClipboardMutex;
        std::optional<std::string> m_oPendingHostClipboard;
        std::unordered_map<wl_data_offer *, std::pair<int, std::string>> m_DataOffers;

        zwp_primary_selection_device_manager_v1 *m_pPrimarySelectionDeviceManager = nullptr;
        zwp_primary_selection_device_v1 *m_pPrimarySelectionDevice = nullptr;
        std::shared_ptr<std::string> m_pPrimarySelection = nullptr;

        struct
        {
            std::vector<wp_color_manager_v1_primaries> ePrimaries;
            std::vector<wp_color_manager_v1_transfer_function> eTransferFunctions;
            std::vector<wp_color_manager_v1_render_intent> eRenderIntents;
            std::vector<wp_color_manager_v1_feature> eFeatures;

            bool bSupportsGamescopeColorManagement = false; // Has everything we want and need?
        } m_WPColorManagerFeatures;

        std::unordered_map<wl_output *, WaylandOutputInfo> m_pOutputs;

        libdecor *m_pLibDecor = nullptr;

        wl_seat *m_pSeat = nullptr;
        wl_keyboard *m_pKeyboard = nullptr;
        wl_pointer *m_pPointer = nullptr;
        wl_touch *m_pTouch = nullptr;
        zwp_locked_pointer_v1 *m_pLockedPointer = nullptr;
		bool m_bPointerLocked = false;
		// D29: what we ASKED for, as opposed to m_bPointerLocked, which is
		// what the host has confirmed via zwp_locked_pointer_v1::locked.
		// The two are not the same and the gap is load-bearing: the lock
		// request is made at connector init, but the host only confirms it
		// once our surface is focused and the pointer is inside it, so
		// m_bPointerLocked can still be false for an arbitrarily long window
		// after gamescope has decided the game holds the pointer. Verified
		// live -- with --force-grab-cursor, m_bPointerLocked never came true
		// in a whole overlay session, and keying the cursor rule on it alone
		// left ZERO cursors on screen. See HasUsableHostCursor().
		bool m_bRelativeMouseRequested = false;
        wl_surface *m_pLockedSurface = nullptr;
        zwp_relative_pointer_v1 *m_pRelativePointer = nullptr;

        // input.general's "Force grab keyboard" -- mirrors
        // m_pLockedPointer/m_pLockedSurface's shape just above: the
        // inhibitor object and the surface it was created for (so a second
        // SetKeyboardGrabbed() call for a DIFFERENT surface tears down and
        // recreates rather than hitting the protocol's own
        // "already_inhibited" error).
        zwp_keyboard_shortcuts_inhibitor_v1 *m_pKeyboardShortcutsInhibitor = nullptr;
        wl_surface *m_pKeyboardShortcutsInhibitedSurface = nullptr;
        // GetKeyboardGrabStatus()'s own state when an inhibitor exists --
        // Requested until the FIRST active/inactive event arrives (some
        // compositors may never send one), then tracks whichever of the two
        // was last received.
        KeyboardGrabStatus m_eKeyboardShortcutsInhibitorState = KeyboardGrabStatus::NotRequested;

        bool m_bCanUseModifiers = false;
        std::unordered_map<uint32_t, std::vector<uint64_t>> m_FormatModifiers;
        std::unordered_map<uint32_t, wl_buffer *> m_ImportedFbs;

        uint32_t m_uPointerEnterSerial = 0;
        bool m_bMouseEntered = false;
        uint32_t m_uKeyboardEnterSerial = 0;
        bool m_bKeyboardEntered = false;

        // Issue #69 / D29: the settings overlay owns the pointer, so present
        // the host's own system cursor instead of the game's cursor image
        // (see backend.h's INestedHints::PresentOverlayCursor comment). Plain
        // bool, not atomic -- consistent with the rest of this cursor/pointer
        // state (m_bPointerLocked etc.), which is likewise written only from
        // whatever thread calls the INestedHints entry points and read back
        // by UpdateCursor() with no additional synchronization.
        bool m_bOverlayCursorActive = false;
        // The Cursor tab's "Use everywhere" toggle, mirrored from
        // PresentOverlayCursor()'s argument so HasUsableHostCursor() and
        // UpdateCursor() (called from several other sites, not only
        // PresentOverlayCursor -- SetRelativeMouseMode(), SetCursorImage(),
        // CWaylandConnector::Init()) can all see the current value without
        // threading a parameter through every one of those call sites. Same
        // write/read discipline as m_bOverlayCursorActive above.
        bool m_bCursorEverywhere = false;
        std::shared_ptr<INestedHints::CursorInfo> m_pCursorInfo;
        wl_surface *m_pCursorSurface = nullptr;
        std::shared_ptr<INestedHints::CursorInfo> m_pDefaultCursorInfo;
        wl_surface *m_pDefaultCursorSurface = nullptr;
    };
    const wl_registry_listener CWaylandBackend::s_RegistryListener =
    {
        .global        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Registry_Global ),
        .global_remove = WAYLAND_NULL(),
    };
    const wl_output_listener CWaylandBackend::s_OutputListener =
    {
        .geometry    = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Geometry ),
        .mode        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Mode ),
        .done        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Done ),
        .scale       = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Scale ),
        .name        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Name ),
        .description = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Description ),
    };
    const wl_seat_listener CWaylandBackend::s_SeatListener =
    {
        .capabilities = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Seat_Capabilities ),
        .name         = WAYLAND_NULL(),
    };
    const wl_pointer_listener CWaylandBackend::s_PointerListener =
    {
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Pointer_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Pointer_Leave ),
        .motion        = WAYLAND_NULL(),
        .button        = WAYLAND_NULL(),
        .axis          = WAYLAND_NULL(),
        .frame         = WAYLAND_NULL(),
        .axis_source   = WAYLAND_NULL(),
        .axis_stop     = WAYLAND_NULL(),
        .axis_discrete = WAYLAND_NULL(),
        .axis_value120 = WAYLAND_NULL(),
    };
    const wl_keyboard_listener CWaylandBackend::s_KeyboardListener =
    {
        .keymap        = WAYLAND_NULL(),
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Keyboard_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Keyboard_Leave ),
        .key           = WAYLAND_NULL(),
        .modifiers     = WAYLAND_NULL(),
        .repeat_info   = WAYLAND_NULL(),
    };
	const zwp_locked_pointer_v1_listener CWaylandBackend::s_LockedPointerListener =
	{
		.locked        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_LockedPointer_Locked ),
		.unlocked      = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_LockedPointer_Unlocked ),
	};

	const zwp_keyboard_shortcuts_inhibitor_v1_listener CWaylandBackend::s_KeyboardShortcutsInhibitorListener =
	{
		.active        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_KeyboardShortcutsInhibitor_Active ),
		.inactive      = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_KeyboardShortcutsInhibitor_Inactive ),
	};

    const wp_color_manager_v1_listener CWaylandBackend::s_WPColorManagerListener
    {
        .supported_intent          = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedIntent ),
        .supported_feature         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedFeature ),
        .supported_tf_named        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedTFNamed ),
        .supported_primaries_named = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedPrimariesNamed ),
        .done        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_ColorManagerDone ),
    };
    const wl_data_source_listener CWaylandBackend::s_DataSourceListener =
    {
        .target             = WAYLAND_NULL(),
        .send               = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataSource_Send ),
        .cancelled          = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataSource_Cancelled ),
        .dnd_drop_performed = WAYLAND_NULL(),
        .dnd_finished       = WAYLAND_NULL(),
        .action             = WAYLAND_NULL(),
    };
    const wl_data_device_listener CWaylandBackend::s_DataDeviceListener =
    {
        .data_offer = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataDevice_DataOffer ),
        .enter      = WAYLAND_NULL(),
        .leave      = WAYLAND_NULL(),
        .motion     = WAYLAND_NULL(),
        .drop       = WAYLAND_NULL(),
        .selection  = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataDevice_Selection ),
    };
    const wl_data_offer_listener CWaylandBackend::s_DataOfferListener =
    {
        .offer         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataOffer_Offer ),
        .source_actions = WAYLAND_NULL(),
        .action        = WAYLAND_NULL(),
    };
    const zwp_primary_selection_source_v1_listener CWaylandBackend::s_PrimarySelectionSourceListener =
    {
        .send      = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_PrimarySelectionSource_Send ),
        .cancelled = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_PrimarySelectionSource_Cancelled ),
    };

    //////////////////
    // CWaylandFb
    //////////////////

    CWaylandFb::CWaylandFb( CWaylandBackend *pBackend, wl_buffer *pHostBuffer )
        : CBaseBackendFb()
        , m_pBackend     { pBackend }
        , m_pHostBuffer  { pHostBuffer }
    {
        wl_buffer_add_listener( pHostBuffer, &s_BufferListener, this );
    }

    CWaylandFb::~CWaylandFb()
    {
        // I own the pHostBuffer.
        wl_buffer_destroy( m_pHostBuffer );
        m_pHostBuffer = nullptr;
    }

    void CWaylandFb::OnCompositorAcquire()
    {
        // One buffer can be attached to several plane surfaces at once, and the host
        // sends one wl_buffer.release per surface that took it. So acquisitions nest
        // and this has to count them rather than latch a bool: a bool would swallow
        // the second IncRef, and then the *first* release would drop our reference
        // while the host is still scanning the buffer out for the second attach.
        //
        // The count is per SURFACE-ATTACHMENT, not per wl_surface.commit. Only
        // CWaylandPlane::Present() may call this, and only when it is about to
        // actually attach the buffer to that plane's surface -- see the comment
        // there for why acquiring on every commit leaked a reference per
        // redundant frame, and for the --force-grab-cursor freeze it produced.
        m_uCompositorAcquisitions++;
        IncRef();
    }

    void CWaylandFb::OnCompositorRelease()
    {
        // Compositor has released us, decrement rc.
        if ( !m_uCompositorAcquisitions )
        {
            xdg_log.errorf( "Compositor released us but we were not acquired. Oh no." );
            return;
        }

        m_uCompositorAcquisitions--;
        DecRef();
    }

    void CWaylandFb::Wayland_Buffer_Release( wl_buffer *pBuffer )
    {
        assert( m_pHostBuffer );
        assert( m_pHostBuffer == pBuffer );

        xdg_log.debugf( "buffer_release: %p", pBuffer );

        OnCompositorRelease();
    }

    //////////////////
    // CWaylandConnector
    //////////////////

    CWaylandConnector::CWaylandConnector( CWaylandBackend *pBackend, uint64_t ulVirtualConnectorKey )
        : CBaseBackendConnector{ ulVirtualConnectorKey }
        , m_pBackend( pBackend )
        , m_Planes{ this, this, this, this, this, this, this, this }
    {
        m_HDRInfo.bAlwaysPatchEdid = true;
    }

    CWaylandConnector::~CWaylandConnector()
    {
        m_pBackend->OnConnectorDestroyed( this );
    }

    bool CWaylandConnector::UpdateEdid()
    {
        m_FakeEdid = GenerateSimpleEdid( g_nNestedWidth, g_nNestedHeight );

        return true;
    }

    bool CWaylandConnector::Init()
    {
        for ( uint32_t i = 0; i < 8; i++ )
        {
            bool bSuccess = m_Planes[i].Init( i == 0 ? nullptr : &m_Planes[0], i == 0 ? nullptr : &m_Planes[ i - 1 ] );
            if ( !bSuccess )
                return false;
        }

        if ( g_bFullscreen )
        {
            m_bDesiredFullscreenState = true;
            g_bFullscreen = false;
            UpdateFullscreenState();
        }

        UpdateEdid();
        m_pBackend->HackUpdatePatchedEdid();

        if ( g_bForceRelativeMouse )
            this->SetRelativeMouseMode( true );

        // Config seeds g_bGrabbed here, at connector Init() time, when the
        // CLI (-g/--grab, main.cpp's getopt loop) didn't already set it true
        // -- the same "config seeds, an explicit CLI flag still wins"
        // ordering SDLBackend.cpp's CSDLConnector::Init() uses for the same
        // field (see that function's own comment): this runs after both of
        // main.cpp's getopt passes, so g_bGrabbed already reflects an
        // explicit -g by the time this line runs.
        if ( !g_bGrabbed && gamescope::config::ResolvedSettings().gamescope.force_grab_keyboard )
            g_bGrabbed = true;

        if ( g_bGrabbed )
            this->SetKeyboardGrabbed( true );

        return true;
    }

    void CWaylandConnector::SetFullscreen( bool bFullscreen )
    {
        m_bDesiredFullscreenState = bFullscreen;
    }

    void CWaylandConnector::UpdateFullscreenState()
    {
        if ( !m_bVisible )
            g_bFullscreen = false;

        if ( m_bDesiredFullscreenState != g_bFullscreen && m_bVisible )
        {
            if ( m_bDesiredFullscreenState )
                libdecor_frame_set_fullscreen( m_Planes[0].GetFrame(), nullptr );
            else
                libdecor_frame_unset_fullscreen( m_Planes[0].GetFrame() );

            g_bFullscreen = m_bDesiredFullscreenState;
        }
    }

    // "Block direct scanout" (Compatibility, global.json
    // overlay.diagnostics_block_scanout). Hosts only scan out a
    // window that is a single surface, so one more surface on top, with nothing to
    // see in it, makes them composite instead. Read per frame from an atomic. Without
    // wp_single_pixel_buffer_manager_v1 there is no cheap buffer: the switch does
    // nothing and says so once.
    bool CWaylandConnector::ScanoutBlockWanted() const
    {
        if ( !Diagnostics_BlockScanout() )
            return false;
        if ( !m_pBackend->GetTransparentFb() )
        {
            static bool s_bLogged = false;
            if ( !s_bLogged )
            {
                s_bLogged = true;
                xdg_log.infof( "Block direct scanout is on, but the host has no wp_single_pixel_buffer_manager_v1: doing nothing" );
            }
            return false;
        }
        return true;
    }

    // One Present() per plane per frame, never Present(nullptr) first: the same
    // buffer on the same plane is not re-attached (CWaylandPlane::Present() only
    // attaches on a change), so there is no extra acquire/release to balance.
    // The plane's subsurface already has an empty input region (CWaylandPlane::Init()),
    // so it takes no input and leaves pointer focus on the toplevel.
    void CWaylandConnector::PresentScanoutBlocker( CWaylandPlane &plane )
    {
        CWaylandFb *pFb = m_pBackend->GetTransparentFb();
        plane.Present(
            WaylandPlaneState
            {
                .pBuffer     = pFb->GetHostBuffer(),
                .pFb         = pFb,
                .flSrcWidth  = 1.0,
                .flSrcHeight = 1.0,
                .nDstWidth   = 1,
                .nDstHeight  = 1,
                .eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU,
                .bOpaque     = false,
                .uFractionalScale = plane.GetScale(),
            } );
    }

    int CWaylandConnector::Present( const FrameInfo_t *pFrameInfo, bool bAsync )
    {
        UpdateFullscreenState();

        // Double-buffered on the toplevel, applied by its commit at the end (plane 0 commits
        // last, and latches the sync subsurfaces committed before it). Set before the planes
        // ask for feedback, so that each feedback knows the hint of its own commit.
        m_Planes[0].SetPresentationHint( bAsync );

        bool bNeedsFullComposite = false;
        const bool bBlockScanout = m_bVisible && ScanoutBlockWanted();

        if ( !m_bVisible )
        {
            uint32_t uCurrentPlane = 0;
            for ( int i = 0; i < 8 && uCurrentPlane < 8; i++ )
                m_Planes[uCurrentPlane++].Present( nullptr );
        }
        else
        {
            // TODO: Dedupe some of this composite check code between us and drm.cpp
            bool bLayer0ScreenSize = close_enough(pFrameInfo->layers.get( 0 ).scale.x, 1.0f) && close_enough(pFrameInfo->layers.get( 0 ).scale.y, 1.0f);

            bool bNeedsCompositeFromFilter = (g_upscaleFilter == GamescopeUpscaleFilter::NEAREST || g_upscaleFilter == GamescopeUpscaleFilter::PIXEL) && !bLayer0ScreenSize;

            bNeedsFullComposite |= cv_composite_force;
            // The FPS HUD's single-sample Inverted colour mode needs a real
            // compute-composite dispatch to sample layer 0's own texture --
            // see FrameInfo_t::bNeedsDestinationBlend's own comment (name
            // kept from when this was a true per-pixel invert of the
            // destination).
            bNeedsFullComposite |= pFrameInfo->bNeedsDestinationBlend;
            bNeedsFullComposite |= pFrameInfo->useFSRLayer0;
            bNeedsFullComposite |= pFrameInfo->useNISLayer0;
            bNeedsFullComposite |= pFrameInfo->blurLayer0;
            bNeedsFullComposite |= bNeedsCompositeFromFilter;
            bNeedsFullComposite |= g_bColorSliderInUse;
            bNeedsFullComposite |= pFrameInfo->bFadingOut;
            bNeedsFullComposite |= vulkan_user_effect_active();
            // The bundled effects (Shaders area) run as a compute pre-pass inside
            // vulkan_composite(), so direct scanout would skip them silently.
            bNeedsFullComposite |= vulkan_native_effects_active();
            // So is the running game's picture in the menu copied there.
            bNeedsFullComposite |= gamescope::overlay::LiveView_Wanted();
            // Frame generation substitutes layer 0 inside vulkan_composite() too. RenderWanted(), not Enabled(): after it is switched off one more full composite must run to release what it holds.
            bNeedsFullComposite |= fghost::RenderWanted();

            if ( g_bOutputHDREnabled )
                bNeedsFullComposite |= g_bHDRItmEnable;

            if ( !m_pBackend->SupportsColorManagement() )
                bNeedsFullComposite |= ColorspaceIsHDR( pFrameInfo->layers.get( 0 ).colorspace );

            bNeedsFullComposite |= !!(g_uCompositeDebug & CompositeDebugFlag::Heatmap);

            // Not every layer can be handed to a native Wayland plane/
            // subsurface directly: that path (below) requires each layer's
            // texture to have already been exported as a dmabuf and
            // imported into this backend (CVulkanTexture::BInit()'s
            // bFlippable path -- see CWaylandPlane::Present(Layer_t*)'s own
            // comment). Internally-rendered layers that are only ever meant
            // to be sampled by the compute composite -- the settings
            // overlay and FPS HUD's offscreen ImGui render targets
            // (SettingsOverlay.cpp/FpsDisplay.cpp) -- are not flippable and
            // have no backend Fb. Presenting one as a bare plane is not
            // possible, so force the full vulkan_composite() path instead:
            // that flattens every layer (including these) into one
            // composited, flippable output image before any plane gets
            // touched, the same fallback DRMBackend.cpp's drm_prepare()
            // already falls into via drm_prepare_liftoff()'s equivalent
            // per-layer backend-Fb check. Without this, the direct-plane
            // path below would hand such a layer straight to
            // CWaylandPlane::Present(), which used to crash on the null
            // IBackendFb* (now just silently drops the layer instead) --
            // dropping the overlay/FPS HUD from the screen is still wrong,
            // just not fatal.
            for ( int i = 0; !bNeedsFullComposite && i < pFrameInfo->layers.count(); i++ )
            {
                const FrameInfo_t::Layer_t &layer = pFrameInfo->layers.get( i );
                if ( !layer.tex || !layer.tex->GetBackendFb() )
                    bNeedsFullComposite = true;
            }

            if ( !bNeedsFullComposite )
            {
                bool bNeedsBacking = true;
                if ( pFrameInfo->layers.count() >= 1 )
                {
                    if ( pFrameInfo->layers.get( 0 ).isScreenSize() &&
                         close_enough( pFrameInfo->layers.get( 0 ).offset.x, 0.0f ) &&
                         close_enough( pFrameInfo->layers.get( 0 ).offset.y, 0.0f ) &&
                         !pFrameInfo->layers.get( 0 ).hasAlpha() )
                        bNeedsBacking = false;
                }

                uint32_t uCurrentPlane = 0;
                if ( bNeedsBacking )
                {
                    CWaylandPlane *pPlane = &m_Planes[uCurrentPlane++];
                    pPlane->Present(
                        WaylandPlaneState
                        {
                            .pBuffer     = m_pBackend->GetBlackFb()->GetHostBuffer(),
                            .pFb         = m_pBackend->GetBlackFb(),
                            .flSrcWidth  = 1.0,
                            .flSrcHeight = 1.0,
                            .nDstWidth   = int32_t( g_nOutputWidth ),
                            .nDstHeight  = int32_t( g_nOutputHeight ),
                            .eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU,
                            .bOpaque     = true,
                            .uFractionalScale = pPlane->GetScale(),
                        } );
                }

                for ( int i = 0; i < 8 && uCurrentPlane < 8; i++ )
                {
                    // Plane 7 is normally empty. When a real layer wants it, 8 layers
                    // are in use and the host is not solitary anyway: never override it.
                    if ( bBlockScanout && uCurrentPlane == 7 && i >= pFrameInfo->layers.count() )
                    {
                        PresentScanoutBlocker( m_Planes[uCurrentPlane++] );
                        continue;
                    }
                    m_Planes[uCurrentPlane++].Present( i < pFrameInfo->layers.count() ? &pFrameInfo->layers.get( i ) : nullptr );
                }
            }
            else
            {
                // Never draw into an output image the host still holds: it may be the
                // one on screen (see vulkan_select_free_output_image()). With all three
                // held the host already has newer frames queued than it has shown, so
                // this one is dropped and the next vblank tries again.
                if ( !vulkan_select_free_output_image() )
                {
                    fghostshown::Get().ulNoFreeImage.fetch_add( 1, std::memory_order_relaxed );
                    force_repaint();
                    return -EBUSY;
                }

                std::optional oCompositeResult = vulkan_composite( (FrameInfo_t *)pFrameInfo, nullptr, false );

                if ( !oCompositeResult )
                {
                    xdg_log.errorf( "vulkan_composite failed" );
                    return -EINVAL;
                }

                vulkan_wait( *oCompositeResult, true );

                FrameInfo_t::Layer_t compositeLayer{};
                compositeLayer.scale.x = 1.0;
                compositeLayer.scale.y = 1.0;
                compositeLayer.opacity = 1.0;
                compositeLayer.zpos = g_zposBase;

                compositeLayer.tex = vulkan_get_last_output_image( false, false );
                compositeLayer.applyColorMgmt = false;

                compositeLayer.filter = GamescopeUpscaleFilter::NEAREST;
                compositeLayer.ctm = nullptr;
                compositeLayer.colorspace = pFrameInfo->outputEncodingEOTF == EOTF_PQ ? GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ : GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

                m_Planes[0].Present( &compositeLayer );

                for ( int i = 1; i < 8; i++ )
                {
                    if ( bBlockScanout && i == 7 )
                        PresentScanoutBlocker( m_Planes[i] );
                    else
                        m_Planes[i].Present( nullptr );
                }
            }
        }

        for ( int i = 7; i >= 0; i-- )
            m_Planes[i].Commit();

        wl_display_flush( m_pBackend->GetDisplay() );

        GetVBlankTimer().UpdateWasCompositing( bNeedsFullComposite );
        GetVBlankTimer().ReportDrawTime( get_time_in_nanos() - g_SteamCompMgrVBlankTime.ulWakeupTime );

        m_pBackend->PollState();

        return 0;
    }

    GamescopeScreenType CWaylandConnector::GetScreenType() const
    {
        return gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL;
    }
    GamescopePanelOrientation CWaylandConnector::GetCurrentOrientation() const
    {
        return GAMESCOPE_PANEL_ORIENTATION_0;
    }
    bool CWaylandConnector::SupportsHDR() const
    {
        return GetHDRInfo().IsHDR10();
    }
    bool CWaylandConnector::IsHDRActive() const
    {
        // XXX: blah
        return false;
    }
    const BackendConnectorHDRInfo &CWaylandConnector::GetHDRInfo() const
    {
        return m_HDRInfo;
    }
    bool CWaylandConnector::IsVRRActive() const
    {
        return cv_adaptive_sync && m_bHostCompositorIsCurrentlyVRR;
    }
    std::span<const BackendMode> CWaylandConnector::GetModes() const
    {
        return std::span<const BackendMode>{};
    }

    bool CWaylandConnector::SupportsVRR() const
    {
        return CurrentDisplaySupportsVRR();
    }

    std::span<const uint8_t> CWaylandConnector::GetRawEDID() const
    {
        return std::span<const uint8_t>{ m_FakeEdid.begin(), m_FakeEdid.end() };
    }
    std::span<const uint32_t> CWaylandConnector::GetValidDynamicRefreshRates() const
    {
        return std::span<const uint32_t>{};
    }

    void CWaylandConnector::GetNativeColorimetry(
        bool bHDR10,
        displaycolorimetry_t *displayColorimetry, EOTF *displayEOTF,
        displaycolorimetry_t *outputEncodingColorimetry, EOTF *outputEncodingEOTF ) const
    {
        *displayColorimetry = m_DisplayColorimetry;
        *displayEOTF = EOTF_Gamma22;

        if ( bHDR10 && GetHDRInfo().IsHDR10() )
        {
            // For HDR10 output, expected content colorspace != native colorspace.
            *outputEncodingColorimetry = displaycolorimetry_2020;
            *outputEncodingEOTF = GetHDRInfo().eOutputEncodingEOTF;
        }
        else
        {
            // We always use default 'perceptual' intent, so
            // this should be correct for SDR content.
            *outputEncodingColorimetry = m_DisplayColorimetry;
            *outputEncodingEOTF = EOTF_Gamma22;
        }
    }


    void CWaylandConnector::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
    {
        m_pBackend->SetCursorImage( std::move( info ) );
    }
    void CWaylandConnector::SetRelativeMouseMode( bool bRelative )
    {
        // TODO: Do more tracking across multiple connectors, and activity here if we ever want to use this.
        m_pBackend->SetRelativeMouseMode( m_Planes[0].GetSurface(), bRelative );
    }
    void CWaylandConnector::SetVisible( bool bVisible )
    {
        if ( m_bVisible == bVisible )
            return;

        m_bVisible = bVisible;
        force_repaint();
    }
    bool CWaylandConnector::PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere )
    {
        return m_pBackend->PresentOverlayCursor( bOverlayActive, bCursorEverywhere );
    }
    // Called on the steamcompmgr thread, like SetTitle() below, which already
    // talks to libdecor from there.
    //
    // A REQUEST, not a resize. There is no Wayland request for "make my
    // toplevel this big" -- a client commits a buffer of the size it wants
    // and the compositor either lets it stand (a floating window) or answers
    // with an xdg_toplevel.configure of its own (a tiled one), which
    // LibDecor_Frame_Configure() then writes back into g_nOutputWidth/Height.
    // So the honest implementation is exactly what a host-initiated resize
    // already does, just with our number first: set the output size, mark the
    // decor commit, and let the next Present() render and commit at it. The
    // Resolution area reads the real g_nOutputWidth/Height back, so a refused
    // request shows as the host's answer, not as ours.
    //
    // Fullscreen is left first: a fullscreen toplevel's size is the output's,
    // and libdecor ignores a state size while fullscreen is set.
    // UpdateFullscreenState() is called directly rather than waiting for the
    // next Present() so the unset precedes the sized commit.
    //
    // uWidth/uHeight are PHYSICAL pixels (what the Facts row reads back);
    // CommitLibDecor() converts to logical with the surface's current scale.
    void CWaylandConnector::RequestOutputSize( uint32_t uWidth, uint32_t uHeight )
    {
        if ( !uWidth || !uHeight || !m_Planes[0].GetFrame() )
            return;

        if ( g_bFullscreen || m_bDesiredFullscreenState )
        {
            SetFullscreen( false );
            UpdateFullscreenState();
        }

        g_nOutputWidth = uWidth;
        g_nOutputHeight = uHeight;
        m_Planes[0].RequestDecorCommit();
        force_repaint();
    }

    void CWaylandConnector::SetTitle( std::shared_ptr<std::string> pAppTitle )
    {
        // A null title (a focus pass on a window whose WM_NAME is unset or
        // not read yet, an override...) must not replace a known game title
        // with "gamescope": keep the last real one. "Gamescope" (the initial
        // title) only when nothing was ever set.
        if ( pAppTitle && !pAppTitle->empty() )
            m_szLastTitle = *pAppTitle;
        std::string szTitle = !m_szLastTitle.empty() ? m_szLastTitle : "Gamescope";
        // g_bGrabbed (-g/--grab, and input.general's "Force grab keyboard"
        // row, PanelInput.cpp) reaches this title suffix AND -- since
        // 2026-09-27, via SetKeyboardGrabbed() below -- a real
        // zwp_keyboard_shortcuts_inhibit_v1 for this surface, so "(grabbed)"
        // now means the same thing here it does on the SDL backend: the
        // suffix reflects the REQUEST (g_bGrabbed), not whether the
        // compositor is actually honouring it -- that's
        // GetKeyboardGrabStatus() below, read by the Diagnostics fact.
        if ( g_bGrabbed )
            szTitle += " (grabbed)";
        libdecor_frame_set_title( m_Planes[0].GetFrame(), szTitle.c_str() );
        // Runs on the steamcompmgr thread: push the queued xdg_toplevel
        // request out now instead of waiting for the main loop to wake.
        wl_display_flush( m_pBackend->GetDisplay() );

        // The taskbar Name of the current per-game .desktop follows the title.
        // On a focus change this runs BEFORE SetIcon(), so m_szAppId is still
        // the previous game's key; harmless, SetIcon() writes the new key's
        // entry with this title, and the old key is rewritten when refocused.
        if ( gamescope::taskbar_icon::EnvAppId().empty() )
            gamescope::taskbar_icon::UpdateName( m_szAppId, m_szLastTitle );
    }

    // See this method's own declaration for what it is. Delegates to the
    // backend, which owns the seat and the bound manager -- same shape as
    // CWaylandConnector::SetRelativeMouseMode() above delegating to
    // CWaylandBackend::SetRelativeMouseMode( wl_surface *, bool ).
    void CWaylandConnector::SetKeyboardGrabbed( bool bGrabbed )
    {
        m_pBackend->SetKeyboardGrabbed( m_Planes[0].GetSurface(), bGrabbed );
    }
    // Window icon, two routes (superdoc/features/backend-wayland.md, "Window
    // icon and app id"):
    //  1. app_id: hosts without xdg-toplevel-icon-v1 (Hyprland, GNOME) take the
    //     icon from a .desktop entry matched by app_id. The entry and PNG are
    //     written BEFORE the app_id changes, so the lookup never misses.
    //  2. xdg-toplevel-icon-v1 where the host has it (KDE...).
    // No game icon (null/empty) means the embedded project icon on both routes.
    void CWaylandConnector::SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels )
    {
        if ( gamescope::taskbar_icon::EnvAppId().empty() )
        {
            std::string szKey;
            if ( uIconPixels )
                szKey = gamescope::taskbar_icon::EnsureForIcon( *uIconPixels );
            if ( szKey.empty() )
                szKey = gamescope::taskbar_icon::EnsureFallback();
            // On failure keep the old app_id.
            if ( !szKey.empty() && szKey != m_szAppId && m_Planes[0].GetFrame() )
            {
                m_szAppId = szKey;
                libdecor_frame_set_app_id( m_Planes[0].GetFrame(), m_szAppId.c_str() );
            }
        }

        if ( !m_pBackend->GetToplevelIconManager() )
            return;

        if ( !uIconPixels || uIconPixels->size() < 3 )
        {
            const std::vector<uint32_t> &project = gamescope::taskbar_icon::ProjectIconPixels();
            if ( project.size() >= 3 )
                uIconPixels = std::make_shared<std::vector<uint32_t>>( project );
        }

        if ( uIconPixels && uIconPixels->size() >= 3 )
        {
            xdg_toplevel_icon_v1 *pIcon = xdg_toplevel_icon_manager_v1_create_icon( m_pBackend->GetToplevelIconManager() );
            if ( !pIcon )
            {
                xdg_log.errorf( "Failed to create xdg_toplevel_icon_v1" );
                return;
            }
            defer( xdg_toplevel_icon_v1_destroy( pIcon ) );

            const uint32_t uWidth  = ( *uIconPixels )[0];
            const uint32_t uHeight = ( *uIconPixels )[1];

            const uint32_t uStride = uWidth * 4;
            const uint32_t uSize   = uStride * uHeight;
            int32_t nFd = CreateShmBuffer( uSize, &( *uIconPixels )[2] );
            if ( nFd < 0 )
            {
                xdg_log.errorf( "Failed to create/map shm buffer" );
                return;
            }
            defer( close( nFd ) );

            wl_shm_pool *pPool = wl_shm_create_pool( m_pBackend->GetShm(), nFd, uSize );
            defer( wl_shm_pool_destroy( pPool ) );

            wl_buffer *pBuffer = wl_shm_pool_create_buffer( pPool, 0, uWidth, uHeight, uStride, WL_SHM_FORMAT_ARGB8888 );
            defer( wl_buffer_destroy( pBuffer ) );

            xdg_toplevel_icon_v1_add_buffer( pIcon, pBuffer, 1 );

            xdg_toplevel_icon_manager_v1_set_icon( m_pBackend->GetToplevelIconManager(), m_Planes[0].GetXdgToplevel(), pIcon );
        }
        else
        {
            xdg_toplevel_icon_manager_v1_set_icon( m_pBackend->GetToplevelIconManager(), m_Planes[0].GetXdgToplevel(), nullptr );
        }
    }

    void CWaylandConnector::SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection )
    {
        // The clipboard data device is created up front by InitClipboard(),
        // and only when it is actually the protocol we settled on -- creating
        // one here as well would leave a second, listener-less device
        // receiving offers nobody reads.
        if ( m_pBackend->m_pPrimarySelectionDeviceManager && !m_pBackend->m_pPrimarySelectionDevice )
            m_pBackend->m_pPrimarySelectionDevice = zwp_primary_selection_device_manager_v1_get_device( m_pBackend->m_pPrimarySelectionDeviceManager, m_pBackend->m_pSeat );

        if ( eSelection == GAMESCOPE_SELECTION_CLIPBOARD )
        {
            if ( szContents )
                m_pBackend->PushClipboardToHost( *szContents );
        }
        else if ( eSelection == GAMESCOPE_SELECTION_PRIMARY && m_pBackend->m_pPrimarySelectionDevice )
        {
            m_pBackend->m_pPrimarySelection = szContents;
            zwp_primary_selection_source_v1 *source = zwp_primary_selection_device_manager_v1_create_source( m_pBackend->m_pPrimarySelectionDeviceManager );
            zwp_primary_selection_source_v1_add_listener( source, &m_pBackend->s_PrimarySelectionSourceListener, m_pBackend );
            zwp_primary_selection_source_v1_offer( source, "text/plain" );
            zwp_primary_selection_source_v1_offer( source, "text/plain;charset=utf-8" );
            zwp_primary_selection_source_v1_offer( source, "TEXT" );
            zwp_primary_selection_source_v1_offer( source, "STRING" );
            zwp_primary_selection_source_v1_offer( source, "UTF8_STRING" );
            zwp_primary_selection_device_v1_set_selection( m_pBackend->m_pPrimarySelectionDevice, source, m_pBackend->m_uPointerEnterSerial );
        }
    }

    // The System settings tab's status row (Overlay/PanelSystem.cpp). The
    // answer is fixed at InitClipboard() time on the main thread, before
    // steamcompmgr (and this overlay code, which runs off its own thread)
    // exist -- so reading these fields here, later, from any thread, is safe:
    // nothing ever writes them again after that one-time decision.
    const char *CWaylandConnector::GetClipboardSyncStatus() const
    {
        if ( m_pBackend->m_bHaveDataControl )
            return m_pBackend->m_pExtDataControlManager ? "ext_data_control_v1" : "zwlr_data_control_v1";
        if ( m_pBackend->m_pDataDevice )
            return "wl_data_device (focus-based)";
        return "none";
    }

    //////////////////
    // CWaylandPlane
    //////////////////

    CWaylandPlane::CWaylandPlane( CWaylandConnector *pConnector )
        : m_pConnector{ pConnector }
        , m_pBackend{ pConnector->GetBackend() }
    {
    }

    CWaylandPlane::~CWaylandPlane()
    {
        std::scoped_lock lock{ m_PlaneStateLock };

        m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;
        m_pOutputs.clear();
        m_bNeedsDecorCommit = false;

        m_oCurrentPlaneState = std::nullopt;

        if ( m_pFrame )
            libdecor_frame_unref( m_pFrame ); // Ew.

        if ( m_pSubsurface )
            wl_subsurface_destroy( m_pSubsurface );
        if ( m_pFractionalScale )
            wp_fractional_scale_v1_destroy( m_pFractionalScale );
        if ( m_pTearingControl )
            wp_tearing_control_v1_destroy( m_pTearingControl );
        if ( m_pWPColorManagedSurface )
            wp_color_management_surface_v1_destroy( m_pWPColorManagedSurface );
        if ( m_pWPColorManagedSurfaceFeedback )
            wp_color_management_surface_feedback_v1_destroy( m_pWPColorManagedSurfaceFeedback );
        if ( m_pFrogColorManagedSurface )
            frog_color_managed_surface_destroy( m_pFrogColorManagedSurface );
        if ( m_pViewport )
            wp_viewport_destroy( m_pViewport );
        if ( m_pSurface )
            wl_surface_destroy( m_pSurface );
    }

    bool CWaylandPlane::Init( CWaylandPlane *pParent, CWaylandPlane *pSiblingBelow )
    {
        m_pParent = pParent;
        m_pSurface = wl_compositor_create_surface( m_pBackend->GetCompositor() );
        wl_surface_set_user_data( m_pSurface, this );
        wl_surface_add_listener( m_pSurface, &s_SurfaceListener, this );

        m_pViewport = wp_viewporter_get_viewport( m_pBackend->GetViewporter(), m_pSurface );

        if ( m_pBackend->GetWPColorManager() )
        {
            m_pWPColorManagedSurface = wp_color_manager_v1_get_surface( m_pBackend->GetWPColorManager(), m_pSurface );
            m_pWPColorManagedSurfaceFeedback = wp_color_manager_v1_get_surface_feedback( m_pBackend->GetWPColorManager(), m_pSurface );

            // Only add the listener for the toplevel to avoid useless spam.
            if ( !pParent )
                wp_color_management_surface_feedback_v1_add_listener( m_pWPColorManagedSurfaceFeedback, &s_WPColorManagementSurfaceListener, this );

            UpdateWPPreferredColorManagement();
        }
        else if ( m_pBackend->GetFrogColorManagementFactory() )
        {
            m_pFrogColorManagedSurface = frog_color_management_factory_v1_get_color_managed_surface( m_pBackend->GetFrogColorManagementFactory(), m_pSurface );

            // Only add the listener for the toplevel to avoid useless spam.
            if ( !pParent )
                frog_color_managed_surface_add_listener( m_pFrogColorManagedSurface, &s_FrogColorManagedSurfaceListener, this );
        }

        if ( m_pBackend->GetFractionalScaleManager() )
        {
            m_pFractionalScale = wp_fractional_scale_manager_v1_get_fractional_scale( m_pBackend->GetFractionalScaleManager(), m_pSurface );

            if ( !pParent )
                wp_fractional_scale_v1_add_listener( m_pFractionalScale, &s_FractionalScaleListener, this );
        }

        // Toplevel only: the host decides tearing from the window's root
        // surface; the sync subsurfaces latch with it.
        if ( !pParent && m_pBackend->GetTearingControlManager() )
            m_pTearingControl = wp_tearing_control_manager_v1_get_tearing_control( m_pBackend->GetTearingControlManager(), m_pSurface );

        if ( !pParent )
        {
			wl_proxy_set_tag( (wl_proxy *)m_pSurface, &GAMESCOPE_toplevel_tag );
            m_pFrame = libdecor_decorate( m_pBackend->GetLibDecor(), m_pSurface, &s_LibDecorFrameInterface, this );
            libdecor_frame_set_title( m_pFrame, "Gamescope" );
            // The project icon's .desktop entry is written first, so the host's
            // app lookup by app_id finds it. Falls back to plain "gamescope" if
            // the write failed. SetIcon() below switches it per game.
            {
                // GAMESCOPE_APP_ID fixes the app_id for the session: no files, no switching.
                const std::string szKey = gamescope::taskbar_icon::EnvAppId().empty()
                    ? gamescope::taskbar_icon::EnsureFallback()
                    : gamescope::taskbar_icon::EnvAppId();
                if ( !szKey.empty() )
                    m_pConnector->m_szAppId = szKey;
                libdecor_frame_set_app_id( m_pFrame, m_pConnector->m_szAppId.c_str() );
            }
            libdecor_frame_map( m_pFrame );
        }
        else
        {
			wl_proxy_set_tag( (wl_proxy *)m_pSurface, &GAMESCOPE_plane_tag );
            m_pSubsurface = wl_subcompositor_get_subsurface( m_pBackend->GetSubcompositor(), m_pSurface, pParent->GetSurface() );
            wl_subsurface_place_above( m_pSubsurface, pSiblingBelow->GetSurface() );
            wl_subsurface_set_sync( m_pSubsurface );
			// Allow pParent to receive input while covered by subsurface planes
			wl_surface_set_input_region( m_pSurface, m_pBackend->GetEmptyRegion() );
        }

        wl_surface_commit( m_pSurface );
        wl_display_roundtrip( m_pBackend->GetDisplay() );

        if ( m_pFrame )
            libdecor_frame_set_visibility( m_pFrame, !g_bBorderlessOutputWindow );

        return true;
    }

    uint32_t CWaylandPlane::GetScale() const
    {
        if ( m_pParent )
            return m_pParent->GetScale();

        return m_uFractionalScale;
    }

    void CWaylandPlane::Present( std::optional<WaylandPlaneState> oState )
    {
        wl_buffer *pPreviousBuffer = m_pAttachedBuffer;
        {
            std::unique_lock lock( m_PlaneStateLock );
            m_oCurrentPlaneState = oState;
        }

        // Take the host-side reference HERE, on the attach transition, rather
        // than at every call site that hands us a layer -- and pair it with
        // only attaching when the buffer actually changes (further down).
        //
        // The host does NOT send one wl_buffer.release per wl_surface.commit.
        // Re-attaching the buffer a surface already holds is something it can
        // account for without handing anything back, so the extra attach yields
        // no extra release. Measured against sway with --force-grab-cursor on:
        // 184 buffer-attaches/s produced only 122 releases/s. Acquiring once per
        // attach therefore leaked the 62/s difference, and because
        // CBaseBackendFb::DecRef() only unlocks the client buffer and drops the
        // explicit-sync release point once the count reaches zero, a leaked
        // reference means the game NEVER gets that buffer back.
        //
        // That is not a corner case. --force-grab-cursor makes ShouldDrawCursor()
        // unconditionally true, which makes wlserver_oncursorevent() set
        // hasRepaint on every pointer motion event -- so gamescope repaints on
        // mouse movement even when the game has produced no new frame, and every
        // one of those repaints re-presents the same game buffer and the same
        // cursor buffer. Measured: with force-grab on, outstanding acquisitions
        // climbed ~61/s (one per frame, per plane) without bound and never came
        // back; with it off, over the same run with the game deliberately frozen
        // and motion continuing, they held exactly flat. Once every image in the
        // game's swapchain has been pinned this way the game blocks forever in
        // vkAcquireNextImageKHR -- the reported "freezes after some time".
        //
        // Emitting no redundant attach makes attaches, acquires and releases
        // correspond one-to-one: measured 4573 attaches, 4573 acquires, 4571
        // releases, two outstanding and held flat over a 60s force-grab run,
        // with zero "released us but we were not acquired" warnings (the
        // over-release the counter was introduced to catch).
        //
        // It keeps what that counter was introduced for (1cdb9b1): one buffer
        // genuinely attached to SEVERAL plane surfaces at once still acquires
        // once per surface, because each plane tracks its own attached buffer
        // and each of those surfaces sends its own release. It also stops the
        // acquire happening at all when ClipPlane() has clipped the plane away
        // to nothing, which attaches no buffer and so is never released either.
        if ( oState && oState->pFb && oState->pBuffer != pPreviousBuffer )
            oState->pFb->OnCompositorAcquire();

        if ( oState )
        {
            assert( oState->pBuffer );

            if ( m_pFrame )
            {
                struct wp_presentation_feedback *pFeedback = wp_presentation_feedback( m_pBackend->GetPresentation(), m_pSurface );
                wp_presentation_feedback_add_listener( pFeedback, &s_PresentationFeedbackListener, this );
                fghostshown::Get().ulCommits.fetch_add( 1, std::memory_order_relaxed );
                fghostshown::Get().nVsyncTestHook.store( cv_ritz_host_vsync_test, std::memory_order_relaxed );
                {
                    std::scoped_lock lock( m_FeedbackContentMutex );
                    // Bounded: a host that never answers must not grow this without end.
                    if ( m_FeedbackContent.size() >= 64 )
                        m_FeedbackContent.pop_front();
                    m_FeedbackContent.emplace_back( pFeedback, fghostshown::Get().ulPaintContentNs );
                    // No new buffer: the attach further down is skipped (same buffer as held).
                    const bool bNoNewBuffer = oState->pBuffer == pPreviousBuffer;
                    if ( m_FeedbackCommit.size() >= 64 )
                        m_FeedbackCommit.pop_front();
                    m_FeedbackCommit.push_back( FeedbackCommit_t{ pFeedback, get_time_in_nanos(), bNoNewBuffer, m_bSentAsyncHint,
                        fghostshown::Get().bPaintNewFrame, fghostshown::Get().ulPaintTargetNs } );
                    GetVBlankTimer().NoteHostCommit( bNoNewBuffer );
                }
                // Test hook (ritz_host_vsync_test): forces the verdict per commit sent while the hint is
                // async, so a forced value also stops being applied when the hint goes vsync.
                if ( m_bSentAsyncHint && cv_ritz_host_vsync_test >= 0 )
                    fghostshown::Get().bHostVsync.store( cv_ritz_host_vsync_test != 0, std::memory_order_relaxed );
            }

            if ( m_pWPColorManagedSurface )
            {
                WaylandPlaneColorState colorState =
                {
                    .eColorspace  = oState->eColorspace,
                    .pHDRMetadata = oState->pHDRMetadata,
                };

                float flScale = cv_wayland_hdr10_saturation_scale;

                if ( !m_ColorState || *m_ColorState != colorState || m_flPreviousSaturationScale != flScale )
                {
                    m_ColorState = colorState;
                    m_flPreviousSaturationScale = flScale;

                    if ( m_pCurrentImageDescription )
                    {
                        wp_image_description_v1_destroy( m_pCurrentImageDescription );
                        m_pCurrentImageDescription = nullptr;
                    }

                    if ( oState->eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB )
                    {
                        m_pCurrentImageDescription = wp_color_manager_v1_create_windows_scrgb( m_pBackend->GetWPColorManager() );
                    }
                    else if ( oState->eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ )
                    {
                        wp_image_description_creator_params_v1 *pParams = wp_color_manager_v1_create_parametric_creator( m_pBackend->GetWPColorManager() );

                        if ( close_enough( flScale, 1.0f ) )
                        {
                            wp_image_description_creator_params_v1_set_primaries_named( pParams, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 );
                        }
                        else
                        {
                            wp_image_description_creator_params_v1_set_primaries( pParams,
                                (int32_t)(0.708 * flScale * 1'000'000.0),
                                (int32_t)(0.292 / flScale * 1'000'000.0),
                                (int32_t)(0.170 / flScale * 1'000'000.0),
                                (int32_t)(0.797 * flScale * 1'000'000.0),
                                (int32_t)(0.131 / flScale * 1'000'000.0),
                                (int32_t)(0.046 / flScale * 1'000'000.0),
                                (int32_t)(0.3127 * 1'000'000.0),
                                (int32_t)(0.3290 * 1'000'000.0) );
                        }
                        wp_image_description_creator_params_v1_set_tf_named( pParams, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ );
                        if ( m_ColorState->pHDRMetadata )
                        {
                            const hdr_metadata_infoframe *pInfoframe = &m_ColorState->pHDRMetadata->View<hdr_output_metadata>().hdmi_metadata_type1;

                            wp_image_description_creator_params_v1_set_mastering_display_primaries( pParams,
                                // Rescale...
                                (((int32_t)pInfoframe->display_primaries[0].x) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->display_primaries[0].y) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->display_primaries[1].x) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->display_primaries[1].y) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->display_primaries[2].x) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->display_primaries[2].y) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->white_point.x) * 1'000'000) / 0xC350,
                                (((int32_t)pInfoframe->white_point.y) * 1'000'000) / 0xC350);

                            wp_image_description_creator_params_v1_set_mastering_luminance( pParams,
                                pInfoframe->min_display_mastering_luminance,
                                pInfoframe->max_display_mastering_luminance );

                            wp_image_description_creator_params_v1_set_max_cll( pParams,
                                pInfoframe->max_cll );

                            wp_image_description_creator_params_v1_set_max_fall( pParams,
                                pInfoframe->max_fall );
                        }
                        m_pCurrentImageDescription = wp_image_description_creator_params_v1_create( pParams );
                    }
                }

                if ( m_pCurrentImageDescription )
                {
                    wp_color_management_surface_v1_set_image_description( m_pWPColorManagedSurface, m_pCurrentImageDescription, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL );
                }
                else
                {
                    wp_color_management_surface_v1_unset_image_description( m_pWPColorManagedSurface );
                }
            }
            else if ( m_pFrogColorManagedSurface )
            {
                frog_color_managed_surface_set_render_intent( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_RENDER_INTENT_PERCEPTUAL );
                switch ( oState->eColorspace )
                {
                    default:
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_UNDEFINED );
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_UNDEFINED );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR:
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC709 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_GAMMA_22 );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC2020 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC709 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_SCRGB_LINEAR );
                        break;
                }
            }

            // Fraction with denominator of 120 per. spec
            const uint32_t uScale = oState->uFractionalScale;

            wp_viewport_set_source(
                m_pViewport,
                wl_fixed_from_double( oState->flSrcX ),
                wl_fixed_from_double( oState->flSrcY ),
                wl_fixed_from_double( oState->flSrcWidth ),
                wl_fixed_from_double( oState->flSrcHeight ) );
            wp_viewport_set_destination(
                m_pViewport,
                WaylandScaleToLogical( oState->nDstWidth, uScale ),
                WaylandScaleToLogical( oState->nDstHeight, uScale ) );

            if ( m_pSubsurface )
            {
                wl_subsurface_set_position(
                    m_pSubsurface,
                    WaylandScaleToLogical( oState->nDestX, uScale ),
                    WaylandScaleToLogical( oState->nDestY, uScale ) );
            }
            // The x/y here does nothing? Why? What is it for...
            // Use the subsurface set_position thing instead.
            // Only attach when the buffer this surface holds actually changes.
            // Re-attaching the buffer already attached buys nothing and is what
            // desynchronised the acquire accounting -- see Present()'s comment
            // above. Damage plus commit is enough to have the host re-read the
            // buffer it already holds.
            if ( oState->pBuffer != m_pAttachedBuffer )
            {
                m_pAttachedBuffer = oState->pBuffer;
                wl_surface_attach( m_pSurface, oState->pBuffer, 0, 0 );
            }
            wl_surface_damage( m_pSurface, 0, 0, INT32_MAX, INT32_MAX );
            wl_surface_set_opaque_region( m_pSurface, oState->bOpaque ? m_pBackend->GetFullRegion() : nullptr );
            wl_surface_set_buffer_scale( m_pSurface, 1 );
        }
        else
        {
            if ( m_pAttachedBuffer )
            {
                m_pAttachedBuffer = nullptr;
                wl_surface_attach( m_pSurface, nullptr, 0, 0 );
            }
            wl_surface_damage( m_pSurface, 0, 0, INT32_MAX, INT32_MAX );
        }
    }

    void CWaylandPlane::CommitLibDecor( libdecor_configuration *pConfiguration )
    {
        int32_t uScale = GetScale();
        libdecor_state *pState = libdecor_state_new(
            WaylandScaleToLogical( g_nOutputWidth, uScale ),
            WaylandScaleToLogical( g_nOutputHeight, uScale ) );
        libdecor_frame_commit( m_pFrame, pState, pConfiguration );
        libdecor_state_free( pState );
    }

    void CWaylandPlane::Commit()
    {
        if ( m_bNeedsDecorCommit )
        {
            CommitLibDecor( nullptr );
            m_bNeedsDecorCommit = false;
        }

        wl_surface_commit( m_pSurface );
    }

    void CWaylandPlane::SetPresentationHint( bool bAsync )
    {
        if ( !m_pTearingControl || bAsync == m_bSentAsyncHint )
            return;

        m_bSentAsyncHint = bAsync;
        fghostshown::Get().bAsyncHint.store( bAsync, std::memory_order_relaxed );
        xdg_log.infof( "wayland: tearing hint -> %s", bAsync ? "async" : "vsync" );
        wp_tearing_control_v1_set_presentation_hint( m_pTearingControl,
            bAsync ? WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC : WP_TEARING_CONTROL_V1_PRESENTATION_HINT_VSYNC );
    }

    xdg_toplevel *CWaylandPlane::GetXdgToplevel() const
    {
        if ( !m_pFrame )
            return nullptr;

        return libdecor_frame_get_xdg_toplevel( m_pFrame );
    }

    void CWaylandPlane::Present( const FrameInfo_t::Layer_t *pLayer )
    {
        // A layer's texture only has a backend Fb (and therefore something
        // EnsureImported() can be called on) if it was created bFlippable --
        // i.e. actually exported as a dmabuf and imported into this backend.
        // Internally-rendered layers that are only ever sampled by the
        // compute composite (e.g. the settings overlay/FPS HUD's offscreen
        // ImGui render targets, SettingsOverlay.cpp/FpsDisplay.cpp) are not
        // flippable and have no backend Fb -- GetBackendFb() is nullptr for
        // them, same as CDRMFb's equivalent lookup in DRMBackend.cpp's
        // drm_prepare_liftoff() already guards against. Presenting one of
        // those directly as a Wayland plane isn't possible; the caller
        // (CWaylandConnector::Present()) is responsible for detecting this
        // and forcing a full vulkan_composite() pass instead so the layer
        // still ends up on screen -- this is just the last-line defence
        // against dereferencing a null IBackendFb*.
        CWaylandFb *pWaylandFb = ( pLayer && pLayer->tex && pLayer->tex->GetBackendFb() )
            ? static_cast<CWaylandFb*>( pLayer->tex->GetBackendFb()->EnsureImported() )
            : nullptr;
        wl_buffer *pBuffer = pWaylandFb ? pWaylandFb->GetHostBuffer() : nullptr;

        if ( pBuffer )
        {
            Present(
                ClipPlane( WaylandPlaneState
                {
                    .pBuffer     = pBuffer,
                    .pFb         = pWaylandFb,
                    .nDestX      = int32_t( -pLayer->offset.x ),
                    .nDestY      = int32_t( -pLayer->offset.y ),
                    .flSrcX      = 0.0,
                    .flSrcY      = 0.0,
                    .flSrcWidth  = double( pLayer->tex->width() ),
                    .flSrcHeight = double( pLayer->tex->height() ),
                    .nDstWidth   = int32_t( ceil( pLayer->tex->width() / double( pLayer->scale.x ) ) ),
                    .nDstHeight  = int32_t( ceil( pLayer->tex->height() / double( pLayer->scale.y ) ) ),
                    .eColorspace = pLayer->colorspace,
                    .pHDRMetadata = pLayer->hdr_metadata_blob,
                    .bOpaque     = pLayer->zpos == g_zposBase,
                    .uFractionalScale = GetScale(),
                } ) );
        }
        else
        {
            Present( std::nullopt );
        }
    }

    void CWaylandPlane::UpdateVRRRefreshRate()
    {
        if ( m_pParent )
            return;

        if ( !m_pConnector->HostCompositorIsCurrentlyVRR() )
            return;

        if ( m_pOutputs.empty() )
            return;

        int32_t nLargestRefreshRateMhz = 0;
        for ( wl_output *pOutput : m_pOutputs )
        {
            WaylandOutputInfo *pOutputInfo = m_pBackend->GetOutputInfo( pOutput );
            if ( !pOutputInfo )
                continue;

            nLargestRefreshRateMhz = std::max( nLargestRefreshRateMhz, pOutputInfo->nRefresh );
        }

        if ( nLargestRefreshRateMhz && nLargestRefreshRateMhz != g_nOutputRefresh )
        {
            // TODO(strategy): We should pick the largest refresh rate.
            xdg_log.infof( "Changed refresh to: %.3fhz", ConvertmHzToHz( (float) nLargestRefreshRateMhz ) );
            g_nOutputRefresh = nLargestRefreshRateMhz;
        }
    }

    void CWaylandPlane::Wayland_Surface_Enter( wl_surface *pSurface, wl_output *pOutput )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_pOutputs.emplace_back( pOutput );

        UpdateVRRRefreshRate();
    }
    void CWaylandPlane::Wayland_Surface_Leave( wl_surface *pSurface, wl_output *pOutput )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        std::erase( m_pOutputs, pOutput );

        UpdateVRRRefreshRate();
    }

    void CWaylandPlane::LibDecor_Frame_Configure( libdecor_frame *pFrame, libdecor_configuration *pConfiguration )
    {
	    if ( !libdecor_configuration_get_window_state( pConfiguration, &m_eWindowState ) )
		    m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;

        // The host's real fullscreen state, for "Only in fullscreen" (ForceGrab.h).
        steamcompmgr_set_outer_window_fullscreen( ( m_eWindowState & LIBDECOR_WINDOW_STATE_FULLSCREEN ) != 0 );

        int32_t uScale = GetScale();

        int nWidth, nHeight;
        if ( !libdecor_configuration_get_content_size( pConfiguration, m_pFrame, &nWidth, &nHeight ) )
        {
            // XXX(virtual connector): Move g_nOutputWidth etc to connector.
            // Right now we are doubling this up when we should not be.
            //
            // Which is causing problems.
            nWidth  = WaylandScaleToLogical( g_nOutputWidth, uScale );
            nHeight = WaylandScaleToLogical( g_nOutputHeight, uScale );
        }
        g_nOutputWidth  = WaylandScaleToPhysical( nWidth, uScale );
        g_nOutputHeight = WaylandScaleToPhysical( nHeight, uScale );

        CommitLibDecor( pConfiguration );

        force_repaint();
	}
    void CWaylandPlane::LibDecor_Frame_Close( libdecor_frame *pFrame )
    {
        xdg_log.warnf( "shutdown: outer window close requested by the compositor" );
        raise( SIGTERM );
    }
    void CWaylandPlane::LibDecor_Frame_Commit( libdecor_frame *pFrame )
    {
        m_bNeedsDecorCommit = true;
        force_repaint();
    }
    void CWaylandPlane::LibDecor_Frame_DismissPopup( libdecor_frame *pFrame, const char *pSeatName )
    {
    }

    void CWaylandPlane::Wayland_PresentationFeedback_SyncOutput( struct wp_presentation_feedback *pFeedback, wl_output *pOutput )
    {
    }
    uint64_t CWaylandPlane::TakeFeedbackContent( struct wp_presentation_feedback *pFeedback )
    {
        std::scoped_lock lock( m_FeedbackContentMutex );
        for ( auto it = m_FeedbackContent.begin(); it != m_FeedbackContent.end(); ++it )
        {
            if ( it->first == pFeedback )
            {
                const uint64_t ulContent = it->second;
                m_FeedbackContent.erase( it );
                return ulContent;
            }
        }
        return 0;
    }
    std::optional<CWaylandPlane::FeedbackCommit_t> CWaylandPlane::TakeFeedbackCommit( struct wp_presentation_feedback *pFeedback )
    {
        std::scoped_lock lock( m_FeedbackContentMutex );
        for ( auto it = m_FeedbackCommit.begin(); it != m_FeedbackCommit.end(); ++it )
        {
            if ( it->pFeedback == pFeedback )
            {
                const FeedbackCommit_t entry = *it;
                m_FeedbackCommit.erase( it );
                return entry;
            }
        }
        return std::nullopt;
    }
    void CWaylandPlane::Wayland_PresentationFeedback_Presented( struct wp_presentation_feedback *pFeedback, uint32_t uTVSecHi, uint32_t uTVSecLo, uint32_t uTVNSec, uint32_t uRefreshCycle, uint32_t uSeqHi, uint32_t uSeqLo, uint32_t uFlags )
    {
        uint64_t ulTime = ( ( ( uint64_t( uTVSecHi ) << 32ul ) | uTVSecLo ) * 1'000'000'000lu ) +
                          ( uint64_t( uTVNSec ) );

        if ( uRefreshCycle )
        {
            int32_t nRefresh = RefreshCycleTomHz( uRefreshCycle );
            if ( nRefresh && nRefresh != g_nOutputRefresh )
            {
                xdg_log.infof( "Changed refresh to: %.3fhz", ConvertmHzToHz( (float) nRefresh ) );
                g_nOutputRefresh = nRefresh;
            }

            m_pConnector->SetHostCompositorIsCurrentlyVRR( false );
        }
        else
        {
            m_pConnector->SetHostCompositorIsCurrentlyVRR( true );

            UpdateVRRRefreshRate();
        }

        fghostshown::Get().ulShown.fetch_add( 1, std::memory_order_relaxed );
        if ( uFlags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY )
            fghostshown::Get().ulZeroCopy.fetch_add( 1, std::memory_order_relaxed );
        if ( !( uFlags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC ) )
            fghostshown::Get().ulTorn.fetch_add( 1, std::memory_order_relaxed );
        // Does the host honour the async hint? (HostShown.h, VsyncVerdict.) Only commits
        // sent while the hint is async tell; the hint changes rarely, so a few feedbacks of
        // commits from before a change are noise the verdict's window absorbs.
        if ( m_bSentAsyncHint && cv_ritz_host_vsync_test < 0 )
            fghostshown::Get().bHostVsync.store( m_VsyncVerdict.Note( uFlags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC ), std::memory_order_relaxed );
        if ( m_bSentAsyncHint )
            fghostshown::Get().ulVerdictSamples.fetch_add( 1, std::memory_order_relaxed );
        fghostshown::Get().uFeedbackRefreshNs.store( uRefreshCycle, std::memory_order_relaxed );
        {
            // Judder (FrameGen/Judder.h): the refresh period is the host's, else the output's.
            const uint64_t ulContent = TakeFeedbackContent( pFeedback );
            const uint64_t ulRefreshNs = uRefreshCycle ? uRefreshCycle
                : ( g_nOutputRefresh > 0 ? gamescope::mHzToRefreshCycle( g_nOutputRefresh ) : 0 );
            fghostshown::JudderShared &J = fghostshown::Judder();
            std::scoped_lock lock( J.mutex );
            J.meter.Note( ulTime, ulContent, ulRefreshNs );
        }
        const std::optional<FeedbackCommit_t> oCommit = TakeFeedbackCommit( pFeedback );
        const bool bVsyncKind = uFlags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC;
        // Whether the host says at all how it showed the picture (a headless one sets no flag).
        const delaysave::Shown eShown = delaysave::ShownAs( bVsyncKind,
            uFlags & ( WP_PRESENTATION_FEEDBACK_KIND_HW_CLOCK | WP_PRESENTATION_FEEDBACK_KIND_HW_COMPLETION ), uRefreshCycle != 0 );
        if ( oCommit && !oCommit->bNoNewBuffer && oCommit->bNewFrame )
        {
            const int nRefresh = GetVBlankTimer().GetRefresh();
            delayprofile::Global().Host( oCommit->ulCommitNs, ulTime, oCommit->ulTargetNs,
                nRefresh > 0 ? mHzToRefreshCycle( nRefresh ) : 0, eShown );
        }
        if ( oCommit && !oCommit->bAsync && !oCommit->bNoNewBuffer && eShown != delaysave::Shown::Unknown )
            fghostshown::Get().bTearsUnasked.store( m_TearProofUnasked.Note( !bVsyncKind ), std::memory_order_relaxed );
        // Proof that the host really tears, for painting composited frames on arrival. Only a
        // new picture sent with the async hint says anything.
        if ( oCommit && oCommit->bAsync && !oCommit->bNoNewBuffer )
        {
            const bool bTears = m_TearProof.Note( !bVsyncKind );
            fghostshown::Get().bHostTears.store( bTears && cv_ritz_host_vsync_test != 1, std::memory_order_relaxed );
        }
        if ( oCommit )
            GetVBlankTimer().NoteHostLatency( int64_t( ulTime - oCommit->ulCommitNs ), oCommit->bNoNewBuffer );
        GetVBlankTimer().MarkVBlank( ulTime, true, gamescope::VBlankSource::HostFeedback );
        wp_presentation_feedback_destroy( pFeedback );

        // Nudge so that steamcompmgr releases commits.
        nudge_steamcompmgr();
    }
    void CWaylandPlane::Wayland_PresentationFeedback_Discarded( struct wp_presentation_feedback *pFeedback )
    {
        fghostshown::Get().ulDiscarded.fetch_add( 1, std::memory_order_relaxed );
        TakeFeedbackContent( pFeedback );
        TakeFeedbackCommit( pFeedback );
        wp_presentation_feedback_destroy( pFeedback );

        // Nudge so that steamcompmgr releases commits.
        nudge_steamcompmgr();
    }

    void CWaylandPlane::Wayland_FrogColorManagedSurface_PreferredMetadata(
        frog_color_managed_surface *pFrogSurface,
        uint32_t uTransferFunction,
        uint32_t uOutputDisplayPrimaryRedX,
        uint32_t uOutputDisplayPrimaryRedY,
        uint32_t uOutputDisplayPrimaryGreenX,
        uint32_t uOutputDisplayPrimaryGreenY,
        uint32_t uOutputDisplayPrimaryBlueX,
        uint32_t uOutputDisplayPrimaryBlueY,
        uint32_t uOutputWhitePointX,
        uint32_t uOutputWhitePointY,
        uint32_t uMaxLuminance,
        uint32_t uMinLuminance,
        uint32_t uMaxFullFrameLuminance )
    {
        auto *pHDRInfo = &m_pConnector->m_HDRInfo;
        pHDRInfo->bExposeHDRSupport         = ( cv_hdr_enabled && uTransferFunction == FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ );
        pHDRInfo->eOutputEncodingEOTF       = ( cv_hdr_enabled && uTransferFunction == FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ ) ? EOTF_PQ : EOTF_Gamma22;
        pHDRInfo->uMaxContentLightLevel     = uMaxLuminance;
        pHDRInfo->uMaxFrameAverageLuminance = uMaxFullFrameLuminance;
        pHDRInfo->uMinContentLightLevel     = uMinLuminance;

        auto *pDisplayColorimetry = &m_pConnector->m_DisplayColorimetry;
        pDisplayColorimetry->primaries.r = glm::vec2{ uOutputDisplayPrimaryRedX * 0.00002f, uOutputDisplayPrimaryRedY * 0.00002f };
        pDisplayColorimetry->primaries.g = glm::vec2{ uOutputDisplayPrimaryGreenX * 0.00002f, uOutputDisplayPrimaryGreenY * 0.00002f };
        pDisplayColorimetry->primaries.b = glm::vec2{ uOutputDisplayPrimaryBlueX * 0.00002f, uOutputDisplayPrimaryBlueY * 0.00002f };
        pDisplayColorimetry->white = glm::vec2{ uOutputWhitePointX * 0.00002f, uOutputWhitePointY * 0.00002f };

        xdg_log.infof( "PreferredMetadata: Red: %g %g, Green: %g %g, Blue: %g %g, White: %g %g, Max Luminance: %u nits, Min Luminance: %g nits, Max Full Frame Luminance: %u nits",
            uOutputDisplayPrimaryRedX * 0.00002, uOutputDisplayPrimaryRedY * 0.00002,
            uOutputDisplayPrimaryGreenX * 0.00002, uOutputDisplayPrimaryGreenY * 0.00002,
            uOutputDisplayPrimaryBlueX * 0.00002, uOutputDisplayPrimaryBlueY * 0.00002,
            uOutputWhitePointX * 0.00002, uOutputWhitePointY * 0.00002,
            uint32_t( uMaxLuminance ),
            uMinLuminance * 0.0001,
            uint32_t( uMaxFullFrameLuminance ) );
    }

    //

    void CWaylandPlane::Wayland_WPColorManagementSurfaceFeedback_PreferredChanged( wp_color_management_surface_feedback_v1 *pColorManagementSurface, unsigned int data)
    {
        UpdateWPPreferredColorManagement();
    }

    void CWaylandPlane::UpdateWPPreferredColorManagement()
    {
        if ( m_pParent )
            return;

        wp_image_description_v1 *pImageDescription = wp_color_management_surface_feedback_v1_get_preferred( m_pWPColorManagedSurfaceFeedback );
        wp_image_description_info_v1 *pImageDescInfo = wp_image_description_v1_get_information( pImageDescription );
        wp_image_description_info_v1_add_listener( pImageDescInfo, &s_ImageDescriptionInfoListener, this );
        wl_display_roundtrip( m_pBackend->GetDisplay() );

        wp_image_description_info_v1_destroy( pImageDescInfo );
        wp_image_description_v1_destroy( pImageDescription );
    }

    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Done( wp_image_description_info_v1 *pImageDescInfo )
    {
        auto *pHDRInfo = &m_pConnector->m_HDRInfo;
        if (m_pBackend->SupportsColorManagement()) {
            pHDRInfo->bExposeHDRSupport   = ( cv_hdr_enabled && m_pConnector->m_uMaxTargetLuminance > m_pConnector->m_uReferenceLuminance );
            pHDRInfo->eOutputEncodingEOTF = pHDRInfo->bExposeHDRSupport ? EOTF_PQ : EOTF_Gamma22;
        }

        xdg_log.infof( "HDR INFO" );
        xdg_log.infof( "  cv_hdr_enabled: %s", cv_hdr_enabled ? "true" : "false" );
        xdg_log.infof( "  uMaxLum: %u, uRefLum: %u", m_pConnector->m_uMaxTargetLuminance, m_pConnector->m_uReferenceLuminance);
        xdg_log.infof( "  bExposeHDRSupport: %s", pHDRInfo->bExposeHDRSupport ? "true" : "false" );
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_ICCFile( wp_image_description_info_v1 *pImageDescInfo, int32_t nICCFd, uint32_t uICCSize )
    {
        if ( nICCFd >= 0 )
            close( nICCFd );
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Primaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY )
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_PrimariesNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uPrimaries )
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TFPower( wp_image_description_info_v1 *pImageDescInfo, uint32_t uExp)
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TFNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uTF)
    {
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Luminances( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum, uint32_t uRefLum )
    {
        m_pConnector->m_uReferenceLuminance = uRefLum;
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TargetPrimaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY )
    {
        auto *pDisplayColorimetry = &m_pConnector->m_DisplayColorimetry;
        pDisplayColorimetry->primaries.r = glm::vec2{ nRedX / 1000000.0f, nRedY / 1000000.0f };
        pDisplayColorimetry->primaries.g = glm::vec2{ nGreenX / 1000000.0f, nGreenY / 1000000.0f };
        pDisplayColorimetry->primaries.b = glm::vec2{ nBlueX / 1000000.0f, nBlueY / 1000000.0f };
        pDisplayColorimetry->white = glm::vec2{ nWhiteX / 1000000.0f, nWhiteY / 1000000.0f };
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TargetLuminance( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum )
    {
        m_pConnector->m_uMaxTargetLuminance = uMaxLum;
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Target_MaxCLL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxCLL )
    {
        auto *pHDRInfo = &m_pConnector->m_HDRInfo;
        pHDRInfo->uMaxContentLightLevel = uMaxCLL;
        xdg_log.infof( "uMaxContentLightLevel: %u", uMaxCLL );
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Target_MaxFALL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxFALL )
    {
        auto *pHDRInfo = &m_pConnector->m_HDRInfo;
        pHDRInfo->uMaxFrameAverageLuminance = uMaxFALL;
    }

    //

    void CWaylandPlane::Wayland_FractionalScale_PreferredScale( wp_fractional_scale_v1 *pFractionalScale, uint32_t uScale )
    {
        bool bDirty = false;

        static uint32_t s_uGlobalFractionalScale = 120;
        if ( s_uGlobalFractionalScale != uScale )
        {
            if ( m_bHasRecievedScale )
            {
                g_nOutputWidth  = ( g_nOutputWidth  * uScale ) / m_uFractionalScale;
                g_nOutputHeight = ( g_nOutputHeight * uScale ) / m_uFractionalScale;
            }

            s_uGlobalFractionalScale = uScale;
            bDirty = true;
        }

        if ( m_uFractionalScale != uScale )
        {
            m_uFractionalScale = uScale;
            bDirty = true;
        }

        m_bHasRecievedScale = true;

        if ( bDirty )
            force_repaint();
    }

    ////////////////
    // CWaylandBackend
    ////////////////

    // Not const... weird.
    static libdecor_interface s_LibDecorInterface =
    {
        .error = []( libdecor *pContext, libdecor_error eError, const char *pMessage )
        {
            xdg_log.errorf( "libdecor: %s", pMessage );
        },
    };

    CWaylandBackend::CWaylandBackend()
    {
    }

    bool CWaylandBackend::Init()
    {
        g_nOutputWidth = g_nPreferredOutputWidth;
        g_nOutputHeight = g_nPreferredOutputHeight;
        g_nOutputRefresh = g_nNestedRefresh;

        // TODO: Dedupe the init of this stuff,
        // maybe move it away from globals for multi-display...
        if ( g_nOutputHeight == 0 )
        {
            if ( g_nOutputWidth != 0 )
            {
                fprintf( stderr, "Cannot specify -W without -H\n" );
                return false;
            }
            g_nOutputHeight = 720;
        }
        if ( g_nOutputWidth == 0 )
            g_nOutputWidth = g_nOutputHeight * 16 / 9;
        if ( g_nOutputRefresh == 0 )
            g_nOutputRefresh = ConvertHztomHz( 60 );

        if ( !( m_pDisplay = wl_display_connect( nullptr ) ) )
        {
            xdg_log.errorf( "Couldn't connect to Wayland display." );
            return false;
        }

        wl_registry *pRegistry;
        if ( !( pRegistry = wl_display_get_registry( m_pDisplay ) ) )
        {
            xdg_log.errorf( "Couldn't create Wayland registry." );
            return false;
        }

        wl_registry_add_listener( pRegistry, &s_RegistryListener, this );
        wl_display_roundtrip( m_pDisplay );

        if ( !m_pCompositor || !m_pSubcompositor || !m_pXdgWmBase || !m_pLinuxDmabuf || !m_pViewporter || !m_pPresentation || !m_pRelativePointerManager || !m_pPointerConstraints || !m_pShm )
        {
            xdg_log.errorf( "Couldn't create Wayland objects." );
            return false;
        }

		m_pEmptyRegion = wl_compositor_create_region( m_pCompositor );
		m_pFullRegion = wl_compositor_create_region( m_pCompositor );
		wl_region_add( m_pFullRegion, 0, 0, INT32_MAX, INT32_MAX );

        // Grab stuff from any extra bindings/listeners we set up, eg. format/modifiers.
        // (This round trip also delivers each wl_output's current mode.)
        wl_display_roundtrip( m_pDisplay );

        // The screen's resolution, for the game's default (nested) size. The
        // window has no output yet (wl_surface.enter needs a mapped surface),
        // so only an unambiguous single output is used; with several, leave it
        // unknown rather than guess the wrong monitor.
        if ( m_pOutputs.size() == 1 )
        {
            const WaylandOutputInfo &output = m_pOutputs.begin()->second;
            if ( output.nWidth > 0 && output.nHeight > 0 )
            {
                const bool bRotated = output.nTransform & 1; // 90/270, flipped or not
                g_nScreenWidth  = bRotated ? output.nHeight : output.nWidth;
                g_nScreenHeight = bRotated ? output.nWidth : output.nHeight;
            }
        }

        wl_registry_destroy( pRegistry );
        pRegistry = nullptr;

        InitClipboard();

        if ( m_pWPColorManager )
        {
            m_WPColorManagerFeatures.bSupportsGamescopeColorManagement = [this]() -> bool
            {
                // Features
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_PARAMETRIC ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_SET_PRIMARIES ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_SET_MASTERING_DISPLAY_PRIMARIES ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_EXTENDED_TARGET_VOLUME ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_SET_LUMINANCES ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, WP_COLOR_MANAGER_V1_FEATURE_WINDOWS_SCRGB ) )
                    return false;

                // Transfer Functions
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.eTransferFunctions, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ ) )
                    return false;

                // Primaries
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.ePrimaries, WP_COLOR_MANAGER_V1_PRIMARIES_SRGB ) )
                    return false;
                if ( !Algorithm::Contains( m_WPColorManagerFeatures.ePrimaries, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 ) )
                    return false;

                return true;
            }();

            if ( m_WPColorManagerFeatures.bSupportsGamescopeColorManagement )
            {
                // HDR10.
                {
                    wp_image_description_creator_params_v1 *pParams = wp_color_manager_v1_create_parametric_creator( m_pWPColorManager );
                    wp_image_description_creator_params_v1_set_primaries_named( pParams, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 );
                    wp_image_description_creator_params_v1_set_tf_named( pParams, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ );
                    m_pWPImageDescriptions[ GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ ] = wp_image_description_creator_params_v1_create( pParams );
                }

                // scRGB
                {
                    m_pWPImageDescriptions[ GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB ] = wp_color_manager_v1_create_windows_scrgb( m_pWPColorManager );
                }
            }
        }

        m_pLibDecor = libdecor_new( m_pDisplay, &s_LibDecorInterface );
        if ( !m_pLibDecor )
        {
            xdg_log.errorf( "Failed to init libdecor." );
            return false;
        }

        if ( !vulkan_init( vulkan_get_instance(), VK_NULL_HANDLE ) )
        {
            return false;
        }
        
        if ( !wlsession_init() )
        {
            xdg_log.errorf( "Failed to initialize Wayland session" );
            return false;
        }

        if ( !m_InputThread.Init( this ) )
        {
            xdg_log.errorf( "Failed to initialize input thread" );
            return false;
        }

        xdg_log.infof( "Initted Wayland backend" );

        return true;
    }

    bool CWaylandBackend::PostInit()
    {
        if ( m_pSinglePixelBufferManager )
        {
            wl_buffer *pBlackBuffer = wp_single_pixel_buffer_manager_v1_create_u32_rgba_buffer( m_pSinglePixelBufferManager, 0, 0, 0, ~0u );
            m_pOwnedBlackFb = new CWaylandFb( this, pBlackBuffer );
            m_BlackFb = m_pOwnedBlackFb.get();

            // Non-opaque, alpha 0: for "Block direct scanout" (CWaylandConnector::Present()).
            wl_buffer *pClearBuffer = wp_single_pixel_buffer_manager_v1_create_u32_rgba_buffer( m_pSinglePixelBufferManager, 0, 0, 0, 0 );
            m_pOwnedTransparentFb = new CWaylandFb( this, pClearBuffer );
        }
        else
        {
            m_pBlackTexture = vulkan_create_flat_texture( 1, 1, 0, 0, 0, 255 );
            if ( !m_pBlackTexture )
            {
                xdg_log.errorf( "Failed to create dummy black texture." );
                return false;
            }
            m_BlackFb = static_cast<CWaylandFb *>( m_pBlackTexture->GetBackendFb() );
        }

        if ( m_BlackFb == nullptr )
        {
            xdg_log.errorf( "Failed to create 1x1 black buffer." );
            return false;
        }

        m_pDefaultCursorInfo = GetX11HostCursor();
        m_pDefaultCursorSurface = CursorInfoToSurface( m_pDefaultCursorInfo );

        xdg_log.infof( "Post-Initted Wayland backend" );

        return true;
    }

    std::span<const char *const> CWaylandBackend::GetInstanceExtensions() const
    {
        return std::span<const char *const>{};
    }

    std::span<const char *const> CWaylandBackend::GetDeviceExtensions( VkPhysicalDevice pVkPhysicalDevice ) const
    {
        return std::span<const char *const>{};
    }

    VkImageLayout CWaylandBackend::GetPresentLayout() const
    {
        return VK_IMAGE_LAYOUT_GENERAL;
    }

    void CWaylandBackend::GetPreferredOutputFormat( uint32_t *pPrimaryPlaneFormat, uint32_t *pOverlayPlaneFormat ) const
    {
        // Prefer opaque for composition on the Wayland backend.

        uint32_t u8BitFormat = DRM_FORMAT_INVALID;
        if ( SupportsFormat( DRM_FORMAT_XRGB8888 ) )
            u8BitFormat = DRM_FORMAT_XRGB8888;
        else if ( SupportsFormat( DRM_FORMAT_XBGR8888 ) )
            u8BitFormat = DRM_FORMAT_XBGR8888;
        else if ( SupportsFormat( DRM_FORMAT_ARGB8888 ) )
            u8BitFormat = DRM_FORMAT_ARGB8888;
        else if ( SupportsFormat( DRM_FORMAT_ABGR8888 ) )
            u8BitFormat = DRM_FORMAT_ABGR8888;

        uint32_t u10BitFormat = DRM_FORMAT_INVALID;
        if ( SupportsFormat( DRM_FORMAT_XBGR2101010 ) )
            u10BitFormat = DRM_FORMAT_XBGR2101010;
        else if ( SupportsFormat( DRM_FORMAT_XRGB2101010 ) )
            u10BitFormat = DRM_FORMAT_XRGB2101010;
        else if ( SupportsFormat( DRM_FORMAT_ABGR2101010 ) )
            u10BitFormat = DRM_FORMAT_ABGR2101010;
        else if ( SupportsFormat( DRM_FORMAT_ARGB2101010 ) )
            u10BitFormat = DRM_FORMAT_ARGB2101010;

        assert( u8BitFormat != DRM_FORMAT_INVALID );

        *pPrimaryPlaneFormat = u10BitFormat != DRM_FORMAT_INVALID ? u10BitFormat : u8BitFormat;
        *pOverlayPlaneFormat = u8BitFormat;
    }

    bool CWaylandBackend::ValidPhysicalDevice( VkPhysicalDevice pVkPhysicalDevice ) const
    {
        return true;
    }

    void CWaylandBackend::DirtyState( bool bForce, bool bForceModeset )
    {
    }
    bool CWaylandBackend::PollState()
    {
        wl_display_flush( m_pDisplay );

        if ( wl_display_prepare_read( m_pDisplay ) == 0 )
        {
            int nRet = 0;
            pollfd pollfd =
            {
                .fd     = wl_display_get_fd( m_pDisplay ),
                .events = POLLIN,
            };

            do
            {
                nRet = poll( &pollfd, 1, 0 );
            } while ( nRet < 0 && ( errno == EINTR || errno == EAGAIN ) );

            if ( nRet > 0 )
                wl_display_read_events( m_pDisplay );
            else
                wl_display_cancel_read( m_pDisplay );
        }

        wl_display_dispatch_pending( m_pDisplay );

        DrainHostClipboard();

        return false;
    }

    std::shared_ptr<BackendBlob> CWaylandBackend::CreateBackendBlob( const std::type_info &type, std::span<const uint8_t> data )
    {
        return std::make_shared<BackendBlob>( data );
    }

    OwningRc<IBackendFb> CWaylandBackend::ImportDmabufToBackend( wlr_dmabuf_attributes *pDmaBuf )
    {
        zwp_linux_buffer_params_v1 *pBufferParams = zwp_linux_dmabuf_v1_create_params( m_pLinuxDmabuf );
        if ( !pBufferParams )
        {
            xdg_log.errorf( "Failed to create imported dmabuf params" );
            return nullptr;
        }

        for ( int i = 0; i < pDmaBuf->n_planes; i++ )
        {
            zwp_linux_buffer_params_v1_add(
                pBufferParams,
                pDmaBuf->fd[i],
                i,
                pDmaBuf->offset[i],
                pDmaBuf->stride[i],
                pDmaBuf->modifier >> 32,
                pDmaBuf->modifier & 0xffffffff);
        }

        wl_buffer *pImportedBuffer = zwp_linux_buffer_params_v1_create_immed(
            pBufferParams,
            pDmaBuf->width,
            pDmaBuf->height,
            pDmaBuf->format,
            0u );

        if ( !pImportedBuffer )
        {
            xdg_log.errorf( "Failed to import dmabuf" );
            return nullptr;
        }

        zwp_linux_buffer_params_v1_destroy( pBufferParams );

        return new CWaylandFb{ this, pImportedBuffer };
    }

    bool CWaylandBackend::UsesModifiers() const
    {
        if ( !cv_wayland_use_modifiers )
            return false;

        return m_bCanUseModifiers;
    }
    std::span<const uint64_t> CWaylandBackend::GetSupportedModifiers( uint32_t uDrmFormat ) const
    {
        auto iter = m_FormatModifiers.find( uDrmFormat );
        if ( iter == m_FormatModifiers.end() )
            return std::span<const uint64_t>{};

        return std::span<const uint64_t>{ iter->second.begin(), iter->second.end() };
    }

    IBackendConnector *CWaylandBackend::GetCurrentConnector()
    {
        return m_pFocusConnector;
    }
    IBackendConnector *CWaylandBackend::GetConnector( GamescopeScreenType eScreenType )
    {
        if ( eScreenType == GAMESCOPE_SCREEN_TYPE_INTERNAL )
            return GetCurrentConnector();

        return nullptr;
    }

    bool CWaylandBackend::SupportsPlaneHardwareCursor() const
    {
        // We use the nested hints cursor stuff.
        // Not our own plane.
        return false;
    }

    bool CWaylandBackend::SupportsTearing() const
    {
        // Host offers wp_tearing_control_v1; whether it tears: superdoc/features/backend-wayland.md, Tearing.
        return m_pTearingControlManager != nullptr;
    }
    bool CWaylandBackend::UsesVulkanSwapchain() const
    {
        return false;
    }

    bool CWaylandBackend::IsSessionBased() const
    {
        return false;
    }

    bool CWaylandBackend::SupportsExplicitSync() const
    {
        return true;
    }

    bool CWaylandBackend::IsPaused() const
    {
        return false;
    }

    bool CWaylandBackend::IsVisible() const
    {
        return true;
    }

    glm::uvec2 CWaylandBackend::CursorSurfaceSize( glm::uvec2 uvecSize ) const
    {
        return uvecSize;
    }

    void CWaylandBackend::HackUpdatePatchedEdid()
    {
        if ( !GetCurrentConnector() )
            return;

        // XXX: We should do this a better way that handles per-window and appid stuff
        // down the line
        if ( cv_hdr_enabled && GetCurrentConnector()->GetHDRInfo().bExposeHDRSupport )
        {
            setenv( "DXVK_HDR", "1", true );
        }
        else
        {
            setenv( "DXVK_HDR", "0", true );
        }

        WritePatchedEdid( GetCurrentConnector()->GetRawEDID(), GetCurrentConnector()->GetHDRInfo(), false );
    }

    bool CWaylandBackend::UsesVirtualConnectors()
    {
        return true;
    }
    std::shared_ptr<IBackendConnector> CWaylandBackend::CreateVirtualConnector( uint64_t ulVirtualConnectorKey )
    {
        std::shared_ptr<CWaylandConnector> pConnector = std::make_shared<CWaylandConnector>( this, ulVirtualConnectorKey );
        m_pFocusConnector = pConnector.get();

        if ( !pConnector->Init() )
        {
            return nullptr;
        }

        return pConnector;
    }

    ///////////////////
    // INestedHints
    ///////////////////

    void CWaylandBackend::OnBackendBlobDestroyed( BackendBlob *pBlob )
    {
        // Do nothing.
    }

    wl_surface *CWaylandBackend::CursorInfoToSurface( const std::shared_ptr<INestedHints::CursorInfo> &info )
    {
        if ( !info )
            return nullptr;

        uint32_t uStride = info->uWidth * 4;
        uint32_t uSize = uStride * info->uHeight;

        int32_t nFd = CreateShmBuffer( uSize, info->pPixels.data() );
        if ( nFd < 0 )
            return nullptr;
        defer( close( nFd ) );

        wl_shm_pool *pPool = wl_shm_create_pool( m_pShm, nFd, uSize );
        defer( wl_shm_pool_destroy( pPool ) );

        wl_buffer *pBuffer = wl_shm_pool_create_buffer( pPool, 0, info->uWidth, info->uHeight, uStride, WL_SHM_FORMAT_ARGB8888 );
        defer( wl_buffer_destroy( pBuffer ) );

        wl_surface *pCursorSurface = wl_compositor_create_surface( m_pCompositor );
        wl_surface_attach( pCursorSurface, pBuffer, 0, 0 );
        wl_surface_damage( pCursorSurface, 0, 0, INT32_MAX, INT32_MAX );
        wl_surface_commit( pCursorSurface );

        return pCursorSurface;
    }

    bool CWaylandBackend::SupportsColorManagement() const
    {
        return m_pFrogColorMgmtFactory != nullptr || ( m_pWPColorManager != nullptr && m_WPColorManagerFeatures.bSupportsGamescopeColorManagement );
    }

    void CWaylandBackend::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
    {
        m_pCursorInfo = info;

        if ( m_pCursorSurface )
        {
            wl_surface_destroy( m_pCursorSurface );
            m_pCursorSurface = nullptr;
        }

        m_pCursorSurface = CursorInfoToSurface( info );

        UpdateCursor();
    }
    void CWaylandBackend::SetRelativeMouseMode( wl_surface *pSurface, bool bRelative )
    {
        // Recorded before the early-out below, deliberately: with no pointer
        // yet there is nothing to lock, but the *intent* still stands and is
        // what the cursor rule needs (see m_bRelativeMouseRequested).
        m_bRelativeMouseRequested = bRelative;

        if ( !m_pPointer )
            return;

        if ( !!bRelative != !!m_pLockedPointer || ( pSurface != m_pLockedSurface && bRelative ) )
        {
            if ( m_pLockedPointer )
            {
                assert( m_pRelativePointer );

                zwp_locked_pointer_v1_destroy( m_pLockedPointer );
                m_pLockedPointer = nullptr;
                m_bPointerLocked = false;

                zwp_relative_pointer_v1_destroy( m_pRelativePointer );
                m_pRelativePointer = nullptr;

                m_pLockedSurface = nullptr;
            }

			if ( bRelative )
			{
				m_pLockedPointer = zwp_pointer_constraints_v1_lock_pointer( m_pPointerConstraints, pSurface, m_pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT );
				zwp_locked_pointer_v1_add_listener( m_pLockedPointer, &s_LockedPointerListener, this );

				m_pRelativePointer = zwp_relative_pointer_manager_v1_get_relative_pointer( m_pRelativePointerManager, m_pPointer );

				m_pLockedSurface = pSurface;
			}

            m_InputThread.SetRelativePointer( bRelative );

            UpdateCursor();
        }
    }

    // input.general's "Force grab keyboard" -- same shape as
    // SetRelativeMouseMode() just above: an early bookkeeping write (there
    // is nothing here that needs "requested but not yet possible" tracking
    // the way m_bRelativeMouseRequested does for the cursor rule, since
    // GetKeyboardGrabStatus() derives its answer entirely from
    // m_pKeyboardShortcutsInhibitManager/m_pKeyboardShortcutsInhibitor
    // instead of a separate intent flag), then create-or-destroy the
    // inhibitor to match.
    //
    // SAFETY: this only ever calls zwp_keyboard_shortcuts_inhibit_manager_v1
    // _inhibit_shortcuts(), which per the protocol's own doc comment stops
    // the HOST compositor's own shortcuts on pSurface+m_pSeat -- it has no
    // effect at all on which wl_keyboard events THIS process receives, so
    // gamescope's own keybind matching (wlserver's keyboard handling, RShift
    // / the reserved Ctrl+Alt+Shift+O) is untouched regardless of this
    // switch. See superdoc/features/input-general.md's Safety section.
    void CWaylandBackend::SetKeyboardGrabbed( wl_surface *pSurface, bool bGrabbed )
    {
        // Unsupported by this compositor -- see GetKeyboardGrabStatus().
        // g_bGrabbed/the config field still get written by the caller (same
        // as every non-SDL backend before this), just nothing live happens.
        if ( !m_pKeyboardShortcutsInhibitManager || !m_pSeat )
            return;

        if ( !!bGrabbed == !!m_pKeyboardShortcutsInhibitor && pSurface == m_pKeyboardShortcutsInhibitedSurface )
            return;

        if ( m_pKeyboardShortcutsInhibitor )
        {
            zwp_keyboard_shortcuts_inhibitor_v1_destroy( m_pKeyboardShortcutsInhibitor );
            m_pKeyboardShortcutsInhibitor = nullptr;
            m_pKeyboardShortcutsInhibitedSurface = nullptr;
            m_eKeyboardShortcutsInhibitorState = KeyboardGrabStatus::NotRequested;
        }

        if ( bGrabbed )
        {
            // Raises the protocol's own "already_inhibited" error if called
            // twice for the same surface+seat without a destroy between --
            // the early-out and the unconditional destroy-before-create
            // above both exist to keep that from ever happening here.
            m_pKeyboardShortcutsInhibitor = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts( m_pKeyboardShortcutsInhibitManager, pSurface, m_pSeat );
            zwp_keyboard_shortcuts_inhibitor_v1_add_listener( m_pKeyboardShortcutsInhibitor, &s_KeyboardShortcutsInhibitorListener, this );
            m_pKeyboardShortcutsInhibitedSurface = pSurface;
            m_eKeyboardShortcutsInhibitorState = KeyboardGrabStatus::Requested;

            xdg_log.infof( "input.force_grab_keyboard: requested a keyboard-shortcuts inhibitor" );
        }
        else
        {
            xdg_log.infof( "input.force_grab_keyboard: released the keyboard-shortcuts inhibitor" );
        }
    }

    CWaylandBackend::KeyboardGrabStatus CWaylandBackend::GetKeyboardGrabStatus() const
    {
        if ( !m_pKeyboardShortcutsInhibitManager )
            return KeyboardGrabStatus::Unsupported;
        if ( !m_pKeyboardShortcutsInhibitor )
            return KeyboardGrabStatus::NotRequested;
        return m_eKeyboardShortcutsInhibitorState;
    }

    void CWaylandBackend::Wayland_KeyboardShortcutsInhibitor_Active( zwp_keyboard_shortcuts_inhibitor_v1 *pInhibitor )
    {
        m_eKeyboardShortcutsInhibitorState = KeyboardGrabStatus::Active;
        xdg_log.infof( "input.force_grab_keyboard: compositor confirmed the inhibitor active" );
    }
    void CWaylandBackend::Wayland_KeyboardShortcutsInhibitor_Inactive( zwp_keyboard_shortcuts_inhibitor_v1 *pInhibitor )
    {
        m_eKeyboardShortcutsInhibitorState = KeyboardGrabStatus::Inactive;
        // Per the protocol doc: the compositor restored its own shortcuts,
        // typically the user invoking whatever escape it offers (Hyprland's
        // bypass bind -- see superdoc/features/input-general.md). Not an
        // error and not resent automatically; the switch itself is
        // unaffected and a later re-toggle (or the compositor's own
        // re-enable mechanism, which resends `active`) is how it comes back.
        xdg_log.infof( "input.force_grab_keyboard: compositor reported the inhibitor inactive (shortcuts restored)" );
    }

    // Can this backend put a real host cursor on screen right now, one that
    // follows the actual pointer? Two things can stop it: the pointer being
    // locked (a grabbed game -- the host pointer is pinned, so a host cursor
    // would sit frozen at the lock point rather than tracking anything), and
    // having no host cursor image to show in the first place. The latter is
    // real: m_pDefaultCursorSurface comes from GetX11HostCursor(), which
    // returns nullptr when gamescope was started with no X11/XWayland display
    // to snapshot the system cursor from.
    bool CWaylandBackend::HasUsableHostCursor() const
    {
        return NestedHostCursorUsable(
            /* bHavePointer     = */ m_pPointer != nullptr,
            // Requested OR confirmed. Either alone is unsafe: the request can
            // precede the host's confirmation by an unbounded time (and, as
            // seen live, may never be confirmed at all), while the
            // confirmation can outlive a request we've already withdrawn.
            // "Any sign the pointer is grabbed" is the answer that keeps
            // ImGui's cursor on, which is the failure-safe direction.
            /* bPointerLocked   = */ m_bPointerLocked || m_bRelativeMouseRequested,
            /* bHaveCursorImage = */ m_pDefaultCursorSurface != nullptr,
            /* bCursorEverywhere = */ m_bCursorEverywhere );
    }

    bool CWaylandBackend::PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere )
    {
        // Both terms, not just bOverlayActive: "Use everywhere" can be
        // toggled live while the overlay stays open, and UpdateCursor() has
        // to re-run to actually hide the host cursor it was already showing
        // -- an unchanged m_bOverlayCursorActive would otherwise skip that.
        if ( m_bOverlayCursorActive != bOverlayActive || m_bCursorEverywhere != bCursorEverywhere )
        {
            m_bOverlayCursorActive = bOverlayActive;
            m_bCursorEverywhere = bCursorEverywhere;
            UpdateCursor();
        }

        return bOverlayActive && HasUsableHostCursor();
    }

    void CWaylandBackend::UpdateCursor()
    {
        bool bUseHostCursor = false;

        if ( !m_pPointer )
            return;

        // Issue #69 / D29: while the settings overlay owns the pointer, show
        // the host's system cursor -- unconditionally, ahead of every rule
        // below. In particular ahead of the m_bKeyboardEntered test, which
        // normally sends us to the game's cursor image: gamescope holds
        // keyboard focus in exactly the situation the overlay is used in, and
        // a game's cursor image is the wrong chrome for the overlay anyway
        // (it can be a crosshair, or blank). Note this branch is reachable
        // only when the pointer isn't locked, which keeps it in agreement
        // with HasUsableHostCursor() -- the two must never disagree, or
        // SettingsOverlay would drop ImGui's cursor while nothing replaced
        // it. See backend.h's PresentOverlayCursor comment.
        if ( m_bOverlayCursorActive )
        {
            if ( HasUsableHostCursor() )
                wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, m_pDefaultCursorSurface, m_pDefaultCursorInfo->uXHotspot, m_pDefaultCursorInfo->uYHotspot );
            else
                // No system cursor available to show (pointer locked, or no
                // X11 display to have snapshotted one from). ImGui is drawing
                // its own, because PresentOverlayCursor() returned false --
                // so hide ours rather than leave the game's cursor image
                // doubled underneath it, which is #69's original bug.
                wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, nullptr, 0, 0 );

            return;
        }

		if ( cv_wayland_mouse_warp_without_keyboard_focus )
			bUseHostCursor = m_bPointerLocked && !m_bKeyboardEntered && m_pDefaultCursorSurface;
		else
			bUseHostCursor = !m_bKeyboardEntered && m_pDefaultCursorSurface;

        if ( bUseHostCursor )
        {
            wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, m_pDefaultCursorSurface, m_pDefaultCursorInfo->uXHotspot, m_pDefaultCursorInfo->uYHotspot );
        }
        else
        {
			bool bHideCursor = m_bPointerLocked || !m_pCursorSurface;

            if ( bHideCursor )
                wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, nullptr, 0, 0 );
            else
                wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, m_pCursorSurface, m_pCursorInfo->uXHotspot, m_pCursorInfo->uYHotspot );
        }
    }

    /////////////////////
    // Wayland Callbacks
    /////////////////////

    void CWaylandBackend::Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion )
    {
        if ( !strcmp( pInterface, wl_compositor_interface.name ) && uVersion >= 4u )
        {
            m_pCompositor = (wl_compositor *)wl_registry_bind( pRegistry, uName, &wl_compositor_interface, 4u );
        }
        if ( !strcmp( pInterface, wp_single_pixel_buffer_manager_v1_interface.name ) )
        {
            m_pSinglePixelBufferManager = (wp_single_pixel_buffer_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_single_pixel_buffer_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_subcompositor_interface.name ) )
        {
            m_pSubcompositor = (wl_subcompositor *)wl_registry_bind( pRegistry, uName, &wl_subcompositor_interface, 1u );
        }
        else if ( !strcmp( pInterface, xdg_wm_base_interface.name ) && uVersion >= 1u )
        {
            static constexpr xdg_wm_base_listener s_Listener =
            {
                .ping = []( void *pData, xdg_wm_base *pXdgWmBase, uint32_t uSerial )
                {
                    xdg_wm_base_pong( pXdgWmBase, uSerial );
                }
            };
            m_pXdgWmBase = (xdg_wm_base *)wl_registry_bind( pRegistry, uName, &xdg_wm_base_interface, 1u );
            xdg_wm_base_add_listener( m_pXdgWmBase, &s_Listener, this );
        }
        else if ( !strcmp( pInterface, zwp_linux_dmabuf_v1_interface.name ) && uVersion >= 3 )
        {
            m_pLinuxDmabuf = (zwp_linux_dmabuf_v1 *)wl_registry_bind( pRegistry, uName, &zwp_linux_dmabuf_v1_interface, 3u );
            static constexpr zwp_linux_dmabuf_v1_listener s_Listener =
            {
                .format   = WAYLAND_NULL(), // Formats are also advertised by the modifier event, ignore them here.
                .modifier = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Modifier ),
            };
            zwp_linux_dmabuf_v1_add_listener( m_pLinuxDmabuf, &s_Listener, this );
        }
        else if ( !strcmp( pInterface, wp_viewporter_interface.name ) )
        {
            m_pViewporter = (wp_viewporter *)wl_registry_bind( pRegistry, uName, &wp_viewporter_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_seat_interface.name ) && uVersion >= 8u )
        {
            m_pSeat = (wl_seat *)wl_registry_bind( pRegistry, uName, &wl_seat_interface, 8u );
            wl_seat_add_listener( m_pSeat, &s_SeatListener, this );
        }
        else if ( !strcmp( pInterface, wp_presentation_interface.name ) )
        {
            m_pPresentation = (wp_presentation *)wl_registry_bind( pRegistry, uName, &wp_presentation_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_output_interface.name ) )
        {
            wl_output *pOutput  = (wl_output *)wl_registry_bind( pRegistry, uName, &wl_output_interface, 4u );
            wl_output_add_listener( pOutput , &s_OutputListener, this );
            m_pOutputs.emplace( std::make_pair<struct wl_output *, WaylandOutputInfo>( std::move( pOutput ), WaylandOutputInfo{} ) );
        }
        else if ( !strcmp( pInterface, frog_color_management_factory_v1_interface.name ) )
        {
            m_pFrogColorMgmtFactory = (frog_color_management_factory_v1 *)wl_registry_bind( pRegistry, uName, &frog_color_management_factory_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_color_manager_v1_interface.name ) )
        {
            m_pWPColorManager = (wp_color_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_color_manager_v1_interface, 1u );
            wp_color_manager_v1_add_listener( m_pWPColorManager, &s_WPColorManagerListener, this );
        }
        else if ( !strcmp( pInterface, zwp_pointer_constraints_v1_interface.name ) )
        {
            m_pPointerConstraints = (zwp_pointer_constraints_v1 *)wl_registry_bind( pRegistry, uName, &zwp_pointer_constraints_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwp_relative_pointer_manager_v1_interface.name ) )
        {
            m_pRelativePointerManager = (zwp_relative_pointer_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_relative_pointer_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name ) )
        {
            // Optional -- unlike the required-globals check in Init(), a
            // host missing this one just leaves the switch unable to do
            // anything live (GetKeyboardGrabStatus() -> Unsupported), same
            // degrade-gracefully treatment force_grab_keyboard already gets
            // on every OTHER backend that isn't SDL. See
            // superdoc/features/input-general.md.
            m_pKeyboardShortcutsInhibitManager = (zwp_keyboard_shortcuts_inhibit_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_fractional_scale_manager_v1_interface.name ) )
        {
            m_pFractionalScaleManager = (wp_fractional_scale_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_fractional_scale_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_tearing_control_manager_v1_interface.name ) )
        {
            m_pTearingControlManager = (wp_tearing_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_tearing_control_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_shm_interface.name ) )
        {
            m_pShm = (wl_shm *)wl_registry_bind( pRegistry, uName, &wl_shm_interface, 1u );
        }
        else if ( !strcmp( pInterface, xdg_toplevel_icon_manager_v1_interface.name ) )
        {
            m_pToplevelIconManager = (xdg_toplevel_icon_manager_v1 *)wl_registry_bind( pRegistry, uName, &xdg_toplevel_icon_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_data_device_manager_interface.name ) )
        {
            m_pDataDeviceManager = (wl_data_device_manager *)wl_registry_bind( pRegistry, uName, &wl_data_device_manager_interface, 3u );
        }
        else if ( !strcmp( pInterface, zwp_primary_selection_device_manager_v1_interface.name ) )
        {
            m_pPrimarySelectionDeviceManager = (zwp_primary_selection_device_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_primary_selection_device_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, ext_data_control_manager_v1_interface.name ) )
        {
            m_pExtDataControlManager = (ext_data_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &ext_data_control_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwlr_data_control_manager_v1_interface.name ) )
        {
            // Version 1 on purpose: v2 only adds the primary selection, which
            // we deliberately do not sync.
            m_pWlrDataControlManager = (zwlr_data_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwlr_data_control_manager_v1_interface, 1u );
        }
    }

    void CWaylandBackend::Wayland_Modifier( zwp_linux_dmabuf_v1 *pDmabuf, uint32_t uFormat, uint32_t uModifierHi, uint32_t uModifierLo )
    {
        uint64_t ulModifier = ( uint64_t( uModifierHi ) << 32 ) | uModifierLo;

#if 0
        const char *pszExtraModifierName = "";
        if ( ulModifier == DRM_FORMAT_MOD_INVALID )
            pszExtraModifierName = " (Invalid)";
        if ( ulModifier == DRM_FORMAT_MOD_LINEAR )
            pszExtraModifierName = " (Invalid)";

        xdg_log.infof( "Modifier: %s (0x%" PRIX32 ") %lx%s", drmGetFormatName( uFormat ), uFormat, ulModifier, pszExtraModifierName );
#endif

        if ( ulModifier != DRM_FORMAT_MOD_INVALID )
            m_bCanUseModifiers = true;

        m_FormatModifiers[uFormat].emplace_back( ulModifier );
    }

    // Output

    void CWaylandBackend::Wayland_Output_Geometry( wl_output *pOutput, int32_t nX, int32_t nY, int32_t nPhysicalWidth, int32_t nPhysicalHeight, int32_t nSubpixel, const char *pMake, const char *pModel, int32_t nTransform )
    {
        m_pOutputs[ pOutput ].nTransform = nTransform;
    }
    void CWaylandBackend::Wayland_Output_Mode( wl_output *pOutput, uint32_t uFlags, int32_t nWidth, int32_t nHeight, int32_t nRefresh )
    {
        m_pOutputs[ pOutput ].nRefresh = nRefresh;
        if ( uFlags & WL_OUTPUT_MODE_CURRENT )
        {
            m_pOutputs[ pOutput ].nWidth = nWidth;
            m_pOutputs[ pOutput ].nHeight = nHeight;
        }
    }
    void CWaylandBackend::Wayland_Output_Done( wl_output *pOutput )
    {
    }
    void CWaylandBackend::Wayland_Output_Scale( wl_output *pOutput, int32_t nFactor )
    {
        m_pOutputs[ pOutput ].nScale = nFactor;
    }
    void CWaylandBackend::Wayland_Output_Name( wl_output *pOutput, const char *pName )
    {
    }
    void CWaylandBackend::Wayland_Output_Description( wl_output *pOutput, const char *pDescription )
    {
    }

    // Seat

    void CWaylandBackend::Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities )
    {
        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_POINTER ) != !!m_pPointer )
        {
            if ( m_pPointer )
            {
                wl_pointer_release( m_pPointer );
                m_pPointer = nullptr;
            }
            else
            {
                m_pPointer = wl_seat_get_pointer( m_pSeat );
                wl_pointer_add_listener( m_pPointer, &s_PointerListener, this );
            }
        }

        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_KEYBOARD ) != !!m_pKeyboard )
        {
            if ( m_pKeyboard )
            {
                wl_keyboard_release( m_pKeyboard );
                m_pKeyboard = nullptr;
            }
            else
            {
                m_pKeyboard = wl_seat_get_keyboard( m_pSeat );
                wl_keyboard_add_listener( m_pKeyboard, &s_KeyboardListener, this );
            }
        }
    }

    // Pointer

    void CWaylandBackend::Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_uPointerEnterSerial = uSerial;
        m_bMouseEntered = true;

        UpdateCursor();
    }
    void CWaylandBackend::Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_bMouseEntered = false;
    }

    // Keyboard

    void CWaylandBackend::Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_uKeyboardEnterSerial = uSerial;
        m_bKeyboardEntered = true;

        UpdateCursor();
    }
    void CWaylandBackend::Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_bKeyboardEntered = false;

        UpdateCursor();
    }

	void CWaylandBackend::Wayland_LockedPointer_Locked( zwp_locked_pointer_v1 *pLockedPointer )
	{
		m_bPointerLocked = true;
		UpdateCursor();
	}
	void CWaylandBackend::Wayland_LockedPointer_Unlocked( zwp_locked_pointer_v1 *pLockedPointer )
	{
		m_bPointerLocked = false;
		UpdateCursor();
	}

    // WP Color Manager

    void CWaylandBackend::Wayland_WPColorManager_SupportedIntent( wp_color_manager_v1 *pWPColorManager, uint32_t uRenderIntent )
    {
        m_WPColorManagerFeatures.eRenderIntents.push_back( static_cast<wp_color_manager_v1_render_intent>( uRenderIntent ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedFeature( wp_color_manager_v1 *pWPColorManager, uint32_t uFeature )
    {
        m_WPColorManagerFeatures.eFeatures.push_back( static_cast<wp_color_manager_v1_feature>( uFeature ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedTFNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uTF )
    {
        m_WPColorManagerFeatures.eTransferFunctions.push_back( static_cast<wp_color_manager_v1_transfer_function>( uTF ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedPrimariesNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uPrimaries )
    {
        m_WPColorManagerFeatures.ePrimaries.push_back( static_cast<wp_color_manager_v1_primaries>( uPrimaries ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_ColorManagerDone( wp_color_manager_v1 *pWPColorManager )
    {

    }

    // Data Source

    void CWaylandBackend::Wayland_DataSource_Send( struct wl_data_source *pSource, const char *pMime, int nFd )
    {
        // Two hazards fixed here, both of which used to bite on the
        // compositor thread this callback runs on:
        //
        //  - m_pClipboard was dereferenced unguarded, so a `send` arriving
        //    before anything had been copied was a null deref.
        //  - the write() was blocking. The reader is whatever host
        //    application asked to paste; if it is slow to read, a full pipe
        //    buffer stalls gamescope's frame pacing until it isn't.
        if ( !m_pClipboard )
        {
            close( nFd );
            return;
        }

        std::thread( [ nFd, sText = *m_pClipboard ]()
        {
            WriteClipboardPipe( nFd, sText, k_nClipboardTransferTimeoutMs );
        } ).detach();
    }
    void CWaylandBackend::Wayland_DataSource_Cancelled( struct wl_data_source *pSource )
    {
        wl_data_source_destroy( pSource );
    }

    ///////////////////
    // Clipboard sync
    ///////////////////
    //
    // Fallback chain, best first:
    //
    //   1. ext_data_control_manager_v1   -- the standardised protocol.
    //   2. zwlr_data_control_manager_v1  -- its wlroots predecessor, for
    //                                       compositors that have not caught
    //                                       up yet.
    //   3. wl_data_device                -- the ordinary clipboard, which only
    //                                       reports selections while we hold
    //                                       keyboard focus.
    //
    // 1 and 2 are true event hooks: the host tells us the moment its clipboard
    // changes, focused or not. 3 is the focus-based fallback.

    void CWaylandBackend::InitClipboard()
    {
        if ( !m_pSeat )
            return;

        auto fnOnText = [ this ]( std::string sText ) { this->OnHostClipboardText( std::move( sText ) ); };

        if ( m_pExtDataControlManager )
        {
            m_ExtDataControl.Init( m_pDisplay, m_pExtDataControlManager, m_pSeat, fnOnText );
            m_bHaveDataControl = m_ExtDataControl.IsValid();
        }
        else if ( m_pWlrDataControlManager )
        {
            m_WlrDataControl.Init( m_pDisplay, m_pWlrDataControlManager, m_pSeat, fnOnText );
            m_bHaveDataControl = m_WlrDataControl.IsValid();
        }

        if ( m_bHaveDataControl )
        {
            xdg_log.infof( "Clipboard sync: using %s.",
                m_pExtDataControlManager ? CExtDataControlTraits::pszName : CWlrDataControlTraits::pszName );
            return;
        }

        if ( m_pDataDeviceManager )
        {
            m_pDataDevice = wl_data_device_manager_get_data_device( m_pDataDeviceManager, m_pSeat );
            wl_data_device_add_listener( m_pDataDevice, &s_DataDeviceListener, this );
            xdg_log.infof( "Clipboard sync: no data-control protocol on this host; falling back to wl_data_device, "
                           "which only reports the host clipboard while gamescope is focused." );
        }
        else
        {
            xdg_log.infof( "Clipboard sync: host offers no clipboard protocol; disabled." );
        }
    }

    // Compositor thread. Called with whatever the X11 side (or an overlay
    // "copy" action) just put on gamescope's clipboard.
    void CWaylandBackend::PushClipboardToHost( const std::string &sText )
    {
        if ( !m_ClipboardGuard.ShouldPushToHost( sText ) )
            return;

        if ( m_bHaveDataControl )
        {
            if ( m_ExtDataControl.IsValid() )
                m_ExtDataControl.SetSelection( sText );
            else if ( m_WlrDataControl.IsValid() )
                m_WlrDataControl.SetSelection( sText );
            else
                m_bHaveDataControl = false; // The host revoked the device.
            return;
        }

        if ( !m_pDataDevice )
            return;

        m_pClipboard = std::make_shared<std::string>( sText );
        wl_data_source *pSource = wl_data_device_manager_create_data_source( m_pDataDeviceManager );
        wl_data_source_add_listener( pSource, &s_DataSourceListener, this );
        for ( const char *pMime : k_pszClipboardMimes )
            wl_data_source_offer( pSource, pMime );
        wl_data_device_set_selection( m_pDataDevice, pSource, m_uKeyboardEnterSerial );
    }

    // Any thread: this is where a transfer worker lands.
    void CWaylandBackend::OnHostClipboardText( std::string sText )
    {
        std::scoped_lock lock{ m_HostClipboardMutex };
        m_oPendingHostClipboard = std::move( sText );
    }

    // Compositor thread, once per PollState.
    void CWaylandBackend::DrainHostClipboard()
    {
        std::optional<std::string> osText;
        {
            std::scoped_lock lock{ m_HostClipboardMutex };
            osText.swap( m_oPendingHostClipboard );
        }

        if ( !osText )
            return;

        // Gate: the System settings tab's "Clipboard sync" switch
        // (Overlay/PanelSystem.cpp). The mailbox is still drained above even
        // when off, so a host value that arrived while sync was off is
        // dropped here rather than left to fire the moment it's re-enabled.
        if ( !g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) )
            return;

        if ( !m_ClipboardGuard.ShouldAcceptFromHost( *osText ) )
            return;

        // Hands it to every Xwayland server and to our own native Wayland
        // clients. The broadcast also offers it back to the host, which the
        // loop guard above has already recorded and will refuse -- that is the
        // Wayland half of the cycle being cut.
        gamescope_post_selection( *osText );
    }

    // wl_data_device fallback (layer 3 of the chain).

    void CWaylandBackend::Wayland_DataDevice_DataOffer( struct wl_data_device *pDevice, struct wl_data_offer *pOffer )
    {
        wl_data_offer_add_listener( pOffer, &s_DataOfferListener, this );
        m_DataOffers[ pOffer ] = { 0, std::string{} };
    }

    void CWaylandBackend::Wayland_DataOffer_Offer( struct wl_data_offer *pOffer, const char *pMime )
    {
        auto it = m_DataOffers.find( pOffer );
        if ( it == m_DataOffers.end() )
            return;

        int nRank = RankClipboardMime( pMime );
        if ( nRank > it->second.first )
            it->second = { nRank, pMime };
    }

    void CWaylandBackend::Wayland_DataDevice_Selection( struct wl_data_device *pDevice, struct wl_data_offer *pOffer )
    {
        if ( !pOffer )
            return;

        auto it = m_DataOffers.find( pOffer );
        std::string sMime = it != m_DataOffers.end() ? it->second.second : std::string{};

        // Privacy gate: the System settings tab's "Clipboard sync" switch
        // (Overlay/PanelSystem.cpp). Off skips the receive() itself, not just
        // the broadcast that follows it -- host clipboard text is never read
        // into this process at all while sync is off.
        if ( !sMime.empty() && g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) )
        {
            int nPipe[ 2 ];
            if ( pipe2( nPipe, O_CLOEXEC ) == 0 )
            {
                wl_data_offer_receive( pOffer, sMime.c_str(), nPipe[ 1 ] );
                close( nPipe[ 1 ] );
                wl_display_flush( m_pDisplay );

                std::thread( [ this, nFd = nPipe[ 0 ] ]()
                {
                    std::optional<std::string> osText = ReadClipboardPipe( nFd, k_nClipboardTransferTimeoutMs );
                    if ( osText )
                        this->OnHostClipboardText( std::move( *osText ) );
                } ).detach();
            }
        }

        m_DataOffers.erase( pOffer );
        wl_data_offer_destroy( pOffer );
    }

    // Primary Selection Source

    void CWaylandBackend::Wayland_PrimarySelectionSource_Send( struct zwp_primary_selection_source_v1 *pSource, const char *pMime, int nFd )
    {
	ssize_t len = m_pPrimarySelection->length();
        if ( write( nFd, m_pPrimarySelection->c_str(), len ) != len )
	    xdg_log.infof( "Failed to write all %zd bytes to clipboard", len );
        close( nFd );
    }
    void CWaylandBackend::Wayland_PrimarySelectionSource_Cancelled( struct zwp_primary_selection_source_v1 *pSource)
    {
        zwp_primary_selection_source_v1_destroy( pSource );
    }

    ///////////////////////
    // CWaylandInputThread
    ///////////////////////

    CWaylandInputThread::CWaylandInputThread()
        : m_Thread{ [this](){ this->ThreadFunc(); } }
    {
    }

    CWaylandInputThread::~CWaylandInputThread()
    {
        m_bInitted = true;
        m_bInitted.notify_all();

        m_Waiter.Shutdown();
        m_Thread.join();
    }

    bool CWaylandInputThread::Init( CWaylandBackend *pBackend )
    {
        m_pBackend = pBackend;

        if ( !( m_pXkbContext = xkb_context_new( XKB_CONTEXT_NO_FLAGS ) ) )
        {
            xdg_log.errorf( "Couldn't create xkb context." );
            return false;
        }

        if ( !( m_pQueue = wl_display_create_queue( m_pBackend->GetDisplay() ) ) )
        {
            xdg_log.errorf( "Couldn't create input thread queue." );
            return false;
        }

        if ( !( m_pDisplayWrapper = QueueLaunder( m_pBackend->GetDisplay() ) ) )
        {
            xdg_log.errorf( "Couldn't create display proxy for input thread" );
            return false;
        }

        wl_registry *pRegistry;
        if ( !( pRegistry = wl_display_get_registry( m_pDisplayWrapper.get() ) ) )
        {
            xdg_log.errorf( "Couldn't create registry for input thread" );
            return false;
        }
        wl_registry_add_listener( pRegistry, &s_RegistryListener, this );

        wl_display_roundtrip_queue( pBackend->GetDisplay(), m_pQueue );
        wl_display_roundtrip_queue( pBackend->GetDisplay(), m_pQueue );

        wl_registry_destroy( pRegistry );
        pRegistry = nullptr;

        if ( !m_pSeat || !m_pRelativePointerManager )
        {
            xdg_log.errorf( "Couldn't create Wayland input objects." );
            return false;
        }

        m_bInitted = true;
        m_bInitted.notify_all();
        return true;
    }

    // The display connection is dead by the time we get here, so say why before we take the process with us.
    static void LogDisplayError( const char *pszWhat, wl_display *pDisplay )
    {
        int nError = wl_display_get_error( pDisplay );

        if ( nError == EPROTO )
        {
            const wl_interface *pInterface = nullptr;
            uint32_t uId = 0;
            uint32_t uCode = wl_display_get_protocol_error( pDisplay, &pInterface, &uId );

            xdg_log.errorf( "%s: protocol error %u on %s@%u", pszWhat, uCode, pInterface ? pInterface->name : "<unknown>", uId );
        }
        else
        {
            xdg_log.errorf( "%s: %s", pszWhat, strerror( nError ) );
        }
    }

    void CWaylandInputThread::ThreadFunc()
    {
        m_bInitted.wait( false );

        if ( !m_Waiter.IsRunning() )
            return;

        int nFD = wl_display_get_fd( m_pBackend->GetDisplay() );
        if ( nFD < 0 )
        {
            xdg_log.errorf( "Couldn't get Wayland display fd for input thread." );
            abort();
        }

        CFunctionWaitable waitable( nFD );
        m_Waiter.AddWaitable( &waitable );

        int nRet = 0;
        while ( m_Waiter.IsRunning() )
        {
            if ( ( nRet = wl_display_dispatch_queue_pending( m_pBackend->GetDisplay(), m_pQueue ) ) < 0 )
            {
                LogDisplayError( "Failed to dispatch input thread queue", m_pBackend->GetDisplay() );
                abort();
            }

            if ( ( nRet = wl_display_prepare_read_queue( m_pBackend->GetDisplay(), m_pQueue ) ) < 0 )
            {
                if ( errno == EAGAIN || errno == EINTR )
                    continue;

                LogDisplayError( "Failed to prepare read of input thread queue", m_pBackend->GetDisplay() );
                abort();
            }

            if ( ( nRet = m_Waiter.PollEvents() ) <= 0 )
            {
                wl_display_cancel_read( m_pBackend->GetDisplay() );
                if ( nRet < 0 )
                {
                    xdg_log.errorf_errno( "Input thread poll failed" );
                    abort();
                }

                assert( nRet == 0 );
                continue;
            }

            if ( ( nRet = wl_display_read_events( m_pBackend->GetDisplay() ) ) < 0 )
            {
                LogDisplayError( "Failed to read events on input thread", m_pBackend->GetDisplay() );
                abort();
            }
        }
    }

    template <typename T>
    std::shared_ptr<T> CWaylandInputThread::QueueLaunder( T* pObject )
    {
        if ( !pObject )
            return nullptr;

        T *pObjectWrapper = (T*)wl_proxy_create_wrapper( (void *)pObject );
        if ( !pObjectWrapper )
            return nullptr;
        wl_proxy_set_queue( (wl_proxy *)pObjectWrapper, m_pQueue );

        return std::shared_ptr<T>{ pObjectWrapper, []( T *pThing ){ wl_proxy_wrapper_destroy( (void *)pThing ); } };
    }

    void CWaylandInputThread::SetRelativePointer( bool bRelative )
    {
        if ( bRelative == !!m_pRelativePointer.load() )
            return;
        // This constructors/destructors the display's mutex, so should be safe to do across threads.
        if ( !bRelative )
        {
            m_pRelativePointer = nullptr;
        }
        else
        {
            zwp_relative_pointer_v1 *pRelativePointer = zwp_relative_pointer_manager_v1_get_relative_pointer( m_pRelativePointerManager, m_pPointer );
            m_pRelativePointer = std::shared_ptr<zwp_relative_pointer_v1>{ pRelativePointer, []( zwp_relative_pointer_v1 *pObject ){ zwp_relative_pointer_v1_destroy( pObject ); } };
            zwp_relative_pointer_v1_add_listener( pRelativePointer, &s_RelativePointerListener, this );
        }
    }

    void CWaylandInputThread::HandleKey( uint32_t uKey, bool bPressed )
    {
        if ( m_uKeyModifiers & m_uModMask[ GAMESCOPE_WAYLAND_MOD_META ] )
        {
            switch ( uKey )
            {
                case KEY_F:
                {
                    if ( !bPressed )
                    {
                        static_cast< CWaylandConnector * >( m_pBackend->GetCurrentConnector() )->SetFullscreen( !g_bFullscreen );
                    }
                    return;
                }

                case KEY_N:
                {
                    if ( !bPressed )
                    {
                        g_wantedUpscaleFilter = GamescopeUpscaleFilter::PIXEL;
                    }
                    return;
                }

                case KEY_B:
                {
                    if ( !bPressed )
                    {
                        g_wantedUpscaleFilter = GamescopeUpscaleFilter::LINEAR;
                    }
                    return;
                }

                case KEY_U:
                {
                    if ( !bPressed )
                    {
                        g_wantedUpscaleFilter = ( g_wantedUpscaleFilter == GamescopeUpscaleFilter::FSR ) ?
                            GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::FSR;
                    }
                    return;
                }

                case KEY_Y:
                {
                    if ( !bPressed )
                    {
                        g_wantedUpscaleFilter = ( g_wantedUpscaleFilter == GamescopeUpscaleFilter::NIS ) ?
                            GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::NIS;
                    }
                    return;
                }

                case KEY_I:
                {
                    if ( !bPressed )
                    {
                        g_upscaleFilterSharpness = std::min( 20, g_upscaleFilterSharpness + 1 );
                    }
                    return;
                }

                case KEY_O:
                {
                    if ( !bPressed )
                    {
                        g_upscaleFilterSharpness = std::max( 0, g_upscaleFilterSharpness - 1 );
                    }
                    return;
                }

                case KEY_S:
                {
                    if ( !bPressed )
                    {
                        gamescope::CScreenshotManager::Get().TakeScreenshot( true );
                    }
                    return;
                }

                default:
                    break;
            }
        }

        wlserver_lock();
        wlserver_key( uKey, bPressed, ++m_uFakeTimestamp );
        wlserver_unlock();
    }

    // Registry

    void CWaylandInputThread::Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion )
    {
        if ( !strcmp( pInterface, wl_seat_interface.name ) && uVersion >= 8u )
        {
            m_pSeat = (wl_seat *)wl_registry_bind( pRegistry, uName, &wl_seat_interface, 8u );
            wl_seat_add_listener( m_pSeat, &s_SeatListener, this );
        }
        else if ( !strcmp( pInterface, zwp_relative_pointer_manager_v1_interface.name ) )
        {
            m_pRelativePointerManager = (zwp_relative_pointer_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_relative_pointer_manager_v1_interface, 1u );
        }
    }

    // Seat

    void CWaylandInputThread::Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities )
    {
        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_POINTER ) != !!m_pPointer )
        {
            if ( m_pPointer )
            {
                wl_pointer_release( m_pPointer );
                m_pPointer = nullptr;
            }
            else
            {
                m_pPointer = wl_seat_get_pointer( m_pSeat );
                wl_pointer_add_listener( m_pPointer, &s_PointerListener, this );
            }
        }

        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_KEYBOARD ) != !!m_pKeyboard )
        {
            if ( m_pKeyboard )
            {
                wl_keyboard_release( m_pKeyboard );
                m_pKeyboard = nullptr;
            }
            else
            {
                m_pKeyboard = wl_seat_get_keyboard( m_pSeat );
                wl_keyboard_add_listener( m_pKeyboard, &s_KeyboardListener, this );
            }
        }
    }

    void CWaylandInputThread::Wayland_Seat_Name( wl_seat *pSeat, const char *pName )
    {
        xdg_log.infof( "Seat name: %s", pName );
    }

    // Pointer

	void CWaylandInputThread::Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
	{
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

		m_pCurrentCursorSurface = pSurface;
		m_bMouseEntered = true;
		m_uPointerEnterSerial = uSerial;

		Wayland_Pointer_Motion( pPointer, 0, fSurfaceX, fSurfaceY );
	}
	void CWaylandInputThread::Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface )
	{
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

		m_pCurrentCursorSurface = nullptr;
		m_bMouseEntered = false;
	}
	void CWaylandInputThread::Wayland_Pointer_Motion( wl_pointer *pPointer, uint32_t uTime, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
	{
		if ( !m_bMouseEntered )
			return;

		CWaylandPlane *pPlane = (CWaylandPlane *)wl_surface_get_user_data( m_pCurrentCursorSurface );

		if ( !pPlane )
			return;

        if ( m_pRelativePointer.load() != nullptr )
            return;

        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
        {
            // Don't do any motion/movement stuff if we don't have kb focus
            m_ofPendingCursorX = fSurfaceX;
            m_ofPendingCursorY = fSurfaceY;
            return;
        }

		auto oState = pPlane->GetCurrentState();
        if ( !oState )
            return;

        uint32_t uScale = oState->uFractionalScale;

        double flX = ( wl_fixed_to_double( fSurfaceX ) * uScale / 120.0 + oState->nDestX ) / g_nOutputWidth;
        double flY = ( wl_fixed_to_double( fSurfaceY ) * uScale / 120.0 + oState->nDestY ) / g_nOutputHeight;

        wlserver_lock();
        wlserver_touchmotion( flX, flY, 0, ++m_uFakeTimestamp );
        wlserver_unlock();
    }
    void CWaylandInputThread::Wayland_Pointer_Button( wl_pointer *pPointer, uint32_t uSerial, uint32_t uTime, uint32_t uButton, uint32_t uState )
    {
        // Don't do any motion/movement stuff if we don't have kb focus
        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        wlserver_lock();
        wlserver_mousebutton( uButton, uState == WL_POINTER_BUTTON_STATE_PRESSED, ++m_uFakeTimestamp );
        wlserver_unlock();
    }
    void CWaylandInputThread::Wayland_Pointer_Axis( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis, wl_fixed_t fValue )
    {
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Source( wl_pointer *pPointer, uint32_t uAxisSource )
    {
        m_uAxisSource = uAxisSource;
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Stop( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis )
    {
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Discrete( wl_pointer *pPointer, uint32_t uAxis, int32_t nDiscrete )
    {
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Value120( wl_pointer *pPointer, uint32_t uAxis, int32_t nValue120 )
    {
        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        assert( uAxis == WL_POINTER_AXIS_VERTICAL_SCROLL || uAxis == WL_POINTER_AXIS_HORIZONTAL_SCROLL );

        // Vertical is first in the wl_pointer_axis enum, flip y,x -> x,y
        m_flScrollAccum[ !uAxis ] += nValue120 / 120.0;
    }
    void CWaylandInputThread::Wayland_Pointer_Frame( wl_pointer *pPointer )
    {
        defer( m_uAxisSource = WL_POINTER_AXIS_SOURCE_WHEEL );
        double flX = m_flScrollAccum[0];
        double flY = m_flScrollAccum[1];
        m_flScrollAccum[0] = 0.0;
        m_flScrollAccum[1] = 0.0;

        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        if ( m_uAxisSource != WL_POINTER_AXIS_SOURCE_WHEEL )
            return;

        if ( flX == 0.0 && flY == 0.0 )
            return;

        wlserver_lock();
        wlserver_mousewheel( flX, flY, ++m_uFakeTimestamp );
        wlserver_unlock();
    }

    // Keyboard

    void CWaylandInputThread::Wayland_Keyboard_Keymap( wl_keyboard *pKeyboard, uint32_t uFormat, int32_t nFd, uint32_t uSize )
    {
        // We are not doing much with the keymap, we pass keycodes thru.
        // Ideally we'd use this to influence our keymap to clients, eg. x server.

        defer( close( nFd ) );
        if ( uFormat != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 )
		return;

        char *pMap = (char *)mmap( nullptr, uSize, PROT_READ, MAP_PRIVATE, nFd, 0 );
        if ( !pMap || pMap == MAP_FAILED )
        {
            xdg_log.errorf( "Failed to map keymap fd." );
            return;
        }
        defer( munmap( pMap, uSize ) );

        xkb_keymap *pKeymap = xkb_keymap_new_from_string( m_pXkbContext, pMap, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS );
        if ( !pKeymap )
        {
            xdg_log.errorf( "Failed to create xkb_keymap" );
            return;
        }

        xkb_keymap_unref( m_pXkbKeymap );
        m_pXkbKeymap = pKeymap;

        for ( uint32_t i = 0; i < GAMESCOPE_WAYLAND_MOD_COUNT; i++ )
            m_uModMask[ i ] = 1u << xkb_keymap_mod_get_index( m_pXkbKeymap, WaylandModifierToXkbModifierName( ( WaylandModifierIndex ) i ) );
    }
    void CWaylandInputThread::Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_bKeyboardEntered = true;
        m_uScancodesHeld.clear();

        // Issue #102: the host is about to tell us exactly which keys are
        // down, so anything gamescope still *believes* is down is stale by
        // definition. Normally there is nothing to drop -- Keyboard_Leave
        // below released everything it knew about -- but a leave we never got
        // (the toplevel being destroyed and recreated, say) would otherwise
        // strand those presses in the hotkey ledger forever. See
        // wlserver_clear_pressed_hotkeys() for what one stranded modifier does
        // to the Right Ctrl binding.
        wlserver_lock();
        wlserver_clear_pressed_hotkeys();
        wlserver_unlock();

        const uint32_t *pBegin = (uint32_t *)pKeys->data;
        const uint32_t *pEnd = pBegin + ( pKeys->size / sizeof(uint32_t) );
        std::span<const uint32_t> keys{ pBegin, pEnd };
        for ( uint32_t uKey : keys )
        {
            HandleKey( uKey, true );
            m_uScancodesHeld.insert( uKey );
        }

        if ( m_ofPendingCursorX )
        {
            assert( m_ofPendingCursorY.has_value() );

            Wayland_Pointer_Motion( m_pPointer, 0, *m_ofPendingCursorX, *m_ofPendingCursorY );
            m_ofPendingCursorX = std::nullopt;
            m_ofPendingCursorY = std::nullopt;
        }
    }
    void CWaylandInputThread::Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_bKeyboardEntered = false;
        m_uKeyModifiers = 0;

        for ( uint32_t uKey : m_uScancodesHeld )
            HandleKey( uKey, false );

        m_uScancodesHeld.clear();

        // Issue #102: the releases above already emptied the hotkey ledger for
        // everything this thread knew was held. This covers what it did not --
        // a press that reached wlserver by some other route (the DRM/libinput
        // keyboard group, wlserver_debug_key) and whose release will now go to
        // the host instead of to us.
        wlserver_lock();
        wlserver_clear_pressed_hotkeys();
        wlserver_unlock();
    }
    void CWaylandInputThread::Wayland_Keyboard_Key( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uTime, uint32_t uKey, uint32_t uState )
    {
        if ( !m_bKeyboardEntered )
            return;

        const bool bPressed = uState == WL_KEYBOARD_KEY_STATE_PRESSED;
        const bool bWasPressed = m_uScancodesHeld.contains( uKey );
        if ( bWasPressed == bPressed )
            return;

        HandleKey( uKey, bPressed );

        if ( bWasPressed )
            m_uScancodesHeld.erase( uKey );
        else
            m_uScancodesHeld.emplace( uKey );
    }
    void CWaylandInputThread::Wayland_Keyboard_Modifiers( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uModsDepressed, uint32_t uModsLatched, uint32_t uModsLocked, uint32_t uGroup )
    {
        m_uKeyModifiers = uModsDepressed | uModsLatched | uModsLocked;
        // "Caps Lock behavior: Sync with system". Sent after enter too.
        wlserver_set_host_caps_lock( uModsLocked & m_uModMask[ GAMESCOPE_WAYLAND_MOD_CAPS ] );
    }
    void CWaylandInputThread::Wayland_Keyboard_RepeatInfo( wl_keyboard *pKeyboard, int32_t nRate, int32_t nDelay )
    {
    }

    // Relative Pointer

    void CWaylandInputThread::Wayland_RelativePointer_RelativeMotion( zwp_relative_pointer_v1 *pRelativePointer, uint32_t uTimeHi, uint32_t uTimeLo, wl_fixed_t fDx, wl_fixed_t fDy, wl_fixed_t fDxUnaccel, wl_fixed_t fDyUnaccel )
    {
		// Don't do any motion/movement stuff if we don't have kb focus
		if ( !m_pBackend->m_bPointerLocked || ( !cv_wayland_mouse_relmotion_without_keyboard_focus && !m_bKeyboardEntered ) )
			return;

        wlserver_lock();
        wlserver_mousemotion( wl_fixed_to_double( fDxUnaccel ), wl_fixed_to_double( fDyUnaccel ), ++m_uFakeTimestamp, ( uint64_t( uTimeHi ) << 32 ) | uTimeLo );
        wlserver_unlock();
    }

    /////////////////////////////////////
    // input.general's "Force grab keyboard"
    /////////////////////////////////////

    // Declared ad hoc, same convention SDLBackend.cpp's own
    // SDLBackend_SetKeyboardGrabbed() uses (see that function's comment) and
    // PanelInput.cpp already relies on for it -- no shared header, since
    // CWaylandBackend is local to this translation unit. A no-op on every
    // other backend (the dynamic_cast fails); on THIS backend, still a no-op
    // if the host compositor never advertised
    // zwp_keyboard_shortcuts_inhibit_manager_v1 (see SetKeyboardGrabbed()'s
    // own comment) -- g_bGrabbed and the config field are written by the
    // caller regardless, same as before this backend had a real
    // implementation.
    //
    // Runs on whichever thread calls it -- the same "steamcompmgr thread"
    // SetTitle()/RequestOutputSize() already call straight into libdecor
    // from (see SetTitle()'s own comment); this file's ONLY separate
    // dispatch thread is CWaylandInputThread, which owns nothing this
    // function touches (m_pSeat, the inhibit manager, and the connector's
    // own surface are all main-connection / steamcompmgr-thread state).
    void WaylandBackend_SetKeyboardGrabbed( bool bGrabbed )
    {
        if ( CWaylandBackend *pWaylandBackend = dynamic_cast<CWaylandBackend *>( GetBackend() ) )
        {
            if ( CWaylandConnector *pConnector = dynamic_cast<CWaylandConnector *>( pWaylandBackend->GetCurrentConnector() ) )
                pConnector->SetKeyboardGrabbed( bGrabbed );
        }
    }

    // PanelInput.cpp's input.backend_grab_support Diagnostics fact. A plain
    // literal C string, not the enum above -- same "no shared header, no
    // shared type" ad hoc convention as the free function just above (the
    // enum stays internal to this file; crossing a scoped enum between two
    // independently-compiled ad hoc declarations would be its own hazard for
    // no benefit over a string the row just prints verbatim). Returns
    // "not applicable" when this isn't even the running backend, so the
    // fact reads as "not this backend" rather than implying a request that
    // was never made on it.
    bool WaylandBackend_KeyboardGrabUnsupported()
    {
        CWaylandBackend *pBackend = dynamic_cast<CWaylandBackend *>( GetBackend() );
        return pBackend && pBackend->GetKeyboardGrabStatus() == CWaylandBackend::KeyboardGrabStatus::Unsupported;
    }

    const char *WaylandBackend_GetKeyboardGrabStatus()
    {
        CWaylandBackend *pWaylandBackend = dynamic_cast<CWaylandBackend *>( GetBackend() );
        if ( !pWaylandBackend )
            return "not applicable";

        switch ( pWaylandBackend->GetKeyboardGrabStatus() )
        {
            case CWaylandBackend::KeyboardGrabStatus::NotRequested: return "not requested";
            case CWaylandBackend::KeyboardGrabStatus::Unsupported:  return "unsupported by this compositor (no keyboard-shortcuts-inhibit protocol)";
            case CWaylandBackend::KeyboardGrabStatus::Requested:    return "requested; waiting for compositor confirmation";
            case CWaylandBackend::KeyboardGrabStatus::Active:       return "live (compositor honouring it)";
            case CWaylandBackend::KeyboardGrabStatus::Inactive:     return "requested; compositor declined";
        }
        return "not applicable";
    }

    /////////////////////////
    // Backend Instantiator
    /////////////////////////

    template <>
    bool IBackend::Set<CWaylandBackend>()
    {
        return Set( new CWaylandBackend{} );
    }
}
