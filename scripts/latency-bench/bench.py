#!/usr/bin/env python3
"""Input-to-display delay of one or more gamescope builds, hidden. See README.md."""
import argparse, bisect, glob, json, os, random, re, shutil, signal, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
BITS, CELLS = 12, 14

# ---- configurations: (gamescope arguments, gamescope-ritz profile sections) ----

def fg(**kw):
    d = {'enabled': True, 'mode': 'target', 'multiplier': 2, 'priority': 'low_latency', 'motion_version': 'v4'}
    d.update(kw)
    return {'framegen': d}

HUD = {'fps_display': {'enabled': True, 'update_mode': 'smoothing'}}
CONFIGS = {
    # argument-only: work with any gamescope
    'floor': ([], {}),                       # client directly on the host, no gamescope
    'default': ([], {}),
    'best': (['-f', '--adaptive-sync', '--rt'], {}),
    'immediate': (['--immediate-flips'], {}),
    'fsr': (['-F', 'fsr'], {}),
    'nis': (['-F', 'nis'], {}),
    'down': (['-w', '2560', '-h', '1440'], {}),
    'fsr-down': (['-w', '2560', '-h', '1440', '-F', 'fsr'], {}),
    # gamescope-ritz settings
    'off': ([], {'gamescope': {'low_latency_wakeup': False}}),
    'hud': ([], HUD),
    'hud-changing': ([], {'fps_display': {'enabled': True, 'update_mode': 'immediate'}}),
    'crosshair': ([], {'crosshair': {'enabled': True}}),
    'hud-crosshair': ([], {'crosshair': {'enabled': True}, **HUD}),
    'hud-changing-crosshair': ([], {'crosshair': {'enabled': True}, 'fps_display': {'enabled': True, 'update_mode': 'immediate'}}),
    'shader': ([], {'reshade': {'vibrancy': {'enabled': True, 'strength': 1.0}}}),
    'autovsync': ([], {'gamescope': {'auto_vsync': True}}),
    'tearing': ([], {'gamescope': {'tearing_enabled': True}}),
    'blur': ([], {'motion_blur': {'enabled': True}}),
    'fg-ll-2x': ([], fg(mode='fixed')),
    'fg-smooth-2x': ([], fg(mode='fixed', priority='smoothness')),
    'fg-ll': ([], fg()),
    'fg-smooth': ([], fg(priority='smoothness')),
    'fg-ll-warp': ([], fg(mouse_warp=True)),
    'mix': ([], dict(fg(), crosshair={'enabled': True}, **HUD)),
}
# Added to a configuration with "+": "hud+tear", "default+vrr".
MODS = {
    'tear': (['--immediate-flips'], {}),   # Allow tearing (a no-op in upstream nested on Wayland)
    'vrr': (['--adaptive-sync'], {}),
    'nowake': ([], {'gamescope': {'low_latency_wakeup': False}}),
    'noout': ([], {'gamescope': {'low_latency_output': False}}),
    'hud': ([], HUD),
    'small': (['-w', '1280', '-h', '720'], {}),   # the game at 720p, so that FSR and NIS have something to do
    'fx': ([], {'reshade': {k: {'enabled': True} for k in ('vibrancy', 'bloom', 'sharpener')}}),
    'blur': ([], {'motion_blur': {'enabled': True}}),
    'ultra': ([], {'gamescope': {'ultra_low_latency': True}}),
    'limit72': ([], {'gamescope': {'fps_limit': 72}}),   # divides 144 Hz: on the refresh grid without Low-latency output
}
# What the host does (host.c). "hint" tears for surfaces that ask to.
HOSTS = {'hint': [], 'tear': ['--force-tear'], 'notear': ['--no-tear'], 'vrr': ['--vrr'],
         'vrr-tear': ['--vrr', '--force-tear'], 'queue': ['--flip-queue']}

def configure(name):
    args, profile = [], {}
    base, *mods = name.split('+')
    for a, p in [CONFIGS[base], *(MODS[m] for m in mods)]:
        args += a
        for section, keys in p.items():
            profile[section] = {**profile.get(section, {}), **keys}
    return args, profile

