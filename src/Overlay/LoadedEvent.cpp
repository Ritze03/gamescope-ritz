// The default painter of the "loaded" event: the launch toast. See LoadedEvent.h.
#include "LoadedEvent.h"

#include "Fonts.h"
#include "Palette.h"

#include <cfloat>

namespace gamescope
{
	namespace
	{
		// Unscaled sizes, multiplied by LoadedEvent::flScale. The user's UI scale
		// does not count: the toast belongs to the launch, not to the menu.
		constexpr float kTitlePx = 20.0f;   // Style::Hero
		constexpr float kHintPx  = 13.0f;   // Style::Meta

		// Short on purpose, about 2.6 s in all: it appears over the game at every
		// launch, so anything slow or loud irritates by the tenth time.
		constexpr float kInSec = 0.280f, kHoldSec = 1.800f, kOutSec = 0.550f;

		float EaseOut( float t ) { const float u = 1.0f - t; return 1.0f - u * u * u; }

		// Not an ImGui window: no title bar, no focus, no input. Every colour
		// carries the toast's own alpha, because the layer's opacity may belong to
		// the settings overlay in the same frame.
		void PaintToast( ImDrawList *pDrawList, const LoadedEvent &ev )
		{
			const float s = ev.flScale;
			const float flAlpha = EaseOut( ev.flIn ) * ( 1.0f - ev.flOut );
			if ( flAlpha <= 0.0f )
				return;

			// Down into place on the way in (the fade's own curve, so both read as
			// one movement), a slight drift up on the way out.
			const float flSlideY = !ev.bMove ? 0.0f
				: ( ev.flOut > 0.0f ? -8.0f * ev.flOut : ( 1.0f - EaseOut( ev.flIn ) ) * -18.0f ) * s;

			const float flCardWidth = 480.0f * s;
			const float flPadX = 22.0f * s, flPadTop = 16.0f * s;
			const char *pszTitle = "GAMESCOPE-RITZ ACTIVE";
			// ONE chord only (D22, issue #98): a toast that lists every way in
			// teaches none of them. It is the live binding, not a literal, so it
			// cannot name a chord the user has rebound.
			const char *pszHint = "opens the settings overlay";

			ImFont *pTitleFont = fonts::Get( fonts::Style::Hero );
			ImFont *pHintFont  = fonts::Get( fonts::Style::Meta );
			const float flTitle = fonts::RasterSize( kTitlePx * s );
			const float flHint  = fonts::RasterSize( kHintPx * s );
			const ImVec2 titleSize  = pTitleFont->CalcTextSizeA( flTitle, FLT_MAX, 0.0f, pszTitle );
			const ImVec2 hotkeySize = pHintFont->CalcTextSizeA( flHint, FLT_MAX, 0.0f, ev.pszHotkey );
			const ImVec2 hintSize   = pHintFont->CalcTextSizeA( flHint, FLT_MAX, 0.0f, pszHint );

			const float flUnderlineY = flPadTop + titleSize.y + 10.0f * s;
			const float flHintY = flUnderlineY + 12.0f * s;
			const float flCardHeight = flHintY + hintSize.y + 14.0f * s;

			const ImVec2 cardMin( ( ev.vScreen.x - flCardWidth ) * 0.5f, 56.0f * s + flSlideY );
			const ImVec2 cardMax( cardMin.x + flCardWidth, cardMin.y + flCardHeight );

			// Surface fill and hairline border: the overlay's own tokens, so this
			// reads as the same product.
			pDrawList->AddRectFilled( cardMin, cardMax, palette::Black( 0.35f * flAlpha ), 4.0f * s );
			pDrawList->AddRectFilled( cardMin, cardMax, IM_COL32( 0x09, 0x0A, 0x0C, (int)( 0.90f * flAlpha * 255.0f + 0.5f ) ), 4.0f * s );
			pDrawList->AddRect( cardMin, cardMax, palette::White( 0.10f * flAlpha ), 4.0f * s );

			const float flDot = 6.0f * s;
			const ImVec2 dotMin( cardMin.x + flPadX, cardMin.y + flPadTop + titleSize.y * 0.5f - flDot * 0.5f );
			pDrawList->AddRectFilled( dotMin, ImVec2( dotMin.x + flDot, dotMin.y + flDot ), palette::Accent( flAlpha ) );
			pDrawList->AddText( pTitleFont, flTitle, ImVec2( dotMin.x + flDot + 10.0f * s, cardMin.y + flPadTop ),
				palette::Text( 0.94f * flAlpha ), pszTitle );

			// The accent line grows in from the left, a little longer than the slide.
			const float flGrow = ev.bMove ? std::clamp( ev.flSeconds / ( kInSec + 0.260f ), 0.0f, 1.0f ) : 1.0f;
			pDrawList->AddRectFilled( ImVec2( cardMin.x + flPadX, cardMin.y + flUnderlineY ),
				ImVec2( cardMin.x + flPadX + ( flCardWidth - flPadX * 2.0f ) * flGrow, cardMin.y + flUnderlineY + 2.0f * s ),
				palette::Accent( 0.85f * flAlpha ) );

			const ImVec2 hotkeyPos( cardMin.x + flPadX, cardMin.y + flHintY );
			pDrawList->AddText( pHintFont, flHint, hotkeyPos, palette::Accent( 0.9f * flAlpha ), ev.pszHotkey );
			pDrawList->AddText( pHintFont, flHint, ImVec2( hotkeyPos.x + hotkeySize.x + 8.0f * s, hotkeyPos.y ),
				palette::Text( 0.55f * flAlpha ), pszHint );
		}

		void WarmToast( ImDrawList *pDrawList, float flWrapWidth, float flScale )
		{
			fonts::WarmGlyphs( pDrawList, fonts::Get( fonts::Style::Hero ), fonts::RasterSize( kTitlePx * flScale ), flWrapWidth );
			fonts::WarmGlyphs( pDrawList, fonts::Get( fonts::Style::Meta ), fonts::RasterSize( kHintPx * flScale ), flWrapWidth );
		}
	}

	const LoadedPainter &GetLoadedPainter()
	{
		static constexpr LoadedPainter kToast{ kInSec, kHoldSec, kOutSec, &PaintToast, &WarmToast };
		return kToast;
	}
}
