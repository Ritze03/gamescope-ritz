#include "Pictures.h"

#include <algorithm>
#include <charconv>
#include <span>
#include <string_view>
#include <vector>

#include "EffectPreview.h"
#include "HudPreview.h"
#include "Pane.h"
#include "PicturesKit.h"
#include "UiBoxPreview.h"
#include "convar.h"
#include "steamcompmgr.hpp"

namespace gamescope::overlay
{
	using namespace gamescope::ui;

	namespace
	{
		// Height as a share of the width, between two limits in base units.
		ImVec2 Shape( float flWidth, float flShare, float flLow, float flHigh )
		{
			return ImVec2( flWidth, std::floor( std::clamp( flWidth * flShare, Px( flLow ), Px( flHigh ) ) ) );
		}
		// A 16:9 picture with a caption line.
		ImVec2 Screen( float flWidth )
		{
			return ImVec2( flWidth, std::floor( flWidth * 9.0f / 16.0f + Px( tok::kXS ) + pic::LineH() ) );
		}
	}

	ImVec2 Pictures_Size( PictureKind eKind, float flWidth )
	{
		switch ( eKind )
		{
			case PictureKind::Nothing:
			case PictureKind::Count:
				break;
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
			case PictureKind::Hud:
				return ImVec2( flWidth, HudPreview_Height() );
			case PictureKind::LiveCompare:
			case PictureKind::SharpCompare:
			case PictureKind::Crosshair:
			case PictureKind::Zoom:
			case PictureKind::Scaling:
			case PictureKind::ToastPlacement:
				return Screen( flWidth );
			case PictureKind::Delay:       return Shape( flWidth, 0.95f, 250.0f, 420.0f );
			case PictureKind::DelayLine:   return ImVec2( flWidth, pic::LineH( TypeRole::Value ) );
			case PictureKind::Cursor:      return Shape( flWidth, 0.55f, 135.0f, 300.0f );
			case PictureKind::AudioCurve:
			case PictureKind::HdrCurve:    return Shape( flWidth, 0.62f, 150.0f, 320.0f );
			case PictureKind::NullBinds:
			case PictureKind::FrameGen:    return Shape( flWidth, 0.48f, 135.0f, 240.0f );
			case PictureKind::FrameTiming:
			case PictureKind::MotionBlur:
			case PictureKind::TrueSens:    return Shape( flWidth, 0.40f, 120.0f, 210.0f );
			case PictureKind::Autoclicker: return Shape( flWidth, 0.26f, 76.0f, 130.0f );
			default: break;   // declared by a page, no painter yet: the page shows the game
		}
		return ImVec2( 0.0f, 0.0f );
	}

	void Pictures_Draw( PictureKind eKind, const ImRect &rc )
	{
		if ( rc.GetWidth() < 2.0f || rc.GetHeight() < 2.0f )
			return;
		switch ( eKind )
		{
			case PictureKind::Nothing:
			case PictureKind::Count:              break;
			case PictureKind::AdaptiveBrightness: AbPreview_Draw( rc ); break;
			case PictureKind::UiBox:              UiBoxPreview_Draw( rc ); break;
			case PictureKind::LiveCompare:        pic::DrawLiveCompare( rc ); break;
			case PictureKind::Hud:                HudPreview_Draw( rc ); break;
			case PictureKind::SharpCompare:       pic::DrawSharpCompare( rc ); break;
			case PictureKind::Delay:              pic::DrawDelay( rc ); break;
			case PictureKind::DelayLine:          pic::DrawDelayLine( rc ); break;
			case PictureKind::Crosshair:          pic::DrawCrosshair( rc ); break;
			case PictureKind::Zoom:               pic::DrawZoom( rc ); break;
			case PictureKind::Cursor:             pic::DrawCursor( rc ); break;
			case PictureKind::FrameGen:           pic::DrawFrameGen( rc ); break;
			case PictureKind::FrameTiming:        pic::DrawFrameTiming( rc ); break;
			case PictureKind::MotionBlur:         pic::DrawMotionBlur( rc ); break;
			case PictureKind::Scaling:            pic::DrawScaling( rc ); break;
			case PictureKind::AudioCurve:         pic::DrawAudioCurve( rc ); break;
			case PictureKind::HdrCurve:           pic::DrawHdrCurve( rc ); break;
			case PictureKind::NullBinds:          pic::DrawNullBinds( rc ); break;
			case PictureKind::Autoclicker:        pic::DrawAutoclicker( rc ); break;
			case PictureKind::TrueSens:           pic::DrawTrueSens( rc ); break;
			case PictureKind::ToastPlacement:     pic::DrawToastPlacement( rc ); break;
			default: break;
		}
	}

	// ---- the test sheet ---------------------------------------------------------------
	namespace
	{
		struct Test { int nKind; float w, h; std::string sSel; };
		std::vector<Test> s_Tests;

		void PictureCmd( std::span<std::string_view> args )
		{
			const auto Num = [ & ]( size_t i, float fl )
			{
				int n = 0;
				return i < args.size() && std::from_chars( args[ i ].data(), args[ i ].data() + args[ i ].size(), n ).ec == std::errc() ? (float)n : fl;
			};
			const float w = Num( 2, 480.0f ), h = Num( 3, 270.0f );
			if ( args.size() < 2 || args[ 1 ] == "off" )
				s_Tests.clear();
			else if ( args[ 1 ] == "all" )
				for ( int i = 1; i < (int)PictureKind::Count; i++ )
					s_Tests.push_back( { i, w, h, "" } );
			else
				s_Tests.push_back( { std::clamp( (int)Num( 1, 0.0f ), 0, (int)PictureKind::Count - 1 ), w, h, args.size() > 4 ? std::string( args[ 4 ] ) : "" } );
			force_repaint();
		}
		ConCommand cc_overlay_e2_picture( "overlay_e2_picture",
			"Draw a picture (ui::PictureKind, by number) over the open menu at any size in pixels, for "
			"looking at it: overlay_e2_picture \"<number>|all [w] [h] [selected row]\"; each call adds one, \"off\" "
			"removes them. Laid out in rows.", PictureCmd );
	}

	void Pictures_DrawTestSheet()
	{
		if ( s_Tests.empty() )
			return;
		const ImVec2 vScreen = ImGui::GetIO().DisplaySize;
		ImGui::SetNextWindowPos( ImVec2( 0, 0 ) );
		ImGui::SetNextWindowSize( vScreen );
		ImGui::PushStyleColor( ImGuiCol_WindowBg, WithAlpha( Col( Role::Surface ), 1.0f ) );
		if ( ImGui::Begin( "##pictures", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings ) )
		{
			const float g = 10.0f;
			float x = g, y = g, flRow = 0.0f;
			for ( size_t i = 0; i < s_Tests.size(); i++ )
			{
				const Test &t = s_Tests[ i ];
				if ( x > g && x + t.w > vScreen.x )
				{
					x = g;
					y += flRow + g;
					flRow = 0.0f;
				}
				ImGui::PushID( (int)i );
				Pane::Draw( (PictureKind)t.nKind, ImRect( x, y, x + t.w, y + t.h ), t.sSel );
				ImGui::PopID();
				x += t.w + g;
				flRow = std::max( flRow, t.h );
			}
		}
		ImGui::End();
		ImGui::PopStyleColor();
	}
}
