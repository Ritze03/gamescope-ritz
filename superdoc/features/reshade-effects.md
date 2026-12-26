# ReShade Effects — runtime post-process shader pipeline (third-party `.fx` only)

A runtime pipeline that compiles and runs [ReShade](https://reshade.me/)-style `.fx`
shader effects against the composited frame, for visual post-processing (e.g. color
grading, sharpening, CRT-style filters) chosen by the user at runtime.

**Scope since 2026-09-05:** this loader serves a user's *own* `.fx` files —
`--reshade-effect`, the `gamescope_reshade` protocol, and the four-path search below all
still work. The fork's **bundled** effects (Saturation, Vibrancy, Shadow Control, Pre-Sharpen,
Adaptive Brightness) no longer run through it: they are a native compute pre-pass compiled
into the binary, see [shader-effects](shader-effects.md) and
`superdoc/planning/DECISIONS.md` #27. `reshade/Shaders/gamescope-ritz.fx` and the
install step that copied it are gone. `Why:` the stale-copy hazard described below
silently no-op'd two of the four bundled effects; for effects the fork itself ships, the
fix was to remove the runtime compile rather than diagnose it.

This is a **different feature from FSR/NIS upscaling** — those are the *scaling* filters
covered in [scaling-filters](scaling-filters.md); ReShade effects are arbitrary
user-authored shader passes injected into the composite step, not Gamescope's own
upscale/sharpen implementations. *Why the split:* scaling filters are a fixed, built-in
part of the composite path with a small tuning surface (ratio/sharpness), while ReShade
effects are an open-ended plugin surface (arbitrary compiled shader code) with its own
resource/pipeline lifecycle — different enough in shape to be a separate page.

## How it works

- `ReshadeEffectPipeline` (`src/reshade_effect_manager.hpp:ReshadeEffectPipeline`) owns one compiled effect:
  its Vulkan pipelines, textures, samplers, uniform buffer, descriptor sets, and the
  parsed `reshadefx::module`. `init(CVulkanDevice*, const ReshadeEffectKey&)`
  (`ReshadeEffectPipeline::init`) builds all of that for a specific `ReshadeEffectKey` — effect path,
  target buffer size/colorspace/format, and technique index — so a pipeline is keyed to
  both the shader file and the exact framebuffer it will run against.
- `ReshadeEffectManager` (`src/reshade_effect_manager.hpp:ReshadeEffectManager`) caches a single "last"
  compiled pipeline (`m_lastKey` / `m_lastPipeline`); `init(CVulkanDevice*)`
  (`ReshadeEffectManager::init`, implemented in `src/reshade_effect_manager.cpp`) stores the device,
  and `pipeline(const ReshadeEffectKey&)` (`ReshadeEffectManager::pipeline`) returns the cached pipeline if the key
  matches or rebuilds it otherwise. *Why:* effects are swapped rarely relative to frames
  rendered, so a one-entry cache avoids recompiling the shader module every frame while
  keeping the manager itself trivial — no need for a full pipeline cache/LRU.
- Free functions bridge the manager to the rest of Gamescope:
  `reshade_effect_manager_set_uniform_variable(key, value)` pushes a uniform value by
  name; `reshade_effect_manager_set_effect(path, callback)`
  (`src/reshade_effect_manager.hpp:reshade_effect_manager_set_effect`, implemented
  in `src/reshade_effect_manager.cpp`) asynchronously loads/compiles a new effect file
  and invokes `callback` when done; `reshade_effect_manager_enable_effect()` /
  `reshade_effect_manager_disable_effect()` toggle whether the active effect is applied
  during composite.
- The `gamescope_reshade` Wayland protocol (`protocol/gamescope-reshade.xml`) exposes this
  to clients — a client sets/enables/disables an effect and pushes uniform values over the
  protocol rather than Gamescope reading files off disk itself at the client's request.

## A file that is empty, broken or has no uniforms

None of them may end the session: an effect that cannot be used is logged (`Failed to parse reshade fx
shader module`, or `Invalid technique index` for a file without a technique) and the picture stays as
it is. An effect without any `uniform` works like any other; its uniform buffer gets a minimum size,
because a Vulkan buffer of size 0 is invalid and crashed the driver call after it (until 2026-12-26).

