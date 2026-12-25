// PeekState.h -- when the menu clears so that the game can be seen: while the right button holds a
// slider whose effect is visible in the game (its row stays), while V is held, and while the picture is
// pressed. No ImGui; UI/Peek.cpp feeds it, tests/test_overlay_ui.cpp tests it.
#pragma once

#include <algorithm>
#include <string>

namespace gamescope::ui::peek
{
	constexpr float kFadeOut  = 0.20f;   // the menu going
	constexpr float kFadeBack = 0.20f;

	class State
	{
	public:
		// Both once per frame for as long as it lasts.
		void Hold( std::string sRow ) { m_bHeld = true; m_sNext = std::move( sRow ); }
		void Look()                   { m_bLook = true; }

		void Step( float flDt, float flFadeOut, float flFadeBack )
		{
			m_bActive = m_bHeld || m_bLook;
			if ( m_bHeld )
				m_sRow = m_sNext;
			else if ( m_bLook )
				m_sRow.clear();
			const float flSeconds = m_bActive ? flFadeOut : flFadeBack;
			const float flStep = flSeconds > 0.0f ? flDt / flSeconds : 1.0f;
			m_flLinear = std::clamp( m_flLinear + ( m_bActive ? flStep : -flStep ), 0.0f, 1.0f );
			if ( m_flLinear <= 0.0f && !m_bActive )
				m_sRow.clear();   // it stays until the menu is back
			m_bHeld = m_bLook = false;
		}

		bool Active() const { return m_bActive; }
		float Amount() const { return m_flLinear * m_flLinear * ( 3.0f - 2.0f * m_flLinear ); }
		const std::string &Row() const { return m_sRow; }
		bool Animating() const { return m_bActive ? m_flLinear < 1.0f : m_flLinear > 0.0f; }

	private:
		std::string m_sRow, m_sNext;
		bool  m_bHeld = false, m_bLook = false, m_bActive = false;
		float m_flLinear = 0.0f;
	};
}
