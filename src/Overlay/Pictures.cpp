#include "Pictures.h"

#include <algorithm>

#include "EffectPreview.h"
#include "HudPreview.h"
#include "LiveView.h"
#include "UiBoxPreview.h"
#include "UI/Colors.h"
#include "UI/Tokens.h"

namespace gamescope::overlay
{
	using namespace gamescope::ui;

	namespace
	{
		void DrawLiveCompare( const ImRect &rc )
		{
			const float flCaptionH = MeasureText( TypeRole::Meta, "Ag" ).y;
			const ImRect rcImage( rc.Min, ImVec2( rc.Max.x, rc.Max.y - flCaptionH - Px( tok::kS ) ) );
			LiveView_DrawCompare( rcImage, 0.5f );
			const ImRect rcCaption( rc.Min.x, rc.Max.y - flCaptionH, rc.Max.x, rc.Max.y );
			DrawText( rcCaption, TypeRole::Meta, Col( Role::TextMeta ), "Without effects", TextAlign::Left );
			DrawText( rcCaption, TypeRole::Meta, Col( Role::TextMeta ), "With effects", TextAlign::Right );
		}
	}

	ImVec2 Pictures_Size( PictureKind eKind, float flWidth )
	{
		switch ( eKind )
		{
			case PictureKind::Nothing: break;
			case PictureKind::AdaptiveBrightness:
			{
				// 240 logical px, so the picture is 135 tall and the whole block 153: it
				// sits ABOVE the params and pushes them down; 320 left three of eight
				// visible at 1280x720, 240 leaves four and is still legible enough to
				// judge tone on (shader-effects.md).
				const float flW = std::min( flWidth, Px( 240.0f ) );
				return ImVec2( flW, controls::ComparePreviewHeight( flW ) );
			}
			case PictureKind::UiBox:
				return ImVec2( flWidth, UiBoxPreview_Height( flWidth ) );
			case PictureKind::LiveCompare:
				return ImVec2( flWidth, flWidth * 9.0f / 16.0f + Px( tok::kS ) + MeasureText( TypeRole::Meta, "Ag" ).y );
			case PictureKind::Hud:
				return ImVec2( flWidth, HudPreview_Height() );
		}
		return ImVec2( 0.0f, 0.0f );
	}

	void Pictures_Draw( PictureKind eKind, const ImRect &rc )
	{
		switch ( eKind )
		{
			case PictureKind::Nothing:            break;
			case PictureKind::AdaptiveBrightness: AbPreview_Draw( rc ); break;
			case PictureKind::UiBox:              UiBoxPreview_Draw( rc ); break;
			case PictureKind::LiveCompare:        DrawLiveCompare( rc ); break;
			case PictureKind::Hud:                HudPreview_Draw( rc ); break;
		}
	}
}
