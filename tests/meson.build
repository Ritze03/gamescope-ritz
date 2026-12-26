catch2_dep = dependency('catch2-with-main', required: true)

srcdir = '../src'
unittest_src = []
foreach src : gamescope_core_src + ['Script/Script.cpp', 'convar_script.cpp', 'Config/AppId.cpp', 'Config/ConfigManager.cpp', 'Config/ProfileExport.cpp', 'Audio/Volume.cpp', 'Audio/Dynamics.cpp', 'CapsLock.cpp', 'KeyboardLayout.cpp', 'Clipboard/ClipboardSync.cpp', 'Utils/TaskbarIcon.cpp', 'Keybinds.cpp', 'LaunchOptions.cpp', 'FrameGen/FrameGenCapture.cpp']
	unittest_src += srcdir / src
endforeach

# The E2 overlay kit. Tokens/Frame/Registry are deliberately free of an
# ImGui context, a font atlas and the overlay's live-theme globals, so the
# parts of the design with real arithmetic and real laws in them are testable
# on their own (test_overlay_ui.cpp).
#
# Colors.cpp and Controls.cpp do need ImGui and the font set, and are covered
# by test_overlay_atoms.cpp, which runs ImGui headlessly -- no window, no
# renderer, no compositor. That is why imgui_dep and font_headers are here:
# ImRect's inline maths for the pure tests, and the real embedded Geist faces
# so the atoms measure text exactly as the shipping binary does.
foreach src : ['Overlay/UI/Tokens.cpp', 'Overlay/UI/Registry.cpp', 'Overlay/UI/CommandPalette.cpp', 'Overlay/UI/Frame.cpp', 'Overlay/UI/Colors.cpp', 'Overlay/UI/Icons.cpp', 'Overlay/UI/Controls.cpp', 'Overlay/UI/Dialog.cpp', 'Overlay/UI/ShellControl.cpp', 'Overlay/UI/ShellKeys.cpp', 'Overlay/UI/ShellState.cpp', 'Overlay/UI/ShellFrame.cpp', 'Overlay/UI/ShellList.cpp', 'Overlay/UI/ShellSearch.cpp', 'Overlay/UI/ShellSide.cpp', 'Overlay/UI/ShellPicker.cpp', 'Overlay/UI/Peek.cpp', 'Overlay/UI/Kit.cpp', 'Overlay/Fonts.cpp', 'Overlay/FontKern.cpp', 'Overlay/Palette.cpp', 'Overlay/ChangelogParse.cpp', 'Overlay/CursorShapes.cpp', 'Overlay/HudStyles.cpp', 'Overlay/OverlayRaster.cpp']
	unittest_src += srcdir / src
endforeach

