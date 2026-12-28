// The pictures about frames: Frame generation's strips, the cost of its versions, its test views,
// Mouse warp and the shutter of Motion blur. How a picture is added: superdoc/ui/THEME-API.md,
// "Pictures".
#include "PaneTime.h"

#include "Config/ConfigManager.h"
#include "CursorArt.h"
#include "FpsDisplay.h"
#include "FrameGen/AtRefreshExtra.h"
#include "FrameGen/FrameGenHost.h"
#include "FrameGen/MouseWarp.h"
#include "LiveView.h"
#include "PictureMath.h"
#include "convar.h"
#include "steamcompmgr.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>

namespace gamescope::overlay
{
	using namespace panetime;

	namespace
	{
		using Align = Pane::Align;
		bool Has( const Pane &p, const char *psz ) { return p.sSel.find( psz ) != std::string::npos; }
		bool Is( const std::string &s, const char *psz ) { return s == psz; }
		std::string Id( const char *psz, int n ) { return psz + std::to_string( n ); }

		// ---- the motion versions ------------------------------------------------------------
		// In the order the page lists them; their cost: pictures::kMotionCost.
		struct Version { const char *pszKey, *pszName; int nOption; const char *pszNote; };
		constexpr Version kVersions[] = {
			{ "v1",          "V1",          0, "The standard, runs everywhere" },
			{ "v2",          "V2",          1, "Bends the picture, cheapest" },
			{ "v3",          "V3",          3, "Fills hidden areas, 3x the cost of V1" },
			{ "v3_hybrid",   "V3 Hybrid",   4, "V3 with a learned blend" },
			{ "v3_5",        "V3.5",        5, "V3 with better motion detection" },
			{ "v3_5_hybrid", "V3.5 Hybrid", 6, "V3.5 with a learned blend" },
			{ "v4",          "V4",          7, "New search, a third below V3.5" },
			{ "v4_hybrid",   "V4 Hybrid",   8, "V4 with a learned blend" },
			{ "learned",     "Learned",     2, "A small neural network, slow" },
		};
		const Version &VersionOf( const std::string &sKey )
		{
			for ( const Version &v : kVersions )
				if ( sKey == v.pszKey )
					return v;
			return kVersions[ 0 ];
		}
		// V4's advanced edge detection, of Frame generation's own row (Motion blur has no V4): 0 off, 1 Performance, 2 Quality.
		int Edges()
		{
			const std::string &s = config::LiveSettings().framegen.v4_edge_detection;
			return Is( s, "performance" ) ? 1 : Is( s, "quality" ) ? 2 : 0;
		}
		float GuardCost( const Version &v )
		{
			const std::string &s = config::LiveSettings().framegen.v3_guard;
			return v.pszKey[ 1 ] != '3' ? 0.0f : Is( s, "guard" ) ? 0.34f : Is( s, "v2_motion" ) ? 0.31f : 0.0f;
		}

		// ---- what Frame generation does with the game's rate ----------------------------------
		struct Flow
		{
			Rate  game;
			float flOut = 60.0f;   // shown per second, if nothing stops it
			float flPace = 1.0f;   // refreshes from one picture to the next while flOut is the refresh (Extra pictures)
			int   m = 1;           // pictures shown for one of the game, rounded; 1: nothing is made
			bool  bTarget = false, bSmooth = false;
			float Ratio() const { return flOut / game.flFps; }   // the same, exactly: 40 fps on 60 Hz is 1.5
		};
		Flow FlowNow()
		{
			const config::FrameGenSettings &c = config::LiveSettings().framegen;
			Flow f;
			f.game = GameRate();
			f.bTarget = Is( c.mode, "target" );
			f.bSmooth = Is( c.priority, "smoothness" );
			const float flHz = std::round( RefreshHz() );
			const float flWant = f.bTarget ? std::min( flHz, c.target_fps > 0 ? (float)c.target_fps : flHz ) : f.game.flFps * (float)c.multiplier;
			f.flOut = std::max( f.game.flFps, std::min( flWant, flHz ) );
			if ( c.enabled )
				f.m = f.Ratio() < 1.05f ? 1 : std::clamp( (int)std::round( f.Ratio() ), 2, fghost::kMaxMultiplier );
			if ( f.m > 1 && fgatrefresh::AtRefresh( 1000.0 / f.flOut, 1000.0 / flHz ) && steamcompmgr_framegen_pace_counts() )
			{
				f.flPace = (float)fgatrefresh::Pace( c.extra_pictures );
				f.flOut /= f.flPace;
			}
			return f;
		}

