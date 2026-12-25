// The pictures with a time axis: frame generation, the frame limiter, motion blur, null binds,
// the autoclicker. Drawn from the settings (and the game's rate where it is known) with evenly
// spaced frames: a plan, not a recording, so every one is marked "Schematic".
#include "PicturesKit.h"

#include <array>
#include <optional>

#include "Config/ConfigManager.h"
#include "FrameGen/FrameGenHost.h"
#include "FrameTimes.h"
#include "convar.h"
#include "main.hpp"
#include "refresh_rate.h"
#include "steamcompmgr.hpp"

extern gamescope::ConVar<bool> cv_adaptive_sync;

namespace gamescope::overlay::pic
{
	namespace
	{
		float RefreshHz() { return g_nOutputRefresh > 0 ? (float)g_nOutputRefresh / 1000.0f : 60.0f; }

		// The limit that acts on the game: the user's, and Auto V-Sync's if that is lower.
		int LimitFps()
		{
			const int n = config::LiveSettings().gamescope.fps_limit, nAuto = steamcompmgr_auto_vsync_fps();
			return n > 0 && nAuto > 0 ? std::min( n, nAuto ) : std::max( n, nAuto );
		}

		// The game's rate: the median of its last frames, in whole fps and read twice a second so
		// the picture stands still; the limit where that is what it runs at. Without a game: the
		// limit, or an example.
		struct Rate { float flFps = 60.0f; bool bMeasured = false; };
		Rate GameRate()
		{
			static Rate s_Rate;
			static double s_flNext = 0.0;
			static uint64_t s_ulCount = 0;
			static int s_nLimit = -1;
			const double flNow = ImGui::GetTime();
			const int nLimit = LimitFps();
			if ( flNow < s_flNext && s_flNext - flNow < 1.0 && nLimit == s_nLimit )
				return s_Rate;
			s_flNext = flNow + 0.5;
			s_nLimit = nLimit;
			const uint64_t ulCount = frametimes::Global().Count();
			float afl[ frametimes::kFrames ];
			const size_t n = frametimes::Global().Read( afl );
			const size_t nUse = std::min<size_t>( n, 60 );
			const float flMedian = Median( { afl + n - nUse, nUse } );
			const bool bRuns = ulCount != s_ulCount && nUse >= 10 && flMedian > 0.2f;
			s_ulCount = ulCount;
			s_Rate = { nLimit > 0 ? (float)nLimit : std::max( 30.0f, std::round( RefreshHz() * 0.7f ) ), false };
			if ( bRuns )
			{
				const float fl = std::max( 1.0f, std::round( 1000.0f / flMedian ) );
				s_Rate = { nLimit > 0 && std::fabs( fl - (float)nLimit ) < 0.08f * (float)nLimit ? (float)nLimit : fl, true };
			}
			return s_Rate;
		}
		std::string RateText( const Rate &r ) { return Fmt( r.bMeasured ? "%.0f fps" : "e.g. %.0f fps", r.flFps ); }

		// Lanes under each other with their names in front; time runs to the right.
		struct Lanes
		{
			ImRect rc;          // the time area
			float flLane = 0;   // a lane's height
			float flGap = 0;
			float flMs = 1;     // the time shown
			float X( float ms ) const { return rc.Min.x + ms / flMs * rc.GetWidth(); }
			ImRect Lane( int i ) const
			{
				const float y = std::floor( rc.Min.y + (float)i * ( flLane + flGap ) );
				return ImRect( rc.Min.x, y, rc.Max.x, y + std::floor( flLane ) );
			}
			// A block in a lane, cut at the edges; false = outside.
			bool Block( int i, float a, float b, ImRect *pOut ) const
			{
				const ImRect l = Lane( i );
				*pOut = ImRect( std::max( l.Min.x, std::floor( X( a ) ) ), l.Min.y, std::min( l.Max.x, std::floor( X( b ) ) ), l.Max.y );
				return pOut->Max.x > pOut->Min.x;
			}
		};
		Lanes MakeLanes( const ImRect &rc, float flMs, std::initializer_list<const char *> names, float flGapShare = 0.6f )
		{
			Lanes l;
			float w = 0.0f;
			for ( const char *psz : names )
				w = std::max( w, TextW( psz ) );
			const float n = (float)names.size();
			l.flMs = std::max( 0.001f, flMs );
			l.rc = ImRect( rc.Min.x + w + Px( tok::kM ), rc.Min.y, rc.Max.x, rc.Max.y );
			l.flLane = std::min( rc.GetHeight() / ( n + flGapShare * ( n - 1.0f ) ), std::max( Px( 90.0f ), rc.GetHeight() * 0.24f ) );
			l.flGap = l.flLane * flGapShare;
			const float flUsed = l.flLane * n + l.flGap * ( n - 1.0f );
			l.rc.Min.y += std::floor( ( rc.GetHeight() - flUsed ) * 0.5f );
			int i = 0;
			for ( const char *psz : names )
			{
				const ImRect r = l.Lane( i++ );
				DrawText( ImRect( rc.Min.x, r.Min.y, l.rc.Min.x, r.Max.y ), TypeRole::Meta, Col( Role::TextLabel ), psz );
			}
			return l;
		}

