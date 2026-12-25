#include "steamcompmgr_shared.hpp"
#include "Utils/NonCopyable.h"

#include <memory>
#include <optional>
#include "main.hpp"
#include "rendervulkan.hpp"

class CVulkanTexture;

namespace gamescope
{
	class CTimeline;
}

struct UpscaledTexture_t
{
	GamescopeUpscaleFilter eFilter{};
	GamescopeUpscaleScaler eScaler{};
	uint32_t uOutputWidth = 0;
	uint32_t uOutputHeight = 0;
	gamescope::Rc<CVulkanTexture> pTexture{};
	VkColorSpaceKHR colorspace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	// Baked into the picture, so a moved slider must not reuse it.
	int nSharpness = 0;
};

struct commit_t final : public gamescope::RcObject, public gamescope::IWaitable, public gamescope::NonCopyable
{
	commit_t();
    ~commit_t();

	GamescopeAppTextureColorspace colorspace() const;

	// For waitable:
	int GetFD() final;
	void OnPollIn() final;
	void Signal();
	void OnPollHangUp() final;

	bool IsPerfOverlayFIFO();

	// Returns true if we had a fence that was closed.
	bool CloseFenceInternal();
	void SetFence( int nFence, bool bMangoNudge, CommitDoneList_t *pDoneCommits );

	bool ShouldPreemptivelyUpscale();

	struct wlr_buffer *buf = nullptr;
	gamescope::Rc<CVulkanTexture> vulkanTex;
	std::optional<UpscaledTexture_t> upscaledTexture;

	gamescope::Rc<CVulkanTexture> GetTexture( GamescopeUpscaleFilter eFilter, GamescopeUpscaleScaler eScaler, GamescopeAppTextureColorspace &colorspace )
	{
		if ( upscaledTexture &&
			 upscaledTexture->eFilter == eFilter &&
			 upscaledTexture->eScaler == eScaler &&
			 upscaledTexture->nSharpness == g_upscaleFilterSharpness &&
			 upscaledTexture->uOutputWidth == g_nOutputWidth &&
			 upscaledTexture->uOutputHeight == g_nOutputHeight )
		{
			colorspace = VkColorSpaceToGamescopeAppTextureColorSpace( upscaledTexture->pTexture->format(), upscaledTexture->colorspace );
			return upscaledTexture->pTexture;
		}

		colorspace = this->colorspace();
		return vulkanTex;
	}

	uint64_t commitID = 0;
	bool done = false;
	bool async = false;
	bool fifo = false;
	bool is_steam = false;
	uint32_t appID = 0;
	std::optional<wlserver_vk_swapchain_feedback> feedback = std::nullopt;

	uint64_t win_seq = 0;
	struct wlr_surface *surf = nullptr;
	std::vector<struct wl_resource*> presentation_feedbacks;

	std::optional<uint32_t> present_id = std::nullopt;
	uint64_t desired_present_time = 0;
	uint64_t earliest_present_time = 0;
	uint64_t present_margin = 0;
	uint64_t present_time = 0;

	// This fork: the explicit-sync facts of this commit, for the duplicate release point check in
	// update_wayland_res() and frame generation's stale-frame diagnostics (FrameGen_CommitFacts()).
	// The release TIMELINE and value only, never the release point object: holding that would change
	// when the game gets its buffer back (it signals when its last owner lets go).
	std::shared_ptr<gamescope::CTimeline> pReleaseTimeline;
	uint64_t ulReleasePoint = 0;
	uint64_t ulReceivedNs = 0;        // update_wayland_res() took it
	uint64_t ulDoneNs = 0;            // handle_done_commit() made it the window's newest done commit
	bool bExplicitSync = false;       // had an acquire point
	bool bReadyAtCommit = false;      // its acquire point was already signalled when it was received
	bool bRecommit = false;           // the same buffer AND release point as a commit still queued (no new buffer)
	uint64_t ulReadyPass = 0;         // `status:` counter: main-loop pass that imported it already signalled, else 0
	bool bReadyInTick = false;        // ... and that pass was woken by the refresh timer (delay profiler)

	std::mutex m_WaitableCommitStateMutex;
	int m_nCommitFence = -1;
	bool m_bMangoNudge = false;
	CommitDoneList_t *m_pDoneCommits = nullptr; // I hate this
};