		// ---- successive frames of the running game --------------------------------------------
		struct Moment { ImTextureRef tex; ImVec2 uvMax; uint64_t ulNs = 0; bool bMade = false; };
		struct Moments_t { std::vector<Moment> aGame, aShown; };
		// The last n frames of the game and the last pictures on the screen, oldest first, each vDrawn
		// screen pixels large. Every tile goes on with the game, like the live picture.
		Moments_t Moments( int n, ImVec2 vDrawn, bool bShown )
		{
			Moments_t v;
			for ( const LiveFrame &f : LiveView_Frames( LiveFrames::Game, n, vDrawn ) )
				v.aGame.push_back( { f.tex, f.uvMax, f.ulNs } );
			if ( bShown )
				for ( const LiveFrame &f : LiveView_Frames( LiveFrames::Shown, kLiveFramesMax, vDrawn ) )
					v.aShown.push_back( { f.tex, f.uvMax, f.ulNs, f.bMade } );
			if ( const LivePicture &g = LiveView_GetWhole( vDrawn ); v.aGame.empty() && g.Has() )
				v.aGame.push_back( { g.texBefore, g.uvMax } );
			return v;
		}
	}
	namespace panetime
	{
		FrameGenView FrameGenNow()
		{
			static std::mutex s_mut;   // overlay_e2_dump_keys asks from the server's thread
			static fpsmath::SmoothNumber s_Game, s_Out, s_Cost;
			static float s_flRatio = 0.0f;
			const std::lock_guard l( s_mut );

			const config::Settings &all = config::LiveSettings();
			const config::FrameGenSettings &c = all.framegen;
			const Flow f = FlowNow();
			const uint64_t ulNow = get_time_in_nanos();
			const fghost::PacingStatus ps = fghost::GetPacingStatus();
			FrameGenView v;
			v.bMeasured = f.game.bMeasured;
			// An old status means that nothing drives the pacer (FrameGenHost.h, publishedNs).
			v.bLive = c.enabled && ps.valid && ps.fgActive && ulNow - ps.publishedNs < 1'000'000'000ull && ps.presentedFps > 0.0f && f.game.bMeasured;
			v.flGame = v.bMeasured ? s_Game.Step( ulNow, f.game.flFps ) : s_Game.Set( f.game.flFps );
			// Counted while it works. The settings alone do not know what the pacer decides near the
			// screen's rate, nor that it goes past it with Pause at refresh rate off.
			v.flOut = v.bLive ? s_Out.Step( ulNow, ps.presentedFps ) : s_Out.Set( c.enabled ? f.flOut : f.game.flFps );
			v.bIdle = c.enabled && f.game.bMeasured && f.m == 1 && !v.bLive;
			s_flRatio = pictures::CalmRatio( s_flRatio, std::max( 1.0f, s_Out.Target() / std::max( 1.0f, s_Game.Target() ) ) );
			v.flRatio = s_flRatio;
			v.flPace = f.flPace;

			// Measured as long as there is a reading; while it does not work, the last one.
			const fghost::RenderStatus rs = fghost::GetRenderStatus();
			v.bCostMeasured = c.enabled && rs.lastPairGpuMs > 0.0f;
			// The middle one of three readings: the first pair after a change of the Motion version can take
			// thirty times its time, and the smoothing would show that for seconds.
			static float s_flRead[ 3 ] = {};
			if ( v.bCostMeasured && rs.lastPairGpuMs != s_flRead[ 2 ] )
			{
				const bool bFirst = s_flRead[ 2 ] <= 0.0f;
				s_flRead[ 0 ] = bFirst ? rs.lastPairGpuMs : s_flRead[ 1 ];
				s_flRead[ 1 ] = bFirst ? rs.lastPairGpuMs : s_flRead[ 2 ];
				s_flRead[ 2 ] = rs.lastPairGpuMs;
			}
			else if ( !v.bCostMeasured )
				s_flRead[ 2 ] = 0.0f;
			if ( v.bCostMeasured )
				v.flCost = s_Cost.Step( ulNow, std::max( std::min( s_flRead[ 0 ], s_flRead[ 1 ] ), std::min( std::max( s_flRead[ 0 ], s_flRead[ 1 ] ), s_flRead[ 2 ] ) ) );
			else
			{
				const bool bOwn = all.motion_blur.enabled && !all.motion_blur.same_as_framegen;
				const Version &ver = VersionOf( bOwn ? all.motion_blur.motion_version : c.motion_version );
				const float r = f.m == 1 ? 2.0f : f.Ratio();
				const bool bPerf = Is( bOwn ? all.motion_blur.quality : c.quality, "performance" );
				const float flMade = f.bSmooth ? r : r - 1.0f;
				v.flCost = s_Cost.Set( pictures::MotionCostMs( ver.nOption, bPerf, flMade ) + pictures::EdgeCostMs( ver.nOption, Edges(), bPerf, flMade ) + GuardCost( ver ) );
				v.bNoFigure = pictures::EdgeCostUnmeasured( ver.nOption, Edges(), bPerf );
			}
			v.bGliding = s_Game.Gliding() || s_Out.Gliding() || s_Cost.Gliding();
			return v;
		}
		HeldView HeldNow()
		{
			static fpsmath::SmoothNumber s_Held;
			HeldView v;
			const delayprofile::LiveHold::Out h = delayprofile::HoldNow();
			v.eState = h.eState;
			if ( v.eState == delayprofile::LiveHold::State::Off )
				return v;
			v.flMs = v.eState == delayprofile::LiveHold::State::Live ? s_Held.Step( get_time_in_nanos(), (float)h.flMs ) : s_Held.Set( (float)h.flMs );
			v.flTo = s_Held.Target();
			if ( s_Held.Gliding() )
				kit::NoteMoving();
			return v;
		}
		float SteadyHoldMs( bool bSmoothness )
		{
			const FrameGenView v = FrameGenNow();
			const float G = 1000.0f / std::max( 1.0f, v.flGame );
			return pictures::SteadyHold( G, G / std::max( 1.0f, v.bIdle ? 1.0f : v.flRatio ) / v.flPace, bSmoothness );
		}
		void SetRow( const char *pszId, int nValue )
		{
			const std::string s = std::to_string( nValue );
			std::string_view args[] = { "overlay_e2_set", pszId, s };
			ConCommand::Exec( args );
		}
	}