unittest_src += files('test_framegen_profile.cpp')   # what counts as GPU time of frame generation (FrameGen/ProfileSplit.h)
unittest_src += files('test_framegen_stale.cpp')   # frame generation's stale real-frame guard (FrameGen/StaleFrame.h)
gamescope_tests = executable(
	'gamescope_tests',
	unittest_src + font_headers + [bundled_scripts_header, project_icon_header] + ['test_global_isolation.cpp', 'test_convar.cpp', 'test_process.cpp', 'test_config.cpp', 'test_audio_volume.cpp', 'test_audio_capture.cpp', 'test_audio_dynamics.cpp', 'test_settings_overlay_input.cpp', 'test_overlay_ui.cpp', 'test_overlay_atoms.cpp', 'test_overlay_shell.cpp', 'test_overlay_palette.cpp', 'test_cursor_policy.cpp', 'test_changelog_parse.cpp', 'test_bundled_scripts.cpp', 'test_clipboard_sync.cpp', 'test_crosshair.cpp', 'test_overlay_profiles.cpp', 'test_fps_counter.cpp', 'test_pointer_mapping.cpp', 'test_resolution.cpp', 'test_effects_curve.cpp', 'test_effects_sharpen.cpp', 'test_keybinds.cpp', 'test_nullbinds.cpp', 'test_truesens.cpp', 'test_framegen_format.cpp', 'test_framegen_pacing.cpp', 'test_framegen_tearhint.cpp', 'test_limiter_pace.cpp', 'test_diagnostics.cpp', 'test_profile_export.cpp', 'test_taskbar_icon.cpp', 'test_framegen_reach.cpp', 'test_framegen_v3.cpp', 'test_framegen_capture.cpp', 'test_framegen_pair_span.cpp', 'test_judder.cpp', 'test_framegen_debug.cpp', 'test_vblank_schedule.cpp', 'test_hud_pixel_font.cpp', 'test_hud_layout.cpp', 'test_hud_ink.cpp', 'test_force_grab.cpp', 'test_caps_lock.cpp', 'test_keyboard_layout.cpp', 'test_mouse_log.cpp', 'test_mouse_warp.cpp', 'test_confine_clamp.cpp', 'test_overlay_rotation.cpp', 'test_overlay_raster.cpp', 'test_arrival_paint.cpp', 'test_delay_profile.cpp', 'test_delay_stages.cpp', 'test_delay_menu.cpp', 'test_log_selection.cpp', 'test_log_store.cpp', 'test_delay_savings.cpp', 'test_theme_api.cpp', 'test_pictures.cpp', 'test_live_view.cpp'],
	include_directories: [srcdir, sol2_include, '../subprojects/FrameGen/gpu'],
	dependencies: [catch2_dep, stb_dep, luajit_dep, cap_dep, drm_dep, glm_dep, wlroots_dep, nlohmann_json_dep, imgui_dep, xkbcommon, pixman_dep],
	cpp_args: gamescope_cpp_args + ['-DGAMESCOPE_SOURCE_ROOT="' + meson.project_source_root() + '"'],
)
test('isolation', gamescope_tests, args: ['[isolation]'])
test('convar', gamescope_tests, args: ['[convar]'])
test('arrival_paint', gamescope_tests, args: ['[arrival_paint]'])
test('theme_api', gamescope_tests, args: ['[theme_api]'])
test('live_view', gamescope_tests, args: ['[live_view]'])
test('log_selection', gamescope_tests, args: ['[log_selection]'])
test('delay_profile', gamescope_tests, args: ['[delay_profile]'])
test('delay_savings', gamescope_tests, args: ['[delay_savings]'])
test('delay_stages', gamescope_tests, args: ['[delay_stages]'])
test('delay_menu', gamescope_tests, args: ['[delay_menu]'])
test('process', gamescope_tests, args: ['[process]'])
test('diagnostics', gamescope_tests, args: ['[diagnostics]'])
test('profile_export', gamescope_tests, args: ['[profile_export]'])
test('taskbar_icon', gamescope_tests, args: ['[taskbar_icon]'])
test('hud_pixel_font', gamescope_tests, args: ['[hud_pixel_font]'])
test('hud_ink', gamescope_tests, args: ['[hud_ink]'])
test('hud_layout', gamescope_tests, args: ['[hud_layout]'])
test('config', gamescope_tests, args: ['[config]'])
test('audio_volume', gamescope_tests, args: ['[audio_volume]'])
test('audio_capture', gamescope_tests, args: ['[audio_capture]'])
test('audio_dynamics', gamescope_tests, args: ['[audio_dynamics]'])
test('settings_overlay_input', gamescope_tests, args: ['[settings_overlay_input]'])
test('overlay_ui', gamescope_tests, args: ['[overlay_ui]'])
test('overlay_atoms', gamescope_tests, args: ['[overlay_atoms]'])
test('overlay_shell', gamescope_tests, args: ['[overlay_shell]'])
test('overlay_palette', gamescope_tests, args: ['[overlay_palette]'])
test('cursor_policy', gamescope_tests, args: ['[cursor_policy]'])
test('force_grab', gamescope_tests, args: ['[force_grab]'])
test('changelog_parse', gamescope_tests, args: ['[changelog_parse]'])
test('bundled_scripts', gamescope_tests, args: ['[bundled_scripts]'])
test('clipboard_sync', gamescope_tests, args: ['[clipboard_sync]'])
test('caps_lock', gamescope_tests, args: ['[caps_lock]'])
test('crosshair', gamescope_tests, args: ['[crosshair]'])
test('overlay_profiles', gamescope_tests, args: ['[overlay_profiles]'])
test('fps_counter', gamescope_tests, args: ['[fps_counter]'])
test('overlay_rotation', gamescope_tests, args: ['[overlay_rotation]'])
test('overlay_raster', gamescope_tests, args: ['[overlay_raster]'])
test('pointer_mapping', gamescope_tests, args: ['[pointer_mapping]'])
test('confine_clamp', gamescope_tests, args: ['[confine_clamp]'])
test('effects_curve', gamescope_tests, args: ['[effects_curve]'])
test('effects_sharpen', gamescope_tests, args: ['[effects_sharpen]'])
test('upscale_filter_gate', gamescope_tests, args: ['[upscale_filter_gate]'])
test('resolution', gamescope_tests, args: ['[resolution]'])
test('keybinds', gamescope_tests, args: ['[keybinds]'])
test('nullbinds', gamescope_tests, args: ['[nullbinds]'])
test('truesens', gamescope_tests, args: ['[truesens]'])
test('framegen_format', gamescope_tests, args: ['[framegen_format]'])
test('framegen_reach', gamescope_tests, args: ['[framegen_reach]'])
test('framegen_v3', gamescope_tests, args: ['[framegen_v3]'])
test('framegen_capture', gamescope_tests, args: ['[framegen_capture]'])
test('mouse_log', gamescope_tests, args: ['[mouse_log]'])
test('mouse_warp', gamescope_tests, args: ['[mouse_warp]'])
test('framegen_pair_span', gamescope_tests, args: ['[framegen_pair_span]'])
test('framegen_pacing', gamescope_tests, args: ['[framegen_pacing]'])
test('framegen_hold', gamescope_tests, args: ['[framegen_hold]'])
test('framegen_tearhint', gamescope_tests, args: ['[framegen_tearhint]'])
test('framegen_profile', gamescope_tests, args: ['[framegen_profile]'])
test('framegen_stale', gamescope_tests, args: ['[framegen_stale]'])
test('framegen_debug', gamescope_tests, args: ['[framegen_debug]'])

