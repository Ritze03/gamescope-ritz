// When the menu gets out of the way (Peek.h has the whole feature). Pure, times in
// seconds come in with the call; tests/test_theme_api.cpp.
#pragma once

#include <algorithm>
#include <string>

namespace gamescope::ui::peek
{
	constexpr double kHoldBeforePeek = 0.15;   // a held control that does not move yet
	constexpr double kKeyRunGap      = 0.35;   // key steps closer than this are one run
	constexpr int    kKeySteps       = 3;      // the press and two repeats
	constexpr double kAfterLastKey   = 0.6;    // then the menu comes back
	constexpr float  kFadeOut        = 0.12f;  // the menu going
	constexpr float  kFadeBack       = 0.18f;

	class State
	{
	public:
		// The pointer took hold of a row's slider or colour.
		void Press( std::string sRow, double flNow ) { m_sPressRow = std::move( sRow ); m_flPressAt = flNow; m_bMoved = false; m_bWaiting = true; m_bStillHeld = true; }
		// Every frame while it is held; bMoved = the pointer has moved since Press().
		void Dragging( bool bMoved ) { m_bMoved |= bMoved; m_bStillHeld = true; }
		// One step of a value by key. At the end of the range nothing moves any more, which
		// starts no run but does not end one either: the key is still held.
		void KeyStep( const std::string &sRow, double flNow, bool bMoved = true )
		{
			const bool bRun = sRow == m_sKeyRow && flNow - m_flKeyAt <= kKeyRunGap;
			if ( !bMoved && !bRun )
				return;
			m_nKeySteps = bRun ? m_nKeySteps + 1 : 1;
			m_sKeyRow = sRow;
			m_flKeyAt = flNow;
			m_bWaiting = true;
		}
		// Every frame while the "look at the game" key is down; sRow may be "".
		void Look( std::string sRow ) { m_bLook = true; m_sLookRow = std::move( sRow ); }

		// Once per frame after the calls above. The fades are 0 with animations off.
		void Step( double flNow, float flDt, float flFadeOut, float flFadeBack )
		{
			if ( !m_bStillHeld )
				m_sPressRow.clear();
			const bool bKeys = m_nKeySteps >= kKeySteps && flNow - m_flKeyAt <= kAfterLastKey;
			const bool bDrag = !m_sPressRow.empty() && ( m_bMoved || flNow - m_flPressAt >= kHoldBeforePeek );
			m_bWaiting = ( !m_sPressRow.empty() && !bDrag ) || flNow - m_flKeyAt <= kAfterLastKey;
			m_bActive = bDrag || bKeys || m_bLook;
			// The row stays while the menu comes back, so it does not blink.
			if ( m_bActive )
				m_sRow = bDrag ? m_sPressRow : bKeys ? m_sKeyRow : m_sLookRow;
			const float flSeconds = m_bActive ? flFadeOut : flFadeBack;
			const float flStep = flSeconds > 0.0f ? flDt / flSeconds : 1.0f;
			m_flLinear = std::clamp( m_flLinear + ( m_bActive ? flStep : -flStep ), 0.0f, 1.0f );
			if ( m_flLinear <= 0.0f && !m_bActive )
				m_sRow.clear();
			m_bStillHeld = m_bLook = false;
		}

		bool Active() const { return m_bActive; }
		// 0 = the menu, 1 = the game and one row. Eased.
		float Amount() const { return m_flLinear * m_flLinear * ( 3.0f - 2.0f * m_flLinear ); }
		const std::string &Row() const { return m_sRow; }
		// Something changes by itself, so another frame is needed.
		bool Animating() const { return m_bWaiting || ( m_bActive ? m_flLinear < 1.0f : m_flLinear > 0.0f ); }

	private:
		std::string m_sPressRow, m_sKeyRow, m_sLookRow, m_sRow;
		double m_flPressAt = 0.0, m_flKeyAt = -1e9;
		int    m_nKeySteps = 0;
		bool   m_bMoved = false, m_bStillHeld = false, m_bLook = false, m_bActive = false, m_bWaiting = false;
		float  m_flLinear = 0.0f;
	};
}
