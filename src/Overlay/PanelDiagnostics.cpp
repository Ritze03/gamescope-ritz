// The Compatibility area (id system.diagnostics, "Diagnostics" until 2026-11-08) --
// see PanelDiagnostics.h and superdoc/features/diagnostics.md.
#include "PanelDiagnostics.h"

#include <cstdio>
#include <string>

#include "DelayProfile.h"
#include "Diagnostics.h"
#include "UI/Registry.h"

namespace gamescope
{
	namespace
	{
		using diagnostics::ScanoutState;

		std::string Headline( const DiagnosticsView &v )
		{
			if ( v.bRunning )
				return "Checking...";
			if ( !v.bEverChecked )
				return "Not checked yet";
			return v.scanout.sHeadline;
		}

		// The check result under the rows, as ordinary rows (2026-11-08): an area with a
		// content body cannot split into columns, so the former body made the whole area
		// draw as one column.
		bool ScanoutOff()
		{
			const DiagnosticsView v = Diagnostics_View();
			return v.bEverChecked && v.scanout.eState == ScanoutState::Off;
		}

		std::string ReasonText()
		{
			const DiagnosticsView v = Diagnostics_View();
			return v.bEverChecked ? v.scanout.sReason : std::string();
		}

		// ---- delay profiler (DelayProfile.h) --------------------------------
		namespace dp = delayprofile;

		dp::Snapshot Delay() { return dp::Global().Read(); }

		std::string Ms( double fl, const char *pszNone = "not measured" )
		{
			if ( fl < 0 )
				return pszNone;
			char sz[ 32 ];
			snprintf( sz, sizeof( sz ), "%.*f ms", fl < 1.0 ? 2 : 1, fl );
			return sz;
		}

		// The reasons a paint was redrawn, as names; past nMax the rest is counted.
		std::string Reasons( uint32_t uWhy, int nMax )
		{
			static constexpr const char *k_apszWhy[] = { "FSR", "NIS", "effects", "HUD", "Zoom",
				"frame gen", "motion blur", "ReShade", "scaling filter", "colors", "background blur",
				"fade", "notification", "HDR" };
			std::string s;
			int n = 0, nMore = 0;
			for ( uint32_t i = 0; i < std::size( k_apszWhy ); i++ )
			{
				if ( !( uWhy & ( 1u << i ) ) )
					continue;
				if ( n++ >= nMax )
					nMore++;
				else
					s += ( s.empty() ? "" : ", " ) + std::string( k_apszWhy[ i ] );
			}
			if ( nMore )
				s += " +" + std::to_string( nMore );
			return s.empty() ? "other layers" : s;
		}

		// A feature whose work is part of the one GPU pass, so it has no number of its own.
		std::string Shared( uint32_t uBits )
		{
			const dp::Snapshot s = Delay();
			return !s.bPlayed ? "-" : s.uWhy & uBits ? "in the shared pass" : "off";
		}

		std::string Value( uint32_t uBit, double fl, const char *pszFormat, const char *pszNone )
		{
			const dp::Snapshot s = Delay();
			if ( !s.bPlayed )
				return "-";
			if ( !( s.uWhy & uBit ) )
				return "off";
			if ( fl < 0 )
				return pszNone;
			char sz[ 48 ];
			snprintf( sz, sizeof( sz ), pszFormat, fl );
			return sz;
		}