# (build label, config, refresh Hz, client fps; 0 = uncapped, 'fifo' = vsync)
def matrix(name):
    main = lambda b, c: (b, c, 280, 200)
    core = [('host', 'floor'), ('vanilla', 'default'), ('ours', 'default'), ('ours', 'off'), ('ours', 'fg-ll')]
    return {
        'baseline': [main('host', 'floor'), main('vanilla', 'default'), main('vanilla', 'best'),
                     main('vanilla', 'immediate'), main('ours', 'default'), main('ours', 'off')],
        'overlay': [main('ours', c) for c in ('default', 'hud', 'hud-changing', 'crosshair', 'fsr')]
                   + [main('vanilla', 'fsr')],
        'features': [main('ours', c) for c in ('default', 'nis', 'shader', 'autovsync', 'blur', 'fg-ll-2x', 'fg-smooth-2x',
                                               'fg-ll', 'fg-smooth', 'fg-ll-warp', 'mix', 'down', 'fsr-down')]
                    + [main('vanilla', 'nis'), main('vanilla', 'down'), main('vanilla', 'fsr-down')],
        'rates': [(b, c, 280, f) for f in (100, 400, 0, 'fifo') for b, c in core]
                 + [('ours', 'autovsync', 280, 400)],
        'refresh': [(b, c, 144, f) for f in (100, 200) for b, c in core]
                   + [('ours', 'fg-smooth', 144, 100), ('ours', 'mix', 144, 100)],
    }[name]

# ---- running ----

def build_tools(work):
    os.makedirs(work, exist_ok=True)
    def cc(src, libs, out):
        flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', *libs], text=True).split()
        subprocess.check_call(['cc', '-O2', '-Wall', '-D_GNU_SOURCE', '-DWLR_USE_UNSTABLE', os.path.join(HERE, src),
                               '-o', out, *flags, '-lm'])
    wlroots = next(p for p in ('wlroots-0.20', 'wlroots-0.19') if not subprocess.call(['pkg-config', '--exists', p]))
    host, client = os.path.join(work, 'host'), os.path.join(work, 'client')
    cc('host.c', [wlroots, 'wayland-server', 'xkbcommon', 'libdrm'], host)
    cc('client.c', ['sdl2', 'gl', 'vulkan'], client)
    return host, client

def sweep(runtime):
    """Kill whatever still carries this run's private runtime directory (only processes we started)."""
    mark = f'XDG_RUNTIME_DIR={runtime}\0'.encode()
    for sig in (signal.SIGTERM, signal.SIGKILL):
        hit = False
        for d in glob.glob('/proc/[0-9]*'):
            try:
                with open(d + '/environ', 'rb') as f:
                    if mark in f.read():
                        os.kill(int(d[6:]), sig); hit = True
            except OSError:
                pass
        if not hit:
            return
        time.sleep(1.0)

def load():
    busy = []
    for p in glob.glob('/sys/class/drm/card*/device/gpu_busy_percent'):
        try:
            busy.append(int(open(p).read()))
        except (OSError, ValueError):
            pass
    return {'load1': os.getloadavg()[0], 'gpu_busy': max(busy) if busy else None}

COMPILERS = {'cc1', 'cc1plus', 'clang', 'clang++', 'glslang', 'glslangValidator', 'glslc', 'ninja', 'make', 'ld.lld', 'ld.bfd', 'mold', 'lto1', 'rustc'}

def compiling():
    found = set()
    for p in glob.glob('/proc/[0-9]*/comm'):
        try:
            name = open(p).read().strip()
        except OSError:
            continue
        if name in {c[:15] for c in COMPILERS}:
            found.add(name)
    return sorted(found)

def wait_quiet():
    """A build elsewhere on the machine skews timing: wait until there has been none for 10 s."""
    if not compiling():
        return
    print(f'waiting for a build to finish ({", ".join(compiling())}) ...', flush=True)
    quiet = 0
    while quiet < 10:
        time.sleep(2)
        quiet = 0 if compiling() else quiet + 2