		// "■ real  ▨ generated": boxes with names, on one line.
		void Key( const ImRect &rc, std::initializer_list<std::pair<const char *, int>> items )
		{
			const float h = rc.GetHeight(), b = std::floor( h * 0.62f );
			float x = rc.Min.x;
			for ( const auto &[ psz, nKind ] : items )
			{
				const float w = b + Px( tok::kXS ) + TextW( psz );
				if ( x + w > rc.Max.x + 1.0f )
					return;
				const float y = rc.Min.y + std::floor( ( h - b ) * 0.5f );
				const ImRect r( x, y, x + b, y + b );
				if ( nKind == 0 )
					Dl()->AddRectFilled( r.Min, r.Max, Accent( 0.9f ) );
				else if ( nKind == 1 )
					Hatched( r, Col( Role::AccentBase ) );
				else
					Dl()->AddRect( r.Min, r.Max, Col( Role::LineControl ) );
				DrawText( ImRect( r.Max.x + Px( tok::kXS ), rc.Min.y, rc.Max.x, rc.Max.y ), TypeRole::Meta, Col( Role::TextLabel ), psz );
				x += w + Px( tok::kM );
			}
		}
	}

	// ---- frame generation --------------------------------------------------------
	void DrawFrameGen( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const fghost::Config cfg = fghost::GetConfig();
		const fghost::PacingStatus st = fghost::GetPacingStatus();
		const bool bLive = cfg.enabled && st.valid && st.generating && get_time_in_nanos() - st.publishedNs < 1'000'000'000ull && st.gameFps > 1.0f;

		const float flRefresh = RefreshHz();
		const bool bTarget = cfg.mode == fghost::Mode::Target;
		Rate game = GameRate();
		if ( bLive )
			game = { std::fabs( st.gameFps - game.flFps ) < 0.1f * game.flFps ? game.flFps : std::round( st.gameFps ), true };
		const float flWant = bTarget ? ( cfg.targetFps > 0 ? (float)cfg.targetFps : flRefresh ) : game.flFps * (float)cfg.multiplier;
		if ( !game.bMeasured && LimitFps() <= 0 )   // an example has to leave something to generate
			game.flFps = std::round( bTarget ? flWant / 2.0f : flRefresh / (float)std::max( 1, cfg.multiplier ) );
		const float flOutFps = std::max( game.flFps, std::min( bTarget ? flWant : game.flFps * (float)cfg.multiplier, flRefresh ) );
		const bool bGenerates = flOutFps > game.flFps * 1.02f;
		// Close to a whole number of pictures per game frame is drawn as one: the marks are even here,
		// the real frames are not.
		const float flPer = flOutFps / game.flFps, flWhole = std::round( flPer );
		const float G = 1000.0f / game.flFps, O = G / ( std::fabs( flPer - flWhole ) < 0.12f ? flWhole : flPer );
		const float flHold = !bGenerates ? 0.0f : bLive ? st.delayMs : SteadyHold( G, O, cfg.priority == fghost::Priority::Smoothness );

		std::string s = bGenerates ? RateText( game ) + Fmt( " shown as %.0f, held back ~", flOutFps ) + Ms( flHold )
		                           : RateText( game ) + ( cfg.enabled ? ": nothing to add at this rate" : ": nothing would be added" );
		Caption( rc, cfg.enabled ? s : "Off. When on: " + s, kSchematic );
		if ( rc.GetHeight() > Px( 70.0f ) )
			Key( TakeBottom( rc, LineH(), Px( tok::kS ) ), { { "Real", 0 }, { "Generated", 1 } } );

		// The window starts one frame before the followed one and holds its whole way.
		const float flWindow = std::max( 3.0f * G, 2.0f * G + flHold ) + O;
		const Lanes l = MakeLanes( rc, flWindow, { "Game", "Screen" }, 1.1f );
		const float a = cfg.enabled ? 1.0f : 0.45f;
		const float flMark = std::clamp( O / flWindow * l.rc.GetWidth() * 0.62f, 2.0f, Px( 16.0f ) );
		const ImRect rcGame = l.Lane( 0 ), rcScreen = l.Lane( 1 );
		Dl()->AddLine( ImVec2( rcGame.Min.x, rcGame.Max.y ), rcGame.Max, Col( Role::Line ), Hairline() );
		Dl()->AddLine( ImVec2( rcScreen.Min.x, rcScreen.Max.y ), rcScreen.Max, Col( Role::Line ), Hairline() );
		for ( int k = 0; (float)k * G <= flWindow && k < 64; k++ )
		{
			const float x = std::floor( l.X( (float)k * G ) );
			if ( x + flMark <= rcGame.Max.x )
				Dl()->AddRectFilled( ImVec2( x, rcGame.Min.y ), ImVec2( x + flMark, rcGame.Max.y ), Accent( 0.9f * a ) );
		}
		std::array<Output, 128> out;
		const size_t n = GeneratedOutputs( G, O, flHold, 0.0f, flWindow, out );
		for ( size_t i = 0; i < n; i++ )
		{
			const float x = std::floor( l.X( out[ i ].flAt ) );
			if ( x + flMark > rcScreen.Max.x )
				break;
			const float yTop = out[ i ].bReal ? rcScreen.Min.y : rcScreen.Min.y + std::floor( rcScreen.GetHeight() * 0.3f );
			const ImRect r( x, yTop, x + flMark, rcScreen.Max.y );
			if ( out[ i ].bReal )
				Dl()->AddRectFilled( r.Min, r.Max, Accent( 0.9f * a ) );
			else if ( flMark < Px( 5.0f ) )
				Dl()->AddRectFilled( r.Min, r.Max, Accent( 0.4f * a ) );   // too narrow to hatch
			else
				Hatched( r, Accent( 0.8f * a ) );
		}
		// One real frame's way from the game to the screen: the hold.
		if ( flHold > 0.05f )
		{
			const float x0 = l.X( G ), x1 = l.X( G + flHold ), y0 = rcGame.Max.y, y1 = rcScreen.Min.y, yM = std::floor( ( y0 + y1 ) * 0.5f );
			Dashed( ImVec2( x0, y0 ), ImVec2( x0, yM ), Col( Role::TextLabel ) );
			Arrow( ImVec2( x0, yM ), ImVec2( x1, yM ), Col( Role::TextLabel ) );
			Dashed( ImVec2( x1, yM ), ImVec2( x1, y1 ), Col( Role::TextLabel ) );
			const std::string s = "~" + Ms( flHold );
			if ( l.flGap >= LineH() && x1 + Px( tok::kXS ) + TextW( s.c_str() ) <= rc.Max.x )
				DrawText( ImRect( x1 + Px( tok::kXS ), yM - LineH() * 0.5f, rc.Max.x, yM + LineH() * 0.5f ), TypeRole::Meta, Col( Role::TextPrimary ), s.c_str() );
		}
	}

