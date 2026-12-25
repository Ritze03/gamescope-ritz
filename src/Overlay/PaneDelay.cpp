// The added delay as the menu shows it (DelayView.h), and its picture for the right column.
// Solid = measured, outlined = worked out or not there; a "~" stands before every number that is
// not measured. Only what Gamescope-Ritz adds is in the total; the desktop stands beside it.
#include "DelayView.h"

#include "Config/ConfigManager.h"
#include "DelayLive.h"
#include "DelayProfile.h"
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
		// The settings the delay depends on. The values freeze when the menu opens, so what was
		// changed since then is not in them yet.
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
				const config::Settings &s = config::LiveSettings();
				const auto &r = s.reshade;
				return { s.gamescope, s.framegen, s.motion_blur,
					{ r.saturation.enabled, r.vibrancy.enabled, r.color_boost.enabled, r.sharpener.enabled,
					  r.pre_sharpen.enabled, r.bloom.enabled, r.adaptive_brightness.enabled, r.adaptive_gamma.enabled,
					  r.adaptive_brightness_v2.enabled, r.shadow_lift.enabled },
					s.fps_display.enabled, s.crosshair.enabled, s.zoom.enabled, s.fps_display.style };
			}

			// One bit per dp::Id, plus kAny for a change that belongs to none of the modules.
			static constexpr uint32_t kAny = 1u << 31;
			static constexpr uint32_t Bit( dp::Id e ) { return 1u << (uint32_t)e; }
			uint32_t DiffersFrom( const DelaySettings &o ) const
			{
				uint32_t u = 0;
				if ( gs.filter != o.gs.filter )
					u |= Bit( dp::Id::Upscale );
				if ( gs.vrr_enabled != o.gs.vrr_enabled || gs.tearing_enabled != o.gs.tearing_enabled || gs.auto_vsync != o.gs.auto_vsync
					|| gs.fps_limit != o.gs.fps_limit || gs.scaler != o.gs.scaler
					|| gs.hdr_enabled != o.gs.hdr_enabled
					|| gs.nested_width != o.gs.nested_width || gs.nested_height != o.gs.nested_height || gs.nested_refresh_hz != o.gs.nested_refresh_hz )
					u |= kAny;
				if ( fg.enabled != o.fg.enabled || ( fg.enabled && ( fg.mode != o.fg.mode || fg.multiplier != o.fg.multiplier
					|| fg.target_fps != o.fg.target_fps || fg.priority != o.fg.priority || fg.quality != o.fg.quality
					|| fg.motion_version != o.fg.motion_version || fg.v3_hybrid_variant != o.fg.v3_hybrid_variant ) ) )
					u |= Bit( dp::Id::FrameGen ) | Bit( dp::Id::MotionSearch );
				if ( blur.enabled != o.blur.enabled || ( blur.enabled && ( blur.samples != o.blur.samples || blur.amount != o.blur.amount
					|| blur.relative != o.blur.relative ) ) )
					u |= Bit( dp::Id::MotionBlur );
				if ( aEffects != o.aEffects )
					u |= Bit( dp::Id::Effects );
				if ( bHud != o.bHud || bCrosshair != o.bCrosshair || ( bHud && sHudStyle != o.sHudStyle ) )
					u |= Bit( dp::Id::Hud );
				if ( bZoom != o.bZoom )
					u |= Bit( dp::Id::Zoom );
				return u;
			}
		};
		DelaySettings s_AtPlay;
		bool s_bAtPlay = false;
		uint64_t s_ulSeq = 0;   // the settings s_u was compared with
		uint32_t s_u = 0;

		// Compared again only when a setting was written, not per frame.
		uint32_t ChangedSince()
		{
			if ( !s_bAtPlay )
				return 0;
			if ( const uint64_t ul = config::LiveSettingsSeq(); ul != s_ulSeq )
			{
				s_u = DelaySettings::Now().DiffersFrom( s_AtPlay );
				s_ulSeq = config::LiveSettingsSeq();
			}
			return s_u;
		}


		// ---- what is known right now -------------------------------------------------------------
		struct OnTop   // on top of the total: Frame generation, Motion blur
		{
			dp::Id      eId;
			float       flMs = -1.0f;      // for the bar; < 0: not known yet
			std::string sValue;            // "~13.9", "" = not known
			const char *pszTag = "";       // live, last play, estimated
			const dp::Entry *pEntry = nullptr;
		};
		struct Now
		{
			dp::Breakdown b;
			dp::Snapshot  s;
			bool bChanged = false;         // something else than the two switches was changed since play
			bool Known() const { return b.flTotal >= 0; }
			bool Rough() const { return b.bWorkedOut || bChanged; }
			const char *Approx() const { return Rough() ? "~" : ""; }
			std::vector<const dp::Entry *> Parts() const
			{
				std::vector<const dp::Entry *> v;
				for ( dp::Id e : dp::kCauses )
					if ( b[ e ].nTenths > 0 )
						v.push_back( &b[ e ] );
				return v;
			}
			std::vector<const dp::Saving *> Saved() const
			{
				std::vector<const dp::Saving *> v;
				for ( const dp::Saving &x : b.aSavings )
					if ( x.bOn && x.nTenths > 0 )
						v.push_back( &x );
				return v;
			}
			std::vector<OnTop> Motions() const
			{
				std::vector<OnTop> v;
				const config::Settings &c = config::LiveSettings();
				if ( c.framegen.enabled )
				{
					const dp::LiveHold::Out h = dp::HoldNow();
					OnTop m{ .eId = dp::Id::FrameGen, .pEntry = &b[ dp::Id::FrameGen ] };
					if ( h.eState != dp::LiveHold::State::Off )
						m = { dp::Id::FrameGen, (float)h.flMs, Fmt( "~%.1f", h.flShown ), h.eState == dp::LiveHold::State::Live ? "live" : "last play", m.pEntry };
					else if ( FrameGenNow().bIdle )
						m = { dp::Id::FrameGen, 0.0f, "0", "paused", m.pEntry };
					v.push_back( m );
				}
				if ( c.motion_blur.enabled )
				{
					const dp::Entry &e = b[ dp::Id::MotionBlur ];
					v.push_back( e.eKind == dp::Kind::Estimate ? OnTop{ e.eId, (float)e.flMs, Fmt( "~%d.%d", e.nTenths / 10, e.nTenths % 10 ), "estimated", &e } : OnTop{ .eId = e.eId, .pEntry = &e } );
				}
				std::stable_sort( v.begin(), v.end(), []( const OnTop &x, const OnTop &y ) { return x.flMs > y.flMs; } );
				return v;
			}
		};
		// Once per frame for all who ask.
		const Now &Read()
		{
			static Now s;
			static int s_nFrame = -1;
			if ( const int n = ImGui::GetFrameCount(); n != s_nFrame )
			{
				s_nFrame = n;
				s.s = dp::Global().Read();
				s.b = dp::Explain( s.s, dp::Switches{ vblank_measured_lead, cv_ritz_low_latency_output } );
				s.bChanged = s.Known() && ChangedSince() != 0;
			}
			return s;
		}
		std::string Tenths( int n ) { return Fmt( "%d.%d", n / 10, n % 10 ); }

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
		constexpr int kSaving = 100;   // the causes of the highlight: a dp::Id, or this + the saving's number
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
				{
					const ImVec2 v = P( x - w * t.al, y );
					kit::Text( kit::Dl(), ImVec2( std::round( v.x ), std::round( v.y - fs * 1005.0f / 1300.0f ) ), Spec( t ), fs, A( t.c ? t.c : Col( Role::TextBody ) ), s.c_str() );
				}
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
			void Dashed( float x, float y, float w, float h, ImU32 c, float r ) const
			{
				// Along the rounded outline, 5 on and 3.5 off.
				if ( !bDraw )
					return;
				const ImRect rc = kit::Inset( R( x, y, w, h ), Px( 0.75f ), Px( 0.75f ) );
				ImDrawList *pDl = kit::Dl();
				pDl->PathRect( rc.Min, rc.Max, Px( r ) );
				const std::vector<ImVec2> v( pDl->_Path.Data, pDl->_Path.Data + pDl->_Path.Size );
				pDl->PathClear();
				const float on = Px( 5.0f ), all = Px( 8.5f );
				float at = 0.0f;
				for ( size_t i = 0; i < v.size(); i++ )
				{
					const ImVec2 q0 = v[ i ], q1 = v[ ( i + 1 ) % v.size() ];
					const float len = std::hypot( q1.x - q0.x, q1.y - q0.y );
					for ( float t = 0.0f; t < len; )
					{
						const float ph = std::fmod( at + t, all ), d = std::min( len - t, ( ph < on ? on : all ) - ph + 0.01f );
						if ( ph < on )
							pDl->AddLine( ImVec2( q0.x + ( q1.x - q0.x ) * t / len, q0.y + ( q1.y - q0.y ) * t / len ),
							              ImVec2( q0.x + ( q1.x - q0.x ) * ( t + d ) / len, q0.y + ( q1.y - q0.y ) * ( t + d ) / len ), A( c ), Px( 1.5f ) );
						t += d;
					}
					at += len;
				}
			}
			// An area to click or to point at.
			bool Item( const char *pszId, float x, float y, float w, float h, bool *pbHover ) const
			{
				*pbHover = false;
				if ( !bDraw )
					return false;
				const ImRect rc = R( x, y, w, h );
				const ImGuiID id = ImGui::GetID( pszId );
				if ( !ImGui::ItemAdd( rc, id, nullptr, ImGuiItemFlags_AllowOverlap ) )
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
		float Head( const Pen &g, const Now &d, float w, bool bFull )
		{
			const float big = bFull ? Pick( 72.0f, 52.0f ) : Pick( 52.0f, 40.0f ), H = big * 0.92f, base = H - big * 0.315f;
			const bool sm = w < ( bFull ? 620.0f : 560.0f );
			const ImU32 main = Col( Role::TextPrimary );
			float x = g.Text( 0.0f, base, d.Known() ? d.Approx() + Tenths( g.Count( "tot", d.b.nTotal ) ) : "-", { .s = big, .c = main, .bBold = true, .bEven = true, .k = -0.04f } );
			x += g.Text( x + big * 0.1f, base, "ms", { .s = big * 0.4f } ) + big * 0.1f + ( sm ? 14.0f : 22.0f );
			const float s = Pick( 14.5f, 13.0f ), l = Pick( 21.0f, 18.0f ), y = H - 2.0f - l * 0.24f;
			g.Text( x, y - l, sm ? "added by Gamescope-Ritz" : "added by Gamescope-Ritz while you play", { .s = s, .c = main, .bBold = true } );
			const bool bButton = !bFull && !sm;
			g.Cut( x, y, !d.Known() ? std::string( "play a moment, then open this menu again" )
				: d.bChanged ? std::string( "from before your change, measured again when you play" )
				: d.b.bWorkedOut ? std::string( "worked out for your change, measured when you play" )
				: bFull ? std::string( "measured in the last second of play" )
				: d.b.nSaved > 0 ? "about " + Tenths( d.b.nWithout ) + " ms without low latency" : std::string( "the low-latency switches save nothing here" ),
				w - x - ( bButton ? 110.0f : 0.0f ), { .s = s } );
			return H;
		}

		// Solid = the delay now, outlined = what the two switches save, together = the delay without them.
		float Bar( const Pen &g0, const Now &d, float y, float w, float h, bool bScale )
		{
			const auto parts = d.Parts();
			const auto saved = d.Saved();
			const int n = (int)( parts.size() + saved.size() );
			const float full = (float)std::max( 1, d.b.nWithout );
			if ( n == 0 )
				g0.Outline( 0.0f, y, w, h, Col( Role::Line ), 10.0f );
			float x = 0.0f;
			for ( int i = 0; g0.bDraw && i < n; i++ )
			{
				const bool gone = i >= (int)parts.size();
				const dp::Entry *pE = gone ? nullptr : parts[ i ];
				const dp::Saving *pS = gone ? saved[ i - parts.size() ] : nullptr;
				const int nT = gone ? pS->nTenths : pE->nTenths, nCause = gone ? kSaving + (int)( pS - d.b.aSavings ) : (int)pE->eId;
				const float W = g0.Wide( Id( "bw", nCause ).c_str(), ( w - 3.0f * (float)( n - 1 ) ) * (float)nT / full );
				Pen g = g0;
				g.a = g0.Lit( Id( "bl", nCause ).c_str(), nCause );
				const float rl = i == 0 ? 10.0f : 5.0f, rr = i == n - 1 ? 10.0f : 5.0f;
				g.Part( g.R( x, y, std::max( 1.0f, W ), h ), rl, rr, gone ? Col( Role::DelaySaved ) : ColorOf( pE->eId ), gone );
				const ImU32 ink = gone ? Col( Role::TextBody ) : Col( Role::Ink );
				const Pen::Style num{ .s = 15.0f, .c = ink, .bBold = true, .bEven = true }, word{ .s = 14.0f, .c = ink };
				const std::string t = ( gone ? "~" : "" ) + Tenths( g.Count( Id( "bn", nCause ).c_str(), nT ) );
				const char *pszWord = gone ? "saved" : pE->pszShort;
				const float a = Pen::W( t, num ), in = W - 20.0f, base = y + h * 0.5f + 5.3f;
				if ( a >= in && a < in + 14.0f )
					g.Text( x + W * 0.5f, base, t, { .s = 15.0f, .c = ink, .bBold = true, .bEven = true, .al = 0.5f } );
				else if ( a < in )
				{
					g.Text( x + 12.0f, base, t, num );
					if ( a + 9.0f + Pen::W( pszWord, word ) < in )
						g.Text( x + 12.0f + a + 7.0f, base - 0.3f, pszWord, word );
				}
				g.Point( x, y, W, h, nCause, ( gone ? std::string( "Saved by " ) + pS->pszLabel : std::string( pE->pszLabel ) ) + ", " + ( gone || d.Rough() ? "~" : "" ) + Tenths( nT ) + " ms",
					gone ? "The delay you would have without this switch." : pE->pszTip );
				x += W + 3.0f;
			}
			if ( !bScale )
				return h;
			if ( saved.empty() || !d.Known() )
				return h;
			g0.Text( 0.0f, y + h + 19.0f, std::string( "now " ) + d.Approx() + Tenths( d.b.nTotal ) + " ms", { .bEven = true } );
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
			std::string sName, sTag, sValue, sText;   // sValue without "ms"; "" = none
			float flBar = 0.0f;                       // 0..1
			ImU32 col = 0;
			bool bOutline = false, bQuiet = false, bMs = true;
			const char *pszGo = "", *pszGoLabel = "", *pszTip = "";
		};
		// One cause: name and size, its bar, then what happens there and the setting that changes it.
		constexpr float kRowH = 76.0f;
		void Row( const Pen &g0, float x, float y, float w, const RowOf &r, std::string *psGo )
		{
			if ( !g0.bDraw )
				return;
			Pen g = g0;
			g.a = g0.Lit( Id( "rl", r.nCause ).c_str(), r.nCause );
			g.Point( x - 10.0f, y, w + 20.0f, kRowH, r.nCause, "", "" );
			if ( ImGui::IsMouseHoveringRect( g.P( x, y ), g.P( x + w, y + 50.0f ) ) )
				g.Point( x, y, w, 50.0f, r.nCause, r.sName + ( r.bMs ? ", " + r.sValue + " ms" : "" ), r.pszTip );
			if ( s_nHot == r.nCause )
				g.Fill( x - 10.0f, y, w + 20.0f, kRowH, Col( Role::Field1 ), 8.0f );
			const float nw = g.Text( x, y + 24.0f, r.sName, { .s = 15.5f, .c = Col( Role::TextPrimary ) } );
			if ( !r.sTag.empty() )
				g.Text( x + nw + 8.0f, y + 24.0f, r.sTag, { .s = 12.0f, .c = Col( Role::TextMeta ) } );
			const float mw = r.bMs ? g.Text( x + w, y + 24.0f, "ms", { .al = 1.0f } ) + 4.0f : 0.0f;
			g.Text( x + w - mw, y + 24.0f, r.sValue, { .s = r.bMs ? 16.0f : 13.0f, .c = Col( r.bQuiet ? Role::TextBody : Role::TextPrimary ), .bBold = r.bMs, .bEven = true, .al = 1.0f } );
			const float bw = g.Wide( Id( "rw", r.nCause ).c_str(), std::max( r.flBar > 0.0f ? 0.006f : 0.0f, r.flBar ) * w );
			if ( r.bOutline )
				g.Outline( x, y + 35.0f, bw, 8.0f, r.col, 4.0f );
			else
				g.Fill( x, y + 35.0f, bw, 8.0f, r.col, 4.0f );
			const float lw = *r.pszGo ? Pen::W( r.pszGoLabel, {} ) + 25.0f : 0.0f;
			g.Cut( x, y + 62.0f, r.sText, w - lw, {} );
			Link( g, x + w, y + 62.0f, r.pszGo, r.pszGoLabel, psGo );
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

		float Full( const Pen &g, const Now &d, float w, std::string *psGo )
		{
			static bool s_bDetails = false;
			const bool sm = w < 620.0f;
			float y = Head( g, d, w, true ) + 16.0f;
			y += Bar( g, d, y, w, Pick( 54.0f, 40.0f ), true ) + 8.0f;
			const float cw = sm ? w : ( w - 44.0f ) * 0.5f, x2 = sm ? 0.0f : cw + 44.0f;

			auto parts = d.Parts();
			std::stable_sort( parts.begin(), parts.end(), []( const dp::Entry *a, const dp::Entry *b ) { return a->nTenths > b->nTenths; } );
			const auto motions = d.Motions();
			const dp::Entry &desk = d.b[ dp::Id::Host ];
			float top = 0.1f;
			for ( const dp::Entry *e : parts )
				top = std::max( top, (float)e->nTenths * 0.1f );
			for ( const OnTop &m : motions )
				top = std::max( top, m.flMs );

			// ---- the causes, and apart from them the desktop
			float a = y;
			a += Heading( g, 0.0f, a, cw, "Breakdown" );
			if ( parts.empty() )
			{
				g.Text( 0.0f, a + 18.0f, d.Known() ? "Nothing worth a number." : "Nothing measured yet.", { .s = 13.5f } );
				a += 30.0f;
			}
			for ( size_t i = 0; i < parts.size(); i++, a += kRowH )
			{
				const dp::Entry &e = *parts[ i ];
				if ( i )
					Separator( g, 0.0f, a, cw );
				Row( g, 0.0f, a, cw, { .nCause = (int)e.eId, .sName = e.pszLabel, .sValue = d.Approx() + Tenths( g.Count( Id( "rn", (int)e.eId ).c_str(), e.nTenths ) ), .sText = e.szText,
					.flBar = (float)e.nTenths * 0.1f / top, .col = ColorOf( e.eId ), .pszGo = e.pszGo, .pszGoLabel = e.pszGoLabel, .pszTip = e.pszTip }, psGo );
			}
			if ( d.Known() && ( desk.eKind == dp::Kind::Outside || d.b.bHostMissing ) )
			{
				a += Heading( g, 0.0f, a, cw, "Outside Gamescope-Ritz" );
				const bool b = desk.eKind == dp::Kind::Outside;
				Row( g, 0.0f, a, cw, { .nCause = (int)dp::Id::Host, .sName = "Then your desktop", .sValue = b ? "~" + Tenths( desk.nTenths ) : std::string( "not reported" ), .sText = desk.szText,
					.flBar = b ? std::min( 1.0f, (float)desk.nTenths * 0.1f / top ) : 0.0f, .col = ColorOf( dp::Id::Host ), .bQuiet = true, .bMs = b, .pszGo = desk.pszGo, .pszGoLabel = desk.pszGoLabel, .pszTip = desk.pszTip }, psGo );
				a += kRowH;
			}

			// ---- the switches, and what comes on top
			float b = sm ? a : y;
			b += Heading( g, x2, b, cw, "Savings", !d.Known() ? "" : d.b.nSaved > 0 ? "~" + Tenths( g.Count( "sum", d.b.nSaved ) ) + " ms" : "nothing" );
			for ( int i = 0; i < 2; i++, b += kSaveH )
			{
				if ( i )
					Separator( g, x2, b, cw );
				SaveRow( g, x2, b, cw, d.b.aSavings[ i ], kSaving + i );
			}
			b += Heading( g, x2, b, cw, "Motion" );
			if ( motions.empty() )
			{
				g.Cut( x2, b + 18.0f, "Frame generation and Motion blur are off and add nothing.", cw, { .s = 13.5f } );
				b += 30.0f;
			}
			for ( size_t i = 0; i < motions.size(); i++, b += kRowH )
			{
				const OnTop &m = motions[ i ];
				const dp::Entry &e = *m.pEntry;
				if ( i )
					Separator( g, x2, b, cw );
				const bool bKnown = !m.sValue.empty();
				Row( g, x2, b, cw, { .nCause = (int)m.eId, .sName = e.pszLabel, .sTag = m.pszTag, .sValue = bKnown ? m.sValue : std::string( "known when you play" ),
					.sText = !bKnown ? "" : m.sValue == "0" ? "the game is fast enough alone" : m.eId == dp::Id::FrameGen ? dp::HoldText( config::LiveSettings().framegen.priority != "smoothness" ) : "mixes in earlier moments",
					.flBar = bKnown ? std::clamp( m.flMs / top, 0.0f, 1.0f ) : 0.0f, .col = ColorOf( m.eId ), .bOutline = true, .bMs = bKnown, .pszGo = e.pszGo, .pszGoLabel = e.pszGoLabel, .pszTip = e.pszTip }, psGo );
			}
			y = std::max( a, b );

			// ---- the numbers behind it
			y += 8.0f;
			bool bHover;
			if ( g.Item( "details", -10.0f, y, w + 20.0f, 34.0f, &bHover ) )
				s_bDetails = !s_bDetails;
			if ( bHover )
				g.Fill( -10.0f, y, w + 20.0f, 34.0f, Col( Role::Field1 ), 8.0f );
			const ImU32 col = Col( bHover ? Role::TextPrimary : Role::TextBody );
			const float dw = g.Text( 0.0f, y + 22.0f, "Details", { .s = 14.0f, .c = col } );
			if ( g.bDraw )
				kit::ChevronDown( g.P( dw + 14.0f, y + 17.0f ), col, g.Wide( "chev", s_bDetails ? 0.0f : -90.0f ) );
			y += 28.0f;
			if ( !s_bDetails )
				return y;
			y += 10.0f;
			dp::Detail aFacts[ dp::kDetails ];
			dp::Details( d.b, d.s, dp::Global().Highest(), aFacts );
			for ( size_t i = 0; i < dp::kDetails; i++ )
			{
				const float x = !sm && ( i & 1 ) ? x2 : 0.0f, fy = y + (float)( sm ? i : i / 2 ) * 29.0f + 19.5f;
				g.Text( x, fy, aFacts[ i ].pszLabel, { .s = 14.0f } );
				g.Text( x + cw, fy, aFacts[ i ].szValue, { .s = 14.0f, .c = Col( Role::TextPrimary ), .bEven = true, .al = 1.0f } );
			}
			y += (float)( sm ? dp::kDetails : dp::kDetails / 2 ) * 29.0f + 8.0f;
			y += kit::Prose( g.P( 0.0f, y ), Px( w ), TypeRole::Brief, 19.0f, g.bDraw ? Col( Role::TextBody ) : 0,
				"The total and its parts are measured, from the finished picture of the game until Gamescope-Ritz hands it on. Numbers with ~ are worked out, not measured. "
				"Your desktop and the screen come after that and are not part of the total. This menu adds delay while it is open." ) / Scale();
			return y + 6.0f;
		}

		// The short form for Display > General: the total, the bar, what comes on top, and apart from it the desktop.
		float Short( const Pen &g, const Now &d, float w, std::string *psGo )
		{
			float y = Head( g, d, w, false );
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
			y += Bar( g, d, y, w, Pick( 38.0f, 32.0f ), false ) + Pick( 14.0f, 10.0f );

			const auto motions = d.Motions();
			if ( motions.empty() )
				g.Cut( 0.0f, y + 19.0f, "Frame generation and Motion blur are off and add nothing", w, { .s = 13.5f } );
			else
			{
				float x = g.Text( 0.0f, y + 19.0f, "Motion", { .s = 13.5f } ) + 8.0f;
				for ( const OnTop &m : motions )
				{
					const ImU32 col = ColorOf( m.eId );
					const Pen::Style num{ .s = 13.5f, .c = col, .bBold = true, .bEven = true }, word{ .s = 13.5f, .c = Col( Role::TextPrimary ) };
					const std::string v = m.sValue.empty() ? "?" : m.sValue + " ms";
					const float nw = Pen::W( v, num ), cw = 12.5f + nw + 7.0f + Pen::W( m.pEntry->pszLabel, word ) + 12.5f;
					if ( x + cw > w )
						break;
					Pen q = g;
					q.a = g.Lit( Id( "ml", (int)m.eId ).c_str(), (int)m.eId );
					bool bHover;
					if ( q.Item( m.pEntry->pszGo, x, y, cw, 28.0f, &bHover ) && psGo )
						*psGo = m.pEntry->pszGo;
					q.Dashed( x, y, cw, 28.0f, col, 8.0f );
					q.Text( x + 12.5f, y + 19.0f, v, num );
					q.Text( x + 12.5f + nw + 7.0f, y + 19.0f, m.pEntry->pszLabel, word );
					q.Point( x, y, cw, 28.0f, (int)m.eId, std::string( m.pEntry->pszLabel ) + ( m.sValue.empty() ? ", known when you play" : m.sValue == "0" ? ", paused: the game is fast enough alone" : ", about " + m.sValue.substr( 1 ) + " ms" ), m.pEntry->pszTip );
					x += cw + 8.0f;
				}
			}
			y += 28.0f;

			const dp::Entry &desk = d.b[ dp::Id::Host ];
			if ( d.Known() && ( desk.eKind == dp::Kind::Outside || d.b.bHostMissing ) )
			{
				y += 10.0f;
				Pen q = g;
				q.a = g.Lit( "hostl", (int)dp::Id::Host );
				q.Fill( 0.0f, y + 4.5f, 9.0f, 9.0f, Col( Role::DelayHost ), 2.0f );
				const Pen::Style t{ .s = 13.5f }, n{ .s = 13.5f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true };
				float x = 18.0f;
				if ( desk.eKind == dp::Kind::Outside )
				{
					x += q.Text( x, y + 14.5f, "Then your desktop, ", t );
					x += q.Text( x, y + 14.5f, "~" + Tenths( q.Count( "host", desk.nTenths ) ) + " ms", n );
					x += q.Text( x, y + 14.5f, ", also without Gamescope-Ritz", t );
				}
				else
					x += q.Text( x, y + 14.5f, "Then your desktop, which does not report its time", t );
				q.Point( 0.0f, y, x, 18.0f, (int)dp::Id::Host, std::string( desk.pszLabel ) + ( desk.eKind == dp::Kind::Outside ? ", ~" + Tenths( desk.nTenths ) + " ms" : "" ), desk.pszTip );
				y += 18.0f;
			}
			return y;
		}

		// ---- Frame generation: more delay, graphics card, on your screen ---------------------------
		float FgCost( const Pen &g, float w )
		{
			const bool bOn = config::LiveSettings().framegen.enabled;
			const dp::LiveHold::Out h = dp::HoldNow();
			const fghost::RenderStatus r = fghost::GetRenderStatus();
			const FrameGenView v = FrameGenNow();
			struct Cell { std::string sValue, sUnit, sName, sTag, sTip; };
			const Cell a[] = {
				{ !bOn || v.bIdle ? "0" : h.eState == dp::LiveHold::State::Off ? "-" : Fmt( "~%.1f", h.flShown ), "ms", "more delay", !bOn || v.bIdle ? "" : h.eState == dp::LiveHold::State::Live ? "live" : h.eState == dp::LiveHold::State::LastPlay ? "last play" : "",
				  "A frame in between can only be made once the next real frame is there. Live: what is held back right now." },
				{ !bOn || v.bIdle ? "0" : r.lastPairGpuMs > 0.0f ? Fmt( "%.1f", r.lastPairGpuMs ) : Fmt( "~%.1f", v.flCost ), "ms", "graphics card", bOn && !v.bIdle && r.lastPairGpuMs <= 0.0f ? "example" : "",
				  std::string( "How long it works on the new frames, for every frame of the game." ) + ( r.lastPairGpuMs > 0.0f ? " Measured on your graphics card." : " Not measured here yet: from a Radeon RX 7900 XTX at 1080p." ) },
				{ Fmt( "%.0f", v.flOut ), "fps", "on your screen", v.bMeasured ? "" : "example", v.bMeasured ? "Worked out from the game's own rate and these settings." : "No game rate is known, so this is an example." },
			};
			const float cw = w / 3.0f;
			for ( int i = 0; i < 3; i++ )
			{
				const float x = cw * (float)i + ( i ? 16.0f : 0.0f );
				if ( i )
					g.Fill( cw * (float)i, 0.0f, 1.0f, 46.0f, Col( Role::Line ) );
				const float nw = g.Text( x, 21.5f, a[ i ].sValue, { .s = 22.0f, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true, .k = -0.02f } );
				g.Text( x + nw + 4.0f, 21.5f, a[ i ].sUnit, { .s = 14.0f } );
				const float tw = g.Text( x, 41.0f, a[ i ].sName, {} );
				// Where there is no room for it, "~" and the pointer's card say it.
				if ( const Pen::Style t{ .s = 12.0f, .c = Col( Role::TextMeta ) }; !a[ i ].sTag.empty() && x + tw + 8.0f + Pen::W( a[ i ].sTag, t ) < cw * (float)( i + 1 ) - 6.0f )
					g.Text( x + tw + 8.0f, 41.0f, a[ i ].sTag, t );
				g.Point( cw * (float)i, 0.0f, cw, 46.0f, -1, std::string( 1, (char)std::toupper( a[ i ].sName[ 0 ] ) ) + a[ i ].sName.substr( 1 ), a[ i ].sTip.c_str() );
			}
			return 54.0f;
		}
	}

	float DelayCard( ui::CardPicture eWhat, ImVec2 vPos, float flWidth, bool bDraw, std::string *psGo )
	{
		if ( const int n = ImGui::GetFrameCount(); bDraw && n != s_nHotFrame )
		{
			// What the pointer was on in the last frame is lit in this one.
			s_nHot = n - s_nHotFrame == 1 ? s_nHotNext : -1;
			s_nHotNext = -1;
			s_nHotFrame = n;
		}
		// The number stands lower under the card's name than a row would.
		const float flTop = eWhat == ui::CardPicture::DelayShort ? Pick( 11.0f, 8.0f ) : eWhat == ui::CardPicture::DelayProfiler ? Pick( 14.0f, 10.0f ) : 0.0f;
		const Pen g{ ImVec2( vPos.x, vPos.y + Px( flTop ) ), bDraw };
		const float w = flWidth / Scale();
		ImGui::PushID( "delay" );
		ImGui::PushID( (int)eWhat );
		const float h = eWhat == ui::CardPicture::DelayShort ? Short( g, Read(), w, psGo )
			: eWhat == ui::CardPicture::DelayProfiler ? Full( g, Read(), w, psGo )
			: eWhat == ui::CardPicture::FrameGenCost ? FgCost( g, w ) : 0.0f;
		ImGui::PopID();
		ImGui::PopID();
		return std::ceil( Px( flTop + h ) );
	}

	float DelayHeader( const ImRect &rc, bool bWord, bool bDraw )
	{
		const Now &d = Read();
		const Pen g{ ImVec2( rc.Min.x, rc.GetCenter().y ), bDraw };
		const float s = Pick( 14.5f, 13.5f );
		ImGui::PushID( "delayheader" );
		float x = bWord ? g.Text( 0.0f, s * 0.35f, "Added delay", { .s = s } ) + 8.0f : 0.0f;
		x += g.Text( x, s * 0.35f, d.Known() ? d.Approx() + Tenths( g.Count( "tot", d.b.nTotal ) ) + " ms" : "-", { .s = s, .c = Col( Role::TextPrimary ), .bBold = true, .bEven = true } );
		const auto parts = d.Parts();
		if ( !parts.empty() )
		{
			x += 10.0f;
			const float room = 44.0f - 1.5f * (float)( parts.size() - 1 );
			float at = x;
			for ( size_t i = 0; i < parts.size(); i++ )
			{
				const float W = g.Wide( Id( "p", (int)parts[ i ]->eId ).c_str(), room * (float)parts[ i ]->nTenths / (float)std::max( 1, d.b.nTotal ) );
				if ( bDraw )
					g.Part( g.R( at, -3.0f, std::max( 1.0f, W ), 6.0f ), i == 0 ? 3.0f : 0.01f, i + 1 == parts.size() ? 3.0f : 0.01f, ColorOf( parts[ i ]->eId ), false );
				at += W + 1.5f;
			}
			x += 44.0f;
		}
		ImGui::PopID();
		return Px( x );
	}

	float DelaySavingLine( const std::string &sRow, ImVec2 vPos, float flWidth, bool bDraw )
	{
		for ( const dp::Saving &x : Read().b.aSavings )
		{
			if ( sRow != x.pszRow )
				continue;
			using N = dp::Saving::Number;
			std::string b, t;
			switch ( x.eNumber )
			{
				case N::Saves:   b = ( x.bAtLeast ? "at least ~" : "~" ) + Tenths( x.nTenths ) + " ms"; t = x.bOn ? "less delay right now" : "less delay if you turn it on"; break;
				case N::Nothing: b = "0 ms"; t = std::string( x.bOn ? "saved right now: " : "to gain right now: " ) + x.szWhy; break;
				case N::Unknown: b = "Unknown"; t = x.bOn ? "how much it saves, until you play with it" : "how much it saves, until it is switched on"; break;
				default:         t = x.szWhy; break;
			}
			const Pen g{ vPos, bDraw };
			const Pen::Style num{ .s = 19.0f, .c = Col( x.eNumber == N::Saves && x.bOn ? Role::AccentBase : Role::TextPrimary ), .bBold = true, .bEven = true }, word{ .s = 14.0f };
			const float w = flWidth / Scale(), nw = b.empty() ? 0.0f : g.Text( 0.0f, 19.0f, b, num ) + 10.0f;
			// Its words go on a line of their own where they do not fit beside the number.
			if ( nw > 0.0f && nw + Pen::W( t, word ) > w )
			{
				const float h = kit::Prose( g.P( 0.0f, 26.0f ), Px( w ), TypeRole::Brief, 19.0f, bDraw ? Col( Role::TextBody ) : 0, t.c_str() );
				return Px( 26.0f + 12.0f ) + h;
			}
			g.Text( nw, 19.0f, t, word );
			return Px( 24.0f + 12.0f );
		}
		return 0.0f;
	}

	void Pictures_PlayEnded()
	{
		s_AtPlay = DelaySettings::Now();
		s_bAtPlay = true;
		s_ulSeq = 0;
	}

	// ---- the picture: the total, its parts, and the last 240 pictures of play ----------------------
	void View_Delay( Pane &p )
	{
		const Now &d = Read();
		const bool lo = p.h < 220.0f;
		const float P = lo ? 14.0f : 20.0f, w = p.w - 2.0f * P;
		const ImU32 main = Col( Role::OnPane );
		if ( !d.Known() )
		{
			p.Text( p.w * 0.5f, p.h * 0.5f - 2.0f, "Nothing measured yet", { .s = 14.0f, .c = main, .a = Pane::Align::Center, .bBold = true } );
			p.Text( p.w * 0.5f, p.h * 0.5f + 20.0f, "Play a moment, then open this menu again", { .a = Pane::Align::Center } );
			return;
		}
		const float y0 = lo ? 34.0f : 48.0f;
		const std::string s = d.Approx() + Tenths( (int)std::lround( p.Glide( "tot", (float)d.b.nTotal ) ) );
		const Pane::Style big{ .s = lo ? 28.0f : 38.0f, .c = main, .bBold = true, .bEven = true, .k = -1.0f };
		p.Text( P, y0, s, big );
		p.Text( P + p.TextW( s, big ) + 5.0f, y0, "ms", { .s = lo ? 13.0f : 16.0f } );
		p.Text( p.w - P, y0, "added by Gamescope-Ritz", { .a = Pane::Align::Right } );

		const float yb = y0 + ( lo ? 10.0f : 16.0f ), hb = lo ? 16.0f : 24.0f, e = p.Seg( 0.0f, 0.7f );
		const auto parts = d.Parts();
		float x = P;
		for ( const dp::Entry *q : parts )
		{
			const float W = p.Glide( Id( "w", (int)q->eId ).c_str(), ( w - 2.0f * (float)( parts.size() - 1 ) ) * (float)q->nTenths / (float)std::max( 1, d.b.nTotal ) ) * e;
			p.Rect( x, yb, W, hb, ColorOf( q->eId ), 3.0f );
			const Pane::Style num{ .s = 12.5f, .c = Col( Role::Ink ), .a = Pane::Align::Center, .bBold = true, .bEven = true };
			if ( W > p.TextW( Tenths( q->nTenths ), num ) + 6.0f )
				p.Text( x + W * 0.5f, yb + hb * 0.5f + 4.5f, Tenths( q->nTenths ), num );
			p.Tip( x, yb, W, hb, std::string( q->pszLabel ) + ", " + d.Approx() + Tenths( q->nTenths ) + " ms", q->pszTip );
			x += W + 2.0f;
		}

		static float s_aFrames[ dp::kFrames ], s_aCols[ dp::kFrames ];
		const size_t n = dp::Global().Frames( s_aFrames );
		const float yt = yb + hb + ( lo ? 22.0f : 34.0f ), y1 = p.h - ( lo ? 24.0f : 34.0f );
		const size_t nCols = std::clamp<size_t>( (size_t)( w / 2.0f ), 1, dp::kFrames );
		const float top = pictures::HistoryColumns( { s_aFrames, n }, dp::kFrames, { s_aCols, nCols } );
		p.Text( P, yt, "The last 240 pictures" );
		p.Text( p.w - P, yt, "highest " + Ms( top ), { .c = main, .a = Pane::Align::Right, .bEven = true } );
		const float hh = y1 - yt - 8.0f, cw = w / (float)nCols, k = top > 0.0f ? hh / ( top * 1.1f ) : 0.0f;
		for ( size_t i = 0; i < nCols; i++ )
			if ( s_aCols[ i ] > 0.0f )
				p.Rect( P + (float)i * cw, y1 - s_aCols[ i ] * k * e, cw + 0.2f, s_aCols[ i ] * k * e, palette::White( 0.36f ) );
		const float ya = y1 - (float)d.b.nTotal * 0.1f * k;
		if ( ya > yt + 6.0f )
			p.Line( P, ya, p.w - P, ya, Accent( e ), 1.5f, 5.0f, 4.0f );
		p.Tip( P, y1 - hh, w, hh, "The last 240 pictures", "The added delay of each one while you played, the newest on the right. Dashed: the total above." );
		p.flAlpha = p.Seg( 0.6f, 1.0f );
		p.Text( P, p.h - ( lo ? 8.0f : 12.0f ), d.bChanged ? "From before your change" : d.b.bWorkedOut ? "Worked out for your change" : "Measured in the last second of play", { .s = lo ? 12.5f : 13.5f, .c = main, .bBold = true } );
		p.flAlpha = 1.0f;
	}
}