	// ---- two rows, one above the other: what the game draws, and what you see and when ---------
	// Made pictures are tinted and carry an accent line.
	void View_Strip( Pane &p )
	{
		const config::FrameGenSettings &c = config::LiveSettings().framegen;
		const float w = p.w, h = p.h, flHz = std::round( RefreshHz() );
		const bool lo = h < 220.0f, run = c.enabled;
		const bool cur = Has( p, "pause_when_cursor" ), pr = Has( p, "pause_at_refresh" ), gl = Has( p, "gpu_limit" );
		const bool only = c.debug && c.debug_only_generated;
		const Flow f = FlowNow();
		const FrameGenView now = FrameGenNow();
		if ( now.bGliding )
			kit::NoteMoving();
		const bool ll = !f.bSmooth;
		// The selected row's own case; its rates are examples unless the game is really there.
		const float gIn = pr ? flHz : gl && !c.gpu_limit ? std::round( f.game.flFps * 0.8f ) : now.flGame;
		const bool bExample = !f.game.bMeasured || ( gl && !c.gpu_limit );
		int m = now.bLive ? std::max( 2, f.m ) : f.m;
		std::string note;
		if ( run && cur )
		{
			note = c.pause_when_cursor_visible ? "A cursor is visible: only real frames" : "A cursor is visible: it goes on";
			if ( c.pause_when_cursor_visible )
				m = 1;
		}
		if ( run && pr )
		{
			const bool bStops = c.pause_at_refresh || f.bTarget;
			note = Fmt( "The game alone reaches %.0f fps: it %s", flHz, bStops ? "stops" : "goes on" );
			m = bStops ? 1 : std::max( m, 2 );
		}
		if ( run && gl )
		{
			note = c.gpu_limit ? "Graphics card is full: fewer new frames" : "Graphics card is full: the game gets slower";
			if ( c.gpu_limit )
			{
				m = std::max( 1, m - 1 );
				if ( m == 1 )
					note = "Graphics card is full: no new frames";
			}
		}

		// Pictures on the screen for one of the game.
		const float r = m == 1 ? 1.0f : pr ? (float)m : gl ? std::max( 1.0f, std::min( (float)m, flHz / gIn ) ) : std::max( now.flRatio, 1.0f );

		constexpr int n = 4;
		const float P = lo ? 12.0f : 18.0f, x0 = P, x1 = w - P, lb = lo ? 17.0f : 24.0f, ft = lo ? 18.0f : 26.0f, gap = lo ? 6.0f : 14.0f;
		const float rh = ( h - P - 2.0f * lb - gap - 8.0f - ft ) * 0.5f, ya = P * 0.6f + lb - 3.0f, yb = ya + rh + gap + lb;
		const float T1w = ( x1 - x0 + 4.0f ) / n, z = T1w * 2.6f, gp = r > 4.5f ? 2.0f : 4.0f, fs = lo ? 12.5f : 13.5f;
		// What the pacing really does right now; not for a case that is only an example.
		const HeldView hold = HeldNow();
		const bool bLive = now.bLive && hold.eState == delayprofile::LiveHold::State::Live && !gl && !pr && !cur;
		const float G = 1000.0f / gIn, flHeld = bLive ? hold.flMs : pictures::SteadyHold( G, G / r / now.flPace, !ll );
		// The box is as wide as the hold is long. It and the row behind it glide to a new value.
		const float offTo = m > 1 ? std::min( 1.8f, ( bLive ? hold.flTo : flHeld ) / G ) * T1w : 0.0f;
		const float off = p.Glide( "fgo", offTo ), rDraw = p.Glide( "fgr", r );

		const ImVec2 vGame = p.GameSize();
		const float zh = z * vGame.y / vGame.x;
		const auto [aFrames, aShown] = Moments( n + 1, ImVec2( Px( z ), Px( zh ) ), run );
		// The picture that was on the screen for game frame i and a share after it, if it is among the last six.
		const auto Shown = [ & ]( int i, float tau, bool made ) -> const Moment *
		{
			if ( !bLive || i + 1 >= (int)aFrames.size() )
				return nullptr;
			const double t0 = (double)aFrames[ i ].ulNs, dt = (double)aFrames[ i + 1 ].ulNs - t0;
			const double t = t0 + dt * tau + (double)hold.flMs * 1e6;
			const Moment *pBest = nullptr;
			double flBest = dt * 0.5 / (double)r;
			for ( const Moment &o : aShown )
				if ( const double d = std::fabs( (double)o.ulNs - t ); o.bMade == made && d < flBest )
				{
					pBest = &o;
					flBest = d;
				}
			return pBest;
		};
		// A tile: the middle of the game at frame i, and a share of the frame after it for a made one.
		const auto Tile = [ & ]( float x, float y, float W, int i, float tau, bool made, float e )
		{
			if ( e <= 0.0f || W < 1.0f )
				return;
			const ImVec2 q0 = p.Px( x, y ), q1 = p.Px( x + W, y + rh );
			const float flRound = Px( 4.0f ), flA = p.flAlpha * e;
			if ( aFrames.empty() )
				kit::Dl()->AddRectFilled( q0, q1, palette::White( 0.16f * flA ), flRound );
			const float u = std::min( 0.5f, W / z * 0.5f ), v = std::min( 0.5f, rh / zh * 0.5f );
			const auto Put = [ & ]( const Moment &o, float a )
			{
				kit::Dl()->AddImageRounded( o.tex, q0, q1, ImVec2( ( 0.5f - u ) * o.uvMax.x, ( 0.5f - v ) * o.uvMax.y ),
					ImVec2( ( 0.5f + u ) * o.uvMax.x, ( 0.5f + v ) * o.uvMax.y ), IM_COL32( 255, 255, 255, (int)( 255.0f * a + 0.5f ) ), flRound );
			};
			const auto Draw = [ & ]( int k, float a )
			{
				if ( !aFrames.empty() && a > 0.004f )
					Put( aFrames[ std::min<size_t>( k, aFrames.size() - 1 ) ], a );
			};
			// A made picture as it really was; mixed from the two around it where it is not known.
			if ( const Moment *pReal = made ? Shown( i, tau, true ) : nullptr )
				Put( *pReal, flA );
			else
			{
				Draw( i, flA );
				if ( made )
					Draw( i + 1, flA * tau );
			}
			if ( made )
			{
				kit::Dl()->AddRectFilled( q0, q1, Accent( 0.24f * flA ), flRound );
			}
		};
		for ( int i = 0; i < n; i++ )
		{
			const float x = x0 + (float)i * T1w;
			Tile( x, ya, T1w - gp, i, 0.0f, false, p.Seg( (float)i * 0.08f, (float)i * 0.08f + 0.4f ) );
			p.Tip( x, ya, T1w - gp, rh, "A frame of the game", Fmt( "The game draws a new one every %.1f ms.", 1000.0f / gIn ) );
		}
		if ( off > gp + 1.5f )
		{
			const float W = off - gp;
			const ImU32 col = palette::White( 0.34f );
			p.Line( x0 + 2.0f, yb + 0.75f, x0 + W - 2.0f, yb + 0.75f, col, 1.5f, 5.0f, 4.0f );
			p.Line( x0 + 2.0f, yb + rh - 0.75f, x0 + W - 2.0f, yb + rh - 0.75f, col, 1.5f, 5.0f, 4.0f );
			p.Line( x0 + 0.75f, yb + 2.0f, x0 + 0.75f, yb + rh - 2.0f, col, 1.5f, 5.0f, 4.0f );
			p.Line( x0 + W - 0.75f, yb + 2.0f, x0 + W - 0.75f, yb + rh - 2.0f, col, 1.5f, 5.0f, 4.0f );
			// The box is as long as the pacing runs behind the game. The number is what that adds to the
			// delay, the one of the Delay profiler: without Frame generation a picture waits for the
			// screen as well.
			const FrameGenAdded adds = FrameGenAdds( !ll );
			const bool bExampleOnly = gl || pr || cur;
			const float flSay = bExampleOnly ? flHeld : adds.flMs;
			const char *pszRough = !bExampleOnly && adds.bMeasured ? "" : "~";
			std::string s = pszRough + Ms( flSay );
			p.Tip( x0, yb, W, rh, "Held back", std::string( "A frame in between needs the next real frame first. So you see everything this much later." )
				+ ( *pszRough ? " Worked out from the rate of the game." : "" ) );
			Pane::Style num{ .s = lo ? 12.5f : 14.0f, .c = Col( Role::OnPane ), .a = Align::Center, .bBold = true, .bEven = true };
			// A narrow box (Low latency) takes the number a little smaller, then without its decimals.
			if ( W <= p.TextW( s, num ) + 2.0f )
				num.s = 12.5f;
			if ( W <= p.TextW( s, num ) + 2.0f )
				s = Fmt( "%s%.0f ms", pszRough, flSay );
			if ( W > p.TextW( s, num ) + 2.0f )
			{
				p.Text( x0 + W * 0.5f, yb + rh * 0.5f, s, num );
				if ( W > p.TextW( "held back", { .s = 12.5f } ) + 6.0f )
					p.Text( x0 + W * 0.5f, yb + rh * 0.5f + 17.0f, "held back", { .s = 12.5f, .a = Align::Center } );
			}
		}
		// Which picture is made and which is the game's own: pictures::ShownAt(), for the tint, the
		// line below, the texts and the sentence alike.
		const float step = T1w / rDraw;
		const auto Seen = [ & ]( float flOff, float flStep, int j ) { return std::min( x1, x0 + flOff + (float)( j + 1 ) * flStep ) - ( x0 + flOff + (float)j * flStep ) - gp >= 2.0f; };
		const std::string sWhy = !ll ? Fmt( "The steps are even: a new picture every %.1f ms. For that each one is made for its own moment between two frames of the game, also when a frame of the game lies very close to it.", G / r )
			: "Every frame of the game is shown once, as the game drew it: in the last picture before the next frame comes. The others are made. When the frame rate is uneven it is a few less.";
		for ( int j = 0; Seen( off, step, j ); j++ )
		{
			const auto [ nFrame, tau, made ] = m > 1 ? pictures::ShownAt( j, r, !ll ) : pictures::ShownPicture{ .nFrame = j };
			const float d0 = std::min( 0.3f, (float)j / ( (float)n * r ) * 0.3f ), e = made ? p.Seg( 0.4f + d0, 0.7f + d0 ) : p.Seg( 0.25f + d0, 0.6f + d0 );
			const float X = x0 + off + (float)j * step, W = std::min( x1 + ( Seen( off, step, j + 1 ) ? 0.0f : gp ), X + step ) - X - gp;
			if ( only && run && ll && !made )
			{
				p.Box( X + 0.75f, yb + 0.75f, W - 1.5f, rh - 1.5f, palette::White( 0.28f ), 1.25f, 4.0f );
				p.Tip( X, yb, W, rh, "Left out", "A frame of the game, hidden by Only generated frames." );
				continue;
			}
			Tile( X, yb, W, nFrame, tau, made, e );
			p.Tip( X, yb, W, rh, made ? "A made frame" : "A frame of the game", ( made ? "Worked out from the two real frames around it. " : "Shown as the game drew it. " ) + ( m > 1 ? sWhy : std::string() ) );
			if ( made )
				p.Rect( X, yb + rh + 4.0f, W, 3.0f, Accent( e ), 1.5f );
		}
		// Counted in the row as it stands when nothing glides any more.
		int nSeen = 0, nOwn = 0;
		for ( ; m > 1 && Seen( offTo, T1w / r, nSeen ); nSeen++ )
			nOwn += !pictures::ShownAt( nSeen, r, !ll ).bMade;
		if ( cur )
		{
			const ImVec2 v = p.Px( x0 + T1w * 2.1f, ya + rh * 0.45f );
			CursorArt_Draw( kit::Dl(), v.x, v.y, Px( lo ? 0.9f : 1.2f ) );
		}
		const float flAll = bLive || ( !gl && !pr && !cur ) ? now.flOut : gIn * r, flOut = only && run && ll && m > 1 ? std::max( 0.0f, flAll - gIn ) : m > 1 ? flAll : gIn;
		const auto Fps = [ & ]( float v ) { return Fmt( bExample ? "e.g. %.0f fps" : "%.0f fps", v ); };
		p.Text( x0, ya - 8.0f, "The game draws", { .s = fs } );
		p.Text( x1, ya - 8.0f, Fps( gIn ), { .s = fs, .c = Col( Role::OnPane ), .a = Align::Right, .bBold = true, .bEven = true } );
		p.Text( x0, yb - 8.0f, "You see", { .s = fs } );
		p.Text( x1, yb - 8.0f, Fps( flOut ), { .s = fs, .c = m > 1 ? Accent( 1.0f ) : Col( Role::OnPane ), .a = Align::Right, .bBold = true, .bEven = true } );
		p.flAlpha = p.Seg( 0.6f, 1.0f );
		const Pane::Style say{ .s = fs, .c = Col( Role::OnPane ), .bBold = true };
		std::string sSay = !note.empty() ? note : !run ? "Frame generation is off" : m == 1 ? "Nothing is made in between" : std::string();
		if ( sSay.empty() )
		{
			const std::string sShort = ll ? Fmt( "%d of these %d are the game's own", nOwn, nSeen ) : std::string( "Every picture is a made one" );
			sSay = ( ll ? "Sooner, but not quite even: " : "Evenly spaced: " ) + sShort;
			sSay[ sSay.find( ": " ) + 2 ] = (char)std::tolower( sSay[ sSay.find( ": " ) + 2 ] );
			if ( p.TextW( sSay, say ) > x1 - x0 - 30.0f )   // the "?" is in the corner
				sSay = sShort;
			p.Tip( x0, h - ( lo ? 22.0f : 27.0f ), p.TextW( sSay, say ), lo ? 20.0f : 24.0f, ll ? "The game's own frames" : "Every picture is a made one", sWhy );
		}
		p.Text( x0, h - ( lo ? 6.0f : 11.0f ), sSay, say );
		p.flAlpha = 1.0f;
	}

