// Peek.cpp -- see Peek.h.
#include "Peek.h"

#include <vector>

#include "Colors.h"
#include "PeekState.h"
#include "Tokens.h"

namespace gamescope::ui::peek
{
	namespace
	{
		State       s_State;
		std::string s_sCurrent;    // the Row that is alive

		// Vertex ranges that do not fade.
		struct Range { const ImDrawList *pDl; int nFirst, nEnd; };
		std::vector<Range> s_Kept;
	}

	bool Active()    { return s_State.Active(); }
	float Amount()   { return s_State.Amount(); }
	bool Animating() { return s_State.Animating(); }
	void Reset()     { s_State = State{}; }
	void Hold()      { s_State.Hold( s_sCurrent ); }
	void Look()      { s_State.Look(); }

	bool Row::Held( const std::string &sKey ) { return Amount() > 0.0f && !sKey.empty() && sKey == s_State.Row(); }

	Row::Row( const std::string &sKey, const ImVec2 &vMin, const ImVec2 &vMax, const ImVec2 &vPad )
		: m_sKey( sKey ), m_sOuter( s_sCurrent ), m_pDl( ImGui::GetWindowDrawList() ), m_nFirstVtx( m_pDl->VtxBuffer.Size )
	{
		s_sCurrent = sKey;
		if ( !Held( sKey ) )
			return;
		// The plate is wider than the row, and the list may cut the row off.
		m_pDl->PushClipRectFullScreen();
		m_pDl->AddRectFilled( ImVec2( vMin.x - vPad.x, vMin.y - vPad.y ), ImVec2( vMax.x + vPad.x, vMax.y + vPad.y ),
			OverGame( WithAlpha( Col( Role::Palette ), 0.96f * Amount() ) ), Px( 10.0f ) );
		m_pDl->PopClipRect();
	}

	Row::~Row()
	{
		if ( Held( m_sKey ) )
			s_Kept.push_back( { m_pDl, m_nFirstVtx, m_pDl->VtxBuffer.Size } );
		s_sCurrent = m_sOuter;
	}

	Keep::~Keep() { s_Kept.push_back( { m_pDl, m_nFirstVtx, m_pDl->VtxBuffer.Size } ); }

	void BeginFrame()
	{
		s_Kept.clear();
		s_State.Step( ImGui::GetIO().DeltaTime,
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
