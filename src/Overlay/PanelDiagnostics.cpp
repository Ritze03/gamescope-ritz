// The Compatibility area (id system.diagnostics, "Diagnostics" until 2026-11-08) --
// see PanelDiagnostics.h and superdoc/features/diagnostics.md.
#include "PanelDiagnostics.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>

#include "DelayLive.h"
#include "Diagnostics.h"
#include "UI/Registry.h"
#include "steamcompmgr.hpp"      // cv_ritz_low_latency_output
#include "vblankmanager.hpp"     // vblank_measured_lead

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

		// Both switches are where this desktop wants them.
		bool AsRecommended()
		{
			const auto rec = Diagnostics_Recommended();
			return !Diagnostics_ScanoutApplicable() ||
				( Diagnostics_BlockScanout() == rec.bBlockScanout && Diagnostics_CompressOutputImages() == rec.bCompress );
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

		// ---- what the profiler's row and Current state say ------------------
		std::string Total()
		{
			const dp::Snapshot s = Delay();
			if ( s.flTotal < 0 )
				return "play a moment first";
			return Ms( s.flTotal );
		}

		std::string Picture()
		{
			const dp::Snapshot s = Delay();
			if ( !s.bPlayed )
				return "-";
			return s.bComposited ? "redrawn: " + Reasons( s.uWhy, 32 ) : std::string( "passed straight through" );
		}

		void RegisterDelayRow( ui::Area &a )
		{
			a.Group( "Delay while playing" );
			a.GroupColumn( 0 );

			a.Facts( "diagnostics.delay_profiler", "Delay profiler", []{ return Total(); } )
				.Brief( "What Gamescope-Ritz adds" )
				.Short( "From a finished game frame until Gamescope-Ritz hands it on, in the last second "
				        "of play. This menu changes the delay itself." )
				.Help( "How much delay Gamescope-Ritz adds, from the game's frame being ready to the picture "
				       "being handed on for its refresh. The values are from the last second of play before this menu opened, "
				       "because the menu itself changes the delay. To measure again, close it, play a "
				       "moment and reopen it." )
				.Keywords( "delay latency input lag profiler total milliseconds performance while playing "
				           "savings low-latency head start queue in line without "
				           "waiting refresh wake-up vblank drawing compositing paint desktop host compositor "
				           "presentation feedback composite passthrough direct redrawn arrival tearing vrr "
				           "gpu graphics card shared pass shader effects fsr nis upscaling sharpen hud fps "
				           "crosshair zoom frame generation motion search motion blur graph spikes" )
				.Style( ui::RowStyle::Delay );
		}
	}

	void PanelDiagnostics_RegisterArea( ui::Registry &reg )
	{
		// Labelled "Compatibility" since 2026-11-08; the id stays, as About kept
		// system.changelog.
		ui::Area &a = reg.Add( "system.diagnostics", "Compatibility", ui::Section::System );
		a.Picture( ui::PictureKind::Live, true );

		a.Keywords( "compatibility environment desktop gpu recommended detect machine "
		            "diagnostics check hyprland gnome kde direct scanout direct_scanout hyprctl frames "
		            "lost frame generation host nested wayland problem warning fix "
		            "wiki docs documentation render options browser link open "
		            "delay latency lag profiler milliseconds" );
		// What needs attention comes first, then the two switches against what fits this desktop.
		a.Summary( []
		{
			if ( Diagnostics_HasWarning() )
				return Headline( Diagnostics_View() );
			return ( AsRecommended() ? "Everything is set as recommended for " : "Not everything is set as recommended for " ) + Diagnostics_Facts().sDesktop;
		} );
		a.WarnWhen( []{ return Diagnostics_HasWarning(); } );

		a.Columns( 2 );

		// ---- left: machine-wide settings ----------------------------------
		// Global, never per profile: they belong to the machine, not to a game. They
		// carry the config key of their global.json field (overlay.*), so the
		// per-profile dot and "Reset to inherited" leave them Plain.
		a.Group( "Output" );
		a.GroupColumn( 0 );

		a.Switch( "display.block_direct_scanout", "Block direct scanout",
			ui::AnyBind::Of<bool>(
				[]{ return Diagnostics_BlockScanout(); },
				[]( bool b ) { Diagnostics_SetBlockScanout( b ); } ) )
			.Key( "overlay.diagnostics_block_scanout" )
			.ShownWhen( []{ return Diagnostics_ScanoutApplicable(); } )
			.Brief( "May help with a broken picture" )
			.Short( "Keeps the desktop from putting this window straight on the screen. Can help with "
			        "a broken picture. Costs frames with Frame generation." )
			.Help( "Stops the host from putting Gamescope-Ritz's window straight on the screen. This "
			       "may help with picture corruption or artifacts. It costs frames with Frame "
			       "generation, because the host then draws every frame again. Not verified to work "
			       "on every host." )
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
			.Brief( "Off if direct scanout misbehaves" )
			.Short( "On is normal: the driver may store pictures compressed. Turn it off if direct "
			        "scanout misbehaves, as on RDNA 3 with Hyprland. Counts from the next start." )
			.Help( "On is Gamescope-Ritz's normal behaviour: the graphics driver may store the output "
			       "images compressed (AMD DCC). Turn it Off if the host's direct scanout misbehaves: "
			       "on RDNA 3 with Hyprland's direct scanout on, the driver picks a compression the "
			       "screen refuses and Hyprland reconfigures the display on every frame. Applies on "
			       "the next launch." )
			.Default( Diagnostics_Recommended().bCompress )
			.Keywords( "dcc compress compression modifier amd rdna output images scanout wayland "
			           "host gnome mutter scrambled noise corruption restart" );

		a.Group( "Recommended settings" );
		a.GroupColumn( 0 );

		a.Action( "diagnostics.pick_recommended", "Pick recommended settings", "Pick",
			[]{ Diagnostics_ApplyRecommended(); } )
			.Brief( "For the two switches above" )
			.Short( "Sets the two switches above to what fits this desktop. Your own choice is only "
			        "replaced when you press this." )
			.Help( "Sets the machine-wide switches above to the recommended values for the detected "
			       "desktop. Your own choices are only overwritten when you press this." )
			.Keywords( "pick recommended settings defaults apply reset desktop" );

		a.Action( "diagnostics.redetect", "Re-detect", "Detect", []{ Diagnostics_Redetect(); } )
			.Brief( "Reads the environment again" )
			.Short( "Reads the environment again. Changes no setting." )
			.Help( "Refreshes the Environment rows and logs what was detected. The desktop is read "
			       "when Gamescope-Ritz starts, so a change of session shows after a restart. It "
			       "changes no setting." )
			.Keywords( "redetect detect desktop gpu backend environment refresh" );

		// ---- right: environment and checks ---------------------------------
		a.Group( "Environment" );
		a.GroupColumn( 1 );

		a.Facts( "diagnostics.desktop", "Desktop", []{ return Diagnostics_Facts().sDesktop; } )
			.Brief( "What Gamescope-Ritz runs on" )
			.Short( "Decides what is recommended here." )
			.Help( "The desktop session Gamescope-Ritz runs under, read at startup (for example "
			       "Hyprland, GNOME, KDE Plasma, or none). It decides which settings are recommended "
			       "for this machine." )
			.Keywords( "desktop session hyprland gnome kde plasma mango" )
			// Under mango: its docs on direct scanout (Inspector only, like the Hyprland one).
			.InspectorVerb( "mango game docs", "Open", []{ Diagnostics_OpenDocs( true ); },
			                []{ return Diagnostics_HostDesktop() == diagnostics::Desktop::Mango && Diagnostics_ScanoutApplicable(); } );

		a.Facts( "diagnostics.gpu", "GPU", []{ return Diagnostics_Facts().sGpu; } )
			.Brief( "Graphics card in use" )
			.Help( "The graphics card and driver in use." )
			.Keywords( "gpu graphics card driver amd nvidia intel" );

		a.Facts( "diagnostics.backend", "Backend", []{ return Diagnostics_Facts().sBackend; } )
			.Brief( "How the picture is shown" )
			.Short( "In a window on Wayland, in an SDL window, or straight on the display." )
			.Help( "How Gamescope-Ritz presents: nested under a Wayland host, in an SDL window, or "
			       "directly on the display. The two host settings only apply to the Wayland backend." )
			.Keywords( "backend wayland sdl drm nested" );

		a.Facts( "diagnostics.recommended", "Recommended", []{ return AsRecommended() ? std::string( "as set" ) : Diagnostics_RecommendationText(); } )
			.Brief( "What fits this desktop" )
			.Short( "Counts for every switch you have never set yourself." )
			.Help( "What this machine's desktop recommends. A switch you have never set uses this "
			       "value; once you set it yourself, only Pick recommended settings changes it." )
			.Keywords( "recommended defaults desktop" );

		a.Facts( "diagnostics.hypr_scanout", "Direct scanout",
			[]{ return Headline( Diagnostics_View() ); } )
			// Same rule as the rail's dot: state Off and the warning not silenced.
			.WarnWhen( []{ return Diagnostics_HasWarning(); } )
			.Brief( "Straight to the screen" )
			.Short( "Whether this window may go straight to the screen. Without it frames made by "
			        "Frame generation get lost." )
			.Help( "Whether the host lets Gamescope-Ritz's window go straight to the screen. Without "
			       "it the host draws every frame itself, and frames that Frame generation makes are "
			       "lost. Read from Hyprland's settings when Gamescope-Ritz runs nested under "
			       "Hyprland." )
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
			                  []( bool b ){ Diagnostics_SetSilenced( b ); },
			                  []{ return Diagnostics_Silenced() || WarnsAbout( Diagnostics_View().scanout.eState ); } );

		a.Group( "Actions" );
		a.GroupColumn( 1 );

		a.Action( "diagnostics.recheck", "Recheck all", "Recheck", []{ Diagnostics_Recheck(); } )
			.DisabledUnless( []{ return !Diagnostics_View().bRunning; }, "A check is running." )
			.Brief( "Runs every check again" )
			.Short( "Runs every check again." )
			.Help( "Runs every diagnostic again and updates the rows. It never shows a pop-up." )
			.Keywords( "recheck rerun refresh check again diagnostics" );

		// The result: the fix when scanout is off, else the one sentence of why nothing
		// is shown. Rows, not a content body, so the area splits into two columns.
		a.Facts( "diagnostics.scanout_off", "Direct scanout is off", []{ return std::string( "Costs frames" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Short( "Hyprland draws every frame itself and waits for the graphics card, so frames "
			        "made by Frame generation get lost. Screen capture turns direct scanout off too." )
			.Help( "Hyprland draws every frame itself, and that draw waits behind the game's GPU work, "
			       "so frames made by Frame generation are lost before they reach the screen. Screen "
			       "capture turns scanout off again while it runs." )
			.Keywords( "direct scanout off hyprland frames lost" );
		a.Facts( "diagnostics.scanout_fix", "Fix", []{ return std::string( "Set render:direct_scanout to 1 or 2, reload" ); } )
			.ShownWhen( []{ return ScanoutOff(); } )
			.Short( "1 is on for a fullscreen window, 2 only for windows of the type game. Your "
			        "choice." )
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
		a.Facts( "diagnostics.scanout_reason", "Detail", []{ return Diagnostics_View().scanout.sShort; } )
			.ShownWhen( []{ return Diagnostics_View().bEverChecked && !Diagnostics_View().scanout.sShort.empty(); } )
			.Short( "Why Direct scanout shows what it shows." )
			.Help( "Why the Direct scanout check shows what it shows." );

		RegisterDelayRow( a );

		// What the other pages report (Registry::Report()).
		reg.ReportsGoTo( a, "Current state" );
		reg.Report( []( ui::Area &d )
		{
			d.Facts( "diagnostics.scanout_check", "Scanout check", []{ const std::string s = ReasonText(); return s.empty() ? std::string( "-" ) : s; } )
				.Brief( "How it was found out" )
				.Short( "What the check of direct scanout went by." )
				.Help( "What the check of direct scanout went by, in full. The Detail row under Environment has it in short." )
				.Keywords( "direct scanout reason why hyprland check" );
			d.Facts( "diagnostics.picture_path", "Picture", []{ return Picture(); } )
				.Brief( "Whether it is drawn again" )
				.Short( "Whether Gamescope-Ritz passed the game's picture on as it is, or had to draw it again, and what for." )
				.Help( "While you last played: whether Gamescope-Ritz passed the game's picture on as it is, "
				       "or had to draw it again, and for which features. Drawing it again takes a little time on the graphics card." )
				.Keywords( "picture composited passthrough direct redrawn layers why" );
		} );

		a.Card( "Delay profiler", { "diagnostics.delay_profiler" } ).Wide().Draws( ui::CardPicture::DelayProfiler );
		a.Card( "Output", { "display.block_direct_scanout", "display.compress_output_images",
		                    "diagnostics.pick_recommended", "diagnostics.redetect" } );
		a.Card( "Environment", { "diagnostics.desktop", "diagnostics.gpu", "diagnostics.backend",
		                         "diagnostics.recommended", "diagnostics.hypr_scanout",
		                         "diagnostics.scanout_reason", "diagnostics.recheck", "diagnostics.scanout_off",
		                         "diagnostics.scanout_fix", "diagnostics.scanout_lua",
		                         "diagnostics.scanout_hyprlang" }, 1 );
		a.Card( "Current state", { "display.resolution_facts", "display.upscaling_facts", "display.limiter_facts",
		                           "display.hdr_facts", "image.shaders_facts", "framegen.status",
		                           "motion_blur.status", "input.backend_grab_support", "audio.server",
		                           "audio.effects.status", "system.clipboard_status", "profiles.status",
		                           "overlay.appearance_routing_facts", "overlay.appearance_atlas_facts",
		                           "overlay.appearance_root_facts", "diagnostics.scanout_check",
		                           "diagnostics.picture_path", "changelog.build" } )
			.Caption( "What every page reports, read only" )
			.Folds();
	}
}
