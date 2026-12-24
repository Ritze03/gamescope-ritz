// The delay pictures: the latency monitor and its one-line version.
// What may be added to what is decided by delayprofile::Explain(), not here
// (superdoc/features/delay-profiler.md): only measured spans make up the total and the solid
// bar; estimates are hatched, carry a "~" and stand beside the total, never in it.
#include "PicturesKit.h"

#include <array>

#include "Config/ConfigManager.h"
#include "DelayProfile.h"

namespace gamescope::overlay
{
	namespace dp = delayprofile;
	using namespace pic;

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
					|| gs.fps_limit != o.gs.fps_limit || gs.low_latency_wakeup != o.gs.low_latency_wakeup
					|| gs.low_latency_output != o.gs.low_latency_output || gs.scaler != o.gs.scaler || gs.hdr_enabled != o.gs.hdr_enabled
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

		const char *ShortName( dp::Id e )
		{
			switch ( e )
			{
				case dp::Id::Wait: return "Waiting";
				case dp::Id::Draw: return "Drawing";
				case dp::Id::Host: return "Desktop";
				default:           return dp::Explain( {} )[ e ].pszLabel;
			}
		}

		constexpr dp::Id k_aParts[] = { dp::Id::Wait, dp::Id::Draw, dp::Id::Host };
		constexpr dp::Id k_aEstimates[] = { dp::Id::FrameGen, dp::Id::MotionBlur };
		constexpr dp::Id k_aModules[] = { dp::Id::Gpu, dp::Id::Effects, dp::Id::MotionSearch, dp::Id::Upscale,
			dp::Id::Hud, dp::Id::Zoom, dp::Id::FrameGen, dp::Id::MotionBlur };

		// The measured parts solid, then, set apart, the estimates hatched, on one scale.
		void Bar( const ImRect &rc, const dp::Breakdown &b )
		{
			if ( b.flTotal < 0 )
			{
				Dl()->AddRect( rc.Min, rc.Max, Col( Role::Line ) );
				return;
			}
			std::array<float, 5> v{};
			std::array<Span, 5> s;
			for ( int i = 0; i < 3; i++ )
				v[ i ] = b[ k_aParts[ i ] ].eKind == dp::Kind::Measured ? (float)b[ k_aParts[ i ] ].flMs : 0.0f;
			for ( int i = 0; i < 2; i++ )
				v[ 3 + i ] = b[ k_aEstimates[ i ] ].eKind == dp::Kind::Estimate ? (float)b[ k_aEstimates[ i ] ].flMs : 0.0f;
			StackSpans( v, s, rc.GetWidth(), Px( 3.0f ), Px( 2.0f ) );
			for ( int i = 0; i < 5; i++ )
			{
				const ImRect r( rc.Min.x + s[ i ].a, rc.Min.y, rc.Min.x + s[ i ].b, rc.Max.y );
				if ( s[ i ].Width() <= 0.0f )
					continue;
				if ( i < 3 )
					Dl()->AddRectFilled( r.Min, r.Max, Part( i ) );
				else
					Hatched( r, Col( Role::AccentBase ) );
			}
		}

		// The bar's parts by name, flowing over as many lines as they need. Returns the height used.
		float Legend( const ImRect &rc, const dp::Breakdown &b )
		{
			const float h = LineH(), flBox = std::floor( h * 0.62f );
			float x = rc.Min.x, y = rc.Min.y;
			const auto Item = [ & ]( const std::string &s, int nPart, bool bMissing )
			{
				const float w = flBox + Px( tok::kXS ) + TextW( s.c_str() );
				if ( x > rc.Min.x && x + w > rc.Max.x )
				{
					x = rc.Min.x;
					y += h + Px( 2.0f );
				}
				if ( y + h <= rc.Max.y + 1.0f )
				{
					const float yB = y + std::floor( ( h - flBox ) * 0.5f );
					const ImRect r( x, yB, x + flBox, yB + flBox );
					if ( bMissing )
						Dl()->AddRect( r.Min, r.Max, Col( Role::LineControl ) );
					else if ( nPart < 3 )
						Dl()->AddRectFilled( r.Min, r.Max, Part( nPart ) );
					else
						Hatched( r, Col( Role::AccentBase ) );
					DrawText( ImRect( r.Max.x + Px( tok::kXS ), y, rc.Max.x, y + h ), TypeRole::Meta,
					          Col( bMissing ? Role::TextMeta : Role::TextLabel ), s.c_str() );
				}
				x += w + Px( tok::kM );
			};
			for ( int i = 0; i < 3; i++ )
			{
				const dp::Entry &e = b[ k_aParts[ i ] ];
				Item( std::string( ShortName( e.eId ) ) + " " + ( e.eKind == dp::Kind::Measured ? Ms( e.flMs ) : e.pszNote ), i, e.eKind != dp::Kind::Measured );
			}
			for ( dp::Id id : k_aEstimates )
				if ( b[ id ].eKind == dp::Kind::Estimate )
					Item( std::string( b[ id ].pszLabel ) + " ~" + Ms( b[ id ].flMs ), 3, false );
			return y + h - rc.Min.y;
		}