# scripts/pointer-regression.sh's test client -- not a meson test (it needs a
# running gamescope), just built here so the script has a binary. See the
# file's own header.
if sdl2_dep.found()
	executable(
		'pointer_lock_client',
		['pointer_lock_client.c'],
		dependencies: [sdl2_dep],
	)
	# scripts/effects-regression.sh's synthetic-scene client, same shape.
	# stb_dep (2026-09-14, Adaptive Brightness V2's harness): --image <png>
	# loads the user's own capture through stb_image, the same vendored
	# single-header decoder src/steamcompmgr.cpp already links for the
	# gamescope binary itself -- nothing new to vendor. libm: stb_image's
	# PNG path calls pow() for gamma-scaled 16-bit depth handling, which a
	# plain C link does not pull in automatically the way C++'s does.
	cc = meson.get_compiler('c')
	libm_dep = cc.find_library('m', required: false)
	executable(
		'effects_scene_client',
		['effects_scene_client.c'],
		dependencies: [sdl2_dep, stb_dep, libm_dep],
	)
endif

# The host mouse for the same script: a zwlr_virtual_pointer_v1 client that
# plugs a pointer into the private sway so the nested backend's own host path
# (absolute samples, host lock, relative motion) runs for real. The protocol
# XML is a verbatim copy of wlroots' protocol/wlr-virtual-pointer-unstable-v1.xml
# (meson refuses to read a file out of a subproject); sway implements it.
wayland_client_tests_dep = dependency('wayland-client', required: false)
virtual_pointer_xml = files('wlr-virtual-pointer-unstable-v1.xml')
if wayland_client_tests_dep.found()
	virtual_pointer_proto = [
		custom_target(
			'wlr-virtual-pointer-unstable-v1-tests-protocol.c',
			input: virtual_pointer_xml,
			output: 'wlr-virtual-pointer-unstable-v1-protocol.c',
			command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
		),
		custom_target(
			'wlr-virtual-pointer-unstable-v1-tests-client-protocol.h',
			input: virtual_pointer_xml,
			output: 'wlr-virtual-pointer-unstable-v1-client-protocol.h',
			command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
		),
	]
	executable(
		'virtual_pointer_tool',
		['virtual_pointer_tool.c'] + virtual_pointer_proto,
		dependencies: [wayland_client_tests_dep],
	)
endif

# The Wine-shaped client for the same script: a Win32 program (Unity's
# cursor lock/confine/menu states, ChangeDisplaySettings, WM_INPUT) built with
# the mingw cross compiler and run with the system wine inside gamescope's
# Xwayland. Not a meson test; the script SKIPs its checks without the .exe or
# wine. See the file's own header.
mingw_cc = find_program('x86_64-w64-mingw32-gcc', required: false)
if mingw_cc.found()
	custom_target(
		'pointer_probe_win32',
		input: files('pointer_probe_win32.c'),
		output: 'pointer_probe_win32.exe',
		command: [mingw_cc, '-O1', '-Wall', '-mconsole', '-o', '@OUTPUT@', '@INPUT@', '-lgdi32', '-luser32'],
		build_by_default: true,
	)
endif

# The CS2-shaped client: native SDL3 relative mode under Xwayland, with an
# XI2 raw-event tap. See the file's own header.
sdl3_dep = dependency('sdl3', required: false)
if sdl3_dep.found()
	executable(
		'pointer_grab_client_x11',
		['pointer_grab_client_x11.c'],
		dependencies: [sdl3_dep, dep_x11, dep_xi],
	)
endif
