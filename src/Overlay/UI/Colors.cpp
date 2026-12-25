#include "Colors.h"

#include "../Palette.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui
{
	namespace
	{
		// Fixed on purpose: they mean the same with every accent.
		constexpr ImU32 kOk     = IM_COL32( 0x7F, 0xD6, 0xA4, 255 );
		constexpr ImU32 kWarn   = IM_COL32( 0xE8, 0xB4, 0x5A, 255 );
		constexpr ImU32 kDanger = IM_COL32( 0xE5, 0x70, 0x7A, 255 );

		float s_flDim = 1.0f;

		float Hue() { return gamescope::palette::g_LiveTheme.flAccentHue; }

		// The darkening behind the window decides how much text needs: with little of it, text gives
		// way to a lower window opacity instead of becoming hard to read. 0 = as designed,
		// 1 = quiet text takes the normal tone, 2 = normal text takes the main tone as well.
		int TextLift()
		{
			const float o = gamescope::palette::WindowOpacity(), d = gamescope::palette::BackgroundDarkening();
			const auto At = [ d ]( float fl0, float fl5, float fl8 )
			{
				return d < 0.5f ? fl0 + ( fl5 - fl0 ) * ( d / 0.5f )
				     : fl5 + ( fl8 - fl5 ) * std::min( ( d - 0.5f ) / 0.3f, 1.0f );
			};
			return o < At( 0.93f, 0.85f, 0.585f ) ? 2 : o < At( 0.97f, 0.93f, 0.80f ) ? 1 : 0;
		}
	}

	float SurfaceHue( float h )
	{
		// Every dark surface leans up to 30 degrees towards 264. Why: pure teal or green tints look
		// swampy, pure brown looks dirty; a lean towards blue keeps every hue clean.
		float flWay = std::fmod( 264.0f - h, 360.0f );
		if ( flWay > 180.0f )  flWay -= 360.0f;
		if ( flWay < -180.0f ) flWay += 360.0f;
		return h + std::clamp( flWay, -30.0f, 30.0f );
	}

	float SurfaceTint( float hf )
	{
		// Half the tint around yellow, where a dark one looks like mud.
		float flAway = std::fabs( std::fmod( hf - 115.0f + 540.0f, 360.0f ) - 180.0f );
		return 1.0f - 0.5f * std::clamp( ( 45.0f - flAway ) / 25.0f, 0.0f, 1.0f );
	}

	float AccentChroma( float h )
	{
		// sRGB ends earlier for blue-violet.
		return 0.11f - 0.015f * std::clamp( ( 40.0f - std::fabs( h - 270.0f ) ) / 20.0f, 0.0f, 1.0f );
	}

	ScopedDim::ScopedDim( bool bDim, float flFactor )
		: m_flPrev( s_flDim )
	{
		// Multiplies rather than assigns, so a dimmed param inside a dimmed
		// parent does not accidentally brighten back up.
		if ( bDim )
			s_flDim *= flFactor;
	}

	ScopedDim::~ScopedDim() { s_flDim = m_flPrev; }

	ScopedUndim::ScopedUndim() : m_flPrev( s_flDim ) { s_flDim = 1.0f; }
	ScopedUndim::~ScopedUndim() { s_flDim = m_flPrev; }

	ImU32 Col( Role eRole )
	{
		namespace pal = gamescope::palette;

		if ( s_flDim < 1.0f )
		{
			// Recurse ONCE with the dim lifted, then scale the result -- so
			// there is still exactly one table below and no dimmed copy of it
			// to keep in step.
			const float flSaved = s_flDim;
			s_flDim = 1.0f;
			const ImU32 col = Col( eRole );
			s_flDim = flSaved;
			return Dim( col, flSaved );
		}

		const float h = Hue(), hf = SurfaceHue( h ), fk = SurfaceTint( hf ), C = AccentChroma( h );
		const auto Tint  = [ & ]( float L, float c, float a = 1.0f ) { return pal::OklchToImU32( L, c * fk, hf, a ); };
		const auto Hued  = [ & ]( float L, float c, float dh = 0.0f, float a = 1.0f ) { return pal::OklchToImU32( L, c, h + dh, a ); };
		const auto Pane  = []( float a ) { return IM_COL32( 248, 250, 252, (int)( a * 255.0f + 0.5f ) ); };

		switch ( eRole )
		{
			case Role::Surface:          return Tint( 0.195f, 0.028f, pal::WindowOpacity() );
			case Role::SurfaceRail:      return IM_COL32( 0, 0, 0, 0 );
			case Role::SurfaceInspector:
			case Role::Card:             return Tint( 0.88f, 0.045f, 0.095f );
			case Role::SurfaceRaised:
			case Role::Field1:           return pal::White( 0.06f );
			case Role::Field2:           return pal::White( 0.10f );
			case Role::Field3:           return pal::White( 0.17f );
			case Role::FieldPress:       return pal::White( 0.20f );
			case Role::Popup:            return Tint( 0.265f, 0.024f );
			case Role::Palette:          return Tint( 0.235f, 0.024f );
			case Role::Tip:              return Tint( 0.225f, 0.024f );
			case Role::PaneGround:       return Tint( 0.165f, 0.018f );
			case Role::PanePlate:        return pal::Black( 0.66f );

			case Role::Rim:              return pal::White( 0.05f );
			case Role::Line:
			case Role::LineRegion:       return pal::White( 0.085f );
			case Role::LineControl:      return pal::White( 0.40f );
			case Role::TrackOff:         return pal::White( 0.28f );

			case Role::TextPrimary:
			case Role::TextLabel:        return Hued( 0.985f, 0.004f, 0.0f, 0.97f );
			case Role::TextBody:
			case Role::TextSegInactive:
			case Role::TextStepGlyph:    return Hued( 0.985f, 0.006f, 0.0f, TextLift() >= 2 ? 0.97f : 0.76f );
			case Role::TextMeta:         return Hued( 0.985f, 0.006f, 0.0f, TextLift() >= 1 ? 0.76f : 0.64f );
			case Role::TextKnobOff:      return pal::White( 0.92f );
			case Role::OnPane:           return Pane( 0.96f );
			case Role::OnPane2:          return Pane( 0.74f );
			case Role::OnPane3:          return Pane( 0.58f );

			case Role::AccentBase:
			case Role::AccentValue:
			case Role::AccentText:
			case Role::AccentIcon:
			case Role::AccentGradHi:     return pal::kAccent;
			case Role::AccentHi:         return Hued( 0.89f, 0.7f * C );
			case Role::AccentSeg:        return pal::Accent( 0.24f );
			case Role::Ink:
			case Role::AccentKnob:       return Tint( 0.19f, 0.022f );
			case Role::AccentHandle:     return IM_COL32_WHITE;
			case Role::Selection:        return pal::Accent( 0.13f );
			case Role::SelectionHover:   return pal::Accent( 0.18f );
			case Role::SelectionRail:    return pal::Accent( 0.14f );
			case Role::IconBlock:        return IM_COL32( 0xF3, 0xF4, 0xF6, 255 );

			case Role::DelayWait:        return pal::kAccent;
			case Role::DelayDraw:        return Hued( 0.88f, 0.95f * C, -62.0f );
			case Role::DelayEarly:       return Hued( 0.70f, 1.25f * C, 62.0f );
			case Role::DelayHost:        return pal::White( 0.38f );
			case Role::DelayFrameGen:    return Hued( 0.86f, 1.05f * C, -125.0f );
			case Role::DelayMotionBlur:  return Hued( 0.76f, 1.15f * C, 178.0f );
			case Role::DelaySaved:       return pal::White( 0.42f );

			case Role::Ok:               return kOk;
			case Role::Warn:
			case Role::WarnText:         return kWarn;
			case Role::Danger:           return kDanger;
			case Role::DangerText:       return pal::OklchToImU32( 0.80f, 0.10f, 18.0f );

			case Role::Count:            break;
		}
		return IM_COL32_WHITE;
	}

	ImU32 Accent( float flAlpha )
	{
		return Dim( gamescope::palette::Accent( flAlpha ), s_flDim );
	}

	ImU32 Dim( ImU32 col, float flFactor )
	{
		// Scale the alpha, not the RGB: dimming toward the background is what
		// keeps the measured ratio predictable (SPEC §7.3's disabled row is a
		// measurement of exactly this operation on TextLabel).
		const unsigned nA = ( col >> IM_COL32_A_SHIFT ) & 0xFF;
		const unsigned nNew = (unsigned)( (float)nA * flFactor + 0.5f );
		return ( col & ~( 0xFFu << IM_COL32_A_SHIFT ) ) | ( ( nNew & 0xFF ) << IM_COL32_A_SHIFT );
	}

	ImU32 WithAlpha( ImU32 col, float flAlpha )
	{
		// Clamp first: a caller passing window_opacity straight through must
		// not be able to wrap the alpha byte on an out-of-range slider value.
		const float flClamped = flAlpha < 0.0f ? 0.0f : ( flAlpha > 1.0f ? 1.0f : flAlpha );
		const unsigned nNew = (unsigned)( flClamped * 255.0f + 0.5f );
		return ( col & ~( 0xFFu << IM_COL32_A_SHIFT ) ) | ( ( nNew & 0xFF ) << IM_COL32_A_SHIFT );
	}
}
