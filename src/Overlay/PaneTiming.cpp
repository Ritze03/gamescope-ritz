// The pictures about time: refresh, tearing and V-Sync, the rate the game is told, the frame
// limiter with its budget, and the HUD's number against the real rate. How a picture is added:
// superdoc/ui/THEME-API.md, "Pictures".
#include "PaneTime.h"

#include "Config/ConfigManager.h"
#include "DelayProfile.h"
#include "FpsDisplay.h"
#include "FrameTimes.h"
#include "PictureMath.h"
#include "convar.h"
#include "main.hpp"
#include "refresh_rate.h"
#include "steamcompmgr.hpp"
#include "vblankmanager.hpp"

#include <algorithm>
#include <cmath>
#include <deque>

extern gamescope::ConVar<bool> cv_adaptive_sync;

namespace gamescope::overlay
{
	namespace panetime
	{
		float RefreshHz() { return g_nOutputRefresh > 0 ? (float)g_nOutputRefresh / 1000.0f : 60.0f; }

		int LimitFps()
		{
			const int n = config::LiveSettings().gamescope.fps_limit, nAuto = steamcompmgr_auto_vsync_fps();
			return n > 0 && nAuto > 0 ? std::min( n, nAuto ) : std::max( n, nAuto );
		}

		namespace
		{
			// Read together twice a second.
			struct State
			{
				Rate   rate;
				Free   free;
				double flNext = 0.0;
				uint64_t ulCount = 0;
				int    nLimit = -1;
			} s;

			void Read()
			{
				const double flNow = ImGui::GetTime();
				const int nLimit = LimitFps();
				if ( flNow < s.flNext && s.flNext - flNow < 1.0 && nLimit == s.nLimit )
					return;
				// Right after the limit changed the last frames still ran at the old one.
				const bool bSettled = nLimit == s.nLimit;
				s.flNext = flNow + 0.5;
				s.nLimit = nLimit;
				const uint64_t ulCount = frametimes::Global().Count(), ulNew = ulCount - s.ulCount;
				s.ulCount = ulCount;
				float afl[ frametimes::kFrames ];
				const size_t n = frametimes::Global().Read( afl ), nUse = std::min<size_t>( n, 60 );
				std::vector<float> last( afl + n - nUse, afl + n );
				const float flMedian = pictures::Median( last );
				const bool bRuns = ulNew > 0 && nUse >= 10 && flMedian > 0.02f;
				s.rate = { nLimit > 0 ? (float)nLimit : std::max( 30.0f, std::round( RefreshHz() * 0.45f ) ), false };
				if ( bRuns )
				{
					const float fl = std::max( 1.0f, std::round( 1000.0f / flMedian ) );
					s.rate = { nLimit > 0 && std::fabs( fl - (float)nLimit ) < 0.08f * (float)nLimit ? (float)nLimit : fl, true };
				}
				s.free.bNow = nLimit <= 0;
				// Slower than the limit is as fast as it can be.
				const bool bFree = nLimit <= 0 || ( bRuns && flMedian > 1080.0f / (float)nLimit );
				if ( bRuns && bFree && bSettled && ulNew >= 10 )
				{
					s.free.flMedian = flMedian;
					// The blocks of the picture stand still while they are looked at.
					static double s_flTaken = -10.0;
					if ( flNow - s_flTaken > 3.0 || s.free.aMs.empty() )
						s.free.aMs.assign( afl + n - nUse, afl + n );
					s_flTaken = flNow;
				}
			}
		}

		Rate GameRate() { Read(); return s.rate; }
		const Free &FreeRunning() { Read(); return s.free; }
	}
	using namespace panetime;

	namespace
	{
		using Align = Pane::Align;

		void Caption( const Pane &p, const std::string &s )
		{
			const bool lo = p.h < 220.0f;
			p.Text( lo ? 12.0f : 18.0f, p.h - ( lo ? 10.0f : 16.0f ), s, { .s = lo ? 12.5f : 13.5f, .c = Col( Role::OnPane ), .bBold = true } );
		}
		std::string Id( const char *psz, int n ) { return psz + std::to_string( n ); }
		bool Has( const std::string &s, const char *psz ) { return s.find( psz ) != std::string::npos; }

