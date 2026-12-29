// The area Delay profiler: PanelDelay.h. What its cards show is in PaneDelay.cpp, what the numbers
// mean in DelayProfile.h.
#include "PanelDelay.h"

#include "DelayMenu.h"
#include "UI/Registry.h"

#include <string>

namespace gamescope
{
	namespace
	{
		namespace dp = delayprofile;

		// What the menu knows best right now: measured behind it, else what was played.
		dp::Snapshot Delay()
		{
			const dp::Snapshot s = dp::InMenu().Steady();
			return s.bPlayed ? s : dp::Global().Read();
		}

		std::string Total()
		{
			const dp::Breakdown b = dp::Explain( Delay() );
			return b.flTotal < 0 ? "not measured yet" : std::to_string( b.nTotal / 10 ) + "." + std::to_string( b.nTotal % 10 ) + " ms";
		}

		std::string Picture()
		{
			const dp::Snapshot s = Delay();
			if ( !s.bPlayed )
				return "-";
			if ( !s.bComposited )
				return "passed straight through";
			char sz[ 96 ];
			dp::DrawnFor( s.uWhy, s.uEffects, sz, sizeof( sz ) );
			return "drawn again for " + std::string( sz );
		}
	}

	void PanelDelay_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "system.delay_profiler", "Delay profiler", ui::Section::System );
		a.Columns( 2 );
		a.Picture( ui::PictureKind::Live, true );
		a.Keywords( "delay latency input lag profiler breakdown milliseconds performance waterfall graph live" );
		a.Summary( []{ return "Everything Gamescope-Ritz adds while you play"; } );   // the number stands right below, live

		a.Group( "Added delay" );
		a.Facts( "diagnostics.delay_profiler", "Added delay", []{ return Total(); } )
			.Brief( "What Gamescope-Ritz adds" )
			.Help( "How much later you see the game because Gamescope-Ritz is running. Use it to find out "
			       "what a setting really costs you. The menu's own share is left out, so this is what you "
			       "get while playing. Click a cause to see what's behind it. Whatever your desktop adds "
			       "isn't included." )
			.Keywords( "delay latency input lag profiler total milliseconds performance while playing "
			           "savings low-latency head start queue in line without "
			           "waiting refresh wake-up vblank drawing compositing paint desktop host compositor "
			           "presentation feedback composite passthrough direct redrawn arrival tearing vrr "
			           "gpu graphics card stages shader effects fsr nis upscaling sharpen hud fps "
			           "crosshair zoom frame generation motion search motion blur graph spikes waterfall breakdown" )
			.Style( ui::RowStyle::Delay );

		// What the page Compatibility lists of every page (Registry::Report()).
		reg.Report( []( ui::Area &d )
		{
			d.Facts( "diagnostics.picture_path", "Picture", []{ return Picture(); } )
				.Brief( "Whether it is drawn again" )
				.Short( "Whether Gamescope-Ritz passes the game's picture on as it is, or has to draw it again, and what for." )
				.Help( "While you play: whether Gamescope-Ritz passes the game's picture on as it is, "
				       "or has to draw it again, and for which features. Drawing it again takes a little time on the graphics card." )
				.Keywords( "picture composited passthrough direct redrawn layers why" );
		} );

		a.Card( "Added delay", { "diagnostics.delay_profiler" } ).Wide().Draws( ui::CardPicture::DelayProfiler );
		a.Card( "The last seconds" ).Wide().Draws( ui::CardPicture::DelayHistory );
		a.Card( "What low latency saves" ).Draws( ui::CardPicture::DelaySavings );
		a.Card( "Not in the number", {}, 1 ).Draws( ui::CardPicture::DelayOutside );
	}
}
