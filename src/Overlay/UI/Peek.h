// Peek -- the menu gets out of the way while a value whose effect is visible in the game
// is being changed (2026-12-24, superdoc/features/peek.md).
//
// While it is active the whole menu, the background blur and the darkening fade out and only
// the row being changed stays, on a small plate. A blurred background replaces FSR/NIS in
// the composite, so with it gone the real, sharpened picture is there to judge.
//
// Triggers: dragging a slider or a colour; changing a value by key from the second
// repeat on; both only in rows marked SeenInGame() (Registry.h); and holding V.
//
// FOR A PAINTER: put a peek::Row around every place that draws a row, nothing else.
// It finds out by itself that its control was grabbed, draws the plate, and what is
// drawn inside it is what stays. Everything else of the frame fades without knowing.
#pragma once

#include <string>

#include "imgui.h"

namespace gamescope::ui
{
	class Entry;

	namespace peek
	{
		// ---- what a theme reads ------------------------------------------
		bool  Active();                    // going, or gone
		float Amount();                    // 0 the menu .. 1 only the game and the row, eased
		const std::string &RowKey();       // Row::Key() of the row that stays; "" = none

		// ---- what a painter does -----------------------------------------
		enum class Host : char { Sheet = 's', Inspector = 'i', Launcher = 'l' };

		// Whether this declaration may start a peek: its effect is visible in the game, and it
		// is a thing one drags (a slider, a colour, an anchor).
		bool CanDrag( const Entry &entry );

		// Everything drawn into the current window between construction and destruction is
		// one row at rcRow. The same setting can be on screen twice, hence the host.
		class Row
		{
		public:
			Row( const std::string &sId, Host eHost, const ImVec2 &vMin, const ImVec2 &vMax, bool bCanDrag );
			~Row();
			Row( const Row & ) = delete;
			Row &operator=( const Row & ) = delete;
			static std::string Key( const std::string &sId, Host eHost ) { return (char)eHost + sId; }

		private:
			std::string m_sKey;
			ImDrawList *m_pDl;
			int         m_nFirstVtx;
			ImGuiID     m_idActiveBefore;
			bool        m_bCanDrag;
		};

		// What is drawn into pDl inside its lifetime never fades (the pointer).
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

		// ---- what the shell and the frame builder call ---------------------
		void KeyStep( const std::string &sId, Host eHost, bool bSeenInGame, bool bMoved );   // a key stepped a value
		void Look( const std::string &sKey );                                   // V is down this frame
		void BeginFrame();                    // before the menu draws; once per frame
		bool Animating();                     // wants another frame
		void FadeDrawData( ImDrawData *p );   // after ImGui::Render()
		void Reset();                         // the menu is gone
	}
}