def layer_dir(binary, outdir):
    """A private implicit-layer directory holding only this build's own gamescope WSI layer."""
    build = os.path.dirname(os.path.dirname(binary))   # BUILD/src/gamescope
    found = glob.glob(f'{build}/layer/*.json')
    if len(found) != 1:
        sys.exit(f'{binary}: no built WSI layer in {build}/layer (needed by --client {{vk,zink}})')
    m = json.load(open(found[0]))
    lib = os.path.join(build, 'layer', os.path.basename(m['layer']['library_path']))
    if not os.path.exists(lib):
        sys.exit(f'{lib}: not built')
    m['layer']['library_path'] = lib
    d = f'{outdir}/layer'
    os.makedirs(d, exist_ok=True)
    with open(f'{d}/layer.json', 'w') as f:
        json.dump(m, f)
    return d, lib

def gpu_ns(pid):
    """GPU engine time a process has used (amdgpu fdinfo), ns by engine."""
    used = {}
    for p in glob.glob(f'/proc/{pid}/fdinfo/*'):
        try:
            text = open(p).read()
        except OSError:
            continue
        m = re.search(r'drm-client-id:\s*(\d+)', text)
        if m:
            used[m.group(1)] = {k: int(v) for k, v in re.findall(r'drm-engine-(\w+):\s*(\d+) ns', text)}
    total = {}
    for c in used.values():
        for k, v in c.items():
            total[k] = total.get(k, 0) + v
    return total

