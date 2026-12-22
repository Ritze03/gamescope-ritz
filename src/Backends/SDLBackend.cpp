// For the nested case, reads input from the SDL window and send to wayland

#include <X11/Xlib.h>
#include <thread>
#include <mutex>
#include <string>
#include <optional>

#include <linux/input-event-codes.h>
#include <signal.h>

#include "SDL_clipboard.h"
#include "SDL_events.h"
#include "gamescope_shared.h"
#include "main.hpp"
#include "wlserver.hpp"
#include <SDL.h>
#include <SDL_vulkan.h>
#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"
#include "ForceGrab.h"
#include "Utils/Defer.h"
#include "Utils/TaskbarIcon.h"
#include "refresh_rate.h"
#include "Clipboard/ClipboardSync.h"
#include "backend.h"
#include "Config/ConfigManager.h"

#include "sdlscancodetable.hpp"

// The focused refresh, restored over g_nNestedRefresh on FOCUS_GAINED after
// FOCUS_LOST swapped in g_nNestedUnfocusedRefresh. Atomic since the Resolution
// area started changing the refresh at runtime: the SDL thread reads it in the
// focus handler while the steamcompmgr thread rewrites it through
// CSDLBackend::OnNestedRefreshChanged() -- a stale copy here would revert a
// runtime refresh change the first time the window regained focus.
static std::atomic<int> g_nOldNestedRefresh = { 0 };
static bool g_bWindowFocused = true;
static LogScope sdl_log( "sdl_backend" );

static int g_nOutputWidthPts = 0;
static int g_nOutputHeightPts = 0;

extern bool g_bForceHDR10OutputDebug;
extern bool steamMode;
extern bool g_bFirstFrame;
extern int g_nPreferredOutputWidth;
extern int g_nPreferredOutputHeight;
extern uint32_t g_nScreenWidth;
extern uint32_t g_nScreenHeight;

namespace gamescope
{
	enum class SDLInitState
	{
		SDLInit_Waiting,
		SDLInit_Success,
		SDLInit_Failure,
	};

	enum SDLCustomEvents
	{
		GAMESCOPE_SDL_EVENT_TITLE,
		GAMESCOPE_SDL_EVENT_ICON,
		GAMESCOPE_SDL_EVENT_VISIBLE,
		GAMESCOPE_SDL_EVENT_GRAB,
		// input.general's "Force grab keyboard" row (PanelInput.cpp), via
		// SDLBackend_SetKeyboardGrabbed() below -- distinct from
		// GAMESCOPE_SDL_EVENT_GRAB just above, which is the MOUSE relative-
		// mode grab CSDLConnector::SetRelativeMouseMode() (force_grab_cursor)
		// drives through INestedHints. This one is the KEYBOARD grab, g_bGrabbed
		// (main.hpp), the same flag -g/--grab and the in-window Super+G
		// toggle (this file's SDL_KEYUP handler, KEY_G) already use.
		GAMESCOPE_SDL_EVENT_KEYBOARD_GRAB,
		GAMESCOPE_SDL_EVENT_CURSOR,
		// INestedHints::RequestOutputSize(): SDL_SetWindowSize() must run on
		// the SDL thread, so the request crosses over as an event with the
		// size parked in m_uRequestedOutputWidth/Height.
		GAMESCOPE_SDL_EVENT_RESIZE,

		GAMESCOPE_SDL_EVENT_COUNT,
	};

	class CSDLBackend;

	class CSDLConnector final : public CBaseBackendConnector, public INestedHints
	{
	public:
		CSDLConnector( CSDLBackend *pBackend );
		virtual bool Init();

		virtual ~CSDLConnector();

		/////////////////////
		// IBackendConnector
		/////////////////////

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
			return "SDLWindow";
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

		virtual int Present( const FrameInfo_t *pFrameInfo, bool bAsync ) override;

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
        virtual const char *GetClipboardSyncStatus() const override { return "SDL clipboard"; }
        virtual void RequestOutputSize( uint32_t uWidth, uint32_t uHeight ) override;
        virtual void OnNestedRefreshChanged( int nRefreshmHz ) override;

		//--

		SDL_Window *GetSDLWindow() const { return m_pWindow; }
		VkSurfaceKHR GetVulkanSurface() const { return m_pVkSurface; }
	private:
		CSDLBackend *m_pBackend = nullptr;
		SDL_Window *m_pWindow = nullptr;
		VkSurfaceKHR m_pVkSurface = VK_NULL_HANDLE;
		BackendConnectorHDRInfo m_HDRInfo{};
	};

	class CSDLBackend : public CBaseBackend
	{
	public:
		CSDLBackend();
		~CSDLBackend();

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

		virtual bool IsSessionBased() const override;
		virtual bool SupportsExplicitSync() const override;

		virtual bool IsPaused() const override;
		virtual bool IsVisible() const override;

		virtual glm::uvec2 CursorSurfaceSize( glm::uvec2 uvecSize ) const override;

		////////////////////////
		// INestedHints Compat
		///////////////////////