		void RegisterDelayRows( ui::Area &a )
		{
			a.Group( "Delay while playing" );
			a.GroupColumn( 0 );

			a.Facts( "diagnostics.delay_total", "Total added", []
			{
				const dp::Snapshot s = Delay();
				if ( s.flTotal < 0 )
					return std::string( "play a moment first" );
				return Ms( s.flTotal ) + ( s.flHost < 0 ? " + desktop" : "" );
			} )
				.Help( "From the game's frame being ready to the picture being shown: the three rows "
				       "below added up. Averaged over the last second of play before this menu opened, "
				       "because the menu itself changes the delay. Close it, play a moment and reopen "
				       "it to measure again. Frame generation and motion blur come on top." )
				.Keywords( "delay latency input lag profiler total milliseconds performance while playing" );

			a.Facts( "diagnostics.delay_wait", "Waiting for refresh", []{ return Ms( Delay().flWait, "-" ); } )
				.Help( "Measured: from the game's frame being ready until gamescope starts on it, mostly "
				       "waiting for the screen's next refresh." )
				.Keywords( "delay waiting refresh wake-up vblank" );

			a.Facts( "diagnostics.delay_draw", "Drawing", []{ return Ms( Delay().flDraw, "-" ); } )
				.Help( "Measured: from gamescope starting on the frame until it is handed to the desktop, "
				       "including the wait for the graphics card." )
				.Keywords( "delay drawing compositing paint" );

			a.Facts( "diagnostics.delay_desktop", "Desktop showing it",
				[]{ const dp::Snapshot s = Delay(); return Ms( s.flHost, s.bPlayed ? "not measured" : "-" ); } )
				.Help( "Measured: from handing the picture to the desktop until the desktop reports it "
				       "shown. Only a Wayland desktop that sends this report can be measured. The "
				       "screen's own delay is not included." )
				.Keywords( "delay desktop host compositor presentation feedback" );

			a.Facts( "diagnostics.delay_picture", "Picture", []
			{
				const dp::Snapshot s = Delay();
				if ( !s.bPlayed )
					return std::string( "-" );
				return s.bComposited ? "redrawn: " + Reasons( s.uWhy, 2 ) : std::string( "passed straight through" );
			} )
				.Help( "Whether gamescope hands the game's picture on untouched, or has to draw a new one, "
				       "and which features ask for that." )
				.Keywords( "composite passthrough direct redrawn why" )
				.Live( "redrawn for", []
				{
					const dp::Snapshot s = Delay();
					return ui::Fact{ "redrawn for", s.bComposited ? Reasons( s.uWhy, 32 ) : std::string( "nothing" ) };
				} );

			a.Facts( "diagnostics.delay_arrival", "New frames go out", []
			{
				const double fl = Delay().flArrivalShare;
				return std::string( fl < 0 ? "-" : fl > 0.8 ? "as soon as ready" : fl < 0.2 ? "on the refresh" : "mixed" );
			} )
				.Help( "Whether a new game frame is sent at once, or waits for the screen's refresh." )
				.Keywords( "delay arrival refresh tearing vrr immediately" );

			a.Group( "What adds delay" );
			a.GroupColumn( 1 );

			a.Facts( "diagnostics.delay_gpu", "Graphics card work", []
			{
				const dp::Snapshot s = Delay();
				if ( !s.bPlayed )
					return std::string( "-" );
				return s.bComposited ? Ms( s.flGpu ) : std::string( "none" );
			} )
				.Help( "Measured: the graphics card's time for one redrawn picture, all features together. "
				       "It is part of Drawing. Features marked 'in the shared pass' are inside it and "
				       "cannot be timed one by one." )
				.Keywords( "delay gpu graphics card time shared pass" );

			a.Facts( "diagnostics.delay_effects", "Shader effects",
				[]{ return Value( dp::kEffects, Delay().flEffects, "%.2f ms", "not measured" ); } )
				.Help( "Measured: the graphics card's time for the shader effects alone. It is part of "
				       "Graphics card work, not on top of it." )
				.Keywords( "delay shader effects cost" );

			a.Facts( "diagnostics.delay_upscale", "FSR / NIS", []{ return Shared( dp::kFsr | dp::kNis ); } )
				.Help( "FSR and NIS have no timer of their own; their time is inside Graphics card work." )
				.Keywords( "delay fsr nis upscaling sharpen cost" );

			a.Facts( "diagnostics.delay_hud", "HUD and crosshair", []{ return Shared( dp::kHud ); } )
				.Help( "Putting them on the picture means redrawing it. No timer of their own; the time "
				       "is inside Graphics card work." )
				.Keywords( "delay hud fps crosshair cost" );

			a.Facts( "diagnostics.delay_zoom", "Zoom", []{ return Shared( dp::kZoom ); } )
				.Help( "Costs only while zoomed in, inside Graphics card work." )
				.Keywords( "delay zoom cost" );

			a.Facts( "diagnostics.delay_fg", "Frame generation",
				[]{ return Value( dp::kFrameGen, Delay().flHold, "+%.1f ms (estimate)", "not generating" ); } )
				.Help( "Estimate from frame pacing: how long pictures are held back so new ones fit in "
				       "between. It comes on top of the total." )
				.Keywords( "delay frame generation hold latency" );

			a.Facts( "diagnostics.delay_search", "Motion search",
				[]{ return Value( dp::kFrameGen, Delay().flMotionSearch, "%.2f ms", "not measured" ); } )
				.Help( "Measured: the graphics card's time for frame generation to follow the movement, "
				       "once per game frame. It is part of Graphics card work." )
				.Keywords( "delay frame generation motion search gpu" );

			a.Facts( "diagnostics.delay_blur", "Motion blur",
				[]{ return Value( dp::kMotionBlur, Delay().flBlur, "+%.1f ms (estimate)", "not applied" ); } )
				.Help( "Estimate: a blurred picture mixes in older moments, so it looks about half the "
				       "blur time late. It comes on top of the total." )
				.Keywords( "delay motion blur latency" );
		}
	}