		// What a module's line says instead of, or behind, its number.
		std::string KindText( const dp::Entry &e, bool bWide )
		{
			switch ( e.eKind )
			{
				case dp::Kind::Measured:    return Ms( e.flMs );
				case dp::Kind::PartOf:      return ( bWide ? std::string( "part of " ) + ( e.eParent == dp::Id::Draw ? "Drawing" : "graphics card work" ) + "  " : std::string() ) + Ms( e.flMs );
				case dp::Kind::Estimate:    return ( bWide ? "estimate, on top  ~" : "~" ) + Ms( e.flMs );
				case dp::Kind::SharedPass:  return bWide ? "in the shared pass, no time of its own" : "shared pass";
				default:                    return e.pszNote;   // "not measured", "off", "none", "not generating"
			}
		}

		void Module( const ImRect &rc, const dp::Entry &e, bool bChanged, bool bOffLook )
		{
			const float flIndent = e.eKind == dp::Kind::PartOf && e.eParent != dp::Id::Draw ? Px( tok::kM ) : 0.0f;
			const float flName = TextW( e.pszLabel ) + flIndent + Px( tok::kM );
			std::string s = bChanged ? "changed, play to measure" : KindText( e, true );
			if ( flName + TextW( s.c_str() ) > rc.GetWidth() )
				s = bChanged ? "changed" : KindText( e, false );
			const float w = std::min( TextW( s.c_str() ), rc.GetWidth() );
			DrawText( ImRect( rc.Min.x + flIndent, rc.Min.y, rc.Max.x - w - Px( tok::kXS ), rc.Max.y ), TypeRole::Meta,
			          Col( bOffLook ? Role::TextMeta : Role::TextLabel ), e.pszLabel );
			DrawText( rc, TypeRole::Meta, Col( bChanged ? Role::WarnText : bOffLook ? Role::TextMeta : Role::TextPrimary ), s.c_str(), TextAlign::Right );
		}

		bool HasTime( const dp::Entry &e )
		{
			return e.eKind != dp::Kind::Off && e.eKind != dp::Kind::NoData;
		}

		// As many lines as fit, down one column and then the next; without room for all, only the ones
		// that are on, and the last line counts what is missing.
		void Modules( const ImRect &rc, const dp::Breakdown &b, uint32_t uChanged, int nCols )
		{
			const float h = LineH() + Px( 4.0f );
			const int nFit = (int)( ( rc.GetHeight() + Px( 4.0f ) + 0.5f ) / h );
			if ( nFit < 1 )
				return;
			const float flCol = ( rc.GetWidth() - Px( tok::kXL ) * (float)( nCols - 1 ) ) / (float)nCols;
			const auto Cell = [ & ]( int n )
			{
				const float x = rc.Min.x + (float)( n / nFit ) * ( flCol + Px( tok::kXL ) ), y = rc.Min.y + (float)( n % nFit ) * h;
				return ImRect( x, y, x + flCol, y + h - Px( 4.0f ) );
			};
			const bool bAll = nFit * nCols >= (int)std::size( k_aModules );
			int n = 0, nMore = 0, nOff = 0;
			for ( dp::Id id : k_aModules )
			{
				const dp::Entry &e = b[ id ];
				const bool bChanged = uChanged & DelaySettings::Bit( id ), bOn = HasTime( e ) || bChanged;
				if ( bAll || ( bOn && n < nFit * nCols - 1 ) )
					Module( Cell( n++ ), e, bChanged, !HasTime( e ) );
				else
					( bOn ? nMore : nOff )++;
			}
			if ( bAll )
				return;
			std::string s = nMore ? Fmt( "%d more", nMore ) : std::string();
			if ( nOff )
				s += ( s.empty() ? "" : ", " ) + Fmt( "%d off", nOff );
			DrawText( Cell( n ), TypeRole::Meta, Col( Role::TextMeta ), s.c_str() );
		}