        void SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info );
        void SetRelativeMouseMode( bool bRelative );
        void SetVisible( bool bVisible );
        bool PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere );
        void SetTitle( std::shared_ptr<std::string> szTitle );
        void SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels );
        void SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection );
        void RequestOutputSize( uint32_t uWidth, uint32_t uHeight );
        void OnNestedRefreshChanged( int nRefreshmHz );

        // input.general's "Force grab keyboard" row (2026-09-27) -- see
        // SDLBackend_SetKeyboardGrabbed() below, the free function
        // PanelInput.cpp actually calls. SDL_SetWindowKeyboardGrab() must run
        // on the SDL thread (same rule RequestOutputSize()'s own comment
        // states for SDL_SetWindowSize()), so this parks the value and
        // crosses over as a user event, exactly like SetRelativeMouseMode()
        // just above does for the mouse-grab case.
        void SetKeyboardGrabbed( bool bGrabbed );
	protected:
		virtual void OnBackendBlobDestroyed( BackendBlob *pBlob ) override;
	private:
		void SDLThreadFunc();

		uint32_t GetUserEventIndex( SDLCustomEvents eEvent ) const;
		void PushUserEvent( SDLCustomEvents eEvent );

		bool m_bShown = false;
		CSDLConnector m_Connector; // Window.
		uint32_t m_uUserEventIdBase = 0u;
		std::vector<const char *> m_pszInstanceExtensions;

		std::thread m_SDLThread;
		std::atomic<SDLInitState> m_eSDLInit = { SDLInitState::SDLInit_Waiting };

		std::atomic<bool> m_bApplicationGrabbed = { false };
		std::atomic<bool> m_bApplicationVisible = { false };
		std::atomic<bool> m_bOverlayCursorActive = { false };
		// The Cursor tab's "Use everywhere" toggle, and whether the host
		// cursor is actually usable this frame (mirrors PresentOverlayCursor()'s
		// NestedHostCursorUsable() result) -- both mirrored here so the
		// GAMESCOPE_SDL_EVENT_CURSOR handler (run on the SDL thread, off of
		// PresentOverlayCursor()'s caller) can decide whether to show the
		// host's default cursor or hide it outright, instead of always
		// showing it whenever the overlay is active the way it did before
		// "Use everywhere" needed a way to say no to that.
		std::atomic<bool> m_bOverlayHostCursorUsable = { false };
		// SetKeyboardGrabbed()'s own parked value -- see that method's
		// comment for why this crosses to the SDL thread as an event
		// instead of calling SDL_SetWindowKeyboardGrab() inline.
		std::atomic<bool> m_bKeyboardGrabbed = { false };
		std::atomic<std::shared_ptr<INestedHints::CursorInfo>> m_pApplicationCursor;
		// Physical pixels asked for by RequestOutputSize(); consumed by the
		// GAMESCOPE_SDL_EVENT_RESIZE handler on the SDL thread.
		std::atomic<uint32_t> m_uRequestedOutputWidth = { 0 };
		std::atomic<uint32_t> m_uRequestedOutputHeight = { 0 };
		std::atomic<std::shared_ptr<std::string>> m_pApplicationTitle;
		std::atomic<std::shared_ptr<std::vector<uint32_t>>> m_pApplicationIcon;
		SDL_Surface *m_pIconSurface = nullptr;
		SDL_Surface *m_pCursorSurface = nullptr;
		SDL_Cursor *m_pCursor = nullptr;
	};

	//////////////////
	// CSDLConnector
	//////////////////

	CSDLConnector::CSDLConnector( CSDLBackend *pBackend )
		: m_pBackend{ pBackend }
	{
	}

	CSDLConnector::~CSDLConnector()
	{
		if ( m_pWindow )
			SDL_DestroyWindow( m_pWindow );
	}

	bool CSDLConnector::Init()
	{
		g_nOutputWidth = g_nPreferredOutputWidth;
		g_nOutputHeight = g_nPreferredOutputHeight;
		g_nOutputRefresh = g_nNestedRefresh;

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
			g_nOutputRefresh = gamescope::ConvertHztomHz( 60 );

		uint32_t uSDLWindowFlags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_ALLOW_HIGHDPI;

		if ( g_bBorderlessOutputWindow == true )
			uSDLWindowFlags |= SDL_WINDOW_BORDERLESS;

		if ( g_bFullscreen == true )
			uSDLWindowFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

		// Config seeds g_bGrabbed here, at backend Init() time, when the CLI
		// (-g/--grab, main.cpp's getopt loop) didn't already set it true --
		// the same "config seeds, an explicit CLI flag still wins" ordering
		// force_grab_cursor's startup seed uses in main.cpp's
		// apply_ritz_config_to_startup_state(), just done locally here
		// instead: this backend's Init() runs after both of main.cpp's
		// getopt passes, so g_bGrabbed already reflects an explicit -g by
		// the time this line runs. See input.general's "Force grab
		// keyboard" row, PanelInput.cpp, and
		// superdoc/features/input-general.md.
		if ( !g_bGrabbed && gamescope::config::ResolvedSettings().gamescope.force_grab_keyboard )
			g_bGrabbed = true;

		if ( g_bGrabbed == true )
			uSDLWindowFlags |= SDL_WINDOW_KEYBOARD_GRABBED;

		m_pWindow = SDL_CreateWindow(
			"gamescope",
			SDL_WINDOWPOS_UNDEFINED_DISPLAY( g_nNestedDisplayIndex ),
			SDL_WINDOWPOS_UNDEFINED_DISPLAY( g_nNestedDisplayIndex ),
			g_nOutputWidth,
			g_nOutputHeight,
			uSDLWindowFlags );

		if ( m_pWindow == nullptr )
			return false;

		if ( !SDL_Vulkan_CreateSurface( m_pWindow, vulkan_get_instance(), &m_pVkSurface ) )
		{
			fprintf(stderr, "SDL_Vulkan_CreateSurface failed: %s", SDL_GetError	() );
			return false;
		}

		return true;
	}

	GamescopeScreenType CSDLConnector::GetScreenType() const
	{
		return gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL;
	}
	GamescopePanelOrientation CSDLConnector::GetCurrentOrientation() const
	{
		return GAMESCOPE_PANEL_ORIENTATION_0;
	}
	bool CSDLConnector::SupportsHDR() const
	{
		return GetHDRInfo().IsHDR10();
	}
	bool CSDLConnector::IsHDRActive() const
	{
		// XXX: blah
		return false;
	}
	const BackendConnectorHDRInfo &CSDLConnector::GetHDRInfo() const
	{
		return m_HDRInfo;
	}
	bool CSDLConnector::IsVRRActive() const
	{
		return false;
	}
	std::span<const BackendMode> CSDLConnector::GetModes() const
	{
		return std::span<const BackendMode>{};
	}

	bool CSDLConnector::SupportsVRR() const
	{
		return false;
	}

	std::span<const uint8_t> CSDLConnector::GetRawEDID() const
	{
		return std::span<const uint8_t>{};
	}
	std::span<const uint32_t> CSDLConnector::GetValidDynamicRefreshRates() const
	{
		return std::span<const uint32_t>{};
	}

	void CSDLConnector::GetNativeColorimetry(
		bool bHDR10,
		displaycolorimetry_t *displayColorimetry, EOTF *displayEOTF,
		displaycolorimetry_t *outputEncodingColorimetry, EOTF *outputEncodingEOTF ) const
	{
		if ( g_bForceHDR10OutputDebug )
		{
			*displayColorimetry = displaycolorimetry_2020;
			*displayEOTF = EOTF_PQ;
			*outputEncodingColorimetry = displaycolorimetry_2020;
			*outputEncodingEOTF = EOTF_PQ;
		}
		else
		{
			*displayColorimetry = displaycolorimetry_709;
			*displayEOTF = EOTF_Gamma22;
			*outputEncodingColorimetry = displaycolorimetry_709;
			*outputEncodingEOTF = EOTF_Gamma22;
		}
	}

	int CSDLConnector::Present( const FrameInfo_t *pFrameInfo, bool bAsync )
	{
		// TODO: Resolve const crap
		std::optional oCompositeResult = vulkan_composite( (FrameInfo_t *)pFrameInfo, nullptr, false );
		if ( !oCompositeResult )
			return -EINVAL;

		vulkan_present_to_window();

		// TODO: Hook up PresentationFeedback.

		// Wait for the composite result on our side *after* we
		// commit the buffer to the compositor to avoid a bubble.
		vulkan_wait( *oCompositeResult, true );

		GetVBlankTimer().UpdateWasCompositing( true );
		GetVBlankTimer().ReportDrawTime( get_time_in_nanos() - g_SteamCompMgrVBlankTime.ulWakeupTime );

		return 0;
	}

	void CSDLConnector::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
	{
		m_pBackend->SetCursorImage( std::move( info ) );
	}
	void CSDLConnector::SetRelativeMouseMode( bool bRelative )
	{
		m_pBackend->SetRelativeMouseMode( bRelative );
	}
	void CSDLConnector::SetVisible( bool bVisible )
	{
		m_pBackend->SetVisible( bVisible );
	}
	bool CSDLConnector::PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere )
	{
		return m_pBackend->PresentOverlayCursor( bOverlayActive, bCursorEverywhere );
	}
	void CSDLConnector::SetTitle( std::shared_ptr<std::string> szTitle )
	{
		m_pBackend->SetTitle( std::move( szTitle ) );
	}
	void CSDLConnector::SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels )
	{
		m_pBackend->SetIcon( std::move( uIconPixels ) );
	}
	void CSDLConnector::RequestOutputSize( uint32_t uWidth, uint32_t uHeight )
	{
		m_pBackend->RequestOutputSize( uWidth, uHeight );
	}
	void CSDLConnector::OnNestedRefreshChanged( int nRefreshmHz )
	{
		m_pBackend->OnNestedRefreshChanged( nRefreshmHz );
	}

	// Loop guard for the SDL backend's clipboard, shared with the Wayland
	// backend. SDL raises SDL_CLIPBOARDUPDATE for our own SDL_SetClipboardText
	// too, so without this a single copy ping-pongs forever.
	// See superdoc/features/clipboard-sync.md.
	gamescope::CClipboardLoopGuard g_SDLClipboardGuard;

    void CSDLConnector::SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection )
    {
        if (eSelection == GAMESCOPE_SELECTION_CLIPBOARD)
		{
			if ( g_SDLClipboardGuard.ShouldPushToHost( *szContents ) )
				SDL_SetClipboardText(szContents->c_str());
		}
		else if (eSelection == GAMESCOPE_SELECTION_PRIMARY)
			SDL_SetPrimarySelectionText(szContents->c_str());
    }

	////////////////
	// CSDLBackend
	////////////////

	CSDLBackend::CSDLBackend()
		: m_Connector{ this }
		, m_SDLThread{ [this](){ this->SDLThreadFunc(); } }
	{
	}

	CSDLBackend::~CSDLBackend() {
		SDL_Event event = { .type = SDL_QUIT };
		SDL_PushEvent(&event);
		if (m_SDLThread.joinable())
			m_SDLThread.join();
	}

	bool CSDLBackend::Init()
	{
		m_eSDLInit.wait( SDLInitState::SDLInit_Waiting );

		return m_eSDLInit == SDLInitState::SDLInit_Success;
	}

	bool CSDLBackend::PostInit()
	{
		return true;
	}

	std::span<const char *const> CSDLBackend::GetInstanceExtensions() const
	{
		return std::span<const char *const>{ m_pszInstanceExtensions.begin(), m_pszInstanceExtensions.end() };
	}

	std::span<const char *const> CSDLBackend::GetDeviceExtensions( VkPhysicalDevice pVkPhysicalDevice ) const
	{
		return std::span<const char *const>{};
	}

	VkImageLayout CSDLBackend::GetPresentLayout() const
	{
		return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	}

	void CSDLBackend::GetPreferredOutputFormat( uint32_t *pPrimaryPlaneFormat, uint32_t *pOverlayPlaneFormat ) const
	{
		*pPrimaryPlaneFormat = VulkanFormatToDRM( VK_FORMAT_A2B10G10R10_UNORM_PACK32 );
		*pOverlayPlaneFormat = VulkanFormatToDRM( VK_FORMAT_B8G8R8A8_UNORM );
	}

	bool CSDLBackend::ValidPhysicalDevice( VkPhysicalDevice pVkPhysicalDevice ) const
	{
		return true;
	}

	void CSDLBackend::DirtyState( bool bForce, bool bForceModeset )
	{
	}
	bool CSDLBackend::PollState()
	{
		return false;
	}

	std::shared_ptr<BackendBlob> CSDLBackend::CreateBackendBlob( const std::type_info &type, std::span<const uint8_t> data )
	{
		return std::make_shared<BackendBlob>( data );
	}

	OwningRc<IBackendFb> CSDLBackend::ImportDmabufToBackend( wlr_dmabuf_attributes *pDmaBuf )
	{
		return new CBaseBackendFb();
	}

	bool CSDLBackend::UsesModifiers() const
	{
		return false;
	}
	std::span<const uint64_t> CSDLBackend::GetSupportedModifiers( uint32_t uDrmFormat ) const
	{
		return std::span<const uint64_t>{};
	}

	IBackendConnector *CSDLBackend::GetCurrentConnector()
	{
		return &m_Connector;
	}
	IBackendConnector *CSDLBackend::GetConnector( GamescopeScreenType eScreenType )
	{
		if ( eScreenType == GAMESCOPE_SCREEN_TYPE_INTERNAL )
			return &m_Connector;

		return nullptr;
	}

	bool CSDLBackend::SupportsPlaneHardwareCursor() const
	{
		// We use the nested hints cursor stuff.
		// Not our own plane.
		return false;
	}

	bool CSDLBackend::SupportsTearing() const
	{
		return false;
	}
	bool CSDLBackend::UsesVulkanSwapchain() const
	{
		return true;
	}

	bool CSDLBackend::IsSessionBased() const
	{
		return false;
	}

	bool CSDLBackend::SupportsExplicitSync() const
	{
		// We use a Vulkan swapchain, so yes.
		return true;
	}

	bool CSDLBackend::IsPaused() const
	{
		return false;
	}

	bool CSDLBackend::IsVisible() const
	{
		return true;
	}

	glm::uvec2 CSDLBackend::CursorSurfaceSize( glm::uvec2 uvecSize ) const
	{
		return uvecSize;
	}

	///////////////////
	// INestedHints
	///////////////////

	void CSDLBackend::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
	{
		m_pApplicationCursor = info;
		PushUserEvent( GAMESCOPE_SDL_EVENT_CURSOR );
	}
	void CSDLBackend::SetRelativeMouseMode( bool bRelative )
	{
		m_bApplicationGrabbed = bRelative;
		PushUserEvent( GAMESCOPE_SDL_EVENT_GRAB );
	}
	void CSDLBackend::SetKeyboardGrabbed( bool bGrabbed )
	{
		m_bKeyboardGrabbed = bGrabbed;
		PushUserEvent( GAMESCOPE_SDL_EVENT_KEYBOARD_GRAB );
	}
	void CSDLBackend::SetVisible( bool bVisible )
	{
		m_bApplicationVisible = bVisible;
		PushUserEvent( GAMESCOPE_SDL_EVENT_VISIBLE );
	}
	bool CSDLBackend::PresentOverlayCursor( bool bOverlayActive, bool bCursorEverywhere )
	{
		// A host cursor is on screen unless the game holds a pointer grab
		// (SDL_SetRelativeMouseMode() hides the OS cursor and pins the
		// pointer) or the user has asked for gamescope's own art everywhere.
		// In either case we report false and ImGui keeps drawing its own.
		//
		// The bHavePointer/bHaveCursorImage terms are unconditionally true
		// for SDL, unlike the Wayland backend: SDL always has a pointer
		// while it has a window, and SDL_GetDefaultCursor() always yields a
		// system cursor image, so there is no "no image to show" case to
		// guard against here.
		const bool bUsable = bOverlayActive && NestedHostCursorUsable(
			/* bHavePointer      = */ true,
			/* bPointerLocked    = */ m_bApplicationGrabbed,
			/* bHaveCursorImage  = */ true,
			/* bCursorEverywhere = */ bCursorEverywhere );

		// Idempotency guard: unlike the other INestedHints setters (which are
		// only ever called on a real state change), this one is driven every
		// frame from paint_all() (see steamcompmgr.cpp) to stay symmetric
		// with the DRM plane's per-frame gate -- so skip the SDL round-trip
		// unless something the event handler cares about actually changed,
		// or the event queue would get spammed at frame rate for no visible
		// effect. Both exchanges always run (no short-circuiting) so both
		// atomics land their new value regardless of which one changed.
		const bool bActiveChanged = m_bOverlayCursorActive.exchange( bOverlayActive ) != bOverlayActive;
		const bool bUsableChanged = m_bOverlayHostCursorUsable.exchange( bUsable ) != bUsable;
		if ( bActiveChanged || bUsableChanged )
			PushUserEvent( GAMESCOPE_SDL_EVENT_CURSOR );

		return bUsable;
	}
	void CSDLBackend::SetTitle( std::shared_ptr<std::string> szTitle )
	{
		m_pApplicationTitle = szTitle;
		PushUserEvent( GAMESCOPE_SDL_EVENT_TITLE );
	}
	void CSDLBackend::SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels )
	{
		m_pApplicationIcon = uIconPixels;
		PushUserEvent( GAMESCOPE_SDL_EVENT_ICON );
	}
	// Called on the steamcompmgr thread (the Resolution area's setter). The
	// SDL window may only be touched from the SDL thread, hence the hand-off
	// -- same shape as every other INestedHints setter above.
	void CSDLBackend::RequestOutputSize( uint32_t uWidth, uint32_t uHeight )
	{
		if ( !uWidth || !uHeight )
			return;
		m_uRequestedOutputWidth = uWidth;
		m_uRequestedOutputHeight = uHeight;
		PushUserEvent( GAMESCOPE_SDL_EVENT_RESIZE );
	}
	// See g_nOldNestedRefresh's comment: without this, FOCUS_GAINED would
	// put the launch-time refresh back over a runtime change.
	void CSDLBackend::OnNestedRefreshChanged( int nRefreshmHz )
	{
		g_nOldNestedRefresh = nRefreshmHz;
	}

	void CSDLBackend::SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection )
	{
		if (eSelection == GAMESCOPE_SELECTION_CLIPBOARD)
			SDL_SetClipboardText(szContents->c_str());
		else if (eSelection == GAMESCOPE_SELECTION_PRIMARY)
			SDL_SetPrimarySelectionText(szContents->c_str());
	}

	void CSDLBackend::OnBackendBlobDestroyed( BackendBlob *pBlob )
	{
		// Do nothing.
	}

	void CSDLBackend::SDLThreadFunc()
	{
		pthread_setname_np( pthread_self(), "gamescope-sdl" );

		m_uUserEventIdBase = SDL_RegisterEvents( GAMESCOPE_SDL_EVENT_COUNT );

		SDL_SetHint( SDL_HINT_APP_NAME, "Gamescope" );
		// GAMESCOPE_APP_ID: SDL2 has no app-id hint, but the WM class hints
		// become the Wayland app_id / X11 WM_CLASS. Only settable before the
		// window exists, so SDL gets no per-game app_id, just this override.
		if ( !gamescope::taskbar_icon::EnvAppId().empty() )
		{
			SDL_SetHint( "SDL_VIDEO_WAYLAND_WMCLASS", gamescope::taskbar_icon::EnvAppId().c_str() );
			SDL_SetHint( "SDL_VIDEO_X11_WMCLASS", gamescope::taskbar_icon::EnvAppId().c_str() );
		}
		SDL_SetHint( SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1" );

		if ( SDL_Init( SDL_INIT_VIDEO | SDL_INIT_EVENTS ) != 0 )
		{
			m_eSDLInit = SDLInitState::SDLInit_Failure;
			m_eSDLInit.notify_all();
			return;
		}

		if ( SDL_Vulkan_LoadLibrary( nullptr ) != 0 )
		{
			fprintf(stderr, "SDL_Vulkan_LoadLibrary failed: %s\n", SDL_GetError());
			m_eSDLInit = SDLInitState::SDLInit_Failure;
			m_eSDLInit.notify_all();
			return;
		}

		unsigned int uExtCount = 0;
		SDL_Vulkan_GetInstanceExtensions( nullptr, &uExtCount, nullptr );
		m_pszInstanceExtensions.resize( uExtCount );
		SDL_Vulkan_GetInstanceExtensions( nullptr, &uExtCount, m_pszInstanceExtensions.data() );

		if ( !m_Connector.Init() )
		{
			m_eSDLInit = SDLInitState::SDLInit_Failure;
			m_eSDLInit.notify_all();
			return;
		}

		if ( !vulkan_init( vulkan_get_instance(), m_Connector.GetVulkanSurface() ) )
		{
			m_eSDLInit = SDLInitState::SDLInit_Failure;
			m_eSDLInit.notify_all();
			return;
		}

		if ( !wlsession_init() )
		{
			fprintf( stderr, "Failed to initialize Wayland session\n" );
			m_eSDLInit = SDLInitState::SDLInit_Failure;
			m_eSDLInit.notify_all();
			return;
		}

		// Update g_nOutputWidthPts.
		{
			int width, height;
			SDL_GetWindowSize( m_Connector.GetSDLWindow(), &width, &height );
			g_nOutputWidthPts = width;
			g_nOutputHeightPts = height;

		#if SDL_VERSION_ATLEAST(2, 26, 0)
			SDL_GetWindowSizeInPixels( m_Connector.GetSDLWindow(), &width, &height );
		#endif
			g_nOutputWidth = width;
			g_nOutputHeight = height;

			// The screen the window opened on, in pixels, for the game's
			// default (nested) size. The desktop mode is in points on a
			// HiDPI host, so scale it by the window's own pixels/points ratio.
			int nDisplay = SDL_GetWindowDisplayIndex( m_Connector.GetSDLWindow() );
			SDL_DisplayMode mode;
			if ( nDisplay < 0 )
				nDisplay = g_nNestedDisplayIndex;
			if ( g_nOutputWidthPts > 0 && g_nOutputHeightPts > 0 && SDL_GetDesktopDisplayMode( nDisplay, &mode ) == 0 && mode.w > 0 && mode.h > 0 )
			{
				g_nScreenWidth  = (uint32_t)( (uint64_t)mode.w * g_nOutputWidth  / g_nOutputWidthPts );
				g_nScreenHeight = (uint32_t)( (uint64_t)mode.h * g_nOutputHeight / g_nOutputHeightPts );
			}
		}

		if ( g_bForceRelativeMouse )
		{
			SDL_SetRelativeMouseMode( SDL_TRUE );
			m_bApplicationGrabbed = true;
		}

		SDL_SetHint( SDL_HINT_TOUCH_MOUSE_EVENTS, "0" );

		g_nOldNestedRefresh = g_nNestedRefresh;

		m_eSDLInit = SDLInitState::SDLInit_Success;
		m_eSDLInit.notify_all();

		static uint32_t fake_timestamp = 0;

		wlserver.bWaylandServerRunning.wait( false );

		SDL_Event event;
		while( SDL_WaitEvent( &event ) )
		{
			fake_timestamp++;

			switch( event.type )
			{
				case SDL_QUIT: return;
				case SDL_CLIPBOARDUPDATE:
				{
					char *pClipBoard = SDL_GetClipboardText();
					char *pPrimarySelection = SDL_GetPrimarySelectionText();

					// Posted, not set directly: this runs on the SDL event
					// thread, and the broadcast has to happen on the
					// steamcompmgr thread.
					// Gate: the System settings tab's "Clipboard sync" switch
					// (Overlay/PanelSystem.cpp). Off means a host clipboard
					// change never reaches a client inside gamescope.
					if ( pClipBoard && gamescope::g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) &&
					     g_SDLClipboardGuard.ShouldAcceptFromHost( pClipBoard ) )
						gamescope_post_selection(pClipBoard);
					gamescope_set_selection(pPrimarySelection, GAMESCOPE_SELECTION_PRIMARY);

					SDL_free(pClipBoard);
					SDL_free(pPrimarySelection);
				}
				break;

				case SDL_MOUSEMOTION:
				{
					if ( m_bApplicationGrabbed )
					{
						if ( g_bWindowFocused )
						{
							wlserver_lock();
							wlserver_mousemotion( event.motion.xrel, event.motion.yrel, fake_timestamp );
							wlserver_unlock();
						}
					}
					else
					{
						wlserver_lock();
						wlserver_touchmotion(
							event.motion.x / float(g_nOutputWidthPts),
							event.motion.y / float(g_nOutputHeightPts),
							0,
							fake_timestamp );
						wlserver_unlock();
					}
				}
				break;

				case SDL_MOUSEBUTTONDOWN:
				case SDL_MOUSEBUTTONUP:
				{
					wlserver_lock();
					wlserver_mousebutton( SDLButtonToLinuxButton( event.button.button ),
										event.button.state == SDL_PRESSED,
										fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_MOUSEWHEEL:
				{
					wlserver_lock();
					wlserver_mousewheel( -event.wheel.x, -event.wheel.y, fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_FINGERMOTION:
				{
					wlserver_lock();
					wlserver_touchmotion( event.tfinger.x, event.tfinger.y, event.tfinger.fingerId, fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_FINGERDOWN:
				{
					wlserver_lock();
					wlserver_touchdown( event.tfinger.x, event.tfinger.y, event.tfinger.fingerId, fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_FINGERUP:
				{
					wlserver_lock();
					wlserver_touchup( event.tfinger.fingerId, fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_KEYDOWN:
				{
					// If this keydown event is super + one of the shortcut keys, consume the keydown event, since the corresponding keyup
					// event will be consumed by the next case statement when the user releases the key
					if ( event.key.keysym.mod & KMOD_LGUI )
					{
						uint32_t key = SDLScancodeToLinuxKey( event.key.keysym.scancode );
						const uint32_t shortcutKeys[] = {KEY_F, KEY_N, KEY_B, KEY_U, KEY_Y, KEY_I, KEY_O, KEY_S, KEY_G};
						const bool isShortcutKey = std::find(std::begin(shortcutKeys), std::end(shortcutKeys), key) != std::end(shortcutKeys);
						if ( isShortcutKey )
						{
							break;
						}
					}
				}
				[[fallthrough]];
				case SDL_KEYUP:
				{
					uint32_t key = SDLScancodeToLinuxKey( event.key.keysym.scancode );

					if ( event.type == SDL_KEYUP && ( event.key.keysym.mod & KMOD_LGUI ) )
					{
						bool handled = true;
						switch ( key )
						{
							case KEY_F:
								g_bFullscreen = !g_bFullscreen;
								SDL_SetWindowFullscreen( m_Connector.GetSDLWindow(), g_bFullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0 );
								break;
							case KEY_N:
								g_wantedUpscaleFilter = GamescopeUpscaleFilter::PIXEL;
								break;
							case KEY_B:
								g_wantedUpscaleFilter = GamescopeUpscaleFilter::LINEAR;
								break;
							case KEY_U:
								g_wantedUpscaleFilter = (g_wantedUpscaleFilter == GamescopeUpscaleFilter::FSR) ?
									GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::FSR;
								break;
							case KEY_Y:
								g_wantedUpscaleFilter = (g_wantedUpscaleFilter == GamescopeUpscaleFilter::NIS) ? 
									GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::NIS;
								break;
							case KEY_I:
								g_upscaleFilterSharpness = std::min(20, g_upscaleFilterSharpness + 1);
								break;
							case KEY_O:
								g_upscaleFilterSharpness = std::max(0, g_upscaleFilterSharpness - 1);
								break;
							case KEY_S:
								gamescope::CScreenshotManager::Get().TakeScreenshot( true );
								break;
							case KEY_G:
								g_bGrabbed = !g_bGrabbed;
								SDL_SetWindowKeyboardGrab( m_Connector.GetSDLWindow(), g_bGrabbed ? SDL_TRUE : SDL_FALSE );

								SDL_Event event;
								event.type = GetUserEventIndex( GAMESCOPE_SDL_EVENT_TITLE );
								SDL_PushEvent( &event );
								break;
							default:
								handled = false;
						}
						if ( handled )
						{
							break;
						}
					}

					// On Wayland, clients handle key repetition
					if ( event.key.repeat )
						break;

					wlserver_set_host_caps_lock( SDL_GetModState() & KMOD_CAPS );
					wlserver_lock();
					wlserver_key( key, event.type == SDL_KEYDOWN, fake_timestamp );
					wlserver_unlock();
				}
				break;

				case SDL_WINDOWEVENT:
				{
					// The host's real fullscreen state, for "Only in fullscreen"
					// (ForceGrab.h); any window event may follow a toggle.
					steamcompmgr_set_outer_window_fullscreen(
						( SDL_GetWindowFlags( m_Connector.GetSDLWindow() ) & SDL_WINDOW_FULLSCREEN ) != 0 );
					switch( event.window.event )
					{
						case SDL_WINDOWEVENT_CLOSE:
							sdl_log.warnf( "shutdown: outer window close requested by the compositor" );
							raise( SIGTERM );
							break;
						default:
							break;
						case SDL_WINDOWEVENT_SIZE_CHANGED:
							int width, height;
							SDL_GetWindowSize( m_Connector.GetSDLWindow(), &width, &height );
							g_nOutputWidthPts = width;
							g_nOutputHeightPts = height;

#if SDL_VERSION_ATLEAST(2, 26, 0)
							SDL_GetWindowSizeInPixels( m_Connector.GetSDLWindow(), &width, &height );
#endif
							g_nOutputWidth = width;
							g_nOutputHeight = height;

						[[fallthrough]];
						case SDL_WINDOWEVENT_MOVED:
						case SDL_WINDOWEVENT_SHOWN:
							{
								int display_index = 0;
								SDL_DisplayMode mode = { SDL_PIXELFORMAT_UNKNOWN, 0, 0, 0, 0 };

								display_index = SDL_GetWindowDisplayIndex( m_Connector.GetSDLWindow() );
								if ( SDL_GetDesktopDisplayMode( display_index, &mode ) == 0 )
								{
									g_nOutputRefresh = ConvertHztomHz( mode.refresh_rate );
								}
							}
							break;
						case SDL_WINDOWEVENT_FOCUS_LOST:
							g_nNestedRefresh = g_nNestedUnfocusedRefresh;
							g_bWindowFocused = false;
							// Issue #102: SDL delivers no release for a key
							// that was down when the window lost focus, so
							// every modifier held at this moment would stay in
							// the hotkey ledger for good. See
							// wlserver_clear_pressed_hotkeys().
							wlserver_lock();
							wlserver_clear_pressed_hotkeys();
							wlserver_unlock();
							break;
						case SDL_WINDOWEVENT_FOCUS_GAINED:
							g_nNestedRefresh = g_nOldNestedRefresh;
							g_bWindowFocused = true;
							wlserver_set_host_caps_lock( SDL_GetModState() & KMOD_CAPS );
							break;
						case SDL_WINDOWEVENT_EXPOSED:
							force_repaint();
							break;
					}
				}
				break;

				default:
				{
					if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_VISIBLE ) )
					{
						bool bVisible = m_bApplicationVisible;

						// If we are Steam Mode in nested, show the window
						// whenever we have had a first frame to match
						// what we do in embedded with Steam for testing
						// held commits, etc.
						if ( steamMode )
							bVisible |= !g_bFirstFrame;

						if ( m_bShown != bVisible )
						{
							m_bShown = bVisible;

							if ( m_bShown )
							{
								SDL_ShowWindow( m_Connector.GetSDLWindow() );
							}
							else
							{
								SDL_HideWindow( m_Connector.GetSDLWindow() );
							}
						}
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_TITLE ) )
					{
						std::shared_ptr<std::string> pAppTitle = m_pApplicationTitle;

						std::string szTitle = pAppTitle ? *pAppTitle : "gamescope";
						if ( g_bGrabbed )
							szTitle += " (grabbed)";
						SDL_SetWindowTitle( m_Connector.GetSDLWindow(), szTitle.c_str() );

						szTitle = "Title: " + szTitle;
						SDL_SetHint(SDL_HINT_SCREENSAVER_INHIBIT_ACTIVITY_NAME, szTitle.c_str() );
						SDL_DisableScreenSaver();
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_ICON ) )
					{
						std::shared_ptr<std::vector<uint32_t>> pIcon = m_pApplicationIcon;

						if ( m_pIconSurface )
						{
							SDL_FreeSurface( m_pIconSurface );
							m_pIconSurface = nullptr;
						}

						// The surface borrows the pixels: m_pApplicationIcon keeps the
						// game's alive, the static project icon covers "no game icon".
						const std::vector<uint32_t> *pPixels = pIcon.get();
						if ( !pPixels || pPixels->size() < 3 )
							pPixels = &gamescope::taskbar_icon::ProjectIconPixels();

						if ( pPixels->size() >= 3 )
						{
							const uint32_t uWidth = (*pPixels)[0];
							const uint32_t uHeight = (*pPixels)[1];

							m_pIconSurface = SDL_CreateRGBSurfaceFrom(
								const_cast<uint32_t *>( &(*pPixels)[2] ),
								uWidth, uHeight,
								32, uWidth * sizeof(uint32_t),
								0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
						}

						SDL_SetWindowIcon( m_Connector.GetSDLWindow(), m_pIconSurface );
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_GRAB ) )
					{
						SDL_SetRelativeMouseMode( m_bApplicationGrabbed ? SDL_TRUE : SDL_FALSE );
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_KEYBOARD_GRAB ) )
					{
						SDL_SetWindowKeyboardGrab( m_Connector.GetSDLWindow(), m_bKeyboardGrabbed ? SDL_TRUE : SDL_FALSE );
						// Refreshes the "(grabbed)" title suffix the same way
						// the in-window Super+G toggle (KEY_G, below) does
						// right after its own SDL_SetWindowKeyboardGrab() call.
						PushUserEvent( GAMESCOPE_SDL_EVENT_TITLE );
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_RESIZE ) )
					{
						const uint32_t uWidth = m_uRequestedOutputWidth;
						const uint32_t uHeight = m_uRequestedOutputHeight;
						if ( uWidth && uHeight )
						{
							// SDL_SetWindowSize() is ignored while
							// FULLSCREEN_DESKTOP is set, so a request
							// leaves fullscreen first -- the user asked for
							// a window of a size, and a fullscreen window
							// has no size of its own.
							if ( g_bFullscreen )
							{
								g_bFullscreen = false;
								SDL_SetWindowFullscreen( m_Connector.GetSDLWindow(), 0 );
							}

							// The request is in physical pixels (what
							// g_nOutputWidth/Height read back as);
							// SDL_SetWindowSize() wants points. On a HiDPI
							// host the two differ by the window's scale.
							int nPtsWidth = (int)uWidth;
							int nPtsHeight = (int)uHeight;
							if ( g_nOutputWidth && g_nOutputHeight && g_nOutputWidthPts && g_nOutputHeightPts )
							{
								nPtsWidth = (int)( (uint64_t)uWidth * g_nOutputWidthPts / g_nOutputWidth );
								nPtsHeight = (int)( (uint64_t)uHeight * g_nOutputHeightPts / g_nOutputHeight );
							}
							// Best effort: the host decides. Whatever it
							// grants arrives as SDL_WINDOWEVENT_SIZE_CHANGED
							// above and lands in g_nOutputWidth/Height the
							// normal way.
							SDL_SetWindowSize( m_Connector.GetSDLWindow(), nPtsWidth, nPtsHeight );
						}
					}
					else if ( event.type == GetUserEventIndex( GAMESCOPE_SDL_EVENT_CURSOR ) )
					{
						std::shared_ptr<INestedHints::CursorInfo> pCursorInfo = m_pApplicationCursor;

						if ( m_pCursorSurface )
						{
							SDL_FreeSurface( m_pCursorSurface );
							m_pCursorSurface = nullptr;
						}

						if ( m_pCursor )
						{
							SDL_FreeCursor( m_pCursor );
							m_pCursor = nullptr;
						}

						if ( pCursorInfo )
						{
							m_pCursorSurface = SDL_CreateRGBSurfaceFrom(
								pCursorInfo->pPixels.data(),
								pCursorInfo->uWidth,
								pCursorInfo->uHeight,
								32,
								pCursorInfo->uWidth * sizeof(uint32_t),
								0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);

							m_pCursor = SDL_CreateColorCursor( m_pCursorSurface, pCursorInfo->uXHotspot, pCursorInfo->uYHotspot );
						}

						// Issue #69 / D29: while the settings overlay owns the
						// pointer, show the host's *system* cursor instead of
						// the game's cursor image -- that image can be a
						// crosshair or fully blank, neither of which is
						// usable overlay chrome, and the system arrow is the
						// one the user recognises. m_pCursor is left built and
						// untouched, so the game's cursor comes back exactly
						// as it was (no staleness) the moment the overlay
						// closes and this event fires again.
						//
						// SDL_SetCursor(nullptr) does NOT restore the default
						// -- in SDL2 it means "redraw the current cursor" --
						// so the no-app-cursor case has to name the default
						// explicitly to get back to where it started.
						//
						// "Use everywhere": m_bOverlayHostCursorUsable is
						// false while it's on (PresentOverlayCursor() folds
						// it into NestedHostCursorUsable()), so this falls
						// into SDL_ShowCursor(SDL_DISABLE) instead of showing
						// the system arrow -- otherwise the overlay's own
						// CursorArt_Draw() pointer and SDL's OS-level one
						// would both be on screen at once. A locked game
						// (m_bApplicationGrabbed) also lands here, same as
						// before -- SDL_SetRelativeMouseMode() already hides
						// the OS cursor in that case, so this is a no-op for
						// that path, not a behaviour change.
						if ( m_bOverlayCursorActive )
						{
							if ( m_bOverlayHostCursorUsable )
							{
								SDL_ShowCursor( SDL_ENABLE );
								SDL_SetCursor( SDL_GetDefaultCursor() );
							}
							else
							{
								SDL_ShowCursor( SDL_DISABLE );
							}
						}
						else
						{
							SDL_ShowCursor( SDL_ENABLE );
							SDL_SetCursor( m_pCursor ? m_pCursor : SDL_GetDefaultCursor() );
						}
					}
				}
				break;
			}
		}
	}

	uint32_t CSDLBackend::GetUserEventIndex( SDLCustomEvents eEvent ) const
	{
		return m_uUserEventIdBase + uint32_t( eEvent );
	}

	void CSDLBackend::PushUserEvent( SDLCustomEvents eEvent )
	{
		SDL_Event event =
		{
			.user =
			{
				.type = GetUserEventIndex( eEvent ),
			},
		};
		SDL_PushEvent( &event );
	}

	// input.general's "Force grab keyboard" row (PanelInput.cpp) calls this
	// -- CSDLBackend is only visible within this translation unit, so a free
	// wrapper (declared ad hoc, no shared header, the same convention
	// PanelDisplay.cpp already uses for e.g. set_color_sdr_gamut_wideness())
	// is the seam PanelInput.cpp reaches through. A no-op on every other
	// backend (GetBackend() isn't a CSDLBackend, the cast fails) -- on
	// those, only the config field and g_bGrabbed itself (set by the row's
	// caller) change; see superdoc/features/input-general.md for what that
	// means per backend.
	void SDLBackend_SetKeyboardGrabbed( bool bGrabbed )
	{
		if ( CSDLBackend *pSDLBackend = dynamic_cast<CSDLBackend *>( GetBackend() ) )
			pSDLBackend->SetKeyboardGrabbed( bGrabbed );
	}

	/////////////////////////
	// Backend Instantiator
	/////////////////////////

	template <>
	bool IBackend::Set<CSDLBackend>()
	{
		return Set( new CSDLBackend{} );
	}
}
