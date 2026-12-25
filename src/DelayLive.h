// Frame generation's hold as a menu shows it: live while the pacer runs behind the open menu,
// the last value of play when only the menu paused it (delayprofile::LiveHold). For the thread
// that draws the overlay; call it in every frame the number is shown, any number of times.
#pragma once

#include "DelayProfile.h"
#include "FrameGen/FrameGenHost.h"

extern uint64_t get_time_in_nanos();

namespace delayprofile
{
	inline LiveHold::Out HoldNow()
	{
		static LiveHold s_Hold;
		const fghost::PacingStatus st = fghost::GetPacingStatus();
		const uint64_t ulNow = get_time_in_nanos();
		// An old status means that nothing drives the pacer (FrameGenHost.h, publishedNs).
		const bool bGenerating = st.valid && st.fgActive && ulNow - st.publishedNs < 1'000'000'000ull;
		return s_Hold.Update( ulNow, fghost::GetConfig().enabled, bGenerating, st.delayMs, Global().Read().flHold );
	}
}