def run_one(a, tools, builds, case, outdir):
    build, config, refresh, fps = case
    host_bin, client_bin = tools
    gs_args, profile = configure(config)
    for d in ('config/gamescope-ritz/profiles', 'cache', 'data', 'home'):
        os.makedirs(f'{outdir}/{d}', exist_ok=True)
    base = {'schema_version': 5, 'name': 'Default', 'kind': 'general', 'audio': {'capture': False},
            'overlay': {'startup_announce_enabled': False}}
    base.update(profile)
    with open(f'{outdir}/config/gamescope-ritz/profiles/Default.json', 'w') as f:
        json.dump(base, f)
    runtime = tempfile.mkdtemp(prefix='lb-')   # short: unix socket paths are limited
    drop = ('DISPLAY', 'WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS', 'LD_PRELOAD', 'RITZ_GS_APPID', 'GS_RITZ_PROFILE')
    env = {k: v for k, v in os.environ.items()
           if k not in drop and not k.startswith(('ENABLE_GAMESCOPE', 'GAMESCOPE', 'SWAY', 'HYPRLAND', 'SDL_'))}
    env.update(XDG_RUNTIME_DIR=runtime, XDG_CONFIG_HOME=f'{outdir}/config', XDG_CACHE_HOME=f'{outdir}/cache',
               XDG_DATA_HOME=f'{outdir}/data', PIPEWIRE_REMOTE='none', PULSE_SERVER='none', SDL_AUDIODRIVER='dummy',
               VK_LOADER_LAYERS_DISABLE='~implicit~')   # no third-party layers loading themselves
    env.update(dict(e.split('=', 1) for e in a.env))
    w, h = map(int, a.size.split('x'))
    procs, info = [], {'before': load()}
    def spawn(cmd, log, e, **kw):
        p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=e, start_new_session=True, **kw)
        procs.append(p)
        return p
    try:
        host = subprocess.Popen([host_bin, '--width', str(w), '--height', str(h), '--refresh', str(refresh),
                                 '--samples', str(a.samples), '--settle', str(a.settle), '--latch-us', str(a.latch_us),
                                 '--timeout', str(a.settle + a.samples * 0.075 + 30), '--log', f'{outdir}/host.log',
                                 '--fences', a.fences, *HOSTS[a.host]],
                                stdout=subprocess.PIPE, stderr=open(f'{outdir}/host.err', 'w'), env=env,
                                start_new_session=True, text=True)
        procs.append(host)
        sock = host.stdout.readline().split()[1]
        henv = dict(env, WAYLAND_DISPLAY=sock)
        client = [client_bin, '0' if fps == 'fifo' else str(fps), '1' if fps == 'fifo' else '0', f'{outdir}/client.log',
                  str(a.gpu_load), *(['vk'] if a.client == 'vk' else [])]
        client_env = ['SDL_VIDEODRIVER=x11']
        if config != 'floor' and a.client != 'gl':
            d, lib = layer_dir(builds[build], outdir)
            info['layer_wanted'] = lib
            # Only this directory's manifest is searched, so no installed layer can load instead.
            client_env += [f'VK_IMPLICIT_LAYER_PATH={d}', 'ENABLE_GAMESCOPE_WSI=1', 'ENABLE_GAMESCOPE_RITZ_WSI=1']
            client_env = ['-u', 'VK_LOADER_LAYERS_DISABLE', *client_env]
        if a.client == 'zink':   # the OpenGL client over Vulkan: passes the layer, can load the GPU
            client_env += ['MESA_LOADER_DRIVER_OVERRIDE=zink']
        log = open(f'{outdir}/gs.log', 'w')
        if config == 'floor':
            spawn(client, log, dict(henv, SDL_VIDEODRIVER='wayland',
                                    **({'MESA_LOADER_DRIVER_OVERRIDE': 'zink'} if a.client == 'zink' else {})))
        else:
            gs = [builds[build], '--backend', 'wayland', '-W', str(w), '-H', str(h), '-r', str(refresh)]
            if '-w' not in gs_args:
                gs += ['-w', str(w), '-h', str(h)]
            gsp = spawn(gs + gs_args + ['--', 'env', *client_env, *client], log, henv)
        if a.gpu_hog:   # another program keeping the GPU's graphics queue busy, shown nowhere
            spawn([client_bin, '200', '0', f'{outdir}/hog.log', str(a.gpu_hog)], open(f'{outdir}/hog.err', 'w'),
                  dict(env, SDL_VIDEODRIVER='offscreen'))
        asked, tick, gpu0, gpu1 = False, 0, None, None
        while host.poll() is None:
            time.sleep(0.2)
            tick += 1
            if asked and config != 'floor':
                now = (time.monotonic_ns(), gpu_ns(gsp.pid))
                if now[1]:
                    gpu0, gpu1 = gpu0 or now, now
            if tick % 5 == 0 and compiling():
                info['disturbed'] = True
            # Well before the first sample: one slow picture at the start (probably the first status line)
            # keeps the wake-up lead wide for a second.
            if not asked and os.path.exists(f'{outdir}/host.log') and open(f'{outdir}/host.log').read().count('\nF ') > 60:
                asked = True
                if config != 'floor':
                    ctl = os.path.join(os.path.dirname(builds[build]), 'gamescopectl')
                    m = re.search(r"wayland display '([^']+)", open(f'{outdir}/gs.log', errors='replace').read())
                    cenv = dict(env, GAMESCOPE_WAYLAND_DISPLAY=m.group(1) if m else 'gamescope-0')
                    cmds = [['ritz_status', '1']] if build != 'vanilla' else []
                    cmds += [c.split(None, 1) for c in a.convar]   # one value argument, spaces kept
                    for c in cmds:
                        subprocess.run([ctl, *c], env=cenv, capture_output=True, timeout=5)
        info['host_exit'] = host.returncode
        if gpu1 and gpu1[0] > gpu0[0]:   # gamescope's own GPU time while sampling, percent of one engine
            info['gs_gpu_pct'] = {k: round(100 * (v - gpu0[1].get(k, 0)) / (gpu1[0] - gpu0[0]), 2)
                                  for k, v in gpu1[1].items() if v > gpu0[1].get(k, 0)}
    finally:
        for p in reversed(procs):
            try:
                os.killpg(p.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
        for p in procs:
            try:
                p.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
        sweep(runtime)
        shutil.rmtree(runtime, ignore_errors=True)
    return info

# ---- analysis ----

def pct(v, p):
    v = sorted(v)
    k = (len(v) - 1) * p / 100
    i = int(k)
    return v[i] + (v[min(i + 1, len(v) - 1)] - v[i]) * (k - i)

def decode(levels):
    white, black = levels[BITS], levels[BITS + 1]
    v = [(l - black) / (white - black) for l in levels[:BITS]]
    n, g = 0, sum(1 << i for i, x in enumerate(v) if x > 0.5)
    while g:
        n ^= g
        g >>= 1
    return n, v

def analyse(outdir):
    inj, frames, tear, host_counts = {}, [], False, {}
    for line in open(f'{outdir}/host.log'):
        p = line.split()
        if p[0] == 'I':
            inj[int(p[1])] = int(p[2])
        elif p[0] == 'F' and len(p) == 3 + CELLS:
            lv = list(map(int, p[3:]))
            if lv[BITS] - lv[BITS + 1] > 60:
                n, v = decode(lv)
                frames.append((int(p[2]), int(p[1]), n, v))
        elif p[0] == 'T':
            tear = True
        elif p[0] == 'D':
            host_counts = dict(zip(('refreshes', 'commits', 'latches', 'unready', 'unready_commit'), map(int, p[1:])))
    got, sent, cfps, loads, layers, present = {}, [], [], [], [], None
    for line in open(f'{outdir}/client.log'):
        p = line.split()
        if p and p[0] == 'E':
            got[int(p[1])] = int(p[2])
        elif p and p[0] == 'S':
            sent.append((int(p[1]), int(p[2])))
        elif p and p[0] == 'FPS':
            cfps.append(float(p[1]))
        elif p and p[0] == 'LOAD':
            loads.append(float(p[2]))
        elif p and p[0] == 'LAYER':
            layers.append(line[6:].strip())
        elif p and p[0] == 'PRESENT':
            present = p[1]
    if not inj or not frames:
        return {'error': 'no samples'}
    sn = [s[0] for s in sent]
    t4s = [f[0] for f in frames]
    rows = []
    for n, t0 in inj.items():
        i = bisect.bisect_left(sn, n)
        if n not in got or i == len(sent):
            continue
        k = bisect.bisect_left(t4s, t0)
        first = full = None
        bit = ((n ^ (n >> 1)) ^ ((n - 1) ^ ((n - 1) >> 1))).bit_length() - 1
        want = (n ^ (n >> 1)) >> bit & 1
        for t4, t3, m, v in frames[k:k + 2000]:
            if first is None and (v[bit] - (1 - want)) * (1 if want else -1) > 0.15:
                first = t4
            if m >= n:
                full = (t4, t3)
                break
        if not full:
            continue
        t1, t2, (t4, t3) = got[n], sent[i][1], full
        rows.append({'total': t4 - t0, 'input': t1 - t0, 'game': t2 - t1, 'display': t4 - t2,
                     'gamescope': t3 - t2, 'host': t4 - t3, 'first': (first or t4) - t0})
    t_first, t_last = min(inj.values()), max(inj.values())
    shown = sum(1 for f in frames if t_first <= f[0] <= t_last)
    r = {'n': len(rows), 'injected': len(inj), 'client_events': max(got, default=0),
         'client_fps': statistics.median(cfps[1:] or cfps or [0]),
         'client_load_ms': statistics.median(loads[1:] or loads or [0]),
         'presented_fps': shown / max((t_last - t_first) / 1e9, 1e-9), 'tearing_hint': tear,
         'layers': layers, 'present_mode': present, **host_counts}
    # A lost or extra motion event shifts every later match: such a run is not usable.
    r['valid'] = len(rows) >= 0.95 * len(inj) and max(got, default=0) == len(inj)
    for key in ('total', 'input', 'game', 'display', 'gamescope', 'host', 'first'):
        v = [x[key] / 1e6 for x in rows]
        if v:
            r[key] = {'med': pct(v, 50), 'mean': statistics.mean(v), 'p95': pct(v, 95), 'p99': pct(v, 99)}
    return r

def gs_log(outdir):
    """What the build itself says: share of composited paints, wake-up lead, longest draw (ms)."""
    try:
        text = open(f'{outdir}/gs.log', errors='replace').read()
    except OSError:
        return {}
    r = {}
    m = re.findall(r'composite (\d+)% gate', text)          # gamescope-ritz: ritz_status
    if m:
        r['composite_pct'] = int(m[-1])
    m = re.findall(r'lead (?:measured|default|vrr) ([\d.]+) ms ring-max [\d.]+ max-draw ([\d.]+)', text)
    if m:
        r['lead_ms'], r['draw_ms'] = map(float, m[-1])
    m = re.findall(r'lastOffset: [\d.]+ms - drawTime: ([\d.]+)ms offset: ([\d.]+)ms', text)   # --convar 'vblank_debug 1'
    if m:
        r['draw_ms'], r['lead_ms'] = (statistics.median(float(x[i]) for x in m) for i in (0, 1))
    # Over all status intervals but the first: the lead and longest draw, and the commit / overlay counters.
    m = re.findall(r'lead (?:measured|default|vrr) ([\d.]+) ms ring-max [\d.]+ max-draw ([\d.]+)', text)[1:]
    if m:
        r['lead_med_ms'] = statistics.median(float(x[0]) for x in m)
        r['lead_max_ms'] = max(float(x[0]) for x in m)
        r['draw_max_med_ms'] = statistics.median(float(x[1]) for x in m)
        r['draw_max_ms'] = max(float(x[1]) for x in m)
    for key, rx in (('ready', r'ready-at-import ([\d.]+)/s tick-pass ([\d.]+) taken-later ([\d.]+)'),
                    ('overlay', r'overlay draws ([\d.]+)/s late ([\d.]+)')):
        m = re.findall(rx, text)
        if m:
            r[key] = [round(statistics.mean(float(x[i]) for x in m), 2) for i in range(len(m[0]))]
    # The delay profiler's own numbers (medians over the intervals after the first): what it says a
    # switch saves can be held against the difference of two runs.
    # delay_menu: what it works out for play behind an open menu (--convar 'settings_overlay_visible 1').
    names = ('now', 'line', 'framegen', 'blur', 'wait', 'draw', 'head', 'without', 'ultra', 'desktop', 'lead',
             'wake', 'wake_why', 'output', 'output_why', 'late', 'vsync', 'hold', 'pacer', 'menu', 'drawing')
    for key, what in (('delay', 'delay'), ('delay_menu', 'delay behind the menu')):
        m = re.findall(rf'status: {what} now ([-\d.]+) line ([-\d.]+) framegen ([-\d.]+) blur ([-\d.]+) wait ([-\d.]+) draw ([-\d.]+) head ([-\d.]+) ms'
                       r' \| without ([-\d.]+) \| ultra saves ([-\d.]+) \| desktop ([-\d.]+) \| lead ([-\d.]+)'
                       r' \| wake-up (?:on|off) ([-+\d.]+) \((.*?)\) \| output (?:on|off) ([-\d.]+)\+? \((.*?)\)'
                       r' \| late ([-\d]+)% vsync ([-\d]+)% arrival [-\d]+% \| hold ([-\d.]+), pacer ([-\d.]+) \| menu ([-\d.]+) \| drawing: (.*)', text)[1:]
        if m:
            r[key] = {k: m[-1][i] if k.endswith('why') or k == 'drawing' else statistics.median(float(x[i]) for x in m) for i, k in enumerate(names)}
    m = re.search(r'status: .*?\| (fg (?!off).*?)$', text, re.M)
    if m:
        r['fg_status'] = m.group(1)[:200]
    return r

def table(results):
    groups = {}
    for r in results:
        if r.get('valid'):
            groups.setdefault((r['refresh'], str(r['fps']), r.get('host_mode', 'hint'), r['build'], r['config']), []).append(r)
    out = ['| Hz | client fps | host kind | build | config | runs | n | total med (run min-max) | p95 | p99 | input | game | display '
           '| commit | host | first blend | shown fps | game fps | gs GPU % |', '|' + '---|' * 19]
    for (hz, fps, kind, b, c), rs in groups.items():
        m = lambda k, s='med': statistics.median(r[k][s] for r in rs)
        meds = [r['total']['med'] for r in rs]
        fps = {'0': 'uncapped'}.get(fps, fps)
        gpu = statistics.median(sum(r.get('gs_gpu_pct', {}).values()) for r in rs)
        out.append(f'| {hz} | {fps} | {kind} | {b} | {c} | {len(rs)} | {sum(r["n"] for r in rs)} | {m("total"):.2f} ({min(meds):.2f}-{max(meds):.2f}) '
                   f'| {m("total", "p95"):.2f} | {m("total", "p99"):.2f} | {m("input"):.2f} | {m("game"):.2f} | {m("display"):.2f} '
                   f'| {m("gamescope"):.2f} | {m("host"):.2f} | {m("first"):.2f} | {statistics.median(r["presented_fps"] for r in rs):.0f} '
                   f'| {statistics.median(r["client_fps"] for r in rs):.0f} | {gpu:.1f} |')
    return '\n'.join(out)

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build', action='append', default=[], metavar='LABEL=GAMESCOPE', help='label=path of a gamescope binary')
    ap.add_argument('--set', action='append', default=[], metavar='NAME', help='baseline, overlay, features, rates, refresh')
    ap.add_argument('--run', action='append', default=[], metavar='LABEL:CONFIG[:HZ[:FPS]]', help='one case; default 280 Hz, 200 fps')
    ap.add_argument('--repeats', type=int, default=3)
    ap.add_argument('--samples', type=int, default=120)
    ap.add_argument('--settle', type=float, default=5.0, help='seconds after the first frame before sampling')
    ap.add_argument('--size', default='1920x1080')
    ap.add_argument('--gpu-load', type=float, default=0, metavar='MS',
                    help="GPU time the client's frames cost (0 = next to nothing)")
    ap.add_argument('--gpu-hog', type=float, default=0, metavar='MS',
                    help='a second, hidden program spending MS of GPU time every 5 ms beside the game')
    ap.add_argument('--host', default='hint', choices=HOSTS, help='what kind of host (README)')
    ap.add_argument('--client', default='gl', choices=('gl', 'vk', 'zink'),
                    help="gl: OpenGL (never asks for async flips); vk / zink: through the build's own WSI layer")
    ap.add_argument('--fences', default='latch', choices=('latch', 'commit'),
                    help='which fences the host judges "GPU finished" by')
    ap.add_argument('--latch-us', type=int, default=500, help='how long before a refresh the host takes the picture')
    ap.add_argument('--env', action='append', default=[], metavar='KEY=VALUE')
    ap.add_argument('--convar', action='append', default=[], metavar="'NAME VALUE'", help='set through gamescopectl once running')
    ap.add_argument('--out', default='latency-bench-out')
    ap.add_argument('--report', action='store_true', help='only print the table of --out')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    path = f'{out}/results.jsonl'
    if a.report:
        print(table([json.loads(l) for l in open(path)]))
        return
    builds = {k: os.path.abspath(v) for k, v in (b.split('=', 1) for b in a.build)}
    cases = [c for s in a.set for c in matrix(s)]
    for spec in a.run:
        p = spec.split(':')
        cases.append((p[0], p[1], int(p[2]) if len(p) > 2 else 280,
                      (p[3] if p[3] == 'fifo' else int(p[3])) if len(p) > 3 else 200))
    cases = list(dict.fromkeys(cases))
    missing = {c[0] for c in cases} - set(builds) - {'host'}
    if missing:
        print(f'skipping cases of builds not given: {", ".join(sorted(missing))}', file=sys.stderr)
        cases = [c for c in cases if c[0] not in missing]
    if not cases:
        ap.error('nothing to run')
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))   # so that "finally" cleans up
    tools = build_tools(f'{out}/bin')
    results = []
    for rep in range(a.repeats):   # repeats interleave the cases, each pass in a new order
        for case in random.sample(cases, len(cases)):
            b, c, hz, fps = case
            for attempt in range(4):   # a run that overlapped a build is repeated
                wait_quiet()
                d = f'{out}/runs/{b}-{c}-{hz}-{fps}-{int(time.time() * 1000)}'
                os.makedirs(d)
                info = run_one(a, tools, builds, case, d)
                try:
                    r = analyse(d)
                except (OSError, ValueError, IndexError) as e:
                    r = {'error': repr(e)}
                r.update(gs_log(d))
                if not info.get('disturbed') and not compiling():
                    break
                print(f'{b}:{c} overlapped a build, repeating', flush=True)
                r['valid'] = False
            if 'layer_wanted' in info and r.get('valid'):   # the client must have mapped this build's layer
                r['valid'] = [l for l in r.get('layers', []) if 'gamescope' in l] == [info['layer_wanted']]
            r.update(info, after=load(), build=b, config=c, refresh=hz, fps=fps, dir=os.path.basename(d),
                     gpu_load=a.gpu_load, gpu_hog=a.gpu_hog, host_mode=a.host, client=a.client)
            results.append(r)
            with open(path, 'a') as f:
                f.write(json.dumps(r) + '\n')
            t = r.get('total', {})
            print(f'[{rep + 1}/{a.repeats}] {b}:{c} {hz} Hz {fps} fps: n={r.get("n", 0)} valid={r.get("valid", False)} '
                  f'total {t.get("med", float("nan")):.2f}/{t.get("p95", float("nan")):.2f} ms load {r["before"]}', flush=True)
    print(table(results))

if __name__ == '__main__':
    main()
