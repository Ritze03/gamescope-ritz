dep_xdamage = dependency('xdamage')
dep_xcomposite = dependency('xcomposite')
dep_xcursor = dependency('xcursor')
dep_xrender = dependency('xrender')
dep_xext = dependency('xext')
dep_xfixes = dependency('xfixes')
dep_xxf86vm = dependency('xxf86vm')
dep_xtst = dependency('xtst')
dep_xres = dependency('xres')
dep_xmu = dependency('xmu')
dep_xi = dependency('xi')

drm_dep = dependency('libdrm', version: '>= 2.4.113', required: get_option('drm_backend'))
eis_dep = dependency('libeis-1.0', required : get_option('input_emulation'))

wayland_server = dependency('wayland-server', version: '>=1.21')
wayland_protos = dependency('wayland-protocols', version: '>=1.17')
xkbcommon = dependency('xkbcommon')
thread_dep = dependency('threads')
cap_dep = dependency('libcap', required: get_option('rt_cap'))
epoll_dep = dependency('epoll-shim', required: false)
sdl2_dep = dependency('SDL2', required: get_option('sdl2_backend'))
avif_dep = dependency('libavif', version: '>=1.0.0', required: get_option('avif_screenshots'))
pixman_dep = dependency('pixman-1')
udev_dep = dependency('libudev')

# Prefer a system wlroots-0.20, then a system wlroots-0.19, then the pinned
# submodule (0.20.2). Separate probes rather than dependency()'s multi-name
# form: the two minors need different version ranges, and multi-name needs
# meson >=0.60 while this project declares >=0.58.
# ponytail: system-only 0.19 support. If a 0.19 submodule is ever needed,
# add a second wrap and a version option then, not now.
wlroots_dep = dependency('wlroots-0.20', version: ['>= 0.20.0', '< 0.21.0'], required: false)
if not wlroots_dep.found()
  wlroots_dep = dependency('wlroots-0.19', version: ['>= 0.19.0', '< 0.20.0'], required: false)
endif
if not wlroots_dep.found()
  wlroots_dep = dependency(
    'wlroots-0.20',
    version: ['>= 0.20.0', '< 0.21.0'],
    fallback: 'wlroots',
    default_options: ['default_library=static', 'examples=false', 'xwayland=enabled', 'backends=libinput', 'renderers=[]', 'allocators=[]', 'session=enabled'],
  )
endif

displayinfo_dep = dependency(
  'libdisplay-info',
  version: ['>= 0.0.0', '< 0.4.0'],
  fallback: 'libdisplay-info',
  default_options: ['default_library=static'],
)

libdecor_dep = dependency('libdecor-0')

glsl_compiler = find_program('glslang', 'glslangValidator', native: true)

# Use --depfile to rebuild shaders when included files have changed. Sadly debian based
# distros don't have up-to-date glslang so we need to check for support first.
if run_command(glsl_compiler, ['--version', '--depfile', 'dummy.dep'], check: false).returncode() == 0
  glsl_generator = generator(
    glsl_compiler,
    output    : ['@BASENAME@.h'],
    arguments : ['-V', '@INPUT@', '--vn', '@BASENAME@', '-o', '@OUTPUT@', '--depfile', '@DEPFILE@', '--quiet'],
    depfile   : '@BASENAME@.h.d',
  )
else
  glsl_generator = generator(
    glsl_compiler,
    output    : ['@BASENAME@.h'],
    arguments : ['-V', '@INPUT@', '--vn', '@BASENAME@', '-o', '@OUTPUT@'],
  )
endif

shader_src = [
  'shaders/cs_composite_blit.comp',
  'shaders/cs_composite_blur.comp',
  'shaders/cs_composite_blur_cond.comp',
  'shaders/cs_composite_rcas.comp',
  'shaders/cs_downscale.comp',
  'shaders/cs_easu.comp',
  'shaders/cs_easu_fp16.comp',
  'shaders/cs_effects_bloom_blurh.comp',
  'shaders/cs_effects_bloom_blurv.comp',
  'shaders/cs_effects_bloom_down.comp',
  'shaders/cs_zoom.comp',
  'shaders/cs_effects_layer0.comp',
  'shaders/cs_effects_measure.comp',
  'shaders/cs_effects_preview.comp',
  'shaders/cs_effects_sharp_edges.comp',
  'shaders/cs_effects_v2_down.comp',
  'shaders/cs_effects_v2_box1.comp',
  'shaders/cs_effects_v2_box2.comp',
  'shaders/cs_effects_v2_box1_fine.comp',
  'shaders/cs_effects_v2_box2_fine.comp',
  'shaders/cs_gaussian_blur_horizontal.comp',
  'shaders/cs_blur_small.comp',
  'shaders/cs_nis.comp',
  'shaders/cs_nis_fp16.comp',
  'shaders/cs_rgb_to_nv12.comp',
  'shaders/cs_fg_copy.comp',
  'shaders/cs_fg_crop.comp',
  'shaders/cs_fg_stale_probe.comp',
  'shaders/cs_overlay.comp',
]

spirv_shaders = glsl_generator.process(shader_src)

