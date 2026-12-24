# The live game picture in the menu

The running game as a texture inside the settings overlay: without the menu, the blur and the
darkening, before the scaling to the screen, and both without and with the Shaders effects
(2026-12-24). Used today by the picture of Shaders > *Preview (split screen)*
(`PictureKind::LiveCompare`); API and example in [THEME-API.md](../ui/THEME-API.md).

- **What:** *Whole* is the frame averaged down by a whole factor to at most 640 x 400; *Crop* is up to
  640 x 400 game pixels around a chosen point, one to one. Both can be shown at once. The picture is the
  one before upscaling, so FSR/NIS are **not** in it (for that, see [peek.md](peek.md)).
- **Where:** `live_view_record()` in `src/rendervulkan.cpp`, called in `vulkan_composite()` after
  the effects pass and before zoom, scaling and blur, with the shader of the UI-protection box
  (`cs_fg_crop.comp`): one small dispatch and copy per half.
- **When:** only while `LiveView_Get()` is called every frame (the request lapses after 0.25 s), at most
  ten times a second. The result is read a paint later, when the GPU is known to be done
  (`completedSeqNo()`); nothing waits. `Why` a copy through the CPU and not the game's texture itself:
  the overlay draws on the other queue, before the composite, and the game's buffer belongs to the
  game; sharing it would need cross-queue synchronisation on every game frame.
- **A still game** gets no new frames, so while the picture is shown the overlay asks for repaints.
- **Not available** for HDR games and video formats (YCbCr): the reason is drawn instead.
- Screenshots and DRM's partial composite are skipped. While a picture is wanted, the pre-emptively
  upscaled copy of a frame is not used (`paint_window_commit()`): the effects are already in it, and a
  paused game would never bring a raw frame.
- ReShade effects and generated frames are part of "before", as they come earlier in the frame.
