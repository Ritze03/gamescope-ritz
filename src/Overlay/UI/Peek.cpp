#include "Peek.h"

#include <vector>

#include "Colors.h"
#include "PeekState.h"
#include "Registry.h"
#include "Tokens.h"

#include "../PanelConfig.h"

#include "imgui_internal.h"

namespace gamescope::ui::peek
{
	namespace
	{
		State s_State;
		ImGuiID s_idHeld = 0;    // the control the pointer holds
		ImVec2 s_vPressedAt;

		struct Range { const ImDrawList *pDl; int nFirst, nEnd; };
		std::vector<Range> s_Kept;

		// THE PLATE under the row that stays. A theme restyles it here.
		void DrawPlate( ImDrawList *pDl, const ImVec2 &vMin, const ImVec2 &vMax, float flAmount )
		{
			const float flPadX = Px( tok::kM ), flPadY = Px( tok::kXS ), flRound = Px( 8.0f );
			const ImVec2 a( vMin.x - flPadX, vMin.y - flPadY ), b( vMax.x + flPadX, vMax.y + flPadY );
			const auto Fade = [ flAmount ]( ImU32 col, float flAlpha )
			{
				return ( col & ~IM_COL32_A_MASK ) | ( (ImU32)( flAlpha * flAmount * 255.0f + 0.5f ) << IM_COL32_A_SHIFT );
			};
			pDl->PushClipRectFullScreen();
			pDl->AddRectFilled( a, b, Fade( Col( Role::Surface ), 0.92f ), flRound );
			pDl->AddRect( a, b, Fade( Accent( 1.0f ), 0.55f ), flRound, 0, Hairline() );
			pDl->PopClipRect();
		}
	}

	bool Active()               { return s_State.Active(); }
	float Amount()              { return s_State.Amount(); }
	const std::string &RowKey() { return s_State.Row(); }
	bool Animating()            { return s_State.Animating(); }
	void Reset()                { s_State = State{}; s_idHeld = 0; }

	bool CanDrag( const Entry &entry )
	{
		return entry.IsSeenInGame() && ( entry.GetKind() == Kind::Slider
			|| ( entry.GetKind() == Kind::Composite && !entry.ReadOnly() && entry.GetCompositeKind() != CompositeKind::List ) );
	}

	Row::Row( const std::string &sId, Host eHost, const ImVec2 &vMin, const ImVec2 &vMax, bool bCanDrag )
		: m_sKey( Key( sId, eHost ) ), m_pDl( ImGui::GetWindowDrawList() ), m_nFirstVtx( m_pDl->VtxBuffer.Size )
		, m_idActiveBefore( ImGui::GetActiveID() ), m_bCanDrag( bCanDrag )
	{
		if ( Amount() > 0.0f && m_sKey == s_State.Row() )
			DrawPlate( m_pDl, vMin, vMax, Amount() );
	}

	Row::~Row()
	{
		if ( Amount() > 0.0f && m_sKey == s_State.Row() )
			s_Kept.push_back( { m_pDl, m_nFirstVtx, m_pDl->VtxBuffer.Size } );

		const ImGuiID id = ImGui::GetActiveID();
		// The row's own full-width button takes the press where no control is: not a drag.
		if ( m_bCanDrag && id != 0 && id != m_idActiveBefore && ImGui::IsMouseClicked( ImGuiMouseButton_Left )
			&& PanelConfig_PeekEnabled() )
		{
			s_idHeld = id;
			s_vPressedAt = ImGui::GetIO().MousePos;
			s_State.Press( m_sKey, ImGui::GetTime() );
		}
	}

	Keep::~Keep() { s_Kept.push_back( { m_pDl, m_nFirstVtx, m_pDl->VtxBuffer.Size } ); }

	void KeyStep( const std::string &sId, Host eHost, bool bSeenInGame, bool bMoved )
	{
		if ( bSeenInGame && PanelConfig_PeekEnabled() )
			s_State.KeyStep( Row::Key( sId, eHost ), ImGui::GetTime(), bMoved );
	}

	void Look( const std::string &sKey )
	{
		if ( PanelConfig_PeekEnabled() )
			s_State.Look( sKey );
	}

	void BeginFrame()
	{
		s_Kept.clear();
		const ImGuiIO &io = ImGui::GetIO();
		if ( s_idHeld && ImGui::GetActiveID() == s_idHeld && io.MouseDown[ 0 ] )
		{
			const float dx = io.MousePos.x - s_vPressedAt.x, dy = io.MousePos.y - s_vPressedAt.y;
			s_State.Dragging( dx * dx + dy * dy >= Px( 3.0f ) * Px( 3.0f ) );
		}
		else
			s_idHeld = 0;
		s_State.Step( ImGui::GetTime(), io.DeltaTime,
			MotionDuration( kFadeOut, Motion::Fade ), MotionDuration( kFadeBack, Motion::Fade ) );
	}

	void FadeDrawData( ImDrawData *pData )
	{
		const float flLeft = 1.0f - Amount();
		if ( flLeft >= 1.0f || !pData )
			return;
		const auto Fade = [ flLeft ]( ImDrawVert &v )
		{
			const ImU32 uA = ( v.col >> IM_COL32_A_SHIFT ) & 0xffu;
			v.col = ( v.col & ~IM_COL32_A_MASK ) | ( (ImU32)( (float)uA * flLeft + 0.5f ) << IM_COL32_A_SHIFT );
		};
		for ( ImDrawList *pDl : pData->CmdLists )
		{
			// The ranges of one list come in drawing order and do not overlap.
			int n = 0;
			for ( const Range &r : s_Kept )
			{
				if ( r.pDl != pDl )
					continue;
				for ( ; n < r.nFirst && n < pDl->VtxBuffer.Size; n++ )
					Fade( pDl->VtxBuffer.Data[ n ] );
				n = r.nEnd > n ? r.nEnd : n;
			}
			for ( ; n < pDl->VtxBuffer.Size; n++ )
				Fade( pDl->VtxBuffer.Data[ n ] );
		}
	}
}