# FRAME GENERATION (FrameGen library, subprojects/FrameGen, pinned submodule).
# Compiled straight into gamescope -- no subproject() call, so it shares our
# compiler flags, Vulkan headers and glslang. Why not subproject(): the library
# ships its own meson.build that also builds the `fgtest` executable and wants
# `buildtype=release`; none of that belongs in this build.
#
# MESON SANDBOX: meson refuses to hand a file under subprojects/ to anything but
# that subproject ("Tried to grab file luma.comp from a nested subproject."),
# which rules out generator.process() / files() on the library's own sources.
# So the shaders go through custom_target() with the path as a plain command-line
# STRING (meson never sees a file object; the depfile below still re-runs glslang
# when a .comp or common.glsl changes), and the library's one .cpp is pulled in
# by FrameGen/FrameGenLib.cpp with a relative #include, so it is still compiled
# as part of gamescope with gamescope's flags.
#
# The library's framegen.cpp includes `<name>_spv.h` and reads a `<name>_spv`
# array, which is its own naming (glsl_generator above emits `<name>.h` /
# `<name>`), hence a separate rule with the same glslang binary and flags.
# `--target-env vulkan1.2` matches the library's own build (the shaders were
# validated against it). `#include "common.glsl"` / `"ui_common.glsl"` /
# `"blur_common.glsl"` (the include of the three blur_* shaders; not a shader of its
# own, and gpu/blendbench.comp is test-only and deliberately not built) resolve
# relative to each .comp (V3's v3_common / v3_format / v3_weights / v3_maps / v3_est / v3_search / v3_static
# .glsl included), so no -I is needed; the depfile lists the includes, so
# editing either re-runs glslang for every shader that uses it.
framegen_gpu_dir = meson.project_source_root() / 'subprojects/FrameGen/gpu'
framegen_has_depfile = run_command(glsl_compiler, ['--version', '--depfile', 'dummy.dep'], check: false).returncode() == 0
framegen_shaders = []
foreach name : ['luma', 'down', 'medhist', 'search', 'median3', 'subpix', 'pixfield', 'error', 'resolve', 'fallback', 'lookup',
                'ui_detect', 'ui_box_update', 'ui_box_mask', 'ui_mask', 'ui_inpaint', 'ui_patch',
                'ui_v2_update', 'ui_v2_mask', 'ui_v2_lumafill',
                'blur_lookup', 'blur_error', 'blur_resolve',
                # Motion version 2 (the plain, Rgba8 set; its four synthesis shaders also get per-format
                # variants below).
                'v2_medhist', 'v2_search', 'v2_clean', 'v2_morph', 'v2_repick', 'v2_qfield', 'v2_qown', 'v2_qcov',
                'v2_qmorph', 'v2_static', 'v2_enclose', 'v2_morph_s', 'v2_qmorph_s',
                # Motion version Learned (V1's motion search replaced by a small conv net; ml_dup, its
                # duplicate-frame test and, since round 2, ml_guard are the colour-reading ones and also get
                # per-format variants below).
                'ml_dup', 'ml_reduce', 'ml_pyr', 'ml_match', 'ml_conv', 'ml_out',
                # Round 2: the zero-motion test (replaces ml_out's output pass) and the static guard
                # (reads colour, so it also gets per-format variants below).
                'ml_zero', 'ml_guard',
                # Motion version 3 (2026-11-19; library acab885): 14 plain compiles, no define. v3_planes and
                # v3_synth also get per-format variants below. V3 reuses V2's v2_static above.
                'v3_synth', 'v3_planes', 'v3_pyr', 'v3_hist', 'v3_search', 'v3_search_top', 'v3_dense', 'v3_wide',
                'v3_stats', 'v3_occl', 'v3_fill', 'v3_project', 'v3_enclose', 'v3_decide',
                # Motion guard (2026-11-20; library f301d7d): 2 more plain compiles, no define.
                'v3_anchor', 'v3_guard',
                # V3.5 (2026-11-25; library a1d18f9): 3 more plain compiles; its dense and search passes (-DV35=1) are below.
                'v35_stats', 'v35_rgn', 'v35_reg',
                # Motion version 4 (2026-12-22; library 03552d5): 10 plain compiles, no define, mandatory. Its builds of V3's passes (-DV4=1) are below.
                'v4_pyr', 'v4_code', 'v4_check', 'v4_coarse', 'v4_search', 'v4_tree', 'v4_cam', 'v4_edge', 'v4_keep', 'v4_ui',
                # Mouse turn (Settings::mouseTurn; library 03552d5): 4 plain compiles, mandatory. v4_turn writes colour, so it
                # is also in framegen_colour_shaders below (probed by the library; without one the turn is inactive there).
                'v4_hold', 'v4_turnfit', 'v4_sure', 'v4_turn']
  fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', '--vn', name + '_spv',
             '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / (name + '.comp')]
  if framegen_has_depfile
    framegen_shaders += custom_target(
      'framegen_' + name + '_spv',
      output  : name + '_spv.h',
      command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
      depfile : name + '_spv.h.d',
    )
  else
    framegen_shaders += custom_target(
      'framegen_' + name + '_spv',
      output  : name + '_spv.h',
      command : [glsl_compiler, fg_args],
    )
  endif
endforeach

# The wide motion search and wide median histogram (2026-11-19; library gpu/meson.build wide_gen / wide2_gen): second
# compiles of existing sources with one define, into <name>_wide_spv.h / <name>_wide_spv, which framegen.cpp includes.
# FG_MAXR=12 serves a search radius above 6; FG_WIDE=1 the exact two-pass median histogram and wide V2 Quality claims.
# The plain builds above carry no define and stay as they were.
foreach w : [['-DFG_MAXR=12', ['search', 'v2_search']],
             ['-DFG_WIDE=1', ['medhist', 'v2_medhist', 'v2_qown', 'v2_qcov']]]
  foreach name : w[1]
    fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', w[0], '--vn', name + '_wide_spv',
               '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / (name + '.comp')]
    if framegen_has_depfile
      framegen_shaders += custom_target(
        'framegen_' + name + '_wide_spv',
        output  : name + '_wide_spv.h',
        command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
        depfile : name + '_wide_spv.h.d',
      )
    else
      framegen_shaders += custom_target(
        'framegen_' + name + '_wide_spv',
        output  : name + '_wide_spv.h',
        command : [glsl_compiler, fg_args],
      )
    endif
  endforeach
endforeach