		bool DrawnOver()
		{
			const config::Settings &c = config::LiveSettings();
			const auto &r = c.reshade;
			return c.fps_display.enabled || c.crosshair.enabled || r.saturation.enabled || r.vibrancy.enabled || r.color_boost.enabled
				|| r.sharpener.enabled || r.pre_sharpen.enabled || r.bloom.enabled || r.adaptive_brightness.enabled
				|| r.adaptive_gamma.enabled || r.adaptive_brightness_v2.enabled || r.shadow_lift.enabled;
		}
	}

	// ---- when a picture is ready, what is done with it, when the screen shows it --------------
	// A small simulation of the paint loop's rules, at the game's own rate if it runs. The numbers
	// and the colours of its parts are those of the delay. For Auto V-Sync the game is drawn faster
	// than the screen, because only then it matters.
	void View_Timing( Pane &p )
	{
		const config::Settings &c = config::LiveSettings();
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		constexpr int n = 7;
		const float x0 = lo ? 14.0f : 20.0f, x1 = w - x0, st = ( x1 - x0 ) / n;
		const float flHz = RefreshHz(), T = 1000.0f / flHz;
		const bool bFg = c.framegen.enabled, mid = bFg || c.motion_blur.enabled;
		const bool vrr = cv_adaptive_sync, tear = cv_tearing_enabled && !vrr;
		const Rate game = GameRate();
		const bool fast = Has( p.sSel, "auto_vsync" ) || ( game.bMeasured && game.flFps > flHz * 1.1f );
		enum { Tick, Vrr, Tear } mode = vrr ? Vrr : tear && !( ( Has( p.sSel, "latency" ) || Has( p.sSel, "wakeup" ) ) && mid ) ? Tear : Tick;

		const delayprofile::Snapshot d = delayprofile::Global().Read();
		const float lead = vblank_measured_lead ? std::clamp( d.flLead > 0 ? (float)d.flLead / T : 0.42f, 0.36f, 0.5f ) : 0.68f;
		const float dr = std::clamp( d.flDraw > 0 ? (float)d.flDraw / T : 0.18f, 0.10f, 0.22f );
		const bool hold = fast && mode == Tick && c.gamescope.auto_vsync;
		const bool late = mode == Tear && !cv_ritz_low_latency_output && DrawnOver();
		const float y1 = lo ? 37.0f : 54.0f, yb = lo ? 55.0f : 82.0f, hb = lo ? 9.0f : 13.0f, y2 = lo ? 104.0f : 158.0f, bh = lo ? 36.0f : 56.0f;

		// Everything in refreshes: ready, begin of drawing, on the screen.
		struct F { float r, b = 0.0f, s = -99.0f; int i; bool Shown() const { return s > -90.0f; } };
		std::vector<F> out;
		if ( hold )
			for ( int i = -2; i < 14; i++ )
				out.push_back( { .r = (float)i + 0.10f, .i = i + 2 } );
		else
		{
			// The game's own spacing, a little uneven as real ones are; 1.5 without a running game.
			const float flStep = fast ? 0.62f : game.bMeasured ? std::clamp( flHz / game.flFps, 0.9f, 2.6f ) : 1.5f;
			static constexpr float kJitter[] = { 0.05f, -0.06f, 0.08f, -0.03f };
			const float flFirst = fast ? 0.0f : 0.40f;
			for ( int i = -2; flFirst + flStep * (float)i < n + 1.5f; i++ )
				out.push_back( { .r = flFirst + flStep * (float)i + kJitter[ ( i + 8 ) % 4 ], .i = i + 2 } );
		}
		float prev = -9.0f;
		if ( mode == Tick )
			for ( int k = -1; k <= n + 1; k++ )
			{
				F *pNew = nullptr;
				for ( F &f : out )
					if ( f.r <= (float)k - lead + 1e-6f && f.r > prev )
						pNew = &f;
				if ( pNew )
				{
					pNew->s = (float)k;
					pNew->b = (float)k - lead;
					prev = pNew->r;
				}
			}
		else
			for ( size_t i = 0; i < out.size(); i++ )
			{
				F &f = out[ i ];
				f.b = late ? std::ceil( f.r + lead ) - lead : f.r + 0.02f;
				f.s = f.b + dr;
				if ( mode == Vrr )
				{
					f.s = std::max( f.s, prev + 1.0f );
					f.b = f.s - dr;
					if ( i + 1 < out.size() && f.s > out[ i + 1 ].r + 1.0f )
						f.s = -99.0f;
					else
						prev = f.s;
				}
			}

		std::vector<F> vis;
		int nLost = 0;
		for ( const F &f : out )
		{
			if ( f.Shown() )
				vis.push_back( f );
			else if ( f.r > 0.0f && f.r < n - 0.4f )
				nLost++;
		}
		const auto X = [ & ]( float v ) { return x0 + v * st; };
		const std::string tag = std::string( fast ? "f" : "s" ) + ( hold ? "h" : "" );
		const float a0 = p.Seg( 0.0f, 0.5f );
		p.Text( x0, y1 - ( lo ? 17.0f : 26.0f ), "The game has a picture" );
		p.Clip( x0 - 5.0f, 0.0f, x1 - x0 + 10.0f, h );
		if ( mode != Vrr )
			for ( int k = 0; k <= n; k++ )
			{
				p.Line( X( k ), yb - 4.0f, X( k ), y2 + bh + 5.0f, palette::White( 0.20f * a0 ) );
				if ( k )
					p.Tip( X( k ) - 1.0f, y2 + bh - 6.0f, 2.0f, 12.0f, "The screen refreshes", Fmt( "Every %.1f ms at %.0f Hz. A normal picture can only change here.", T, flHz ) );
			}
		const float sk = p.Glide( "tk", mode == Tear ? 1.0f : 0.0f ) * bh * 0.16f;
		const ImU32 stem = palette::White( 0.35f );
		for ( size_t j = 0; j < vis.size(); j++ )
		{
			const F &f = vis[ j ];
			const std::string id = tag + std::to_string( f.i );
			const float s = p.Glide( ( "ts" + id ).c_str(), f.s ), b = p.Glide( ( "tb" + id ).c_str(), f.b );
			const float s2 = p.Glide( ( "tn" + id ).c_str(), j + 1 < vis.size() ? vis[ j + 1 ].s : n + 1.2f );
			const float xs = X( s ), xe = X( s2 );
			p.flAlpha = p.Seg( 0.1f + (float)j * 0.05f, 0.5f + (float)j * 0.05f );
			if ( xe > xs + 1.0f )
				p.Fill( { { xs + sk, y2 }, { xe - 2.0f + sk, y2 }, { xe - 2.0f - sk, y2 + bh }, { xs - sk, y2 + bh } }, palette::White( j & 1 ? 0.22f : 0.36f ) );
			const float xa = std::max( x0, xs ), xz = std::min( x1, xe );
			if ( xz - xa > 3.0f )
				p.Tip( xa, y2, xz - xa - 2.0f, bh, "On your screen", std::string( game.bMeasured && !fast ? "At the rate of your game this picture stays for " : "Here this picture stays for " )
					+ Ms( ( s2 - s ) * T ) + "." + ( mode == Tear ? " It appears in the middle of a refresh, so for a moment you see parts of two pictures." : "" ) );
			const float xr = X( f.r ), xb = X( b ), xd = X( std::min( s, b + dr ) );
			const auto Bar = [ & ]( float a, float e, Role eRole, const char *pszTitle, const char *pszText )
			{
				if ( e - a <= 0.8f )
					return;
				p.Rect( a, yb, e - a, hb, Col( eRole ) );
				p.Tip( a, yb, e - a, hb, pszTitle, pszText );
			};
			p.Line( xr, y1 + 3.0f, xr, yb, stem );
			Bar( xr, xb, Role::DelayWait, "Waiting", mode == Tick ? "The picture is ready, but Gamescope-Ritz only starts shortly before the next refresh."
				: mode == Vrr ? "Hardly any: the screen refreshes when the picture is ready."
				: late ? "Without Low-latency output it waits for its next turn." : "Hardly any: it goes out at once." );
			Bar( std::max( xr, xb ), xd, Role::DelayDraw, "Drawing", "Gamescope-Ritz puts effects, HUD and crosshair into the picture." );
			Bar( std::max( xr, xd ), xs, Role::DelayEarly, "Head start", "It begins early to be ready in time. Low-latency wake-up makes this part short." );
			p.Line( xs, yb + hb, xs, y2, stem );
		}
		p.flAlpha = a0;
		for ( const F &f : out )
		{
			const float x = X( f.r );
			if ( x < x0 - 3.0f || x > x1 + 3.0f )
				continue;
			if ( f.Shown() )
			{
				p.Disc( x, y1, 4.5f, Col( Role::OnPane ) );
				p.Tip( x - 5.0f, y1 - 5.0f, 10.0f, 10.0f, "A picture of the game", "Finished at this moment. From here on the delay counts." );
			}
			else if ( f.r < n - 0.4f )
			{
				p.Ring( x, y1, 4.0f, palette::White( 0.62f ), 1.5f );
				p.Tip( x - 5.0f, y1 - 5.0f, 10.0f, 10.0f, "Never shown", "A newer picture was ready before the screen could take this one. The work for it was wasted." );
			}
		}
		p.Unclip();
		p.flAlpha = 1.0f;
		{
			const char *psz = "The screen shows it";
			const float b = y2 - ( lo ? 8.0f : 12.0f );
			p.Rect( x0 - 3.0f, b - 12.0f, p.TextW( psz ) + 8.0f, 17.0f, WithAlpha( Col( Role::PaneGround ), 1.0f ) );
			p.Text( x0, b, psz );
		}
		p.flAlpha = p.Seg( 0.6f, 1.0f );
		Caption( p, hold ? std::string( "The game waits, every picture is shown" )
			: mode == Vrr ? std::string( "The screen waits for the game" )
			: fast && mode == Tick ? Fmt( "%d of %d pictures are never shown", nLost, nLost + (int)std::count_if( vis.begin(), vis.end(), []( const F &f ) { return f.r > 0.0f && f.r < n - 0.4f; } ) )
			: mode == Tear ? std::string( "Shown at once, the picture can tear" )
			: tear ? Fmt( "With %s on, it still waits", bFg ? "Frame generation" : "Motion blur" )
			: std::string( "Every picture waits for a refresh" ) );
		p.flAlpha = 1.0f;
	}

