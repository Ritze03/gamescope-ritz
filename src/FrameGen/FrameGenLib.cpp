// The FrameGen library's single translation unit (subprojects/FrameGen/gpu/
// framegen.cpp, a pinned submodule we must not edit), compiled as part of
// gamescope. A relative #include rather than a file in src/meson.build because
// meson's sandbox will not hand a file under subprojects/ to the parent project
// (see the note above `framegen_shaders` in src/meson.build). The `<name>_spv.h`
// headers framegen.cpp includes are generated into this build directory.
//
// The per-format variants (`<name>_rgb10_spv.h`, `<name>_f16_spv.h`) are found by
// framegen.cpp with `__has_include`. A header that did not exist when an object was
// compiled is not in that object's dependency file, so an INCREMENTAL build dir from
// before the variants were added would keep a library that "does not have" them
// (init() then says "the shader variants of this format are not built into the
// library"). This file is the one place to touch when the variant set changes: the
// edit forces the one recompile. Variants built: rgb10, f16 (NV12 / P010 are not), each including the four MotionVersion::V2
// synthesis shaders (v2_morph, v2_morph_s, v2_qmorph, v2_qmorph_s) and MotionVersion::Learned's duplicate test and static guard
// (ml_dup, ml_guard) and MotionVersion::V3's two colour-reading passes (v3_planes, v3_synth; added 2026-11-19; V3's other
// 14 shaders are plain, unconditional includes). MotionVersion::Learned itself needs the eight ml_* shaders (ml_dup, ml_reduce, ml_pyr, ml_match, ml_conv, ml_out, ml_zero, ml_guard) plus
// the generated ml_weights.h holding the one net, e2v5 (src/meson.build); with any missing the library compiles but refuses
// Learned at init().
// MotionVersion::V4 (2026-12-22): its ten v4_* passes, v3_occl/fill/project/synth_4 and v3_synth_4b are plain, unconditional includes;
// v3_synth_4_rgb10, v3_synth_4_f16 and v3_synth_4b_rgb10 are probed.
// The mouse turn (Settings::mouseTurn, Mouse warp): v4_hold, v4_turnfit, v4_sure and v4_turn are plain, unconditional includes (14 v4_*
// passes in all); v4_turn_rgb10 and v4_turn_f16 are probed, and without one the turn is inactive in that format.
#include "../../subprojects/FrameGen/gpu/framegen.cpp"