	// ---- the price of every motion version on the graphics card ---------------------------------
	void View_Cost( Pane &p )
	{
		const config::Settings &c = config::LiveSettings();
		const float w = p.w, h = p.h;
		// On Motion blur's page: its own version where it has one, else Frame generation's.
		const bool mb = p.sSel.starts_with( "motion_blur" ), own = mb && !c.motion_blur.same_as_framegen;
		const Version &cur = VersionOf( own ? c.motion_blur.motion_version : c.framegen.motion_version );
		const bool perf = Is( own ? c.motion_blur.quality : c.framegen.quality, "performance" );
		std::vector<const Version *> list;
		for ( const Version &v : kVersions )
			if ( !mb || &v == &cur || v.nOption <= 3 )   // Motion blur's own list is the first four
				list.push_back( &v );
		const bool lo = h < 220.0f;
		const float fs = lo ? 12.5f : 13.5f, P = lo ? 14.0f : 20.0f, y0 = lo ? 30.0f : 46.0f;
		const float rh = std::min( ( h - y0 - ( lo ? 6.0f : 24.0f ) ) / (float)list.size(), 30.0f );
		float nw = 0.0f;
		for ( const Version *v : list )
			nw = std::max( nw, p.TextW( v->pszName, { .s = fs, .bBold = true } ) );
		// The scale holds the longest bar, second part included.
		float flMax = 1.95f;
		for ( const Version *v : list )
			flMax = std::max( flMax, pictures::MotionCostMs( v->nOption, perf ) + ( mb ? 0.0f : GuardCost( *v ) + pictures::EdgeCostMs( v->nOption, Edges(), perf ) ) );
		const float x0 = P + nw + 14.0f, rx = w - P - ( lo ? 16.0f : 0.0f ), x1 = rx - 58.0f, k = ( x1 - x0 - 2.0f ) / flMax;
		p.Text( P, y0 - ( lo ? 12.0f : 20.0f ), "Work for the graphics card" );
		p.Text( w - P, y0 - ( lo ? 12.0f : 20.0f ), perf ? "Performance" : "Quality",
			{ .c = Col( Role::OnPane ), .a = Align::Right, .bBold = true } );
		const FrameGenView now = FrameGenNow();
		for ( size_t i = 0; i < list.size(); i++ )
		{
			const Version &v = *list[ i ];
			// The second part of a bar: Motion guard's cost under V3, the advanced edge detection's under V4.
			const float y = y0 + (float)i * rh, m = y + rh * 0.5f, cost = pictures::MotionCostMs( v.nOption, perf ),
				x = mb ? 0.0f : GuardCost( v ) + pictures::EdgeCostMs( v.nOption, Edges(), perf );
			const bool sel = &v == &cur, bRough = perf && pictures::kMotionCost[ v.nOption ].bRough;
			const bool bNoFigure = !mb && pictures::EdgeCostUnmeasured( v.nOption, Edges(), perf );
			const float W = p.Glide( Id( "co", v.nOption ).c_str(), cost ) * k * p.Seg( (float)i * 0.05f, (float)i * 0.05f + 0.6f );
			bool bHover = false;
			if ( ( !mb || own ) && p.Click( Id( "v", v.nOption ).c_str(), P - 6.0f, y, w - 2.0f * P + 12.0f, rh, &bHover ) )
				SetRow( own ? "motion_blur.motion_version" : "framegen.motion_version", v.nOption );
			if ( sel || bHover )
				p.Rect( P - 8.0f, y + 1.0f, w - 2.0f * P + 16.0f, rh - 2.0f, sel ? Accent( 0.16f ) : palette::White( 0.06f ), 6.0f );
			p.Text( P, m + 4.5f, v.pszName, { .s = fs, .c = Col( sel ? Role::OnPane : Role::OnPane2 ), .bBold = sel } );
			p.Rect( x0, m - 4.0f, W, 8.0f, sel ? Accent( 1.0f ) : palette::White( 0.34f ), 2.0f );
			if ( x > 0.0f )
				p.Rect( x0 + W + 2.0f, m - 4.0f, x * k * p.p, 8.0f, sel ? Col( Role::DelayDraw ) : palette::White( 0.20f ), 2.0f );
			p.Text( rx, m + 4.5f, bNoFigure ? std::string( "not measured" ) : Fmt( bRough ? "~%.2f ms" : "%.2f ms", cost + x ), { .s = fs, .c = Col( sel ? Role::OnPane : Role::OnPane2 ), .a = Align::Right, .bEven = true } );
			const bool bV4 = v.nOption == 7 || v.nOption == 8;
			std::string s = std::string( v.pszNote ) + "." + ( x > 0.0f ? bV4 ? " The second part is Advanced edge detection." : " The second part is Motion guard." : "" )
				+ " Time per frame of the game at 1080p and 2x, on a Radeon RX 7900 XTX." + ( bRough ? " Measured at another time than the others." : "" )
				+ ( bNoFigure ? " With Advanced edge detection on Quality this has not been measured on Performance." : "" );
			if ( sel && now.bCostMeasured )
				s += Fmt( " On your graphics card, right now: %.2f ms.", now.flCost );
			p.Tip( x0, y + 1.0f, w - P - x0, rh - 2.0f, v.pszName, s );
		}
	}