	// ---- two rows in the same time: what the screen does, and what the game is told ---------
	void View_Rate( Pane &p )
	{
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		const float P = lo ? 14.0f : 20.0f, x1 = w - P, bh = h * 0.17f, ya = h * 0.20f, yb = h * 0.56f, e = p.Seg( 0.0f, 0.8f );
		const float flHost = std::round( RefreshHz() ), f = g_nNestedRefresh > 0 ? std::round( (float)g_nNestedRefresh / 1000.0f ) : flHost;
		constexpr float span = 50.0f;
		const float u = ( x1 - P ) / span;
		const auto Row = [ & ]( float y, float hz, ImU32 a, ImU32 b, const char *pszTitle, const std::string &sText )
		{
			const float T = 1000.0f / hz, wide = T * u;
			for ( int k = 0; (float)k * T < span * e; k++ )
				p.Rect( P + (float)k * T * u, y, std::max( 1.0f, std::min( span - (float)k * T, T ) * u - ( wide > 8.0f ? 2.0f : 1.0f ) ), bh, k % 2 ? b : a, wide > 8.0f ? 3.0f : 0.0f );
			p.Tip( P, y, x1 - P, bh, pszTitle, sText );
		};
		p.Text( P, ya - 10.0f, "Your screen" );
		p.Text( x1, ya - 10.0f, Fmt( "%.0f Hz", flHost ), { .c = Col( Role::OnPane ), .a = Align::Right, .bBold = true, .bEven = true } );
		Row( ya, flHost, palette::White( 0.36f ), palette::White( 0.22f ), "Your screen", Fmt( "Every block is one refresh, %.1f ms. This setting cannot change it.", 1000.0f / flHost ) );
		p.Text( P, yb - 10.0f, "The game is told" );
		p.Text( x1, yb - 10.0f, Fmt( "%.0f Hz", f ), { .c = Accent( 1.0f ), .a = Align::Right, .bBold = true, .bEven = true } );
		Row( yb, f, Accent( 1.0f ), Accent( 0.60f ), "What the game works with", Fmt( "Every block is one frame it is paced at, %.1f ms.", 1000.0f / f ) );
		p.flAlpha = p.Seg( 0.6f, 1.0f );
		Caption( p, f > flHost ? std::string( "More than your screen can show" ) : f == flHost ? std::string( "One frame for every refresh" ) : Fmt( "A new frame every %.1f ms", 1000.0f / f ) );
		p.flAlpha = 1.0f;
	}

