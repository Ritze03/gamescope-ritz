// Peek.h -- clears the menu while one looks at the game, and keeps the row that is being changed on a
// plate where it was. Works on the finished draw data: nothing is drawn twice. See superdoc/features/peek.md.
#pragma once

#include "imgui.h"

#include <string>

namespace gamescope::ui::peek
{
	bool  Active();                    // going, or gone
	float Amount();                    // 0 the menu .. 1 only the game and the row, eased
	bool  Animating();                 // wants another frame

	// Around the drawing of one row or slider block. While it is the held one it lies on a plate,
	// flPad px larger than the rectangle, and does not fade.
	class Row
	{
	public:
		Row( const std::string &sKey, const ImVec2 &vMin, const ImVec2 &vMax, const ImVec2 &vPad );
		~Row();
		Row( const Row & ) = delete;
		Row &operator=( const Row & ) = delete;
		static bool Held( const std::string &sKey );   // it is the one that stays

	private:
		std::string m_sKey, m_sOuter;
		ImDrawList *m_pDl;
		int         m_nFirstVtx;
	};

	// Whatever is drawn while this lives does not fade (the HUD, the crosshair).
	class Keep
	{
	public:
		explicit Keep( ImDrawList *pDl ) : m_pDl( pDl ), m_nFirstVtx( pDl->VtxBuffer.Size ) {}
		~Keep();
		Keep( const Keep & ) = delete;
		Keep &operator=( const Keep & ) = delete;

	private:
		ImDrawList *m_pDl;
		int         m_nFirstVtx;
	};

	void Hold();                          // the right button drags a slider of the Row that is alive now
	void Look();                          // V is down, or the picture is pressed
	void BeginFrame();                    // before the menu draws; once per frame
	void FadeDrawData( ImDrawData *p );   // after ImGui::Render()
	void Reset();                         // the menu is gone
}