	// ---- the test views of the Debug group, in small -----------------------------------------
	void View_DebugViews( Pane &p )
	{
		const config::FrameGenSettings &c = config::LiveSettings().framegen;
		const float w = p.w, h = p.h;
		p.Game( p.Cover() );
		const std::string v = c.debug ? c.debug_view : "off";
		const bool st = c.debug && c.debug_stats;
		p.Rect( 0.0f, 0.0f, w, h, palette::Black( 0.12f * p.p ) );
		// What the game puts over its picture is not known here: a stand-in map, health bar and ammunition count.
		const float u = h / 100.0f;
		struct Hud { float x, y, w, h; };
		const Hud hud[] = { { 5 * u, 5 * u, 22 * u, 22 * u }, { 5 * u, 86 * u, 40 * u, 7 * u }, { w - 34 * u, 75 * u, 28 * u, 11 * u } };
		if ( !Is( v, "ui_removed" ) )
		{
			const Hud &m = hud[ 0 ], &l = hud[ 1 ], &b = hud[ 2 ];
			const ImU32 white = Col( Role::OnPane );
			p.Rect( m.x, m.y, m.w, m.h, palette::Black( 0.55f ), 3.0f );
			p.Box( m.x, m.y, m.w, m.h, palette::White( 0.8f ), 1.2f, 3.0f );
			p.Poly( { { m.x + 4 * u, m.y + 17 * u }, { m.x + 9 * u, m.y + 9 * u }, { m.x + 16 * u, m.y + 13 * u } }, palette::White( 0.7f ), 1.2f );
			p.Disc( m.x + 11 * u, m.y + 11 * u, 1.5f * u, white );
			p.Rect( l.x, l.y, l.w, l.h, palette::Black( 0.55f ), 2.0f );
			p.Rect( l.x + 1.5f * u, l.y + 1.5f * u, l.w * 0.68f, l.h - 3 * u, palette::White( 0.9f ), 1.0f );
			p.Text( b.x + b.w, b.y + b.h - u, "24 / 90", { .s = 9 * u, .c = white, .a = Align::Right, .bBold = true, .bEven = true } );
		}
		if ( Is( v, "ui_highlight" ) )
		{
			for ( int i = 0; i < 3; i++ )
			{
				p.Rect( hud[ i ].x, hud[ i ].y, hud[ i ].w, hud[ i ].h, i == 2 ? IM_COL32( 60, 220, 255, 128 ) : IM_COL32( 255, 60, 220, 140 ), 3.0f );
				p.Tip( hud[ i ].x, hud[ i ].y, hud[ i ].w, hud[ i ].h, i == 2 ? "Cyan" : "Magenta", std::string( i == 2 ? "Taken for UI, but it changed in this frame." : "Taken for UI and put back exactly as it was." ) + " An example." );
			}
			p.Box( 10.0f, 10.0f, w - 20.0f, h - 20.0f, IM_COL32( 0xff, 0xe1, 0x4d, 255 ), 1.5f, 2.0f );
		}
		if ( Is( v, "motion" ) )
		{
			constexpr int nx = 16, ny = 9;
			for ( int j = 3; j < ny; j++ )
				for ( int i = 0; i < nx; i++ )
				{
					const float s = std::min( 1.0f, (float)( j - 2 ) / 7.0f );
					ImVec4 q( 0, 0, 0, 0.10f + 0.5f * s );
					ImGui::ColorConvertHSVtoRGB( ( 185.0f + (float)i * 6.0f ) / 360.0f, 0.62f, 0.86f, q.x, q.y, q.z );
					p.Rect( (float)i * w / nx, (float)j * h / ny, w / nx, h / ny, ImGui::ColorConvertFloat4ToU32( q ) );
				}
			p.Tip( 0.0f, h * 0.55f, w, h * 0.45f, "Moving areas", "The colour is the direction, stronger means faster. An example, not measured in your game." );
		}
		if ( Is( v, "held" ) )
			for ( const Hud &o : hud )
			{
				p.Rect( o.x - 3.0f, o.y - 3.0f, o.w + 6.0f, o.h + 6.0f, IM_COL32( 240, 70, 70, 140 ), 3.0f );
				p.Tip( o.x - 3.0f, o.y - 3.0f, o.w + 6.0f, o.h + 6.0f, "Red", "Mouse warp keeps this still instead of turning it. An example." );
			}
		if ( c.debug && c.debug_only_generated )
		{
			p.Rect( 0.0f, 0.0f, w, h, Accent( 0.22f ) );
			p.Label( w - 10.0f, st && w < 460.0f ? 56.0f : 10.0f, "Only frames made in between", { .a = Align::Right } );
		}
		if ( st )
		{
			const FrameGenView f = FrameGenNow();
			const HeldView hold = HeldNow();
			const std::string a = Fmt( "%s  %.0f > %.0f fps  %.2gx", VersionOf( c.motion_version ).pszName, f.flGame, f.flOut, f.flRatio ),
				b = ( hold.eState == delayprofile::LiveHold::State::Live ? Fmt( "delay %.1f ms", hold.flMs ) : std::string( "delay -" ) ) + ( f.bCostMeasured ? Fmt( "  gpu %.2f ms", f.flCost ) : std::string( "  gpu -" ) );
			const Pane::Style o{ .s = 12.0f, .c = Col( Role::OnPane ), .bMono = true };
			const float W = std::max( { 210.0f, p.TextW( a, o ) + 16.0f, p.TextW( b, o ) + 16.0f } );
			p.Rect( 10.0f, 10.0f, W, 40.0f, palette::Black( 0.72f ), 4.0f );
			p.Text( 18.0f, 26.0f, a, o );
			p.Text( 18.0f, 42.0f, b, o );
			p.Tip( 10.0f, 10.0f, W, 40.0f, "Stats overlay", "Version, frame rates, delay and graphics time." );
		}
		p.flAlpha = p.p;
		p.Label( w * 0.5f, h - 34.0f, Is( v, "ui_highlight" ) ? "What counts as UI, in colour" : Is( v, "ui_removed" ) ? "The picture without the UI" : Is( v, "motion" ) ? "Where the picture moves"
			: Is( v, "held" ) ? "What Mouse warp keeps still" : st ? "With the numbers" : "The normal picture", { .a = Align::Center } );
		p.flAlpha = 1.0f;
	}