	// ---- the frame limit --------------------------------------------------------------------
	// How long each picture stands without and with it, and how much of that time the game needs.
	void View_Pace( Pane &p )
	{
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		const float P = lo ? 14.0f : 20.0f, x1 = w - P, T = x1 - P, bh = h * 0.115f, e = p.Seg( 0.0f, 1.0f );
		const float ya = h * ( lo ? 0.145f : 0.135f ), yb = h * ( lo ? 0.40f : 0.375f ), yc = h * ( lo ? 0.685f : 0.655f );
		const Free &game = FreeRunning();
		const Rate rate = GameRate();
		const int lim = config::LiveSettings().gamescope.fps_limit;   // this page's own limit, not Auto V-Sync's
		const float d = lim > 0 ? 1000.0f / (float)lim : 0.0f;
		static constexpr float kExample[] = { 5.2f, 7.9f, 4.6f, 6.1f, 11.8f, 5.0f, 6.6f, 4.4f, 9.7f, 5.6f, 7.2f, 4.9f, 5.8f, 8.8f, 6.3f };
		const bool bReal = !game.aMs.empty();
		// Long enough for four pictures under the limit, short enough to see single frames without it.
		const float span = std::max( { bReal ? std::clamp( game.flMedian * 12.0f, 2.0f, 200.0f ) : 60.0f, lim > 0 ? 4.0f * d : 0.0f } ), u = T / span;
		const ImU32 warn = Col( Role::Warn ), bright = Col( Role::OnPane );
		const auto Dash = [ & ]( float y, const std::string &s )
		{
			const ImU32 col = palette::White( 0.30f );
			p.Line( P, y + 0.75f, x1, y + 0.75f, col, 1.5f, 5.0f, 4.0f );
			p.Line( P, y + bh - 0.75f, x1, y + bh - 0.75f, col, 1.5f, 5.0f, 4.0f );
			p.Line( P + 0.75f, y, P + 0.75f, y + bh, col, 1.5f, 5.0f, 4.0f );
			p.Line( x1 - 0.75f, y, x1 - 0.75f, y + bh, col, 1.5f, 5.0f, 4.0f );
			p.Text( w * 0.5f, y + bh * 0.5f + 4.5f, s, { .s = 12.5f, .a = Align::Center } );
		};

		// ---- without
		float flLow = 1e9f, flHigh = 0.0f;
		for ( float f : game.aMs )
			flLow = std::min( flLow, f ), flHigh = std::max( flHigh, f );
		p.Text( P, ya - 8.0f, "Without a limit" );
		p.Text( x1, ya - 8.0f, !bReal ? "an example" : flHigh > 1.25f * game.flMedian || flLow < 0.75f * game.flMedian ? "uneven" : "nearly even",
			{ .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right } );
		float x = 0.0f;
		for ( size_t i = 0; ( span - x ) * u > 3.0f; i++ )
		{
			// Frames too short to be seen are drawn together.
			const size_t nAll = bReal ? game.aMs.size() : std::size( kExample );
			const float f = std::max( 0.01f, bReal ? game.aMs[ i % nAll ] : kExample[ i % nAll ] );
			const float b = std::min( span, x + std::max( f, 3.0f / u ) );
			if ( x / span < e )
			{
				p.Rect( P + x * u, ya, std::max( 1.0f, ( std::min( b, span * e ) - x ) * u - 2.0f ), bh, palette::White( i % 2 ? 0.22f : 0.36f ), 3.0f );
				if ( b < span )
					p.Tip( P + x * u, ya, ( b - x ) * u - 2.0f, bh, "One picture",
						( bReal ? Fmt( "Took %.1f ms%s. ", f, game.bNow ? "" : ", measured when no limit held the game" ) : std::string( "An example, your game was not seen without a limit yet. " ) )
						+ "Every one stays differently long, that feels uneven." );
			}
			x = b;
		}

		// ---- with
		p.Text( P, yb - 8.0f, lim > 0 ? Fmt( "With %d fps", lim ) : std::string( "With a limit" ), { .c = lim > 0 ? bright : Col( Role::OnPane3 ) } );
		if ( lim <= 0 )
		{
			Dash( yb, "no limit is set" );
			p.Text( P, yc - 8.0f, "Frame budget", { .c = Col( Role::OnPane3 ) } );
			Dash( yc, "only with a limit" );
			return;
		}
		p.Text( x1, yb - 8.0f, Ms( d ) + " each", { .c = Accent( 1.0f ), .a = Align::Right, .bEven = true } );
		for ( int k = 0; (float)k * d < span * e && ( span - (float)k * d ) * u > 3.0f && k < 128; k++ )
		{
			const float a = (float)k * d, b = std::min( span, a + d );
			p.Rect( P + a * u, yb, std::max( 1.0f, ( std::min( b, span * e ) - a ) * u - ( d * u > 8.0f ? 2.0f : 1.0f ) ), bh, Accent( k % 2 ? 0.62f : 1.0f ), d * u > 8.0f ? 3.0f : 0.0f );
		}
		p.Tip( P, yb, T, bh, "With the limit", Fmt( "Every picture stays for %.1f ms, 1000 divided by %d.", d, lim ) );

		// ---- the budget
		// While the limit holds the game, the time it needs is not to be seen: it is known from
		// when the game ran free, or because it is slower than the limit.
		const bool over = rate.bMeasured && rate.flFps < (float)lim * 0.92f;
		const float used = over ? 1000.0f / rate.flFps : game.flMedian;
		const float yt = yc + bh + ( lo ? 15.0f : 20.0f );
		p.Text( P, yc - 8.0f, "Frame budget", { .c = bright } );
		const Pane::Style num{ .c = bright, .bBold = true, .bEven = true }, small{ .s = 12.5f };
		const float xr = lo ? x1 - 24.0f : x1;
		{
			Pane::Style r = small, m = num;
			r.a = m.a = Align::Right;
			p.Text( xr, yt, "per picture", r );
			p.Text( xr - p.TextW( "per picture", small ) - 5.0f, yt, Ms( d ), m );
		}
		if ( used <= 0.0f )
		{
			Dash( yc, "not measured yet" );
			p.Tip( P, yc, T, bh, "Not measured yet", "While the limit holds the game, how fast it could be is not to be seen. Turn the limit off for a moment, then it is known." );
			return;
		}
		const float q = std::min( 1.0f, used / d ), qw = p.Glide( "bud", q ) * T * e;
		const ImU32 col = over || used > d ? warn : Accent( 1.0f );
		const bool bFull = over || used > d;
		p.Text( x1, yc - 8.0f, bFull ? std::string( "too slow for this limit" ) : Fmt( "%s%.0f %% used", over ? "" : "~", q * 100.0f ), { .c = bFull ? warn : bright, .a = Align::Right, .bBold = true, .bEven = true } );
		p.Rect( P, yc, T, bh, palette::White( 0.13f ), 3.0f );
		p.Rect( P, yc, qw, bh, col, 3.0f );
		if ( !bFull )
		{
			p.Line( P + qw, yc - 2.0f, P + qw, yc + bh + 5.0f, bright, 1.5f );
			const std::string s1 = "~" + Ms( d - used ) + " free";
			if ( T - qw > p.TextW( s1, { .bEven = true } ) + 16.0f )
				p.Text( P + qw + ( T - qw ) * 0.5f, yc + bh * 0.5f + 4.5f, s1, { .c = bright, .a = Align::Center, .bEven = true } );
			p.Tip( P + qw, yc, T - qw, bh, "Free: ~" + Ms( d - used ), "Room for harder scenes. At zero, frames come too late and you see stutter." );
		}
		p.Text( P, yt, "needs", small );
		p.Text( P + p.TextW( "needs", small ) + 5.0f, yt, ( over ? "" : "~" ) + Ms( used ), num );
		p.Tip( P, yc, qw, bh, "Used: " + ( over ? std::string() : std::string( "~" ) ) + Ms( used ), bFull
			? "The game needs longer than the limit allows, so frames come too late."
			: "What the game needed for one frame when no limit held it. While the limit acts it cannot be measured." );
	}