	void PanelDiagnostics_RegisterArea( ui::Registry &reg )
	{
		// Labelled "Compatibility" since 2026-11-08; the id stays, as About kept
		// system.changelog.
		ui::Area &a = reg.Add( "system.diagnostics", "Compatibility", ui::Section::System );

		a.Keywords( "compatibility environment desktop gpu recommended detect machine "
		            "diagnostics check hyprland gnome kde direct scanout direct_scanout hyprctl frames "
		            "lost frame generation host nested wayland problem warning fix "
		            "wiki docs documentation render options browser link open "
		            "delay latency lag profiler milliseconds" );
		a.Summary( []{ return Headline( Diagnostics_View() ); } );
		a.WarnWhen( []{ return Diagnostics_HasWarning(); } );

		a.Columns( 2 );

		// ---- left: machine-wide settings ----------------------------------
		// Global, never per profile: they belong to the machine, not to a game. They
		// carry the config key of their global.json field (overlay.*), so the
		// per-profile dot and "Reset to inherited" leave them Plain.
		a.Group( "This machine" );
		a.GroupColumn( 0 );

		a.Switch( "display.block_direct_scanout", "Block direct scanout",
			ui::AnyBind::Of<bool>(
				[]{ return Diagnostics_BlockScanout(); },
				[]( bool b ) { Diagnostics_SetBlockScanout( b ); } ) )
			.Key( "overlay.diagnostics_block_scanout" )
			.ShownWhen( []{ return Diagnostics_ScanoutApplicable(); } )
			.Help( "Stops the host from putting gamescope's window straight on the screen. This may "
			       "help with picture corruption or artifacts. It costs frames with Frame generation, "
			       "because the host then draws every frame again. Not verified to work on every "
			       "host." )
			.Default( Diagnostics_Recommended().bBlockScanout )
			.Keywords( "scanout direct wayland host gnome mutter hyprland artifacts corruption "
			           "block noise glitch plane" );

		// Latched at the first output image (rendervulkan.cpp), so a change applies on
		// the next launch: the orange status says so on the row.
		a.Switch( "display.compress_output_images", "Compress output images",
			ui::AnyBind::Of<bool>(
				[]{ return Diagnostics_CompressOutputImages(); },
				[]( bool b ) { Diagnostics_SetCompressOutputImages( b ); } ) )
			.Key( "overlay.compress_output_images" )
			.ShownWhen( []{ return Diagnostics_ScanoutApplicable(); } )
			.StatusWhen( []{ return Diagnostics_CompressOutputImages() != Diagnostics_CompressOutputImagesAtLaunch()
			                         ? std::string( "Restart to apply" ) : std::string(); } )
			.Help( "On is gamescope's normal behaviour: the graphics driver may store the output "
			       "images compressed (AMD DCC). Turn it Off if the host's direct scanout "
			       "misbehaves: on RDNA 3 with Hyprland's direct scanout on, the driver picks a "
			       "compression the screen refuses and Hyprland reconfigures the display on every "
			       "frame. Applies on the next launch." )
			.Default( Diagnostics_Recommended().bCompress )
			.Keywords( "dcc compress compression modifier amd rdna output images scanout wayland "
			           "host gnome mutter scrambled noise corruption restart" );

		a.Group( "Recommended settings" );
		a.GroupColumn( 0 );

		a.Action( "diagnostics.pick_recommended", "Pick recommended settings", "Apply",
			[]{ Diagnostics_ApplyRecommended(); } )
			.Help( "Sets the machine-wide switches above to the recommended values for the detected "
			       "desktop. Your own choices are only overwritten when you press this." )
			.Keywords( "pick recommended settings defaults apply reset desktop" );

		a.Action( "diagnostics.redetect", "Re-detect", "Detect", []{ Diagnostics_Redetect(); } )
			.Help( "Refreshes the Environment rows and logs what was detected. The desktop is read "
			       "when gamescope starts, so a change of session shows after a restart. It changes "
			       "no setting." )
			.Keywords( "redetect detect desktop gpu backend environment refresh" );

		// ---- right: environment and checks ---------------------------------
		a.Group( "Environment" );
		a.GroupColumn( 1 );

		a.Facts( "diagnostics.desktop", "Desktop", []{ return Diagnostics_Facts().sDesktop; } )
			.Help( "The desktop session gamescope runs under, read at startup (for example Hyprland, "
			       "GNOME, KDE Plasma, or none). It decides which settings are recommended for this "
			       "machine." )
			.Keywords( "desktop session hyprland gnome kde plasma mango" )
			// Under mango: its docs on direct scanout (Inspector only, like the Hyprland one).
			.InspectorVerb( "mango game docs", "Open", []{ Diagnostics_OpenDocs( true ); },
			                []{ return Diagnostics_HostDesktop() == diagnostics::Desktop::Mango && Diagnostics_ScanoutApplicable(); } );

		a.Facts( "diagnostics.gpu", "GPU", []{ return Diagnostics_Facts().sGpu; } )
			.Help( "The graphics card and driver in use." )
			.Keywords( "gpu graphics card driver amd nvidia intel" );

		a.Facts( "diagnostics.backend", "Backend", []{ return Diagnostics_Facts().sBackend; } )
			.Help( "How gamescope presents: nested under a Wayland host, in an SDL window, or "
			       "directly on the display. The two host settings only apply to the Wayland "
			       "backend." )
			.Keywords( "backend wayland sdl drm nested" );

		a.Facts( "diagnostics.recommended", "Recommended", []{ return Diagnostics_RecommendationText(); } )
			.Help( "What this machine's desktop recommends. A switch you have never set uses this "
			       "value; once you set it yourself, only Pick recommended settings changes it." )
			.Keywords( "recommended defaults desktop" );

		a.Facts( "diagnostics.hypr_scanout", "Direct scanout",
			[]{ return Headline( Diagnostics_View() ); } )
			// Same rule as the rail's dot: state Off and the warning not silenced.
			.WarnWhen( []{ return Diagnostics_HasWarning(); } )
			.Help( "Whether the host lets gamescope's window go straight to the screen. Without it "
			       "the host draws every frame itself, and frames that Frame generation makes are "
			       "lost. Read from Hyprland's settings when gamescope runs nested under Hyprland." )
			.Keywords( "direct scanout hyprland render direct_scanout frames lost" )
			// The docs button lives in the Inspector only (Entry::InspectorVerb): on
			// this row's page and on the area's Overview. Shown whenever the check
			// applies, i.e. under Hyprland on a backend that can scan out.
			.InspectorVerb( "Hyprland render options", "Open", []{ Diagnostics_OpenDocs(); },
			                []
			{
				const ScanoutState e = Diagnostics_View().scanout.eState;
				return e == ScanoutState::On || e == ScanoutState::Off || e == ScanoutState::Unknown;
			} )
			// Global, never per profile: the host setup belongs to the machine, not to a game.
			.InspectorSwitch( "Silence warning", []{ return Diagnostics_Silenced(); },
			                  []( bool b ){ Diagnostics_SetSilenced( b ); } )
			.Live( "render:direct_scanout", []
			{
				const diagnostics::ScanoutResult r = Diagnostics_View().scanout;
				return ui::Fact{ "render:direct_scanout", r.nValue >= 0 ? std::to_string( r.nValue ) : "unknown" };
			} )
			.Live( "detail", []
			{
				const DiagnosticsView v = Diagnostics_View();
				return ui::Fact{ "detail", v.scanout.sReason.empty() ? "none" : v.scanout.sReason };
			} );

		a.Group( "Actions" );
		a.GroupColumn( 1 );

		a.Action( "diagnostics.recheck", "Recheck all", "Recheck", []{ Diagnostics_Recheck(); } )
			.DisabledUnless( []{ return !Diagnostics_View().bRunning; }, "A check is running." )
			.Help( "Runs every diagnostic again and updates the rows. It never shows a pop-up." )
			.Keywords( "recheck rerun refresh check again diagnostics" );

		// The result: the fix when scanout is off, else the one sentence of why nothing
		// is shown. Rows, not a content body, so the area splits into two columns.
		a.Facts( "diagnostics.scanout_off", "Direct scanout is off", []{ return std::string( "Costs frames" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Help( "Hyprland draws every frame itself, and that draw waits behind the game's GPU work, "
			       "so frames made by Frame generation are lost before they reach the screen. Screen "
			       "capture turns scanout off again while it runs." )
			.Keywords( "direct scanout off hyprland frames lost" );
		a.Facts( "diagnostics.scanout_fix", "Fix", []{ return std::string( "Set render:direct_scanout to 1 or 2, reload" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Help( "1 is on for a fullscreen window, 2 is on only for windows with the game content "
			       "type. Your choice. Lua config: render = { direct_scanout = 1 } (or 2). hyprlang "
			       "config: render { direct_scanout = 1 } (or 2)." )
			.Keywords( "fix direct scanout lua hyprlang config render" );
		a.Facts( "diagnostics.scanout_lua", "Lua config", []{ return std::string( "render = { direct_scanout = 1 }  (or 2)" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Help( "The line that turns direct scanout on in a Lua Hyprland config." )
			.Keywords( "lua config direct scanout render hyprland" );
		a.Facts( "diagnostics.scanout_hyprlang", "hyprlang config", []{ return std::string( "render { direct_scanout = 1 }  (or 2)" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Help( "The same setting in a hyprlang (hyprland.conf) config." )
			.Keywords( "hyprlang hyprland.conf config direct scanout render" );
		a.Facts( "diagnostics.scanout_reason", "Detail", []{ return ReasonText(); } )
			.ShownWhen( []{ return !ReasonText().empty() && !ScanoutOff(); } )
			.Help( "Why the Direct scanout check shows what it shows." );

		RegisterDelayRows( a );
	}
}