	// ---- the finished picture, turned by what the mouse did since the game drew it -----------------
	void View_MouseTurn( Pane &p )
	{
		const config::FrameGenSettings &c = config::LiveSettings().framegen;
		const float w = p.w, h = p.h, y = h * 0.30f, cx = w * 0.5f;
		const bool run = c.mouse_warp && c.motion_version.starts_with( "v4" );
		const fghost::MouseDynamic dy = Is( c.mouse_dynamic, "whole" ) ? fghost::MouseDynamic::Whole : Is( c.mouse_dynamic, "catch_up" ) ? fghost::MouseDynamic::CatchUp : fghost::MouseDynamic::Off;
		const Rate game = GameRate();
		const fghost::MouseStrengths s = fghost::ApplyMouseDynamic( dy, c.mouse_catch_up, fghost::MouseFade( game.flFps ) );
		// Without Catch-up a new frame is turned to its own moment, still behind the mouse.
		constexpr float base = 0.38f;
		const float k = run ? ( base + ( 1.0f - base ) * s.flCatchUp ) * s.flAmount : 0.0f;
		const float focal = std::sqrt( fghost::MouseFocal( c.mouse_fov ) / fghost::MouseFocal( 90 ) );
		const float full = w * 0.15f * p.Glide( "trf", std::clamp( focal, 0.5f, 1.95f ) ), off = full * p.Glide( "trn", k ) * p.p;

		p.Rect( 0.0f, 0.0f, w, h, palette::Black( 1.0f ) );
		Pane::Cam cam = p.Cover();
		cam.cx += off / cam.z;
		const bool bGame = p.Game( cam );
		if ( off > 0.5f )
			p.Rect( w - off, 0.0f, off, h, WithAlpha( Col( Role::PaneGround ), 0.86f ) );
		if ( !bGame )
			return;
		p.Rect( 0.0f, 0.0f, w, h, palette::Black( 0.22f ) );
		p.Line( cx, y - 34.0f, cx, h - 46.0f, palette::White( 0.75f ), 1.5f, 5.0f, 4.0f );
		p.Tip( cx - 3.0f, y - 34.0f, 6.0f, h - 12.0f - y, "As the game drew it", "The view when the game made this picture." );
		p.Line( cx - full, y - 34.0f, cx - full, h - 46.0f, palette::White( 0.75f ), 1.5f );
		p.Tip( cx - full - 3.0f, y - 34.0f, 6.0f, h - 12.0f - y, "Where your mouse is now", "How far you have turned since then. An example: the wider the field of view, the less the picture moves." );
		if ( off > 1.0f )
		{
			p.Rect( cx - off, y, off, 7.0f, Accent( 1.0f ), 2.0f );
			p.Tip( cx - off, y - 3.0f, off, 13.0f, "Turned by Mouse warp", Fmt( "%.0f %% of the way.", k * 100.0f ) );
			p.Disc( cx - off, y + 3.5f, 6.0f, Accent( 1.0f ) );
		}
		p.Label( cx + 8.0f, y - 34.0f, "as drawn" );
		p.Label( cx - full - 8.0f, y - 34.0f, "your mouse", { .a = Align::Right } );
		p.Label( 10.0f, h - 32.0f, !run ? std::string( "Off: the picture stays as the game drew it" )
			: Fmt( "Turned %.0f %% of the way", k * 100.0f ) + ( dy != fghost::MouseDynamic::Off ? ", at " + game.Text() : "" ) );
	}