	// ---- the real rate, and the number the HUD shows for it (Update mode) --------------------
	namespace
	{
		// The game's rate in slices of a thirtieth of a second, and the HUD's number worked out
		// from them the way FpsDisplay.cpp does it from the frames.
		constexpr int kPerSecond = 30, kShown = 3 * kPerSecond;
		struct Trace
		{
			std::deque<float> aBins;      // fps
			uint64_t ulFirst = 0;         // the number of aBins[ 0 ], counted since the start
			uint64_t ulCount = 0;
			double flTime = 0.0;          // ms in the slice being filled
			double flSum = 0.0;           // ms of the nIn frames since the last slice
			int nIn = 0, nSeen = -9;
			bool bReal = false;

			void Push( float fps )
			{
				aBins.push_back( fps );
				while ( aBins.size() > 5 * kPerSecond )
				{
					aBins.pop_front();
					ulFirst++;
				}
			}
			void Frame( float ms )
			{
				flTime += ms;
				flSum += ms;
				nIn++;
				constexpr double kSlice = 1000.0 / kPerSecond;
				if ( flTime < kSlice )
					return;
				const float fps = (float)( 1000.0 * nIn / flSum );
				int n = 0;
				for ( ; flTime >= kSlice && n < 5 * kPerSecond; flTime -= kSlice, n++ )
					Push( fps );
				nIn = 0;
				flSum = 0.0;
			}
			void Example()
			{
				*this = {};
				for ( int i = -2 * kPerSecond; i <= kShown; i++ )
					Push( 72.0f + 9.0f * std::sin( (float)i / 7.0f ) + 6.0f * std::sin( (float)i / 2.3f + 1.0f ) + 4.0f * std::sin( (float)i * 1.7f ) + ( i > 52 && i < 57 ? -22.0f : 0.0f ) );
			}
			float Mean( int64_t a, int64_t b ) const   // of the slices a .. b-1
			{
				float sum = 0.0f;
				int n = 0;
				for ( int64_t i = std::max<int64_t>( a, (int64_t)ulFirst ); i < b && i < (int64_t)( ulFirst + aBins.size() ); i++, n++ )
					sum += aBins[ i - ulFirst ];
				return n ? sum / (float)n : 0.0f;
			}
			float Hud( int64_t i, bool bImmediate ) const
			{
				if ( bImmediate )   // the last finished tenth of a second
				{
					constexpr int k = kPerSecond / 10;
					const int64_t a = i / k * k;
					return Mean( a - k, a );
				}
				const int64_t a = i / kPerSecond * kPerSecond;
				const float to = Mean( a - kPerSecond, a ), from = Mean( a - 2 * kPerSecond, a - kPerSecond );
				return from <= 0.0f ? to : fpsmath::GlideValue( from, to, (uint64_t)( i - a ) * 1'000'000'000ull / kPerSecond );
			}
		};
	}
	void View_NumberTrace( Pane &p )
	{
		static Trace s_T;
		const int nFrame = ImGui::GetFrameCount();
		const bool bNew = nFrame - s_T.nSeen > 1, bMoves = GetAnimations() == Animations::Full;
		if ( bNew || ( !s_T.bReal && GameRate().bMeasured ) )
		{
			float afl[ frametimes::kFrames ];
			const size_t n = GameRate().bMeasured ? frametimes::Global().Read( afl ) : 0;
			s_T = {};
			for ( size_t i = 0; i < n; i++ )
				s_T.Frame( afl[ i ] );
			s_T.ulCount = frametimes::Global().Count();
			s_T.bReal = s_T.aBins.size() >= 4;
			if ( !s_T.bReal )
				s_T.Example();
		}
		else if ( s_T.bReal && bMoves )
		{
			float afl[ frametimes::kFrames ];
			const size_t n = frametimes::Global().Read( afl );
			const uint64_t ul = frametimes::Global().Count();
			for ( size_t i = n - (size_t)std::min<uint64_t>( ul - s_T.ulCount, n ); i < n; i++ )
				s_T.Frame( afl[ i ] );
			s_T.ulCount = ul;
			kit::NoteMoving();
		}
		s_T.nSeen = nFrame;

		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, im = fpsmath::UpdateModeToInt( config::LiveSettings().fps_display.update_mode ) == 1;
		const float x0 = lo ? 14.0f : 20.0f, x1 = w - x0, y0 = h * 0.80f, y1 = h * 0.24f;
		const int64_t nLast = (int64_t)( s_T.ulFirst + s_T.aBins.size() ) - 1, nFirst = std::max<int64_t>( nLast - kShown, (int64_t)s_T.ulFirst );
		// In between two slices the picture moves on, so that it glides and does not jump.
		const float flPart = s_T.bReal && bMoves ? std::clamp( (float)s_T.flTime * kPerSecond / 1000.0f, 0.0f, 1.0f ) : 0.0f;
		const auto X = [ & ]( int64_t i ) { return x1 - ( (float)( nLast - i ) + flPart ) * ( x1 - x0 ) / kShown; };
		float lowest = 1e9f, highest = 0.0f;
		for ( int64_t i = nFirst; i <= nLast; i++ )
		{
			const float f = s_T.aBins[ i - s_T.ulFirst ];
			lowest = std::min( lowest, f );
			highest = std::max( highest, f );
		}
		const float mid = ( lowest + highest ) * 0.5f, half = std::max( ( highest - lowest ) * 0.55f, mid * 0.12f );
		const float a = p.Glide( "lo", mid - half ), b = p.Glide( "hi", mid + half );
		const auto Y = [ & ]( float v ) { return Lerp( y0, y1, std::clamp( ( v - a ) / std::max( 0.1f, b - a ), 0.0f, 1.0f ) ); };

		p.Clip( x0, 0.0f, x1 - x0 + 1.0f, h );
		for ( int64_t i = nLast; i >= nFirst; i-- )
			if ( i % kPerSecond == 0 )
				p.Line( X( i ), y1 - 8.0f, X( i ), y0, palette::White( 0.12f ) );
		std::vector<ImVec2> real, shown;
		const int64_t nEnd = nFirst + 1 + (int64_t)std::round( (float)( nLast - nFirst - 1 ) * p.p );
		for ( int64_t i = nFirst; i <= nEnd && i <= nLast; i++ )
		{
			real.push_back( { X( i ), Y( s_T.aBins[ i - s_T.ulFirst ] ) } );
			if ( const float v = s_T.Hud( i, im ); v > 0.0f )
			{
				if ( im && !shown.empty() && std::fabs( shown.back().y - Y( v ) ) > 0.01f )
					shown.push_back( { X( i ), shown.back().y } );   // it jumps, it does not glide
				shown.push_back( { X( i ), Y( v ) } );
			}
		}
		if ( real.size() > 1 )
			p.Poly( real, palette::White( 0.32f ), 1.5f );
		if ( shown.size() > 1 )
			p.Poly( shown, Accent( 1.0f ), 2.75f );
		p.Unclip();
		p.Text( x0, lo ? 20.0f : 28.0f, s_T.bReal ? "The last three seconds" : "Three seconds, an example" );
		p.Tip( x0, y1, x1 - x0, y0 - y1, im ? "The number follows at once" : "The number holds still",
			std::string( "Bright line: what the HUD shows. Grey: the real frame rate. " ) + ( im ? "It jumps with every change." : "A new reading comes once a second." ) );
		Caption( p, im ? "Shows every jump" : "Calm, one reading a second" );
	}
}