No unit test: `init()` needs a Vulkan device. To check by hand, put this into the effect folder below
as `nouniform.fx`, start with `--reshade-effect nouniform.fx`, and expect the picture's colours
inverted; then the same with an empty file, and with one holding `float4 ps( { broken`.

```hlsl
texture2D t : COLOR; sampler2D s { Texture = t; };
void vs(in uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD) { uv = float2(id == 2 ? 2.0 : 0.0, id == 1 ? 2.0 : 0.0); pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }
float4 ps(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(1 - tex2D(s, uv).rgb, 1); }
technique T { pass { VertexShader = vs; PixelShader = ps; } }
```

## Where effect files are searched, and how a stale copy shadows a new one

`ReshadeEffectPipeline::init()` resolves an effect name to a file by trying four
directories in order, taking the **first** that has it:

1. `$LOCAL/share/gamescope-ritz/reshade/Shaders/`
2. `$LOCAL/share/gamescope/reshade/Shaders/` — legacy, unnamespaced
3. `$USR/share/gamescope-ritz/reshade/Shaders/`
4. `$USR/share/gamescope/reshade/Shaders/` — legacy, unnamespaced

`Why the legacy entries:` this fork namespaced its data directory to
`gamescope-ritz` so it can be installed beside a packaged `/usr/bin/gamescope` without
either clobbering the other's `share/gamescope/reshade`. The plain `gamescope` paths stay
in the list so a shader library a user already had keeps working instead of silently
going unread.

**The hazard.** Because a user-scope hit wins over a system-scope one, an old
`~/.local/share/gamescope/reshade/Shaders/foo.fx` shadows the current
`/usr/share/gamescope-ritz/reshade/Shaders/foo.fx` — with no error, because the older
file compiles perfectly well. It is simply the wrong version, and every uniform the
newer version added is now a name the compiled module never declares. `RuntimeUniform`
looks each uniform up by its `source = "..."` annotation, so a value pushed under a name
the module does not declare is *dropped*: the control moves, nothing on screen changes.

**How to tell.** The mismatch is logged once per uniform name to the `gamescope_reshade`
log scope (the overlay's "loaded from" / "uniforms" Facts rows that surfaced the same
data were removed 2026-09-05 with the bundled `.fx` they existed to diagnose; the
diagnostics functions `reshade_effect_manager_shader_source()` /
`reshade_effect_manager_missing_uniforms()` remain for the log path). `Why once, and why it is a warning rather
than a hard failure:` a user's own `.fx` is allowed to omit uniforms gamescope knows
about — that is a legitimate, working configuration — so this must not refuse to run the
effect; and the uniform push happens on every slider tick, so an unthrottled log would
flood. The state lives in `reshade_effect_manager.cpp`'s "Effect diagnostics" block
(`reshade_effect_manager_shader_source()` /
`reshade_effect_manager_missing_uniforms()`), behind its own mutex so it never touches
the per-frame uniform lock.

## Using it

A client (or Gamescope's own tooling) binds the `gamescope_reshade` protocol global, sends
the path to an `.fx` effect file to compile, waits for the compiled-effect callback/event,
enables it, and optionally pushes uniform variable values to drive runtime parameters
(e.g. a strength slider) each frame.

## Options

| Config key | Default | Meaning |
| --- | --- | --- |
| `ReshadeEffectFlag::AlwaysScanout` (`src/reshade_effect_manager.hpp:ReshadeEffectFlag`) | off | Per-pipeline flag bit; effect always contributes to the scanout-eligible output rather than only an intermediate buffer. |

## Related links

- [scaling-filters](scaling-filters.md) — the separate, built-in FSR/NIS upscale/sharpen path this feature is not part of.
- [compositing-vulkan](compositing-vulkan.md) — the Vulkan composite path ReShade pipelines execute within.
- [wayland-protocols](wayland-protocols.md) — conventions for Gamescope's custom protocols, including `gamescope-reshade.xml`.
- [shader-effects](shader-effects.md) — the fork's bundled effects (Saturation, Vibrancy, Shadow Control, Pre-Sharpen, Adaptive Brightness), a native compute pre-pass that *replaced* the combined `.fx` this loader used to run.