# Motion version 3's two hook switches (2026-11-19; library gpu/meson.build v3j_gen / v3l_gen): second compiles of
# existing V3 sources. -DV3J=1 (colour-weighted matching) into <name>_j_spv for the three search passes; -DV3L=1
# (detail from one frame) into v3_synth_l_spv and, per format below, v3_synth_l_<fmt>_spv. Mandatory: framegen.cpp
# includes the plain ones unconditionally. -DV3B=1 (V3 Hybrid's learned blend, Settings::v3Blend) into v3_synth_b_spv (rgb10 gets its own entry below; includes shaders/v3_blend.glsl and v3_blend_weights.glsl, tracked through the depfile). The plain builds stay as they were (both switches off cost nothing).
foreach h : [['-DV3J=1', 'v3_search', 'v3_search_j'], ['-DV3J=1', 'v3_search_top', 'v3_search_top_j'],
             ['-DV3J=1', 'v3_dense', 'v3_dense_j'], ['-DV3L=1', 'v3_synth', 'v3_synth_l'],
             ['-DV3B=1', 'v3_synth', 'v3_synth_b'],
             ['-DV35=1', 'v3_dense', 'v3_dense_35'],   # V3.5's dense pass (Settings::v3Motion = 1)
             ['-DV35=1', 'v3_search', 'v3_search_35'],   # V3.5's block search (reads the parent level's regularised slot)
             # Motion version 4 (library gpu/meson.build v4_gen / v4b_gen): V3's occlusion, fill, projection and synthesis with -DV4=1,
             # and the synthesis with V4 Hybrid's nets (-DV4=1 -DV3B=1). All mandatory: framegen.cpp includes them without a probe.
             ['-DV4=1', 'v3_occl', 'v3_occl_4'], ['-DV4=1', 'v3_fill', 'v3_fill_4'], ['-DV4=1', 'v3_project', 'v3_project_4'],
             ['-DV4=1', 'v3_synth', 'v3_synth_4'], [['-DV4=1', '-DV3B=1'], 'v3_synth', 'v3_synth_4b'],
             # V4's advanced edge detection (library gpu/meson.build perf_gen / qual_gen / qual4_gen / qualb_gen), all mandatory.
             # Performance: four of V4's passes with -DV4_EDGES_PERF=1.
             ['-DV4_EDGES_PERF=1', 'v4_coarse', 'v4_coarse_perf'], ['-DV4_EDGES_PERF=1', 'v4_search', 'v4_search_perf'],
             ['-DV4_EDGES_PERF=1', 'v4_tree', 'v4_tree_perf'], ['-DV4_EDGES_PERF=1', 'v4_keep', 'v4_keep_perf'],
             # Quality: five of V4's passes and its own with -DV4_EDGES_QUAL=1; V4's fill, projection and synthesis with both
             # defines, and the synthesis with the nets.
             ['-DV4_EDGES_QUAL=1', 'v4_coarse', 'v4_coarse_q'], ['-DV4_EDGES_QUAL=1', 'v4_search', 'v4_search_q'], ['-DV4_EDGES_QUAL=1', 'v4_tree', 'v4_tree_q'],
             ['-DV4_EDGES_QUAL=1', 'v4_keep', 'v4_keep_q'], ['-DV4_EDGES_QUAL=1', 'v4_edge', 'v4_edge_q'], ['-DV4_EDGES_QUAL=1', 'v4q_cam', 'v4q_cam_q'],
             ['-DV4_EDGES_QUAL=1', 'v4q_vote', 'v4q_vote_q'], ['-DV4_EDGES_QUAL=1', 'v4q_splat', 'v4q_splat_q'], ['-DV4_EDGES_QUAL=1', 'v4q_pts', 'v4q_pts_q'],
             ['-DV4_EDGES_QUAL=1', 'v4q_rans', 'v4q_rans_q'], ['-DV4_EDGES_QUAL=1', 'v4q_rig', 'v4q_rig_q'], ['-DV4_EDGES_QUAL=1', 'v4q_line', 'v4q_line_q'],
             ['-DV4_EDGES_QUAL=1', 'v4q_plane', 'v4q_plane_q'], ['-DV4_EDGES_QUAL=1', 'v4q_back', 'v4q_back_q'], ['-DV4_EDGES_QUAL=1', 'v4q_two', 'v4q_two_q'],
             [['-DV4=1', '-DV4_EDGES_QUAL=1'], 'v3_fill', 'v3_fill_4q'], [['-DV4=1', '-DV4_EDGES_QUAL=1'], 'v3_project', 'v3_project_4q'],
             [['-DV4=1', '-DV4_EDGES_QUAL=1'], 'v3_synth', 'v3_synth_4q'], [['-DV4=1', '-DV4_EDGES_QUAL=1', '-DV3B=1'], 'v3_synth', 'v3_synth_4qb']]
  fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', h[0], '--vn', h[2] + '_spv',
             '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / (h[1] + '.comp')]
  if framegen_has_depfile
    framegen_shaders += custom_target(
      'framegen_' + h[2] + '_spv',
      output  : h[2] + '_spv.h',
      command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
      depfile : h[2] + '_spv.h.d',
    )
  else
    framegen_shaders += custom_target(
      'framegen_' + h[2] + '_spv',
      output  : h[2] + '_spv.h',
      command : [glsl_compiler, fg_args],
    )
  endif
endforeach

# Frame generation's Debug views (2026-11-23; library ce8b383, Settings::debugView): plain (Rgba8 / Bgra8) compiles of
# debug_motion.comp (V1 / Learned), debug_ui.comp (UiMask / UiClean) and debug_motion.comp twice with -DDBG_V2=1 / -DDBG_V3=1
# (each motion version keeps its field behind other bindings), into <name>_spv.h; the same four per format (rgb10 and f16;
# none for nv12 / p010) in the second loop. TRAP: framegen.cpp includes a set only when ALL FOUR of it exist (__has_include,
# FG_HAVE_DBG / FG_HAVE_DBG_RGB10 / FG_HAVE_DBG_F16); a partial list still builds and the view is then refused at runtime
# ("... shader variants of this format ... are not built into the library"). superdoc/features/frame-generation-debug.md.
framegen_dbg_list = [['', 'debug_motion', 'debug_motion'], ['', 'debug_ui', 'debug_ui'],
                     ['-DDBG_V2=1', 'debug_motion', 'debug_motion_v2'], ['-DDBG_V3=1', 'debug_motion', 'debug_motion_v3']]