		void History( ImRect rc )
		{
			static float s_afl[ dp::kFrames ], s_aflCol[ dp::kFrames ];
			const size_t n = dp::Global().Frames( s_afl );
			const ImRect rcText = TakeTop( rc, LineH(), Px( tok::kXS ) );
			Dl()->AddLine( ImVec2( rc.Min.x, rc.Max.y ), rc.Max, Col( Role::Line ), Hairline() );
			if ( !n )
			{
				DrawText( rcText, TypeRole::Meta, Col( Role::TextMeta ), "Last 240 frames: none yet" );
				return;
			}
			const size_t nCols = std::clamp<size_t>( (size_t)( rc.GetWidth() / std::max( 1.0f, Px( 1.0f ) ) ), 1, dp::kFrames );
			const float flHighest = HistoryColumns( { s_afl, n }, dp::kFrames, { s_aflCol, nCols } ), flTop = flHighest * 1.2f;   // some air, or a steady game is a solid block
			const float w = rc.GetWidth() / (float)nCols, flGap = w >= 3.0f ? 1.0f : 0.0f;
			for ( size_t i = 0; i < nCols && flTop > 0.0f; i++ )
				if ( s_aflCol[ i ] > 0.0f )
				{
					const float h = std::max( 1.0f, s_aflCol[ i ] / flTop * rc.GetHeight() );
					Dl()->AddRectFilled( ImVec2( rc.Min.x + w * (float)i, rc.Max.y - h ), ImVec2( rc.Min.x + w * (float)( i + 1 ) - flGap, rc.Max.y ), Accent( 0.55f ) );
				}
			const std::string sRight = "highest " + Ms( flHighest );
			const std::string sMedian = "median " + Ms( Median( { s_afl, n } ) );   // sorts, so last
			std::string sLeft = Fmt( "Last %zu frames", n );
			if ( TextW( ( sLeft + "  " + sMedian + sRight ).c_str() ) + Px( tok::kXL ) < rcText.GetWidth() )
				sLeft += "   " + sMedian;
			DrawText( rcText, TypeRole::Meta, Col( Role::TextLabel ), sLeft.c_str() );
			if ( TextW( ( sLeft + sRight ).c_str() ) + Px( tok::kM ) <= rcText.GetWidth() )
				DrawText( rcText, TypeRole::Meta, Col( Role::TextMeta ), sRight.c_str(), TextAlign::Right );
		}
	}

	void Pictures_PlayEnded()
	{
		s_AtPlay = DelaySettings::Now();
		s_bAtPlay = true;
		s_ulSeq = 0;
	}

	namespace pic
	{
		void DrawDelay( const ImRect &rcAll )
		{
			ImRect rc = Ground( rcAll );
			const dp::Breakdown b = dp::Explain( dp::Global().Read() );
			const uint32_t uChanged = b.flTotal >= 0 ? ChangedSince() : 0;
			const float flLine = LineH();

			// ---- the number, and beside it what is not in it
			const ImRect rcHead = TakeTop( rc, NumberH(), Px( tok::kXS ) );
			if ( b.flTotal < 0 )
			{
				const float w = Number( rcHead.Min, Col( Role::TextMeta ), "- ms" );
				DrawText( ImRect( rcHead.Min.x + w + Px( tok::kM ), rcHead.Min.y, rcHead.Max.x, rcHead.Max.y ), TypeRole::Meta, Col( Role::TextLabel ), "Nothing measured yet" );
			}
			else
			{
				const float w = Number( rcHead.Min, Col( uChanged ? Role::TextLabel : Role::TextPrimary ), Ms( b.flTotal ).c_str() );
				const ImRect rcSide( rcHead.Min.x + w + Px( tok::kM ), rcHead.Min.y, rcHead.Max.x, rcHead.Max.y );
				std::string sTop = b.bHostMissing ? "added + desktop" : "added, measured";
				if ( TextW( sTop.c_str() ) > rcSide.GetWidth() )
					sTop = b.bHostMissing ? "+ desktop" : "added";
				std::string sLow = b.flEstimates > 0 ? "~" + Ms( b.flEstimates ) + " more, estimated" : std::string();
				if ( b.flEstimates > 0 && TextW( sLow.c_str() ) > rcSide.GetWidth() )
					sLow = "~" + Ms( b.flEstimates );
				if ( sLow.empty() || rcSide.GetHeight() < 2.0f * flLine )
				{
					const float flLow = sLow.empty() ? 0.0f : TextW( sLow.c_str() );
					const bool bBoth = TextW( sTop.c_str() ) + Px( tok::kM ) + flLow <= rcSide.GetWidth();
					DrawText( rcSide, TypeRole::Meta, Col( Role::TextLabel ), ( sLow.empty() || bBoth ? sTop : sLow ).c_str() );
					if ( bBoth && !sLow.empty() )
						DrawText( rcSide, TypeRole::Meta, Col( Role::TextMeta ), sLow.c_str(), TextAlign::Right );
				}
				else
				{
					const float yMid = rcSide.GetCenter().y;
					DrawText( ImRect( rcSide.Min.x, yMid - flLine, rcSide.Max.x, yMid ), TypeRole::Meta, Col( Role::TextLabel ), sTop.c_str() );
					DrawText( ImRect( rcSide.Min.x, yMid, rcSide.Max.x, yMid + flLine ), TypeRole::Meta, Col( Role::TextMeta ), sLow.c_str() );
				}
			}

			// ---- the bar
			const ImRect rcBar = TakeTop( rc, std::clamp( rcAll.GetHeight() * 0.07f, Px( 12.0f ), Px( 28.0f ) ), Px( tok::kXS ) );
			Bar( rcBar, b );
			if ( b.flTotal < 0 )
			{
				Wrapped( TakeTop( rc, 2.0f * flLine, Px( tok::kS ) ), TypeRole::Meta, Col( Role::TextMeta ), "Close this menu and play a moment, then open it again." );
			}
			else
			{
				if ( uChanged )
				{
					const char *pszLong = "Measured before your last change. Close the menu and play a moment.", *pszShort = "From before your last change";
					const ImRect r = TakeTop( rc, flLine, Px( 2.0f ) );
					DrawText( r, TypeRole::Meta, Col( Role::WarnText ), TextW( pszLong ) <= r.GetWidth() ? pszLong : pszShort );
				}
				TakeTop( rc, Legend( rc, b ), Px( tok::kS ) );
			}

			// ---- the modules and the history share what is left
			constexpr int nAll = (int)std::size( k_aModules );
			if ( b.flTotal < 0 )
			{
				History( rc );
				return;
			}
			const float flRow = flLine + Px( 4.0f ), flHistMin = flLine + Px( tok::kXS ) + Px( 22.0f );
			const bool bWide = rc.GetWidth() >= Px( 560.0f );
			if ( bWide && rc.GetHeight() < flRow * (float)( nAll / 2 ) + flHistMin * 2.0f && rc.GetHeight() >= flRow * 3.0f )
			{
				const float x = std::floor( rc.GetCenter().x );
				Modules( ImRect( rc.Min.x, rc.Min.y, x - Px( tok::kL ), rc.Max.y ), b, uChanged, 1 );
				History( ImRect( x + Px( tok::kL ), rc.Min.y, rc.Max.x, rc.Max.y ) );
				return;
			}
			const int nCols = bWide ? 2 : 1;
			const int nRows = std::min( nAll / nCols, (int)( ( rc.GetHeight() - flHistMin - Px( tok::kS ) ) / flRow ) );
			if ( nRows >= 2 )
				Modules( TakeTop( rc, (float)nRows * flRow, Px( tok::kS ) ), b, uChanged, nCols );
			if ( rc.GetHeight() >= flHistMin )
				History( rc );
		}

		// One line for a bar at the edge of a page: [bar] 6.4 ms + ~8.3 ms. As much as fits,
		// the number first.
		void DrawDelayLine( const ImRect &rc )
		{
			const dp::Breakdown b = dp::Explain( dp::Global().Read() );
			const uint32_t uChanged = b.flTotal >= 0 ? ChangedSince() : 0;
			const std::string sTotal = b.flTotal < 0 ? "Delay: play a moment" : Ms( b.flTotal );
			const std::string sMore = b.flTotal < 0 ? "" : uChanged ? "before the change" : b.flEstimates > 0 ? "+ ~" + Ms( b.flEstimates ) : b.bHostMissing ? "+ desktop" : "";
			const TypeRole eNumber = b.flTotal < 0 ? TypeRole::Meta : TypeRole::Value;
			const float flTotal = TextW( sTotal.c_str(), eNumber );
			float flMore = sMore.empty() ? 0.0f : TextW( sMore.c_str() ) + Px( tok::kS );
			if ( flTotal + flMore > rc.GetWidth() )
				flMore = 0.0f;
			float x = rc.Min.x;
			if ( const float flBar = rc.GetWidth() - flTotal - flMore - Px( tok::kM ); flBar >= Px( 40.0f ) )
			{
				const float h = std::min( Px( 8.0f ), rc.GetHeight() ), y = std::floor( rc.GetCenter().y - h * 0.5f );
				Bar( ImRect( x, y, x + flBar, y + h ), b );
				x += flBar + Px( tok::kM );
			}
			DrawText( ImRect( x, rc.Min.y, x + flTotal + 1.0f, rc.Max.y ), eNumber, Col( b.flTotal < 0 || uChanged ? Role::TextLabel : Role::TextPrimary ), sTotal.c_str() );
			if ( flMore > 0.0f )
				DrawText( ImRect( x + flTotal + Px( tok::kS ), rc.Min.y, rc.Max.x, rc.Max.y ), TypeRole::Meta, Col( uChanged ? Role::WarnText : Role::TextMeta ), sMore.c_str() );
		}
	}
}
