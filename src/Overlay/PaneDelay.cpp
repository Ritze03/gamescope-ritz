// The added delay as the menu shows it (DelayView.h), and its picture for the right column.
// Always what it is while you play: this menu's own work is taken out (DelayMenu.h) and shown apart.
// Solid = measured, outlined = saved, with a "~". Where the delay itself is worked out, words say so:
// a sign before the number would push it to and fro.
#include "DelayView.h"
#include "FrameGen/FrameGenV3.h"   // V4EdgesEffective()

#include "Config/ConfigManager.h"
#include "DelayMenu.h"
#include "PaneTime.h"
#include "Pictures.h"
#include "PictureMath.h"
#include "steamcompmgr.hpp"
#include "vblankmanager.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace gamescope::overlay
{
	using namespace panetime;
	namespace dp = delayprofile;

	namespace
	{
		// The settings the delay depends on: when one changes, it is measured anew.
		struct DelaySettings
		{
			config::GamescopeSettings gs;
			config::FrameGenSettings fg;
			config::MotionBlurSettings blur;
			std::array<bool, 10> aEffects{};
			bool bHud = false, bCrosshair = false, bZoom = false;
			std::string sHudStyle;

			static DelaySettings Now()
			{
				const config::Settings &s = config::LiveInForce();
				const auto &r = s.reshade;
				return { s.gamescope, s.framegen, s.motion_blur,
					{ r.saturation.enabled, r.vibrancy.enabled, r.color_boost.enabled, r.sharpener.enabled,
					  r.pre_sharpen.enabled, r.bloom.enabled, r.adaptive_brightness.enabled, r.adaptive_gamma.enabled,
					  r.adaptive_brightness_v2.enabled, r.shadow_lift.enabled },
					s.fps_display.enabled, s.crosshair.enabled, s.zoom.enabled, s.fps_display.style };
			}
			bool SameMotion( const DelaySettings &o ) const
			{
				return fg.enabled == o.fg.enabled && ( !fg.enabled || ( fg.mode == o.fg.mode && fg.multiplier == o.fg.multiplier
						&& fg.target_fps == o.fg.target_fps && fg.priority == o.fg.priority && fg.quality == o.fg.quality
						&& fg.motion_version == o.fg.motion_version && fg.v3_hybrid_variant == o.fg.v3_hybrid_variant
						&& fghost::V4EdgesEffective( fg.motion_version, fg.v4_edge_detection, fg.v4_quality_unlock )
							== fghost::V4EdgesEffective( o.fg.motion_version, o.fg.v4_edge_detection, o.fg.v4_quality_unlock ) ) )
					&& blur.enabled == o.blur.enabled && ( !blur.enabled || ( blur.samples == o.blur.samples && blur.amount == o.blur.amount
						&& blur.relative == o.blur.relative ) );
			}
			bool Same( const DelaySettings &o ) const
			{
				return SameMotion( o ) && fg.extra_pictures == o.fg.extra_pictures && gs.filter == o.gs.filter && gs.vrr_enabled == o.gs.vrr_enabled && gs.tearing_enabled == o.gs.tearing_enabled
					&& gs.auto_vsync == o.gs.auto_vsync && gs.fps_limit == o.gs.fps_limit && gs.scaler == o.gs.scaler && gs.hdr_enabled == o.gs.hdr_enabled
					&& gs.nested_width == o.gs.nested_width && gs.nested_height == o.gs.nested_height && gs.nested_refresh_hz == o.gs.nested_refresh_hz
					&& gs.low_latency_wakeup == o.gs.low_latency_wakeup && gs.low_latency_output == o.gs.low_latency_output && gs.ultra_low_latency == o.gs.ultra_low_latency
					&& aEffects == o.aEffects && bHud == o.bHud && bCrosshair == o.bCrosshair && ( !bHud || sHudStyle == o.sHudStyle ) && bZoom == o.bZoom;
			}
		};
		DelaySettings s_AtPlay, s_Last;
		uint64_t s_ulSeq = 0;           // the settings s_Last was read with
		bool     s_bNewMenu = true;     // just opened: nothing of its last time counts

		// ---- what is known right now -------------------------------------------------------------
		struct Now
		{
			dp::Breakdown b;
			dp::Snapshot  s;
			bool bOld = false;                                    // from before the last change, the new one is being measured
			bool abShown[ (size_t)dp::Id::Count ] = {};
			bool Known() const { return b.flTotal >= 0; }
			double flOldFor = 0.0;                                // s, since that change
			bool Rough() const { return b.bWorkedOut || bOld || s.bFgUnknown; }
			// "" = measured. A new measurement takes a third of a second: nothing is said about that.
			const char *Note() const
			{
				return bOld && flOldFor > 1.0 ? "being measured again after your change"
					: s.bFgUnknown ? "Frame generation is worked out, this menu pauses it"
					: s.bPausedByMenu ? "with Frame generation as it was while you played"
					: b.bWorkedOut && !bOld ? "worked out for the new setting" : "";
			}
			std::vector<const dp::Saving *> Saved() const
			{
				std::vector<const dp::Saving *> v;
				for ( const dp::Saving &x : b.aSavings )
					if ( Known() && x.bOn && x.nTenths > 0 )
						v.push_back( &x );
				return v;
			}
		};
		// Once per frame for all who ask. bLive: for the profiler's own page, five times a second; else
		// calm, every two seconds (dp::kSteadyEvery), for everything that stands beside other things.
		// What the settings lead to with a steady game, ms: how far the pictures run behind it, and half of
		// what the blur mixes. For settings that were not played with while this menu pauses both.
		double HeldBySettings()
		{
			const config::FrameGenSettings &c = config::LiveSettings().framegen;
			return !c.enabled ? -1.0 : FrameGenNow().bIdle ? 0.0 : SteadyHoldMs( c.priority == "smoothness" );
		}
		double BlurBySettings()
		{
			const config::Settings &c = config::LiveSettings();
			const FrameGenView v = FrameGenNow();
			const float flPerSecond = c.motion_blur.relative == "game" || !c.framegen.enabled ? v.flGame : v.flOut;
			return !c.motion_blur.enabled ? -1.0 : 1000.0 / std::max( 1.0f, flPerSecond ) * std::clamp( c.motion_blur.amount, 0, 100 ) / 200.0;
		}
		float s_flUltra = -1.0f;   // what Ultra low latency would have saved when it was last off
		const Now &Read( bool bLive = false )
		{
			static Now s_a[ 2 ];
			static int s_nFrame = -1;
			static double s_flLiveAt = 0.0, s_flChangedAt = 0.0;
			static bool s_bSameMotion = true;
			const int n = ImGui::GetFrameCount();
			if ( n == s_nFrame )
				return s_a[ bLive ];
			s_nFrame = n;
			if ( const uint64_t ul = config::LiveSettingsSeq(); ul != s_ulSeq )
			{
				const DelaySettings now = DelaySettings::Now();
				if ( s_ulSeq && !now.Same( s_Last ) )
				{
					dp::InMenu().Changed();
					s_flChangedAt = ImGui::GetTime();
				}
				s_bSameMotion = now.SameMotion( s_AtPlay );
				s_Last = now;
				s_ulSeq = ul;
			}
			dp::InMenu().FrameGenAsPlayed( s_bSameMotion, s_bSameMotion ? -1.0 : HeldBySettings(), s_bSameMotion ? -1.0 : BlurBySettings() );
			const dp::Snapshot play = dp::Global().Read();
			const bool bNewMenu = std::exchange( s_bNewMenu, false );
			for ( const bool b : { false, true } )
			{
				Now &d = s_a[ b ];
				if ( b && !bNewMenu && ImGui::GetTime() - s_flLiveAt < 0.2 )
					continue;
				if ( b )
					s_flLiveAt = ImGui::GetTime();
				const dp::Snapshot s = b ? dp::InMenu().Live( play ) : dp::InMenu().Steady();
				d.bOld = !s.bPlayed && !bNewMenu && d.s.bMenu;
				d.flOldFor = ImGui::GetTime() - s_flChangedAt;
				if ( s.bPlayed )
					d.s = s;
				else if ( bNewMenu || !d.s.bPlayed )
					d.s = play;
				d.b = dp::Explain( d.s, dp::Switches{ vblank_measured_lead, cv_ritz_low_latency_output } );
				// A cause around half a tenth must not come and go.
				for ( dp::Id e : dp::kCauses )
				{
					bool &bShown = d.abShown[ (size_t)e ];
					bShown = d.b[ e ].eKind == dp::Kind::Added && d.b[ e ].flMs >= ( bShown ? 0.03 : 0.1 );
				}
				if ( !b && !config::UltraLowLatency() && !d.bOld )
					s_flUltra = (float)dp::UltraSaves( d.s );
			}
			return s_a[ bLive ];
		}
		std::string Tenths( int n ) { return Fmt( "%d.%d", n / 10, n % 10 ); }
		std::string Inside( const Now &d, dp::Id e, size_t nMost = 3 )
		{
			dp::Step a[ dp::kSteps ];
			return dp::Summary( a, dp::Steps( d.b, d.s, e, a ), nMost );
		}

		ImU32 ColorOf( dp::Id e )
		{
			switch ( e )
			{
				case dp::Id::Line:       return Dim( Col( Role::DelayWait ), 0.62f );
				case dp::Id::Wait:       return Col( Role::DelayWait );
				case dp::Id::Draw:       return Col( Role::DelayDraw );
				case dp::Id::HeadStart:  return Col( Role::DelayEarly );
				case dp::Id::FrameGen:   return Col( Role::DelayFrameGen );
				case dp::Id::MotionBlur: return Col( Role::DelayMotionBlur );
				default:                 return Col( Role::DelayHost );
			}
		}

		// ---- the pen: base units from the top left of the card's content, y of text = base line -----
		constexpr int kSaving = 100, kMenu = 200;   // the causes of the highlight: a dp::Id, this + the saving's number, the menu
		int s_nHot = -1, s_nHotNext = -1, s_nHotFrame = 0;
		struct Pen
		{
			ImVec2 o;
			bool   bDraw = true;
			float  a = 1.0f;

			ImVec2 P( float x, float y ) const { return ImVec2( o.x + Px( x ), o.y + Px( y ) ); }
			ImRect R( float x, float y, float w, float h ) const { return ImRect( P( x, y ), P( x + w, y + h ) ); }
			ImU32  A( ImU32 c ) const { return a >= 1.0f ? c : Dim( c, a ); }
			struct Style { float s = 13.0f; ImU32 c = 0; bool bBold = false, bEven = false; float k = 0.0f; float al = 0.0f; };
			static TypeSpec Spec( const Style &t ) { return { Family::Sans, t.bBold ? 500 : 400, t.s, t.s, t.k, t.bEven }; }
			static float Size( const Style &t ) { return fonts::RasterSize( Px( t.s * kEmToFont ) ); }
			static float W( const std::string &s, const Style &t ) { return kit::TextWidth( Spec( t ), Size( t ), s.c_str() ) / Scale(); }
			// al: 0 from x on, 1 up to x, 0.5 around it. Returns the width.
			float Text( float x, float y, const std::string &s, const Style &t ) const
			{
				const float w = W( s, t ), fs = Size( t );
				if ( bDraw )
					kit::Text( kit::Dl(), P( x - w * t.al, y ), Spec( t ), fs, A( t.c ? t.c : Col( Role::TextBody ) ), s.c_str() );
				return w;
			}
			// Cut to maxw with "..".
			void Cut( float x, float y, std::string s, float maxw, const Style &t ) const
			{
				if ( W( s, t ) > maxw )
				{
					while ( s.size() > 1 && W( s + "...", t ) > maxw )
						s.pop_back();
					s += "...";
				}
				Text( x, y, s, t );
			}
			void Fill( float x, float y, float w, float h, ImU32 c, float r = 0.0f ) const { if ( bDraw && w > 0.0f ) kit::Dl()->AddRectFilled( P( x, y ), P( x + w, y + h ), A( c ), std::min( { Px( r ), Px( w ) * 0.5f, Px( h ) * 0.5f } ) ); }
			// A bar that moves: soft edges wherever between two pixels it stands.
			void Soft( float x, float y, float w, float h, ImU32 c, float r ) const { if ( bDraw && w > 0.0f ) kit::Box( kit::Dl(), P( x, y ), P( x + w, y + h ), A( c ), std::min( { Px( r ), Px( w ) * 0.5f, Px( h ) * 0.5f } ), 0, 1.0f ); }
			void Outline( float x, float y, float w, float h, ImU32 c, float r, float lw = 1.5f ) const { if ( bDraw && w > 0.0f ) kit::Ring( R( x, y, w, h ), std::min( { Px( r ), Px( w ) * 0.5f, Px( h ) * 0.5f } ), A( c ), Px( lw ) ); }
			// A part of the bar: the outer corners rounder than the inner ones.
			void Part( const ImRect &rc, float rl, float rr, ImU32 c, bool bOutline ) const
			{
				ImDrawList *pDl = kit::Dl();
				const float in = bOutline ? Px( 0.75f ) : 0.0f, m = std::max( 0.0f, rc.GetWidth() * 0.5f - in );
				rl = std::min( Px( rl ) - in, m );
				rr = std::min( Px( rr ) - in, m );
				const ImVec2 p0( rc.Min.x + in, rc.Min.y + in ), p1( rc.Max.x - in, rc.Max.y - in );
				pDl->PathArcToFast( ImVec2( p0.x + rl, p0.y + rl ), rl, 6, 9 );
				pDl->PathArcToFast( ImVec2( p1.x - rr, p0.y + rr ), rr, 9, 12 );
				pDl->PathArcToFast( ImVec2( p1.x - rr, p1.y - rr ), rr, 0, 3 );
				pDl->PathArcToFast( ImVec2( p0.x + rl, p1.y - rl ), rl, 3, 6 );
				if ( bOutline )
					pDl->PathStroke( A( c ), ImDrawFlags_Closed, Px( 1.5f ) );
				else
					pDl->PathFillConvex( A( c ) );
			}
			// An area to click or to point at.
			bool Item( const char *pszId, float x, float y, float w, float h, bool *pbHover ) const
			{
				*pbHover = false;
				if ( !bDraw )
					return false;
				const ImRect rc = R( x, y, w, h );
				const ImGuiID id = ImGui::GetID( pszId );
				if ( !kit::AddItem( rc, id, pszId ) )
					return false;
				bool bHeld;
				return ImGui::ButtonBehavior( rc, id, pbHover, &bHeld, ImGuiButtonFlags_AllowOverlap );
			}
			// The pointer is on a part: its card, and everything of another cause steps back.
			void Point( float x, float y, float w, float h, int nCause, const std::string &sTitle, const char *pszText ) const
			{
				if ( !bDraw || !ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) || !ImGui::IsMouseHoveringRect( P( x, y ), P( x + w, y + h ) ) )
					return;
				s_nHotNext = nCause;
				if ( !sTitle.empty() )
					kit::Tip( sTitle.c_str(), pszText );
			}
			float Lit( const char *pszId, int nCause ) const { return bDraw ? kit::Glide( ImGui::GetID( pszId ), s_nHot < 0 || s_nHot == nCause ? 1.0f : 0.34f, tok::kDurState, Motion::Fade ) : 1.0f; }
			int   Count( const char *pszId, int n ) const { return bDraw ? (int)std::lround( kit::Glide( ImGui::GetID( pszId ), (float)n, tok::kDurSurface ) ) : n; }
			float Wide( const char *pszId, float fl ) const { return bDraw ? kit::Glide( ImGui::GetID( pszId ), fl, tok::kDurSurface ) : fl; }
		};
		std::string Id( const char *psz, int n ) { return psz + std::to_string( n ); }

		// ---- the total ---------------------------------------------------------------------------
		std::string Total( const Pen &g, const Now &d ) { return d.Known() ? Tenths( g.Count( "tot", d.b.nTotal ) ) : "-"; }
		// The total at the right of a room for two digits before the point: nothing beside it moves when
		// it goes from 9.9 to 10.1. Returns the width of the room.
		float Number( const Pen &g, float x, float y, const Now &d, Pen::Style t )
		{
			const std::string s = Total( g, d );
			const float w = std::max( Pen::W( "00.0", t ), Pen::W( s, t ) );
			t.al = 1.0f;
			g.Text( x + w, y, s, t );
			return w;
		}
		float Head( const Pen &g, const Now &d, float w, bool bFull )
		{
			const float big = bFull ? Pick( 72.0f, 52.0f ) : Pick( 52.0f, 40.0f ), H = big * 0.92f, base = H - big * 0.315f;
			const bool sm = w < ( bFull ? 620.0f : 560.0f );
			const ImU32 main = Col( Role::TextPrimary );
			// Begins where the heading does; the room for a second digit is behind "ms", so the words stand still.
			const Pen::Style num{ .s = big, .c = main, .bBold = true, .bEven = true, .k = -0.04f }, ms{ .s = big * 0.4f };
			const float n = g.Text( 0.0f, base, Total( g, d ), num );
			g.Text( n + big * 0.1f, base, "ms", ms );
			const float x = std::max( n, Pen::W( "00.0", num ) ) + big * 0.1f + Pen::W( "ms", ms ) + ( sm ? 14.0f : 22.0f );
			const float s = Pick( 14.5f, 13.0f ), l = Pick( 21.0f, 18.0f ), y = H - 2.0f - l * 0.24f;
			g.Text( x, y - l, sm ? "added by Gamescope-Ritz" : "added by Gamescope-Ritz while you play", { .s = s, .c = main, .bBold = true } );
			const bool bButton = !bFull && !sm;
			g.Cut( x, y, !d.Known() ? std::string( "measured as soon as the game shows new pictures" )
				: *d.Note() ? std::string( d.Note() )
				: bFull ? std::string( "measured live, without this menu" )
				: d.b.nSaved > 0 ? "about " + Tenths( d.b.nWithout ) + " ms without low latency" : std::string( "the low-latency switches save nothing here" ),
				w - x - ( bButton ? 110.0f : 0.0f ), { .s = s } );
			return H;
		}

		// Solid = the delay now, outlined = what the two switches save, together = the delay without them.
		// The parts keep their unrounded places: they glide and grow by fractions of a pixel.
		struct Slot { const dp::Entry *pE; const dp::Saving *pS; int nCause; float x, W; bool bThere; };   // !bThere: on its way out
		// The share of every cause glides by itself, also of one that comes or goes, and pictures::LayBar()
		// makes them one length at every moment. Not the ms: a small total that becomes a large one would
		// sweep the edges along in the first moment. bSaved: with what the switches save.
		std::vector<Slot> SlotsOf( const Pen &g, const Now &d, float w, float flGap = 3.0f, bool bSaved = true )
		{
			std::vector<Slot> v;
			std::vector<pictures::BarPart> a;
			const auto Shown = [ & ]( dp::Id e ) { return d.Known() && d.abShown[ (size_t)e ]; };
			const auto Saves = [ & ]( const dp::Saving &x ) { return bSaved && d.Known() && x.bOn && x.nTenths > 0; };
			double flAll = 0.0;
			for ( dp::Id e : dp::kCauses )
				flAll += Shown( e ) ? d.b[ e ].flMs : 0.0;
			for ( const dp::Saving &x : d.b.aSavings )
				flAll += Saves( x ) ? x.flMs : 0.0;
			const auto Put = [ & ]( const dp::Entry *pE, const dp::Saving *pS, int nCause, bool bThere, double flMs )
			{
				const float fl = g.Wide( Id( "bw", nCause ).c_str(), bThere && flAll > 0.0 ? float( flMs / flAll ) : 0.0f );
				if ( bThere || fl > 0.0005f )
				{
					v.push_back( { pE, pS, nCause, 0.0f, 0.0f, bThere } );
					a.push_back( { fl } );
				}
			};
			for ( dp::Id e : dp::kCauses )
				Put( &d.b[ e ], nullptr, (int)e, Shown( e ), d.b[ e ].flMs );
			for ( const dp::Saving &x : d.b.aSavings )
				if ( bSaved )
					Put( nullptr, &x, kSaving + (int)( &x - d.b.aSavings ), Saves( x ), x.flMs );
			pictures::LayBar( a, w, flGap );
			for ( size_t i = 0; i < v.size(); i++ )
				v[ i ].x = a[ i ].x, v[ i ].W = a[ i ].W;
			return v;
		}
		// Returns the height; *pnClick becomes the cause that was clicked.
		float Bar( const Pen &g0, const Now &d, float y, float w, float h, bool bScale, int *pnClick )
		{
			const auto slots = SlotsOf( g0, d, w );
			if ( slots.empty() )
				g0.Outline( 0.0f, y, w, h, Col( Role::Line ), 10.0f );
			for ( size_t i = 0; g0.bDraw && i < slots.size(); i++ )
			{
				const auto &[ pE, pS, nCause, x, W, bThere ] = slots[ i ];
				if ( W <= 0.0f )
					continue;
				const bool gone = pS != nullptr;
				const int nT = gone ? pS->nTenths : pE->nTenths;
				Pen g = g0;
				g.a = g0.Lit( Id( "bl", nCause ).c_str(), nCause ) * std::min( 1.0f, W / 8.0f );   // fades in as it grows
				const float rl = std::max( 5.0f, 10.0f - x ), rr = std::max( 5.0f, 10.0f - ( w - x - W ) );
				g.Part( g.R( x, y, W, h ), rl, rr, gone ? Col( Role::DelaySaved ) : ColorOf( pE->eId ), gone );
				const ImU32 ink = gone ? Col( Role::TextBody ) : Col( Role::Ink );
				const Pen::Style num{ .s = 15.0f, .c = ink, .bBold = true, .bEven = true }, word{ .s = 14.0f, .c = ink };
				const std::string t = ( gone ? "~" : "" ) + Tenths( g.Count( Id( "bn", nCause ).c_str(), nT ) );
				const char *pszWord = gone ? "saved" : pE->pszShort;
				const float a = Pen::W( t, num ), in = W - 20.0f, base = y + h * 0.5f + 5.3f;
				if ( !bThere )
					continue;
				if ( a >= in && a < in + 14.0f )
					g.Text( x + W * 0.5f, base, t, { .s = 15.0f, .c = ink, .bBold = true, .bEven = true, .al = 0.5f } );
				else if ( a < in )
				{
					g.Text( x + 12.0f, base, t, num );
					if ( a + 9.0f + Pen::W( pszWord, word ) < in )
						g.Text( x + 12.0f + a + 7.0f, base - 0.3f, pszWord, word );
				}
				bool bHover;
				if ( g.Item( Id( "bi", nCause ).c_str(), x, y, W, h, &bHover ) && pE )
					*pnClick = nCause;
				std::string sTip = gone ? "The delay you would have without this switch." : pE->pszTip;
				if ( pE )
					if ( const std::string sIn = Inside( d, pE->eId, 4 ); !sIn.empty() )
						sTip = sIn + ". " + sTip;
				g.Point( x, y, W, h, nCause, ( gone ? std::string( "Saved by " ) + pS->pszLabel : std::string( pE->pszLabel ) ) + ", " + ( gone ? "~" : "" ) + Tenths( nT ) + " ms", sTip.c_str() );
			}
			if ( !bScale || d.Saved().empty() )
				return h;
			g0.Text( 0.0f, y + h + 19.0f, "now " + Tenths( d.b.nTotal ) + " ms", { .bEven = true } );
			g0.Text( w, y + h + 19.0f, "without low latency ~" + Tenths( d.b.nWithout ) + " ms", { .bEven = true, .al = 1.0f } );
			return h + 23.0f;
		}

		float Heading( const Pen &g, float x, float y, float w, const char *psz, const std::string &sRight = "" )
		{
			g.Text( x, y + 28.0f, psz, { .s = 14.0f, .bBold = true } );
			if ( !sRight.empty() )
				g.Text( x + w, y + 28.0f, sRight, { .s = 14.0f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true, .al = 1.0f } );
			return 34.0f;
		}
		void Separator( const Pen &g, float x, float y, float w )
		{
			if ( g.bDraw && config::LiveSettings().overlay.separator_lines )
				g.Fill( x, y, w, 1.0f / Scale() * std::max( 1.0f, std::round( Scale() ) ), Col( Role::Line ) );
		}
		// "Shaders >": right aligned at x.
		void Link( const Pen &g, float x, float y, const char *pszGo, const char *pszName, std::string *psGo )
		{
			if ( !*pszGo )
				return;
			const float w = Pen::W( pszName, {} ) + 13.0f;
			bool bHover;
			if ( g.Item( ( std::string( "go" ) + pszName + pszGo ).c_str(), x - w - 4.0f, y - 14.0f, w + 8.0f, 20.0f, &bHover ) && psGo )
				*psGo = pszGo;
			const ImU32 col = Col( bHover ? Role::TextPrimary : Role::TextBody );
			g.Text( x - w, y, pszName, { .c = col } );
			if ( g.bDraw )
				kit::ChevronRight( g.P( x - 3.0f, y - 4.3f ), g.A( col ), 3.5f, 7.0f );
		}
		struct RowOf
		{
			int nCause;
			std::string sName, sValue, sText;         // sValue without "ms"; "" = none
			float flAt = 0.0f, flBar = 0.0f;          // the bar: from where, how long; 0..1
			ImU32 col = 0;
			bool bQuiet = false, bMs = true;
			int  nOpen = -1;                          // it opens: 1 = is open, 0 = is not
			const char *pszGo = "", *pszGoLabel = "", *pszTip = "";
		};
		// One cause: name and size, its bar, then what happens there and the setting that changes it.
		constexpr float kRowH = 76.0f;
		bool Row( const Pen &g0, float x, float y, float w, const RowOf &r, std::string *psGo )   // true: clicked
		{
			if ( !g0.bDraw )
				return false;
			Pen g = g0;
			g.a = g0.Lit( Id( "rl", r.nCause ).c_str(), r.nCause );
			g.Point( x - 10.0f, y, w + 20.0f, kRowH, r.nCause, "", "" );
			if ( ImGui::IsMouseHoveringRect( g.P( x, y ), g.P( x + w, y + 50.0f ) ) )
				g.Point( x, y, w, 50.0f, r.nCause, r.sName + ( r.bMs ? ", " + r.sValue + " ms" : "" ), r.pszTip );
			bool bHover;
			const bool bClick = r.nOpen >= 0 && g.Item( Id( "ro", r.nCause ).c_str(), x - 10.0f, y, w + 20.0f, kRowH, &bHover );
			if ( s_nHot == r.nCause )
				g.Fill( x - 10.0f, y, w + 20.0f, kRowH, Col( Role::Field1 ), 8.0f );
			const float nw = g.Text( x, y + 24.0f, r.sName, { .s = 15.5f, .c = Col( Role::TextPrimary ) } );
			if ( r.nOpen >= 0 )
				kit::ChevronDown( g.P( x + nw + 13.0f, y + 19.0f ), g.A( Col( Role::TextBody ) ), g.Wide( Id( "ch", r.nCause ).c_str(), r.nOpen ? 0.0f : -90.0f ) );
			const float mw = r.bMs ? g.Text( x + w, y + 24.0f, "ms", { .al = 1.0f } ) + 4.0f : 0.0f;
			g.Text( x + w - mw, y + 24.0f, r.sValue, { .s = r.bMs ? 16.0f : 13.0f, .c = Col( r.bQuiet ? Role::TextBody : Role::TextPrimary ), .bBold = r.bMs, .bEven = true, .al = 1.0f } );
			g.Fill( x, y + 35.0f, w, 8.0f, Col( Role::Field1 ), 4.0f );
			g.Soft( x + r.flAt * w, y + 35.0f, std::max( r.flBar > 0.0f ? 3.0f : 0.0f, r.flBar * w ), 8.0f, r.col, 4.0f );
			const float lw = *r.pszGo ? Pen::W( r.pszGoLabel, {} ) + 25.0f : 0.0f;
			g.Cut( x, y + 62.0f, r.sText, w - lw, {} );
			Link( g, x + w, y + 62.0f, r.pszGo, r.pszGoLabel, psGo );
			return bClick;
		}
		constexpr float kSaveH = 59.0f, kSwitchW = 42.0f, kSwitchH = 24.0f, kSwitchInset = 3.0f, kSwitchKnob = 18.0f, kSwitchTrvl = 18.0f;
		void SaveRow( const Pen &g0, float x, float y, float w, const dp::Saving &v, int nCause )
		{
			if ( !g0.bDraw )
				return;
			Pen g = g0;
			g.a = g0.Lit( Id( "rl", nCause ).c_str(), nCause );
			g.Point( x - 10.0f, y, w + 20.0f, kSaveH, nCause, "", "" );
			if ( s_nHot == nCause )
				g.Fill( x - 10.0f, y, w + 20.0f, kSaveH, Col( Role::Field1 ), 8.0f );
			g.Text( x, y + 25.0f, v.pszLabel, { .s = 15.5f, .c = Col( Role::TextPrimary ) } );
			// the switch
			const float sx = x + w - kSwitchW, sy = y + 8.0f + ( 24.0f - kSwitchH ) * 0.5f;
			bool bHover;
			if ( g.Item( Id( "sw", nCause ).c_str(), sx, y + 4.0f, kSwitchW, 32.0f, &bHover ) )
				SetRow( v.pszRow, !v.bOn );
			const float t = g.Wide( Id( "sk", nCause ).c_str(), v.bOn ? 1.0f : 0.0f );
			g.Fill( sx, sy, kSwitchW, kSwitchH, kit::Mix( palette::White( bHover ? 0.26f : 0.19f ), Col( bHover ? Role::AccentHi : Role::AccentBase ), t ), kSwitchH * 0.5f );
			g.Fill( sx + kSwitchInset + kSwitchTrvl * t, sy + kSwitchInset, kSwitchKnob, kSwitchKnob, kit::Mix( Col( Role::TextKnobOff ), Col( Role::AccentKnob ), t ), kSwitchKnob * 0.5f );
			// what it saves
			using N = dp::Saving::Number;
			const float rx = sx - 12.0f;
			if ( v.eNumber == N::Saves || v.eNumber == N::Nothing )
			{
				const bool bSaves = v.eNumber == N::Saves;
				float q = g.Text( rx, y + 25.0f, "ms", { .al = 1.0f } ) + 4.0f;
				q += g.Text( rx - q, y + 25.0f, bSaves ? "~" + Tenths( g.Count( Id( "sn", nCause ).c_str(), v.nTenths ) ) : std::string( "0" ),
					{ .s = 16.0f, .c = Col( bSaves && v.bOn ? Role::TextPrimary : Role::TextBody ), .bBold = true, .bEven = true, .al = 1.0f } ) + 5.0f;
				if ( bSaves && ( !v.bOn || v.bAtLeast ) )
					g.Text( rx - q, y + 25.0f, v.bOn ? "at least" : v.bAtLeast ? "would save at least" : "would save", { .al = 1.0f } );
			}
			else
				g.Text( rx, y + 25.0f, v.eNumber == N::Unknown ? v.bOn ? "unknown" : "unknown until switched on" : "-", { .al = 1.0f } );
			g.Cut( x, y + 45.0f, v.szWhy, w, {} );
		}

		// ---- what is inside a cause ---------------------------------------------------------------
		// One bar per stage in the order they run, on one time scale that ends with the cause. Returns
		// the height. The scale and the bars glide, so a new number shifts them and nothing jumps.
		constexpr float kStepH = 46.0f;
		float Waterfall( const Pen &g0, const Now &d, dp::Id eCause, float y, float w, std::string *psGo )
		{
			dp::Step a[ dp::kSteps ];
			const size_t n = dp::Steps( d.b, d.s, eCause, a );
			if ( !n )
				return 0.0f;
			const float H = 24.0f + (float)n * kStepH + 10.0f;
			if ( !g0.bDraw )
				return H;
			Pen g = g0;
			g.a = kit::GlideFrom( ImGui::GetID( Id( "wf", (int)eCause ).c_str() ), 0.0f, 1.0f, tok::kDurSurface, Motion::Fade ) * g0.Lit( Id( "rl", (int)eCause ).c_str(), (int)eCause );
			g.Point( -10.0f, y, w + 20.0f, H, (int)eCause, "", "" );
			const ImU32 col = ColorOf( eCause );
			const float in = 18.0f, nw = w < 620.0f ? 168.0f : 224.0f, x0 = in + nw, x1 = w - 62.0f;
			g.Fill( 1.0f, y + 2.0f, 2.0f, H - 12.0f, Dim( col, 0.55f ), 1.0f );
			const float all = g.Wide( Id( "wa", (int)eCause ).c_str(), std::max( 0.05f, (float)( a[ n - 1 ].flAt + a[ n - 1 ].flMs ) ) ), k = ( x1 - x0 ) / all;
			// The scale: three to six steps of 1, 2 or 5.
			float st = std::pow( 10.0f, std::floor( std::log10( all / 3.0f ) ) );
			st *= all / st >= 15.0f ? 5.0f : all / st >= 6.0f ? 2.0f : 1.0f;
			for ( int i = 0; (float)i * st <= all * 1.0001f; i++ )
			{
				const float X = x0 + (float)i * st * k;
				g.Soft( X - 0.5f, y + 20.0f, 1.0f, H - 32.0f, palette::White( 0.09f ), 0.0f );
				if ( i == 0 || X < x1 - 12.0f )
					g.Text( X, y + 13.0f, Fmt( st < 0.1f ? "%.2f" : st < 1.0f ? "%.1f" : "%.0f", (float)i * st ) + ( i ? "" : " ms" ), { .s = 12.0f, .c = Col( Role::TextMeta ), .bEven = true, .al = i ? 0.5f : 0.0f } );
			}
			for ( size_t i = 0; i < n; i++ )
			{
				const dp::Step &t = a[ i ];
				const float Y = y + 24.0f + (float)i * kStepH;
				const std::string sId = Id( t.szLabel, (int)eCause );
				const float at = g.Wide( ( "a" + sId ).c_str(), (float)t.flAt ), ms = g.Wide( ( "m" + sId ).c_str(), (float)t.flMs );
				if ( i )
					Separator( g, in, Y, w - in );
				g.Cut( in, Y + 20.0f, t.szLabel, nw - 12.0f, { .s = 14.5f, .c = Col( Role::TextPrimary ) } );
				g.Soft( x0 + at * k, Y + 10.0f, std::max( 2.0f, ms * k ), 10.0f, col, 3.0f );
				const float mw = g.Text( w, Y + 20.0f, "ms", { .al = 1.0f } ) + 4.0f;
				g.Text( w - mw, Y + 20.0f, Tenths( g.Count( ( "n" + sId ).c_str(), t.nTenths ) ), { .s = 14.5f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true, .al = 1.0f } );
				const float lw = *t.pszGo ? Pen::W( t.pszGoLabel, {} ) + 25.0f : 0.0f;
				g.Cut( in, Y + 38.0f, t.szText, w - in - lw, { .c = Col( Role::TextMeta ) } );
				ImGui::PushID( (int)i );
				Link( g, w, Y + 38.0f, t.pszGo, t.pszGoLabel, psGo );
				ImGui::PopID();
			}
			return H;
		}

		// ---- the page Delay profiler --------------------------------------------------------------
		uint32_t s_uOpen = 1u << (uint32_t)dp::Id::Draw;   // the causes that are open
		bool Opens( const Now &d, dp::Id e ) { dp::Step a[ dp::kSteps ]; return dp::Steps( d.b, d.s, e, a ) > 0; }

		float Full( const Pen &g, const Now &d, float w, std::string *psGo )
		{
			int nClick = -1;
			float y = Head( g, d, w, true ) + 16.0f;
			y += Bar( g, d, y, w, Pick( 54.0f, 40.0f ), true, &nClick ) + 8.0f;
			y += Heading( g, 0.0f, y, w, "Breakdown" );
			const auto slots = SlotsOf( g, d, w );
			bool bFirst = true;
			for ( const Slot &t : slots )
			{
				if ( !t.pE || !t.bThere )
					continue;
				const dp::Entry &e = *t.pE;
				const bool bOpens = Opens( d, e.eId ), bOpen = bOpens && ( s_uOpen >> (uint32_t)e.eId & 1u );
				if ( !std::exchange( bFirst, false ) )
					Separator( g, 0.0f, y, w );
				const std::string sIn = bOpens ? Inside( d, e.eId ) : "";
				// Its bar stands below its part of the large one.
				if ( Row( g, 0.0f, y, w, { .nCause = t.nCause, .sName = e.pszLabel, .sValue = Tenths( g.Count( Id( "rn", t.nCause ).c_str(), e.nTenths ) ),
					.sText = e.eId == dp::Id::Draw && !sIn.empty() ? sIn : e.szText, .flAt = t.x / w, .flBar = t.W / w, .col = ColorOf( e.eId ), .nOpen = bOpens ? (int)bOpen : -1,
					.pszGo = e.pszGo, .pszGoLabel = e.pszGoLabel, .pszTip = e.pszTip }, psGo ) )
					nClick = t.nCause;
				y += kRowH;
				if ( bOpen )
					y += Waterfall( g, d, e.eId, y, w, psGo );
				else if ( g.bDraw )
					kit::SetGlide( ImGui::GetID( Id( "wf", t.nCause ).c_str() ), 0.0f );
			}
			if ( bFirst )
			{
				g.Text( 0.0f, y + 18.0f, d.Known() ? "Nothing worth a number." : "Nothing measured yet.", { .s = 13.5f } );
				y += 30.0f;
			}
			if ( nClick >= 0 && nClick < kSaving && Opens( d, dp::Id( nClick ) ) )
				s_uOpen ^= 1u << nClick;
			y += 10.0f;
			y += kit::Prose( g.P( 0.0f, y ), Px( w ), TypeRole::Brief, 19.0f, g.bDraw ? Col( Role::TextMeta ) : 0,
				"Measured from the finished picture of the game until Gamescope-Ritz hands it on. A picture that Frame generation makes shows a moment between two of the game's: "
				"its delay counts from that moment. Numbers with ~ are worked out." ) / Scale();
			return y + 4.0f;
		}

		// The last seconds: the causes on top of each other in their colours. The graph moves with the
		// time and not with the samples, a little behind them, so there always is a next one to go to.
		constexpr double kGraphSeconds = 20.0, kGraphBehind = 0.25;
		float History( const Pen &g, float w )
		{
			const float h = Pick( 96.0f, 72.0f ), x0 = 34.0f, W = w - x0;
			if ( !g.bDraw )
				return h + 24.0f;
			static dp::Menu::Point a[ dp::kHistory ];
			const size_t n = dp::InMenu().History( a );
			const double now = (double)get_time_in_nanos() * 1e-9 - kGraphBehind;
			float top = 1.0f;
			for ( size_t i = 0; i < n; i++ )
				if ( (double)a[ i ].ulAt * 1e-9 > now - kGraphSeconds - 1.0 )
				{
					float fl = 0.0f;
					for ( float x : a[ i ].aflMs )
						fl += x;
					top = std::max( top, fl );
				}
			const float raw = std::pow( 10.0f, std::floor( std::log10( top ) ) );
			top = raw * ( top <= raw * 1.9f ? 2.0f : top <= raw * 4.8f ? 5.0f : 10.0f );
			const float sc = g.Wide( "htop", top );
			for ( int i = 0; i <= 2; i++ )
			{
				const float Y = h - h * (float)i * 0.5f;
				g.Fill( x0, Y, W, 1.0f, Col( Role::Line ) );
				g.Text( x0 - 8.0f, i == 2 ? Y + 9.0f : Y + 4.5f, Fmt( top < 4.0f ? "%.1f" : "%.0f", top * (float)i * 0.5f ), { .s = 12.0f, .c = Col( Role::TextMeta ), .bEven = true, .al = 1.0f } );
			}
			g.Text( x0, h + 17.0f, Fmt( "%.0f seconds ago", kGraphSeconds ), { .s = 12.0f, .c = Col( Role::TextMeta ) } );
			g.Text( w, h + 17.0f, "now", { .s = 12.0f, .c = Col( Role::TextMeta ), .al = 1.0f } );
			if ( n < 2 )
				return h + 24.0f;

			// Heights at whole steps of the scale would jump: every corner keeps its fraction.
			const auto X = [ & ]( size_t i ) { return g.P( x0 + W * (float)( 1.0 + ( (double)a[ i ].ulAt * 1e-9 - now ) / kGraphSeconds ), 0.0f ).x; };
			ImDrawList *pDl = kit::Dl();
			pDl->PushClipRect( g.P( x0, 0.0f ), g.P( w, h ), true );
			std::vector<float> below( n, 0.0f ), above( n );
			std::vector<ImVec2> line;
			for ( size_t c = 0; c < std::size( dp::kCauses ); c++ )
			{
				bool bAny = false;
				for ( size_t i = 0; i < n; i++ )
				{
					bAny |= a[ i ].aflMs[ c ] >= 0.03f;
					above[ i ] = below[ i ] + a[ i ].aflMs[ c ];
				}
				if ( !bAny )
					continue;
				const ImU32 col = g.A( ColorOf( dp::kCauses[ c ] ) );
				const auto Y = [ & ]( float ms ) { return g.P( 0.0f, h - h * ms / sc ).y; };
				const ImVec2 uv = pDl->_Data->TexUvWhitePixel;
				for ( size_t from = 0, i = 1; i <= n; i++ )
				{
					// A stretch without pictures is a gap.
					if ( i < n && a[ i ].ulAt - a[ i - 1 ].ulAt < 1'500'000'000ull )
						continue;
					const int m = (int)( i - from );
					if ( m > 1 )
					{
						pDl->PrimReserve( ( m - 1 ) * 6, m * 2 );
						const unsigned int uBase = pDl->_VtxCurrentIdx;
						line.clear();
						for ( size_t j = from; j < i; j++ )
						{
							const float x = X( j );
							pDl->PrimWriteVtx( ImVec2( x, Y( above[ j ] ) ), uv, Dim( col, 0.72f ) );
							pDl->PrimWriteVtx( ImVec2( x, Y( below[ j ] ) ), uv, Dim( col, 0.72f ) );
							line.push_back( ImVec2( x, Y( above[ j ] ) ) );
						}
						for ( int j = 0; j + 1 < m; j++ )
							for ( unsigned int u : { 0u, 2u, 1u, 1u, 2u, 3u } )
								pDl->PrimWriteIdx( (ImDrawIdx)( uBase + (unsigned int)j * 2 + u ) );
						pDl->AddPolyline( line.data(), (int)line.size(), col, 0, Px( 1.5f ) );
					}
					from = i;
				}
				below = above;
			}
			pDl->PopClipRect();
			kit::NoteMoving();
			return h + 24.0f;
		}

		constexpr const char *kUltraNothing = "what it turns off is done in time for the refresh anyway";
		float Savings( const Pen &g, const Now &d, float w )
		{
			float y = 0.0f;
			const bool bUltra = config::UltraLowLatency();
			// Ultra low latency holds both on, so there is nothing to switch then.
			for ( int i = 0; !bUltra && i < 2; i++, y += kSaveH )
			{
				if ( i )
					Separator( g, 0.0f, y, w );
				SaveRow( g, 0.0f, y, w, d.b.aSavings[ i ], kSaving + i );
			}
			if ( !bUltra )
				Separator( g, 0.0f, y, w );
			dp::Saving u{ .pszLabel = "Ultra low latency", .pszRow = "display.ultra_low_latency", .bOn = bUltra };
			u.eNumber = s_flUltra < 0.0f ? dp::Saving::Number::NoData : s_flUltra < (float)delaysave::kShown ? dp::Saving::Number::Nothing : dp::Saving::Number::Saves;
			u.nTenths = dp::detail::Tenths( s_flUltra );
			snprintf( u.szWhy, sizeof( u.szWhy ), "%s", u.eNumber == dp::Saving::Number::Nothing ? kUltraNothing : "nothing is drawn over the game" );
			SaveRow( g, 0.0f, y, w, u, kSaving + 2 );
			return y + kSaveH;
		}

		// Not in the total, and why.
		float Outside( const Pen &g, const Now &d, float w, std::string *psGo )
		{
			const dp::Entry &desk = d.b[ dp::Id::Host ];
			const float top = std::max( { 0.1f, (float)d.b.flTotal, (float)desk.flMs, (float)d.s.flMenu } );
			float y = 0.0f;
			if ( d.s.bDesktop )
			{
				const bool b = desk.eKind == dp::Kind::Outside;
				Row( g, 0.0f, y, w, { .nCause = (int)dp::Id::Host, .sName = "Then your desktop", .sValue = b ? "~" + Tenths( g.Count( "hn", desk.nTenths ) ) : std::string( d.Known() ? "not reported" : "not known yet" ), .sText = desk.szText,
					.flBar = b ? (float)desk.flMs / top : 0.0f, .col = ColorOf( dp::Id::Host ), .bQuiet = true, .bMs = b, .pszGo = desk.pszGo, .pszGoLabel = desk.pszGoLabel, .pszTip = desk.pszTip }, psGo );
				y += kRowH;
				Separator( g, 0.0f, y, w );
			}
			const bool b = d.s.bMenu && d.s.flMenu >= 0;
			Row( g, 0.0f, y, w, { .nCause = kMenu, .sName = "This menu", .sValue = b ? "~" + Tenths( g.Count( "mn", dp::detail::Tenths( d.s.flMenu ) ) ) : std::string( "not known yet" ), .sText = "only while it is open",
				.flBar = b ? (float)d.s.flMenu / top : 0.0f, .col = ColorOf( dp::Id::Host ), .bQuiet = true, .bMs = b, .pszTip = "Drawing the menu, the blurred game behind it and the pictures in it. It is gone as soon as you close it, so it is in no other number." }, psGo );
			return y + kRowH;
		}

		// The short form for Display > General: the total, the bar, what drawing is made of, and apart from it the desktop.
		float Short( const Pen &g, const Now &d, float w, std::string *psGo )
		{
			float y = Head( g, d, w, false );
			int nClick = -1;
			if ( w >= 560.0f )
			{
				const Pen::Style t{ .s = 13.5f, .c = Col( Role::TextPrimary ), .bBold = true };
				const float bw = Pen::W( "Breakdown", t ) + 24.0f;
				bool bHover;
				if ( g.Item( "breakdown", w - bw, y - 30.0f, bw, 30.0f, &bHover ) && psGo )
					*psGo = "diagnostics.delay_profiler";
				g.Fill( w - bw, y - 30.0f, bw, 30.0f, Col( bHover ? Role::Field3 : Role::Field2 ), 8.0f );
				g.Text( w - bw + 12.0f, y - 10.5f, "Breakdown", t );
			}
			y += 16.0f;
			y += Bar( g, d, y, w, Pick( 38.0f, 32.0f ), false, &nClick ) + 4.0f;
			if ( nClick >= 0 && psGo )
			{
				s_uOpen |= 1u << nClick;
				*psGo = "diagnostics.delay_profiler";
			}

			const auto Line = [ & ]( dp::Id e, const std::string &sWhat, const std::string &sMs, const std::string &sThen, const char *pszTip )
			{
				y += 10.0f;
				Pen q = g;
				q.a = g.Lit( Id( "ll", (int)e ).c_str(), (int)e );
				q.Fill( 0.0f, y + 4.5f, 9.0f, 9.0f, ColorOf( e ), 2.0f );
				const Pen::Style t{ .s = 13.5f }, n{ .s = 13.5f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true };
				float x = 18.0f;
				x += q.Text( x, y + 14.5f, sWhat, t );
				if ( !sMs.empty() )
					x += q.Text( x, y + 14.5f, sMs, n );
				q.Cut( x, y + 14.5f, sThen, w - x, { .s = 13.5f, .bEven = true } );
				q.Point( 0.0f, y, w, 18.0f, (int)e, sWhat + sMs, pszTip );
				y += 18.0f;
			};
			const dp::Entry &draw = d.b[ dp::Id::Draw ], &desk = d.b[ dp::Id::Host ];
			if ( d.Known() )
			{
				const std::string sIn = Inside( d, dp::Id::Draw, 4 );
				Line( dp::Id::Draw, "Drawing ", Tenths( g.Count( "dn", draw.nTenths ) ) + " ms", !d.s.bComposited ? ", nothing is drawn over the game" : sIn.empty() ? "" : ": " + sIn, draw.pszTip );
			}
			if ( d.Known() && desk.eKind == dp::Kind::Outside )
				Line( dp::Id::Host, "Then your desktop, ", "~" + Tenths( g.Count( "host", desk.nTenths ) ) + " ms", ", also without Gamescope-Ritz", desk.pszTip );
			else if ( d.b.bHostMissing )
				Line( dp::Id::Host, "Then your desktop", "", ", which does not report its time", desk.pszTip );
			return y;
		}

		// ---- Frame generation: more delay, graphics card, on your screen ---------------------------
		float FgCost( const Pen &g, float w )
		{
			const bool bOn = config::LiveSettings().framegen.enabled;
			const FrameGenView v = FrameGenNow();
			const FrameGenAdded h = FrameGenAdds( config::LiveSettings().framegen.priority == "smoothness" );
			if ( v.bGliding )
				kit::NoteMoving();
			struct Cell { std::string sValue, sUnit, sName, sTag, sTip; };
			const Cell a[] = {
				{ !bOn || v.bIdle ? "0" : Fmt( h.bMeasured ? "%.1f" : "~%.1f", h.flMs ), "ms", "more delay", !bOn || v.bIdle ? "" : !h.bMeasured ? "worked out" : h.bAsPlayed ? "last play" : "",
				  "A frame in between can only be made once the next real frame is there. What the Delay profiler counts for it: holding back and making." },
				{ !bOn || v.bIdle ? "0" : Fmt( v.bCostMeasured ? "%.2f" : "~%.2f", v.flCost ), "ms", "graphics card", !bOn || v.bIdle ? "" : !v.bCostMeasured ? "example" : v.bLive ? "" : "last play",
				  std::string( "How long it works on the new frames, for every frame of the game." ) + ( v.bCostMeasured ? " Measured on your graphics card." : " Not measured here yet: from a Radeon RX 7900 XTX at 1080p." ) },
				{ Fmt( "%.0f", v.flOut ), "fps", "on your screen", v.bMeasured ? "" : "example", v.bLive ? "Counted: the game's own frames and the made ones." : v.bMeasured ? "Worked out from the game's own rate and these settings." : "No game rate is known, so this is an example." },
			};
			const float cw = w / 3.0f;
			for ( int i = 0; i < 3; i++ )
			{
				const float x = cw * (float)i + ( i ? 16.0f : 0.0f );
				if ( i )
					g.Fill( cw * (float)i, 0.0f, 1.0f, 46.0f, Col( Role::Line ) );
				const float nw = g.Text( x, 21.5f, a[ i ].sValue, { .s = 22.0f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true, .k = -0.02f } );
				g.Text( x + nw + 4.0f, 21.5f, a[ i ].sUnit, { .s = 14.0f } );
				const float tw = g.Text( x, 42.5f, a[ i ].sName, {} );
				// Where there is no room for it, "~" and the pointer's card say it.
				if ( const Pen::Style t{ .s = 12.0f, .c = Col( Role::TextMeta ) }; !a[ i ].sTag.empty() && x + tw + 8.0f + Pen::W( a[ i ].sTag, t ) < cw * (float)( i + 1 ) - 6.0f )
					g.Text( x + tw + 8.0f, 42.5f, a[ i ].sTag, t );
				g.Point( cw * (float)i, 0.0f, cw, 46.0f, -1, std::string( 1, (char)std::toupper( a[ i ].sName[ 0 ] ) ) + a[ i ].sName.substr( 1 ), a[ i ].sTip.c_str() );
			}
			return 56.0f;
		}
	}

	static int s_nPageFrame = -9;   // the frame the profiler's page was last drawn in
	float DelayCard( ui::CardPicture eWhat, ImVec2 vPos, float flWidth, bool bDraw, std::string *psGo )
	{
		if ( bDraw && eWhat == ui::CardPicture::DelayProfiler )
			s_nPageFrame = ImGui::GetFrameCount();
		if ( const int n = ImGui::GetFrameCount(); bDraw && n != s_nHotFrame )
		{
			// What the pointer was on in the last frame is lit in this one.
			s_nHot = n - s_nHotFrame == 1 ? s_nHotNext : -1;
			s_nHotNext = -1;
			s_nHotFrame = n;
		}
		// The number stands lower under the card's name than a row would.
		const float flTop = eWhat == ui::CardPicture::DelayShort ? Pick( 11.0f, 8.0f ) : eWhat == ui::CardPicture::DelayProfiler ? Pick( 14.0f, 10.0f ) : eWhat == ui::CardPicture::DelayHistory ? 8.0f : 0.0f;
		const Pen g{ ImVec2( vPos.x, vPos.y + Px( flTop ) ), bDraw };
		const float w = flWidth / Scale();
		ImGui::PushID( "delay" );
		ImGui::PushID( (int)eWhat );
		const float h = eWhat == ui::CardPicture::DelayShort ? Short( g, Read(), w, psGo )
			: eWhat == ui::CardPicture::DelayProfiler ? Full( g, Read( true ), w, psGo )
			: eWhat == ui::CardPicture::DelayHistory ? History( g, w )
			: eWhat == ui::CardPicture::DelaySavings ? Savings( g, Read(), w )
			: eWhat == ui::CardPicture::DelayOutside ? Outside( g, Read(), w, psGo )
			: eWhat == ui::CardPicture::FrameGenCost ? FgCost( g, w ) : 0.0f;
		ImGui::PopID();
		ImGui::PopID();
		return std::ceil( Px( flTop + h ) );
	}

	float DelayHeader( const ImRect &rc, bool bWord, bool bDraw )
	{
		// Calm, but the same number as the profiler's page while that is open beside it.
		const Now &d = Read( ImGui::GetFrameCount() - s_nPageFrame <= 1 );
		const Pen g{ ImVec2( rc.Min.x, rc.GetCenter().y ), bDraw };
		const float s = Pick( 14.5f, 13.5f );
		ImGui::PushID( "delayheader" );
		float x = bWord ? g.Text( 0.0f, s * 0.35f, "Added delay", { .s = s } ) + 8.0f : 0.0f;
		const Pen::Style t{ .s = s, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true };
		x += Number( g, x, s * 0.35f, d, t );
		x += g.Text( x, s * 0.35f, " ms", t ) + 10.0f;
		const auto parts = SlotsOf( g, d, 44.0f, 1.5f, false );
		std::string sTip;
		if ( parts.empty() )
			g.Fill( x, -3.0f, 44.0f, 6.0f, Col( Role::Field2 ), 3.0f );
		for ( const Slot &p : parts )
		{
			if ( bDraw && p.W > 0.0f )
			{
				Pen q = g;
				q.a = std::min( 1.0f, p.W / 2.0f );
				q.Part( q.R( x + p.x, -3.0f, p.W, 6.0f ), std::max( 0.01f, 3.0f - p.x ), std::max( 0.01f, 3.0f - ( 44.0f - p.x - p.W ) ), ColorOf( p.pE->eId ), false );
			}
			if ( p.bThere )
				sTip += std::string( p.pE->pszLabel ) + " " + Tenths( p.pE->nTenths ) + ", ";
		}
		x += 44.0f;
		if ( !sTip.empty() )
		{
			sTip.resize( sTip.size() - 2 );
			sTip += *d.Note() ? ". It is " + std::string( d.Note() ) + "." : ". Measured, without this menu.";
			g.Point( -8.0f, -16.0f, x + 16.0f, 32.0f, -1, "Added by Gamescope-Ritz while you play", sTip.c_str() );
		}
		ImGui::PopID();
		return Px( x );
	}

	float DelaySavingLine( const std::string &sRow, ImVec2 vPos, float flWidth, bool bDraw )
	{
		std::string b, t;
		bool bGood = false;
		if ( sRow == "display.ultra_low_latency" )
		{
			Read();
			const bool bOn = config::UltraLowLatency();
			if ( s_flUltra < 0.0f )
				t = bOn ? "How much it saves is known once it has been off." : "How much it saves is known as soon as the game shows new pictures.";
			else if ( s_flUltra < (float)delaysave::kShown )
			{
				b = "0 ms";
				t = std::string( bOn ? "saved right now: " : "to gain right now: " ) + kUltraNothing;
			}
			else
			{
				b = "~" + Tenths( dp::detail::Tenths( s_flUltra ) ) + " ms";
				t = bOn ? "less delay than without it" : "less delay if you turn it on";
				bGood = bOn;
			}
		}
		for ( const dp::Saving &x : Read().b.aSavings )
		{
			if ( sRow != x.pszRow || config::UltraLowLatency() )
				continue;
			using N = dp::Saving::Number;
			bGood = x.eNumber == N::Saves && x.bOn;
			switch ( x.eNumber )
			{
				case N::Saves:   b = ( x.bAtLeast ? "at least ~" : "~" ) + Tenths( x.nTenths ) + " ms"; t = x.bOn ? "less delay right now" : "less delay if you turn it on"; break;
				case N::Nothing: b = "0 ms"; t = std::string( x.bOn ? "saved right now: " : "to gain right now: " ) + x.szWhy; break;
				case N::Unknown: b = "Unknown"; t = x.bOn ? "how much it saves, until you play with it" : "how much it saves, until it is switched on"; break;
				default:         t = x.szWhy; break;
			}
		}
		if ( t.empty() )
			return 0.0f;
		const Pen g{ vPos, bDraw };
		const Pen::Style num{ .s = 19.0f, .c = Col( bGood ? Role::AccentBase : Role::TextPrimary ), .bBold = true, .bEven = true }, word{ .s = 14.0f };
		const float w = flWidth / Scale(), nw = b.empty() ? 0.0f : g.Text( 0.0f, 19.0f, b, num ) + 10.0f;
		// Its words go on lines of their own where they do not fit beside the number.
		if ( nw + Pen::W( t, word ) > w )
		{
			const float y = nw > 0.0f ? 26.0f : 4.0f;
			const float h = kit::Prose( g.P( 0.0f, y ), Px( w ), TypeRole::Brief, 19.0f, bDraw ? Col( Role::TextBody ) : 0, t.c_str() );
			return Px( y + 12.0f ) + h;
		}
		g.Text( nw, 19.0f, t, word );
		return Px( 24.0f + 12.0f );
	}

	namespace panetime
	{
		FrameGenAdded FrameGenAdds( bool bSmoothness )
		{
			const Now &d = Read();
			const bool bNow = config::LiveSettings().framegen.priority == "smoothness";
			const dp::Entry &e = d.b[ dp::Id::FrameGen ];
			if ( d.Known() && e.eKind == dp::Kind::Added && d.s.flHold >= 0 )
			{
				const float fl = (float)e.flMs + ( bNow == bSmoothness ? 0.0f : SteadyHoldMs( bSmoothness ) - SteadyHoldMs( bNow ) );
				return { std::max( 0.0f, fl ), bNow == bSmoothness && !d.Rough(), d.s.bPausedByMenu || !d.s.bMenu };
			}
			// Not at work: with it the whole delay is as long as the pacing runs behind the game, and what
			// there is without it goes into that.
			const float flBase = d.Known() ? (float)( std::max( 0.0, d.b[ dp::Id::Wait ].flMs ) + std::max( 0.0, d.b[ dp::Id::Draw ].flMs ) + std::max( 0.0, d.b[ dp::Id::HeadStart ].flMs ) ) : 0.0f;
			return { std::max( 0.0f, SteadyHoldMs( bSmoothness ) - flBase ), false, false };
		}
	}

	void Pictures_PlayEnded()
	{
		s_AtPlay = s_Last = DelaySettings::Now();
		s_ulSeq = 0;
		s_bNewMenu = true;
		dp::InMenu().FrameGenAsPlayed( true );
	}
}