foreach fmt : ['', 'rgb10', 'f16']
  foreach d : framegen_dbg_list
    fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet']
    if fmt != ''
      fg_args += ['-DFG_FORMAT_' + fmt.to_upper() + '=1']
    endif
    if d[0] != ''
      fg_args += [d[0]]
    endif
    dbg_name = d[2] + (fmt == '' ? '' : '_' + fmt) + '_spv'
    fg_args += ['--vn', dbg_name, '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / (d[1] + '.comp')]
    if framegen_has_depfile
      framegen_shaders += custom_target(
        'framegen_' + dbg_name,
        output  : dbg_name + '.h',
        command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
        depfile : dbg_name + '.h.d',
      )
    else
      framegen_shaders += custom_target(
        'framegen_' + dbg_name,
        output  : dbg_name + '.h',
        command : [glsl_compiler, fg_args],
      )
    endif
  endforeach
endforeach

# MotionVersion::Learned's weights: the library embeds its one net, e2v5 (LearnedNet value 4; the nine others left
# the library 2026-11-25), as ml_weights.h, generated by its own gpu/ml/embed_weights.py from
# gpu/ml/e2v5/{manifest.json,weights.bin}. There is no runtime weights file. The library accepts exactly this net;
# any other makes the script or the library refuse. Same sandbox rule as the shaders: paths are plain strings. The `<name>_spv.h` headers above (ml_conv,
# ml_zero and ml_guard among them) and this one together are what framegen.cpp's `__has_include` checks look for; without
# any of them the library silently refuses Learned at init() ("kMlNotBuilt") and the host falls back to V1.
framegen_ml_dir = framegen_gpu_dir / 'ml'
framegen_ml_nets = ['e2v5']
framegen_ml_args = [find_program('python3'), '-I', framegen_ml_dir / 'embed_weights.py', '@OUTPUT@']
framegen_ml_deps = [framegen_ml_dir / 'embed_weights.py']
foreach net : framegen_ml_nets
  framegen_ml_args += [net, framegen_ml_dir / net / 'manifest.json', framegen_ml_dir / net / 'weights.bin']
  framegen_ml_deps += [framegen_ml_dir / net / 'manifest.json', framegen_ml_dir / net / 'weights.bin']
endforeach
framegen_shaders += custom_target(
  'framegen_ml_weights',
  output  : 'ml_weights.h',
  command : framegen_ml_args,
  depend_files : framegen_ml_deps,
)

# The library's per-format colour-shader variants (frame-gen-ritz INTEGRATION.md,
# "Shader variants"): the SAME sources as above, compiled again with
# -DFG_FORMAT_<FMT>=1 into <name>_<fmt>_spv.h / <name>_<fmt>_spv, which framegen.cpp
# picks up through __has_include (without them it refuses that format at init()).
# rgb10 = A2B10G10R10 / A2R10G10B10 (10-bit and HDR10 games), f16 =
# R16G16B16A16_SFLOAT (scRGB and fp16 games). NV12 / P010 are deliberately NOT
# built: gamescope would have to hand the library a multi-planar game buffer as
# two plane views and write one back, and the only layer-0 YCbCr surfaces are video
# players (superdoc/features/frame-generation.md, "HDR and 10-bit games").
framegen_colour_shaders = ['luma', 'error', 'resolve', 'fallback', 'ui_detect', 'ui_box_update', 'ui_inpaint', 'ui_patch',
                           'ui_v2_update', 'ui_v2_lumafill', 'blur_error', 'blur_resolve',
                           # Motion version 2's synthesis (both modes, with and without the static-overlay tests):
                           # the only V2 passes that read or write colour; the rest read the luma above
                           'v2_morph', 'v2_morph_s', 'v2_qmorph', 'v2_qmorph_s',
                           # Learned's duplicate-frame test and static guard (the net and the zero test read
                           # the luma)
                           'ml_dup', 'ml_guard',
                           # Motion version 3's two colour-reading passes (the rest read V3's own planes)
                           'v3_planes', 'v3_synth',
                           # Mouse turn's last pass
                           'v4_turn']
foreach fmt : ['rgb10', 'f16']
  foreach name : framegen_colour_shaders
    fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', '-DFG_FORMAT_' + fmt.to_upper() + '=1',
               '--vn', name + '_' + fmt + '_spv', '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / (name + '.comp')]
    if framegen_has_depfile
      framegen_shaders += custom_target(
        'framegen_' + name + '_' + fmt + '_spv',
        output  : name + '_' + fmt + '_spv.h',
        command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
        depfile : name + '_' + fmt + '_spv.h.d',
      )
    else
      framegen_shaders += custom_target(
        'framegen_' + name + '_' + fmt + '_spv',
        output  : name + '_' + fmt + '_spv.h',
        command : [glsl_compiler, fg_args],
      )
    endif
  endforeach
endforeach
# ... and the detail-split synthesis (-DV3L=1) of the same two formats: V3 is refused for a format without it.
foreach fmt : ['rgb10', 'f16']
  fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', '-DFG_FORMAT_' + fmt.to_upper() + '=1', '-DV3L=1',
             '--vn', 'v3_synth_l_' + fmt + '_spv', '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / 'v3_synth.comp']
  if framegen_has_depfile
    framegen_shaders += custom_target(
      'framegen_v3_synth_l_' + fmt + '_spv',
      output  : 'v3_synth_l_' + fmt + '_spv.h',
      command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
      depfile : 'v3_synth_l_' + fmt + '_spv.h.d',
    )
  else
    framegen_shaders += custom_target(
      'framegen_v3_synth_l_' + fmt + '_spv',
      output  : 'v3_synth_l_' + fmt + '_spv.h',
      command : [glsl_compiler, fg_args],
    )
  endif
endforeach
# ... and V3 Hybrid's learned blend (-DV3B=1) in rgb10 only (the library builds no other format of it): a 10-bit SDR
# output makes the game's frames 10-bit. framegen.cpp includes it behind __has_include("v3_synth_b_rgb10_spv.h") and
# defines FG_HAVE_V3B_RGB10; without this entry the build still compiles and 10-bit silently runs V3's rule
# (Interpolator::v3BlendActive() tells). Includes v3_blend.glsl / v3_blend_weights.glsl, tracked through the depfile.
fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', '-DFG_FORMAT_RGB10=1', '-DV3B=1',
           '--vn', 'v3_synth_b_rgb10_spv', '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / 'v3_synth.comp']
if framegen_has_depfile
  framegen_shaders += custom_target(
    'framegen_v3_synth_b_rgb10_spv',
    output  : 'v3_synth_b_rgb10_spv.h',
    command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
    depfile : 'v3_synth_b_rgb10_spv.h.d',
  )
else
  framegen_shaders += custom_target(
    'framegen_v3_synth_b_rgb10_spv',
    output  : 'v3_synth_b_rgb10_spv.h',
    command : [glsl_compiler, fg_args],
  )
endif

# Motion version 4's synthesis per format (-DV4=1), and V4 Hybrid's in rgb10. framegen.cpp probes each with __has_include inside V3's probe of
# the same format, so a missing one builds fine and V4 is then refused in that format (or V4 Hybrid runs the rule in 10-bit).
foreach v : [['v3_synth_4_rgb10', ['-DFG_FORMAT_RGB10=1', '-DV4=1']], ['v3_synth_4_f16', ['-DFG_FORMAT_F16=1', '-DV4=1']],
             ['v3_synth_4b_rgb10', ['-DFG_FORMAT_RGB10=1', '-DV4=1', '-DV3B=1']],
             # ... and the same two with advanced edge detection Quality (without them Quality runs V4's synthesis in that format)
             ['v3_synth_4q_rgb10', ['-DFG_FORMAT_RGB10=1', '-DV4=1', '-DV4_EDGES_QUAL=1']],
             ['v3_synth_4q_f16', ['-DFG_FORMAT_F16=1', '-DV4=1', '-DV4_EDGES_QUAL=1']],
             ['v3_synth_4qb_rgb10', ['-DFG_FORMAT_RGB10=1', '-DV4=1', '-DV4_EDGES_QUAL=1', '-DV3B=1']]]
  fg_args = ['-V', '--target-env', 'vulkan1.2', '--quiet', v[1], '--vn', v[0] + '_spv',
             '-o', '@OUTPUT@', framegen_gpu_dir / 'shaders' / 'v3_synth.comp']
  if framegen_has_depfile
    framegen_shaders += custom_target(
      'framegen_' + v[0] + '_spv',
      output  : v[0] + '_spv.h',
      command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
      depfile : v[0] + '_spv.h.d',
    )
  else
    framegen_shaders += custom_target(
      'framegen_' + v[0] + '_spv',
      output  : v[0] + '_spv.h',
      command : [glsl_compiler, fg_args],
    )
  endif
endforeach

# cs_fg_copy.comp again, with a `dst` in the game's own bit depth (see the shader's
# header and descriptor_set.h's DST_FORMAT): the ring copy of a 10-bit / fp16 game.
# (appended to framegen_shaders: a generator list cannot be extended with a custom_target)
fg_copy_src = meson.current_source_dir() / 'shaders/cs_fg_copy.comp'
foreach v : [['rgb10', 'rgb10_a2'], ['f16', 'rgba16f']]
  fg_args = ['-V', '--quiet', '-DDST_FORMAT=' + v[1], '--vn', 'cs_fg_copy_' + v[0], '-o', '@OUTPUT@', fg_copy_src]
  if framegen_has_depfile
    framegen_shaders += custom_target(
      'cs_fg_copy_' + v[0],
      output  : 'cs_fg_copy_' + v[0] + '.h',
      command : [glsl_compiler, fg_args, '--depfile', '@DEPFILE@'],
      depfile : 'cs_fg_copy_' + v[0] + '.h.d',
    )
  else
    framegen_shaders += custom_target(
      'cs_fg_copy_' + v[0],
      output  : 'cs_fg_copy_' + v[0] + '.h',
      command : [glsl_compiler, fg_args],
    )
  endif
endforeach

# M8 typography (issue #13, swapped to Geist by issue #53): embeds the
# bundled Geist Sans/Mono weights (OFL-licensed, see
# Overlay/fonts/LICENSE-OFL.txt) as C byte arrays, the same generated-header
# shape glsl_generator already uses above for shaders -- reused here instead
# of adding a whole new build-time tool/dependency just to get font bytes
# into the binary. See Overlay/fonts/embed_font.py.
font_embed_gen = generator(
  find_program('Overlay/fonts/embed_font.py'),
  output    : ['@BASENAME@.h'],
  arguments : ['@INPUT@', '@OUTPUT@'],
)

font_headers = font_embed_gen.process([
  'Overlay/fonts/Geist-Regular.ttf',
  'Overlay/fonts/Geist-Medium.ttf',
  'Overlay/fonts/Geist-SemiBold-Name.otf',
  # The faces' own digits of one width (their OpenType feature tnum), at U+E030.
  'Overlay/fonts/Geist-Regular-Digits.ttf',
  'Overlay/fonts/Geist-Medium-Digits.ttf',
  'Overlay/fonts/GeistMono-Regular.ttf',
  'Overlay/fonts/GeistMono-Medium.ttf',
  'Overlay/fonts/GeistMono-SemiBold.ttf',
])

# The licence texts the About area renders (2026-09-09). Same script, same
# byte-array shape, different symbol prefix -- the fonts' glyph outlines and
# these notices are both "a file that has to be inside the binary", and the
# OFL is only satisfied by the fonts travelling WITH their licence, so the
# licence has to be embedded exactly as the fonts are rather than installed
# beside them where an installer could decline to copy it (which is what
# used to happen; see the deleted default_extras_install.sh).
asset_embed_gen = generator(
  find_program('Overlay/fonts/embed_font.py'),
  output    : ['@BASENAME@.h'],
  arguments : ['@INPUT@', '@OUTPUT@', 'g_Asset_'],
)

license_headers = asset_embed_gen.process([
  '../LICENSE',
  '../THIRD-PARTY-LICENSES.md',
  'Overlay/fonts/LICENSE-OFL.txt',
])

reshade_src = [
  'reshade/source/effect_codegen_spirv.cpp',
  'reshade/source/effect_expression.cpp',
  'reshade/source/effect_lexer.cpp',
  'reshade/source/effect_parser_exp.cpp',
  'reshade/source/effect_parser_stmt.cpp',
  'reshade/source/effect_preprocessor.cpp',
  'reshade/source/effect_symbol_table.cpp',
]

reshade_include = include_directories([
  'reshade/source',
  'reshade/include',
  '../thirdparty/SPIRV-Headers/include/spirv/unified1'
])

sol2_include = include_directories(['../thirdparty'])

required_wlroots_features = ['xwayland']

src = [
  'Backends/HeadlessBackend.cpp',
  'Backends/WaylandBackend.cpp',
  'Utils/DirHelpers.cpp',
  'Utils/TempFiles.cpp',
  'Utils/Version.cpp',
  'Utils/Process.cpp',
  'Utils/TaskbarIcon.cpp',
  'Config/AppId.cpp',
  'Config/ConfigManager.cpp',
  'Config/ProfileExport.cpp',
  'Audio/Volume.cpp',
  'Audio/Capture.cpp',
  'Audio/Dynamics.cpp',
  'CapsLock.cpp',
  'KeyboardLayout.cpp',
  'Clipboard/ClipboardSync.cpp',
  'Script/Script.cpp',
  'BufferMemo.cpp',
  'steamcompmgr.cpp',
  'convar.cpp',
  'convar_script.cpp',
  'commit.cpp',
  'color_helpers.cpp',
  'main.cpp',
  'edid.cpp',
  'wlserver.cpp',
  'vblankmanager.cpp',
  'rendervulkan.cpp',
  'log.cpp',
  'ime.cpp',
  'mangoapp.cpp',
  'Timeline.cpp',
  'reshade_effect_manager.cpp',
  'SettingsOverlay.cpp',
  'Keybinds.cpp',
  'LaunchOptions.cpp',
  'Overlay/Fonts.cpp',
  'Overlay/FontKern.cpp',
  'Overlay/CursorArt.cpp',
  'Overlay/CursorShapes.cpp',
  'Overlay/LiveView.cpp',
  'Overlay/Pane.cpp',
  'Overlay/PaneInput.cpp',
  'Overlay/PaneOther.cpp',
  'Overlay/PaneFrames.cpp',
  'Overlay/PaneTiming.cpp',
  'Overlay/PaneDelay.cpp',
  'Overlay/PaneFx.cpp',
  'Overlay/PaneGame.cpp',
  'Overlay/PaneMenu.cpp',
  'Overlay/Pictures.cpp',
  'Overlay/PicturesGame.cpp',
  'Overlay/UI/Peek.cpp',
  'Overlay/Palette.cpp',
  'Overlay/Widgets.cpp',
  'Overlay/PanelDisplay.cpp',
  'Overlay/PanelInput.cpp',
  'Overlay/PanelCursor.cpp',
  'Overlay/PanelSystem.cpp',
  'Overlay/PanelKeybinds.cpp',
  'Overlay/FpsDisplay.cpp',
  'Overlay/OverlayRaster.cpp',
  'Overlay/OverlaySurface.cpp',
  'Overlay/HudSensors.cpp',
  'Overlay/HudStyles.cpp',
  'Overlay/Crosshair.cpp',
  'Overlay/FgStats.cpp',
  'Overlay/Zoom.cpp',
  'Overlay/Autoclicker.cpp',
  'Overlay/ForceQuit.cpp',
  'Overlay/NullBinds.cpp',
  'Overlay/TrueSens.cpp',
  'Overlay/TrueSensArea.cpp',
  'Overlay/TrueSensHud.cpp',
  'Overlay/EffectPreview.cpp',
  'Overlay/Notifications.cpp',
  'Overlay/LoadedEvent.cpp',
  'Overlay/PanelShaders.cpp',
  'Overlay/PanelFrameGen.cpp',
  'Overlay/PanelMotionBlur.cpp',
  'Overlay/PanelLagBuffer.cpp',
  'Overlay/PanelAudio.cpp',
  'Overlay/PanelConfig.cpp',
  'Overlay/LogCapture.cpp',
  'Overlay/PanelLog.cpp',
  'Overlay/PanelChangelog.cpp',
  'Overlay/PanelDiagnostics.cpp',
  'Overlay/PanelDelay.cpp',
  'Overlay/PanelSteamOverlay.cpp',
  'Overlay/Diagnostics.cpp',
  'Overlay/SteamOverlay.cpp',
  'Overlay/ChangelogParse.cpp',
  # E2 overlay kit (superdoc/planning/redesign/round-2/e2-inspector-plus).
  'Overlay/UI/Tokens.cpp',
  'Overlay/UI/Colors.cpp',
  'Overlay/UI/Registry.cpp',
  'Overlay/UI/CommandPalette.cpp',
  'Overlay/UI/Icons.cpp',
  'Overlay/UI/Controls.cpp',
  'Overlay/UI/Dialog.cpp',
  'Overlay/UI/Kit.cpp',
  'Overlay/UI/Frame.cpp',
  'Overlay/UI/Shell.cpp',
  'Overlay/UI/ShellCommands.cpp',
  'Overlay/UI/ShellControl.cpp',
  'Overlay/UI/ShellKeys.cpp',
  'Overlay/UI/ShellFrame.cpp',
  'Overlay/UI/ShellList.cpp',
  'Overlay/UI/ShellPicker.cpp',
  'Overlay/UI/ShellSearch.cpp',
  'Overlay/UI/ShellSide.cpp',
  'Overlay/UI/ShellState.cpp',
  'backend.cpp',
  'x11cursor.cpp',
  'InputEmulation.cpp',
  'LibInputHandler.cpp',
  'FrameGen/FrameGenHost.cpp',
  'FrameGen/FrameGenCapture.cpp',
  'FrameGen/FrameGenCaptureSession.cpp',
  'MouseLog.cpp',
  'FrameGen/FrameGenLib.cpp',
]

luajit_dep = dependency( 'luajit' )
libinput_dep = dependency('libinput', required: true)

gamescope_cpp_args = []
if drm_dep.found()
  src += 'Backends/DRMBackend.cpp'
  src += 'modegen.cpp'
  required_wlroots_features += 'libinput_backend'
  liftoff_dep = dependency(
    'libliftoff',
    version: ['>= 0.5.0', '< 0.6.0'],
    fallback: 'libliftoff',
    default_options: ['default_library=static'],
  )
else
  liftoff_dep = dependency('', required: false)
endif

if sdl2_dep.found()
  src += 'Backends/SDLBackend.cpp'
endif

gamescope_cpp_args += '-DHAVE_DRM=@0@'.format(drm_dep.found().to_int())
gamescope_cpp_args += '-DHAVE_SDL2=@0@'.format(sdl2_dep.found().to_int())
gamescope_cpp_args += '-DHAVE_AVIF=@0@'.format(avif_dep.found().to_int())
gamescope_cpp_args += '-DHAVE_LIBCAP=@0@'.format(cap_dep.found().to_int())
gamescope_cpp_args += '-DHAVE_LIBEIS=@0@'.format(eis_dep.found().to_int())
gamescope_cpp_args += '-DHAVE_SCRIPTING=1'

# THIS FORK'S OWN WSI LAYER (layer/meson.build): its installed manifest path
# and the env var that activates it, baked in so steamcompmgr.cpp can tell at
# runtime whether our layer is actually present on this machine. When it is,
# we point our children at it; when it is not -- a binary copied somewhere
# without `meson install`, or a build with the layer disabled -- we fall back
# to upstream's ENABLE_GAMESCOPE_WSI so the system layer still gets used.
# Without that fallback a missing layer would mean NO WSI layer at all, which
# is a worse regression than the version skew this whole thing exists to fix.
if get_option('enable_gamescope_wsi_layer')
  gamescope_cpp_args += '-DGAMESCOPE_RITZ_WSI_LAYER_JSON="@0@"'.format(ritz_layer_json_path)
  gamescope_cpp_args += '-DGAMESCOPE_RITZ_WSI_ENABLE_ENV="@0@"'.format(ritz_layer_enable_env)
endif

src += spirv_shaders
src += framegen_shaders
src += font_headers
src += license_headers
src += protocols_server_src
src += protocols_client_src

if pipewire_dep.found()
  src += 'pipewire.cpp'
endif

if openvr_dep.found()
  src += 'Backends/OpenVRBackend.cpp'
endif

foreach feat : required_wlroots_features
  if wlroots_dep.get_variable('have_' + feat) != 'true'
    error('Cannot use wlroots built without ' + feat + ' support')
  endif
endforeach

cc = meson.get_compiler('c')
compiler_name = cc.get_id()
compiler_version = cc.version()

vcs_tag_cmd = ['git', 'describe', '--always', '--tags', '--dirty=+']
vcs_tag = run_command(vcs_tag_cmd, check: false).stdout().strip()
version_tag = vcs_tag + ' (' + compiler_name + ' ' + compiler_version + ')'

gamescope_version_conf = configuration_data()
gamescope_version_conf.set('VCS_TAG', version_tag)

gamescope_version = configure_file(
  input : 'GamescopeVersion.h.in',
  output : 'GamescopeVersion.h',
  configuration : gamescope_version_conf
)

# ---------------------------------------------------------------------------
#  gamescope-ritz's own version identity  (see src/RitzVersion.h.in)
# ---------------------------------------------------------------------------
# version_tag above CANNOT answer "which upstream gamescope is this built on":
# this fork carries no tags of its own and project() declares no version, so
# `git describe --always --tags` degrades to a bare short hash describing the
# FORK's tip. The two facts below are derived here instead.
ritz_src_root = meson.project_source_root()

# THE FORK POINT IS A RECORDED FACT WITH NO IN-TREE DERIVATION. There are no
# tags to describe it, and `origin` points at the fork itself rather than at
# ValveSoftware/gamescope, so no remote can be consulted for it either. It is
# therefore stated once, HERE, and then VERIFIED against git rather than
# trusted -- which is what makes the version string a claim instead of a hope.
# Recorded identically in CLAUDE.md and CHANGELOG.md.
ritz_base_recorded = 'fcc1341'

ritz_base_commit   = 'unknown'
ritz_base_verified = 'false'

# If the recorded base is no longer an ancestor of HEAD, the fork was rebased
# onto a different upstream and the recorded base has gone STALE. Printing it
# anyway would make the screen lie, so the check gates the value: everything
# downstream falls back to "unknown", and the UI says so out loud.
ritz_ancestor = run_command(
  ['git', '-C', ritz_src_root, 'merge-base', '--is-ancestor', ritz_base_recorded, 'HEAD'],
  check : false,
)

if ritz_ancestor.returncode() == 0
  ritz_base_rev = run_command(
    ['git', '-C', ritz_src_root, 'rev-parse', '--short', ritz_base_recorded],
    check : false,
  )
  if ritz_base_rev.returncode() == 0
    ritz_base_commit   = ritz_base_rev.stdout().strip()
    ritz_base_verified = 'true'
  endif
endif

if ritz_base_verified == 'true'
  ritz_base_version = 'upstream ' + ritz_base_commit
else
  ritz_base_version = 'unknown -- recorded base is not in this history'
endif

# THE PATCH DATE IS HEAD'S COMMIT DATE, NOT THE WALL CLOCK. A build date would
# change every time anyone rebuilt an unchanged tree, so two builds of the same
# source would report different versions and the number would answer "when did
# you compile" instead of "what are you running".
ritz_date_cmd = run_command(
  ['git', '-C', ritz_src_root, 'log', '-1', '--format=%cd', '--date=short'],
  check : false,
)
ritz_patch_date = ritz_date_cmd.returncode() == 0 ? ritz_date_cmd.stdout().strip() : 'unknown'

ritz_commit_cmd = run_command(
  ['git', '-C', ritz_src_root, 'rev-parse', '--short', 'HEAD'],
  check : false,
)
ritz_commit = ritz_commit_cmd.returncode() == 0 ? ritz_commit_cmd.stdout().strip() : 'unknown'

# The FrameGen library's pinned commit (the submodule's HEAD), for ritz_fg_capture's capture.txt.
# "unknown" when it cannot be read (no checkout of the submodule, no git).
ritz_framegen_cmd = run_command(
  ['git', '-C', ritz_src_root / 'subprojects/FrameGen', 'rev-parse', '--short', 'HEAD'],
  check : false,
)
ritz_framegen_commit = ritz_framegen_cmd.returncode() == 0 ? ritz_framegen_cmd.stdout().strip() : 'unknown'

# A dirty tree makes the commit date an approximation of what is running, so
# it is surfaced rather than hidden.
ritz_status_cmd = run_command(
  ['git', '-C', ritz_src_root, 'status', '--porcelain'],
  check : false,
)
ritz_dirty = (ritz_status_cmd.returncode() == 0 and ritz_status_cmd.stdout().strip() != '') ? 'true' : 'false'

ritz_version_conf = configuration_data()
ritz_version_conf.set('RITZ_BASE_COMMIT',   ritz_base_commit)
ritz_version_conf.set('RITZ_BASE_VERSION',  ritz_base_version)
ritz_version_conf.set('RITZ_BASE_VERIFIED', ritz_base_verified)
ritz_version_conf.set('RITZ_PATCH_DATE',    ritz_patch_date)
ritz_version_conf.set('RITZ_COMMIT',        ritz_commit)
ritz_version_conf.set('RITZ_DIRTY',         ritz_dirty)
ritz_version_conf.set('RITZ_FRAMEGEN_COMMIT', ritz_framegen_commit)

ritz_version = configure_file(
  input : 'RitzVersion.h.in',
  output : 'RitzVersion.h',
  configuration : ritz_version_conf
)

# CHANGELOG.md, embedded as a byte array -- the same generated-header shape
# used for fonts and shaders. See Overlay/embed_changelog.py for why this is
# embedded at build time rather than read from disk at runtime.
#
# The path is passed as an ARGUMENT rather than an input so that a source tree
# without CHANGELOG.md still configures and builds (the script emits a short
# "not embedded" placeholder); files() would hard-fail configure instead, which
# would make that graceful path unreachable. Dependency tracking is preserved
# via depend_files when the file is actually there.
fs = import('fs')
changelog_path = ritz_src_root / 'CHANGELOG.md'
changelog_deps = fs.exists(changelog_path) ? files('../CHANGELOG.md') : []

changelog_header = custom_target(
  'Changelog.h',
  output       : 'Changelog.h',
  command      : [find_program('Overlay/embed_changelog.py'), changelog_path, '@OUTPUT@'],
  depend_files : changelog_deps,
)

# The project icon (icon-256.png, exported from icon.svg with rsvg-convert),
# embedded as a byte array for the taskbar-icon fallback. See Utils/TaskbarIcon.cpp.
project_icon_header = custom_target(
  'ProjectIcon.h',
  output       : 'ProjectIcon.h',
  command      : [find_program('Utils/embed_project_icon.py'), ritz_src_root / 'icon-256.png', '@OUTPUT@'],
  depend_files : files('../icon-256.png'),
)

# The bundled Lua tree (scripts/00-gamescope), embedded as byte arrays plus
# an ordered table -- the known-displays database and the modegen helpers
# that DRMBackend looks a panel up in. Compiled in as of 2026-09-09 because
# it used to be COPIED to $prefix/share/gamescope-ritz/scripts by an install
# step the old interactive installer prompted for and defaulted to declining, which silently
# produced installs with no display database. See Script/embed_scripts.py.
#
# The directory is an argument (the script walks it in RunFolder's own
# order, which is a behavioural contract); depend_files carries the rebuild
# dependency on the files themselves. A new display .lua needs adding to
# this list, deliberately -- meson has no glob, and a script that silently
# stops being embedded because nobody listed it is the failure mode this
# whole change is about.
bundled_scripts_dir = ritz_src_root / 'scripts' / '00-gamescope'
bundled_scripts_header = custom_target(
  'BundledScripts.h',
  output       : 'BundledScripts.h',
  command      : [find_program('Script/embed_scripts.py'), bundled_scripts_dir, '@OUTPUT@'],
  depend_files : files(
    '../scripts/00-gamescope/common/inspect.lua',
    '../scripts/00-gamescope/common/modegen.lua',
    '../scripts/00-gamescope/common/util.lua',
    '../scripts/00-gamescope/displays/asus.rogally.lcd.lua',
    '../scripts/00-gamescope/displays/deckhd.steamdeck.deckhd-lcd.lua',
    '../scripts/00-gamescope/displays/gpd.win4.lcd.lua',
    '../scripts/00-gamescope/displays/lenovo.legiongo.lcd.lua',
    '../scripts/00-gamescope/displays/lenovo.legiongos.lcd.lua',
    '../scripts/00-gamescope/displays/onexplayer.f1.oled.lua',
    '../scripts/00-gamescope/displays/valve.steamdeck.lcd.lua',
    '../scripts/00-gamescope/displays/valve.steamdeck.oled.lua',
    '../scripts/00-gamescope/displays/zotac.zone.oled.lua',
  ),
)

  executable(
    'gamescope',
    src, reshade_src, gamescope_version, ritz_version, changelog_header, project_icon_header,
    bundled_scripts_header,
    include_directories : [reshade_include, sol2_include],
    dependencies: [
      dep_wayland, dep_x11, dep_xdamage, dep_xcomposite, dep_xrender, dep_xext, dep_xfixes,
      dep_xxf86vm, dep_xres, glm_dep, drm_dep, wayland_server,
      xkbcommon, thread_dep, sdl2_dep, wlroots_dep,
      vulkan_dep, liftoff_dep, dep_xtst, dep_xmu, cap_dep, epoll_dep, pipewire_dep, librt_dep,
      stb_dep, displayinfo_dep, openvr_dep, dep_xcursor, avif_dep, dep_xi,
      libdecor_dep, eis_dep, luajit_dep, libinput_dep, pixman_dep, udev_dep,
      nlohmann_json_dep,
      imgui_dep,
    ],
    install: true,
    cpp_args: gamescope_cpp_args,
  )

gamescope_core_src = [
  'convar.cpp',
  'log.cpp',
  'Utils/DirHelpers.cpp',
  'Utils/Process.cpp',
  'Utils/Version.cpp',
]

if pipewire_dep.found()
  executable( 'gamescopestream', ['Apps/gamescopestream.cpp'], gamescope_core_src, gamescope_version, protocols_client_src, dependencies: [ pipewire_dep, dep_wayland, libdecor_dep, cap_dep ], install: true )
endif

executable('gamescopereaper', ['Apps/gamescopereaper.cpp', gamescope_core_src], gamescope_version, dependencies: [cap_dep], install:true )

# The Steam overlay's dummy window (superdoc/features/steam-overlay.md): plain Xlib + Vulkan, nothing of ours.
executable('gamescopesteamoverlay', ['Apps/gamescopesteamoverlay.cpp'], dependencies: [dep_x11, vulkan_dep], install: true )

benchmark_dep = dependency('benchmark', required: get_option('benchmark'), disabler: true)
executable('gamescope_color_microbench', ['color_bench.cpp', 'color_helpers.cpp'], gamescope_core_src, gamescope_version, dependencies:[benchmark_dep, glm_dep, cap_dep])

executable('gamescope_color_tests', ['color_tests.cpp', 'color_helpers.cpp'], gamescope_core_src, gamescope_version, dependencies:[glm_dep, cap_dep])

executable('gamescopectl', ['Apps/gamescopectl.cpp'], gamescope_core_src, gamescope_version, protocols_client_src, dependencies: [dep_wayland, cap_dep], install:true )

executable('gamescope-type', ['Apps/gamescope_type.c'], protocols_client_src, dependencies: [dep_wayland, cap_dep], install:true )

executable('gamescope_hotkey_example', ['Apps/gamescope_hotkey_example.cpp'], gamescope_core_src, gamescope_version, protocols_client_src, dependencies: [dep_wayland, xkbcommon, cap_dep], install: false )