	// ---- Motion blur: the moments that are mixed, on the game itself ----------------------------
	void View_Shutter( Pane &p )
	{
		const config::MotionBlurSettings &c = config::LiveSettings().motion_blur;
		const float w = p.w, h = p.h;
		const bool run = c.enabled, pz = Has( p, "pause_when" ), stop = pz && c.pause_when_cursor_visible, gf = Is( c.relative, "game" ), gs = Is( c.weights, "gaussian" );
		const int n = std::clamp( c.samples, fghost::kMinBlurSamples, fghost::kMaxBlurSamples );
		const Flow f = FlowNow();
		const float r = f.m == 1 ? 1.0f : f.Ratio();
		const float un = gf ? 1.0f : 1.0f / r, open = std::clamp( (float)c.amount / 100.0f, 0.0f, 1.0f ) * un;
		const float am = p.Glide( "mb", run && !stop ? open : 0.0f ) * p.p, sp = 0.075f * am;

		// The picture mixed with itself a little to each side, as when the view turns that far
		// while the shutter is open. A little larger, so that no edge comes into view.
		Pane::Cam cam = p.Cover();
		cam.z *= 1.0f + 0.09f * am;
		float sum = 0.0f;
		for ( int i = 0; i < n; i++ )
		{
			const float wt = pictures::BlurWeight( i, n, gs );
			sum += wt;
			Pane::Cam q = cam;
			q.cx += ( (float)i / (float)( n - 1 ) - 0.5f ) * sp;
			p.flAlpha = wt / sum;
			const bool bGame = p.Game( q );
			p.flAlpha = 1.0f;
			if ( !bGame || sp <= 0.0f )
				break;
		}
		if ( pz )
		{
			const ImVec2 v = p.Px( w * 0.55f, h * 0.28f );
			CursorArt_Draw( kit::Dl(), v.x, v.y, Px( 1.2f ) );
		}

		const bool lo = h < 220.0f;
		const float H = lo ? 56.0f : 74.0f, P = lo ? 14.0f : 20.0f, x0 = P, x1 = w - P, by = h - ( lo ? 24.0f : 32.0f ), FW = x1 - x0, bw = FW * p.Glide( "open", open ), sh = FW / r;
		p.Rect( 0.0f, h - H, w, H, palette::Black( 0.72f ) );
		p.Rect( x0, by, FW, 3.0f, palette::White( 0.22f ), 1.5f );
		for ( int i = 1; (float)i < r - 0.02f; i++ )
			p.Line( x0 + (float)i * sh, by - 4.0f, x0 + (float)i * sh, by + 7.0f, palette::White( 0.45f ), 1.25f );
		p.Tip( x0, by - 3.0f, FW, 9.0f, "One frame of the game", r > 1.0f ? Fmt( "Frame generation shows %.2g pictures in this time, the ticks part them.", r ) : std::string( "The time until the next one." ) );
		p.Rect( x0, by, bw, 3.0f, run ? Accent( 1.0f ) : palette::White( 0.5f ), 1.5f );
		if ( bw > 2.0f )
			p.Tip( x0, by - ( lo ? 22.0f : 28.0f ), bw, lo ? 20.0f : 26.0f, "The shutter is open",
				Fmt( "%d %% of %s. Every stick is a moment that is mixed in; a taller one counts more.", c.amount, gf ? "one frame of the game" : "one shown picture" ) );
		for ( int i = 0; i < n; i++ )
		{
			const float x = x0 + 2.0f + std::max( 0.0f, bw - 4.0f ) * (float)i / (float)( n - 1 ), t = 0.1f + (float)i / (float)n * 0.4f;
			const float q = pictures::BlurWeight( i, n, gs ) * ( lo ? 18.0f : 24.0f ) * p.Seg( t, t + 0.4f );
			p.Rect( x - 1.5f, by - q - 2.0f, 3.0f, q, Col( run ? Role::OnPane : Role::OnPane3 ), 1.5f );
		}
		p.Text( x0, h - ( lo ? 7.0f : 11.0f ), "One frame of the game", { .s = 12.5f } );
		p.Text( x1 - 26.0f, h - ( lo ? 7.0f : 11.0f ), !run ? std::string( "Motion blur is off" ) : stop ? std::string( "paused for the cursor" ) : Fmt( "%d moments mixed", n ),
			{ .s = 12.5f, .c = Col( Role::OnPane ), .a = Align::Right } );
	}
}