	// ---- game frames and refreshes --------------------------------------------------
	void DrawFrameTiming( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const Rate game = GameRate();
		const float flRefresh = RefreshHz(), G = 1000.0f / game.flFps, R = 1000.0f / flRefresh;
		const bool bVrr = cv_adaptive_sync, bTear = cv_tearing_enabled;
		const bool bFaster = game.flFps > flRefresh * 1.005f;
		const Present eHow = bVrr && !( bFaster && bTear ) ? Present::Vrr : bTear ? Present::Tear : Present::Refresh;

		const float flWindow = std::clamp( 5.0f * std::max( G, R ), 4.0f * R, 12.0f * R );
		std::array<Meeting, 96> m;
		// Off the grid by a third, as a game that knows nothing of the refresh would be.
		const size_t n = MeetRefreshes( G, R, R * 0.35f, eHow, m );
		float flWait = 0.0f;
		for ( size_t i = 0; i < n && m[ i ].flReady < flWindow; i++ )
			if ( !m[ i ].bSkipped )
				flWait = std::max( flWait, m[ i ].flShown - m[ i ].flReady );
		std::string s = RateText( game ) + Fmt( " on %.0f Hz. ", flRefresh );
		switch ( eHow )
		{
			case Present::Vrr:     s += bFaster ? "VRR at its top: frames queue or drop" : "VRR: the screen follows the game"; break;
			case Present::Tear:    s += "Tearing: shown at once"; break;
			case Present::Refresh: s += bFaster ? Fmt( "%.0f %% of frames are never shown", 100.0f * ( 1.0f - flRefresh / game.flFps ) ) : "Waits up to ~" + Ms( flWait ) + " for a refresh"; break;
		}
		Caption( rc, s, kSchematic );
		const Lanes l = MakeLanes( rc, flWindow, { "Game", "Screen" }, 0.8f );
		const ImRect rcGame = l.Lane( 0 ), rcScreen = l.Lane( 1 );

		if ( eHow != Present::Vrr )
			for ( int k = 0; (float)k * R <= flWindow; k++ )
				Dashed( ImVec2( std::floor( l.X( (float)k * R ) ), rcGame.Min.y ), ImVec2( std::floor( l.X( (float)k * R ) ), rcScreen.Max.y ), Col( Role::LineControl ) );

		size_t nShown = 0;
		for ( size_t i = 0; i < n && m[ i ].flReady - G < flWindow; i++ )
		{
			const ImU32 col = Accent( ( nShown & 1 ) ? 0.45f : 0.85f );
			ImRect r;
			// The game works on it from the last one's end to its own.
			if ( l.Block( 0, std::max( 0.0f, m[ i ].flReady - G ), m[ i ].flReady, &r ) )
			{
				r.Max.x = std::max( r.Min.x + 1.0f, r.Max.x - 1.0f );
				if ( m[ i ].bSkipped )
					Dl()->AddRect( r.Min, r.Max, Col( Role::LineControl ) );
				else
					Dl()->AddRectFilled( r.Min, r.Max, col );
			}
			if ( m[ i ].bSkipped )
				continue;
			nShown++;
			float flEnd = flWindow;
			for ( size_t k = i + 1; k < n; k++ )
				if ( !m[ k ].bSkipped )
				{
					flEnd = m[ k ].flShown;
					break;
				}
			if ( m[ i ].flShown < flWindow && l.Block( 1, m[ i ].flShown, flEnd, &r ) )
			{
				r.Max.x = std::max( r.Min.x + 1.0f, r.Max.x - 1.0f );
				Dl()->AddRectFilled( r.Min, r.Max, col );
				Dl()->AddLine( ImVec2( l.X( m[ i ].flReady ), rcGame.Max.y ), ImVec2( l.X( m[ i ].flShown ), rcScreen.Min.y ), Col( Role::TextLabel ), Hairline() );
			}
		}
	}

