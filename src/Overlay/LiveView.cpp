#include "LiveView.h"

#include <algorithm>
#include <cmath>

#include "UI/Colors.h"
#include "UI/Controls.h"
#include "UI/Tokens.h"
#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"   // get_time_in_nanos()

namespace gamescope::overlay
{
	using namespace gamescope::ui;

	namespace
	{
		constexpr uint64_t kStaleNs = 2'000'000'000ull;   // older: not what is running now

		struct Source
		{
			ImTextureData tex[ 2 ];   // before, after
			ImGuiContext *pCtx = nullptr;
			LiveViewFrame_t frame;
			LivePicture pic;
		};
		Source s_Source[ 2 ];
		uint64_t s_ulShownNs = 0;

		void Upload( ImTextureData &tex, const LiveViewFrame_t &f )
		{
			tex.UseColors = true;
			ImTextureDataQueueUpload( &tex, 0, 0, (int)f.uW, (int)f.uH );
		}
	}

	const LivePicture &LiveView_Get( LiveSource eSource, float flCenterX, float flCenterY )
	{
		Source &s = s_Source[ (int)eSource ];
		const LiveViewSlot eSlot = eSource == LiveSource::Crop ? LiveViewSlot::Crop : LiveViewSlot::Whole;
		const uint64_t ulNow = get_time_in_nanos();
		s_ulShownNs = ulNow;

		if ( s.pCtx != ImGui::GetCurrentContext() )
		{
			for ( ImTextureData &t : s.tex )
			{
				if ( !t.Pixels )
					t.Create( ImTextureFormat_RGBA32, kLiveViewMaxW, kLiveViewMaxH );
				ImGui::RegisterUserTexture( &t );
			}
			s.pCtx = ImGui::GetCurrentContext();
		}

		vulkan_live_view_request( eSlot, flCenterX, flCenterY );
		if ( vulkan_live_view_fetch( eSlot, &s.frame, s.tex[ 0 ].Pixels, s.tex[ 1 ].Pixels, s.tex[ 0 ].GetPitch() ) )
		{
			Upload( s.tex[ 0 ], s.frame );
			if ( s.frame.bAfter )
				Upload( s.tex[ 1 ], s.frame );
		}

		LivePicture &p = s.pic;
		p.bReady = s.frame.ulGeneration && ulNow - s.frame.ulCapturedNs < kStaleNs;
		switch ( vulkan_live_view_state( eSlot ) )
		{
			case LiveViewState::Hdr:         p.pszReason = "Not available while the game shows HDR."; break;
			case LiveViewState::Unsupported: p.pszReason = "Not available for this game's picture format."; break;
			default:                         p.pszReason = "Waiting for a game frame."; break;
		}
		p.texBefore = s.tex[ 0 ].GetTexRef();
		p.texAfter = s.tex[ s.frame.bAfter ? 1 : 0 ].GetTexRef();
		p.uvMax = ImVec2( (float)s.frame.uW / kLiveViewMaxW, (float)s.frame.uH / kLiveViewMaxH );
		p.nWidth = (int)s.frame.uW;
		p.nHeight = (int)s.frame.uH;
		p.nGameWidth = (int)s.frame.uGameW;
		p.nGameHeight = (int)s.frame.uGameH;
		p.bEffects = s.frame.bAfter;
		return p;
	}

	ImRect LiveView_DrawCompare( const ImRect &rc, float flSplit, LiveSource eSource )
	{
		const LivePicture &p = LiveView_Get( eSource );
		ImDrawList *pDl = ImGui::GetWindowDrawList();
		pDl->AddRectFilled( rc.Min, rc.Max, Col( Role::SurfaceRaised ) );
		if ( !p.bReady || p.nWidth <= 0 || p.nHeight <= 0 )
		{
			DrawText( rc, TypeRole::Meta, Col( Role::TextMeta ), p.pszReason, TextAlign::Center );
			pDl->AddRect( rc.Min, rc.Max, Col( Role::Line ) );
			return rc;
		}

		// The part of the picture shown, in its own pixels, and the size it gets.
		ImVec2 vPart( (float)p.nWidth, (float)p.nHeight ), vSize;
		if ( eSource == LiveSource::Crop )
			vSize = vPart = ImVec2( std::floor( std::min( rc.GetWidth(), vPart.x ) ), std::floor( std::min( rc.GetHeight(), vPart.y ) ) );
		else
		{
			const float flFit = std::min( rc.GetWidth() / vPart.x, rc.GetHeight() / vPart.y );
			vSize = ImVec2( vPart.x * flFit, vPart.y * flFit );
		}
		const ImVec2 vMin( std::floor( rc.GetCenter().x - vSize.x * 0.5f ), std::floor( rc.GetCenter().y - vSize.y * 0.5f ) );
		const ImRect r( vMin, ImVec2( vMin.x + vSize.x, vMin.y + vSize.y ) );
		const ImVec2 vTexel( p.uvMax.x / (float)p.nWidth, p.uvMax.y / (float)p.nHeight );
		const ImVec2 uv0( std::floor( ( (float)p.nWidth - vPart.x ) * 0.5f ) * vTexel.x, std::floor( ( (float)p.nHeight - vPart.y ) * 0.5f ) * vTexel.y );
		const ImVec2 uv1( uv0.x + vPart.x * vTexel.x, uv0.y + vPart.y * vTexel.y );

		flSplit = std::clamp( flSplit, 0.0f, 1.0f );
		const float w = std::floor( r.GetWidth() * flSplit ), x = r.Min.x + w, u = uv0.x + ( uv1.x - uv0.x ) * w / std::max( 1.0f, r.GetWidth() );
		if ( flSplit > 0.0f )
			pDl->AddImage( p.texBefore, r.Min, ImVec2( x, r.Max.y ), uv0, ImVec2( u, uv1.y ) );
		if ( flSplit < 1.0f )
			pDl->AddImage( p.texAfter, ImVec2( x, r.Min.y ), r.Max, ImVec2( u, uv0.y ), uv1 );
		if ( flSplit > 0.0f && flSplit < 1.0f )
			pDl->AddLine( ImVec2( x, r.Min.y ), ImVec2( x, r.Max.y ), Accent( 1.0f ), std::max( 1.0f, Px( 1.0f ) ) );
		pDl->AddRect( rc.Min, rc.Max, Col( Role::Line ) );
		return r;
	}

	bool LiveView_WantsFrame() { return s_ulShownNs && get_time_in_nanos() - s_ulShownNs < 100'000'000ull; }
}