	// ---- motion blur -------------------------------------------------------------------
	void DrawMotionBlur( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const fghost::BlurConfig b = fghost::GetBlurConfig();
		const fghost::PacingStatus st = fghost::GetPacingStatus();
		const Rate game = GameRate();
		const bool bLive = b.enabled && st.valid && st.blurActive && get_time_in_nanos() - st.publishedNs < 1'000'000'000ull && st.gameFps > 1.0f && st.presentedFps >= st.gameFps;
		const float G = 1000.0f / game.flFps;
		// A shown frame lasts as long as a game frame, unless frames are generated in between.
		const float flShown = b.relative == fghost::BlurRel::Shown && bLive ? G * st.gameFps / st.presentedFps : G;
		const float S = flShown * std::clamp( (float)b.amountPercent / 100.0f, 0.0f, 1.0f );
		const float flEnd = 2.0f * G, a = b.enabled ? 1.0f : 0.45f;

		std::string s = S > 0.0f ? Fmt( "%d moments over ", b.samples ) + Ms( S ) + " at " + RateText( game ) : std::string( "Amount 0: no blur" );
		Caption( rc, b.enabled ? s : "Off. When on: " + s, kSchematic );
		const Lanes l = MakeLanes( rc, 2.35f * G, { "Game", "Picture" }, 0.5f );
		const ImRect rcGame = l.Lane( 0 ), rcPic = l.Lane( 1 );
		for ( int k = 0; k <= 2; k++ )
		{
			const float x = std::floor( l.X( (float)k * G ) );
			Dl()->AddLine( ImVec2( x, rcGame.Min.y ), ImVec2( x, rcPic.Max.y ), Col( Role::LineControl ), Hairline() );
			Dl()->AddRectFilled( ImVec2( x, rcGame.Min.y ), ImVec2( x + Px( 4.0f ), rcGame.Max.y ), Accent( 0.9f * a ) );
		}
		const float x0 = std::floor( l.X( flEnd - S ) ), x1 = std::floor( l.X( flEnd ) );
		Dl()->AddLine( ImVec2( rcPic.Min.x, rcPic.Max.y ), rcPic.Max, Col( Role::Line ), Hairline() );
		if ( x1 - x0 >= 2.0f )
		{
			Dl()->AddRectFilled( ImVec2( x0, rcGame.Min.y ), ImVec2( x1, rcPic.Max.y ), Accent( 0.12f * a ) );
			// The averaged moments, as high as they weigh.
			const int n = std::clamp( b.samples, fghost::kMinBlurSamples, fghost::kMaxBlurSamples );
			const float w = std::max( 2.0f, std::min( Px( 6.0f ), ( x1 - x0 ) / (float)n * 0.6f ) );
			for ( int i = 0; i < n; i++ )
			{
				const float x = std::floor( x0 + ( x1 - x0 - w ) * (float)i / (float)( n - 1 ) );
				const float h = rcPic.GetHeight() * BlurWeight( i, n, b.weights == fghost::BlurWeighting::Gaussian );
				Dl()->AddRectFilled( ImVec2( x, rcPic.Max.y - h ), ImVec2( x + w, rcPic.Max.y ), Accent( 0.9f * a ) );
			}
		}
	}
}
