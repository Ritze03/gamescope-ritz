#!/usr/bin/env python3
"""Comparison picture of frame generation settings on a capture (superdoc/features/frame-generation-compare.md).

  fg-compare.py CAPTURE_DIR --row "Name=PROGRAM[:k=v,..]" [--row ..] -o out.png [--pair N] [--box x,y,w,h]
                [--anim out.webp|out.mp4] [--lock FILE] [--open]
  fg-compare.py --self-test

CAPTURE_DIR is a `gamescopectl ritz_fg_capture` folder. PROGRAM is the library's test program (fgtest); every row
renders with the capture's own settings, with the row's k=v on top. Rows: the versions. Columns: a real frame, the
frames generated 10 to 90 % of the way to the next one, the next real frame, all cut to the same box."""
import argparse, os, re, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw, ImageFont

STILLS = (0.1, 0.3, 0.5, 0.7, 0.9)   # the picture's columns
LOOP = (0.2, 0.4, 0.6, 0.8)          # the animation: even steps from one real frame to the next
MAX_W, GAP, HEAD, LOOP_FPS = 3300, 6, 84, 8


def load_capture(d):
    """(width, height, BGRA?, the capture's settings, [(prev file, curr file)]) of capture.txt."""
    head, sets, pairs = {}, {}, []
    for line in open(os.path.join(d, 'capture.txt'), errors='replace'):
        w = line.split()
        if not w: continue
        kv = dict(t.split('=', 1) for t in w[1:] if '=' in t)
        if w[0] == 'capture': head = kv
        elif w[0] == 'setting': sets.update((k, v) for k, v in kv.items() if k != 'text')
        elif w[0] == 'frame' and (kv['prev_file'], kv['curr_file']) not in pairs: pairs.append((kv['prev_file'], kv['curr_file']))
    vk = int(head.get('vk_format', 0))
    if vk not in (37, 43, 44, 50): sys.exit('only 8-bit captures (this one: %s)' % head.get('format_name', 'no capture line'))
    if not pairs: sys.exit('the capture holds no generated frame')
    if sets.get('v4Edges') == '3': sets['v4Edges'] = 'quality'   # a 2026-12-28 build's fourth value: the same picture; fgtest refuses 3
    return int(head['width']), int(head['height']), vk in (44, 50), sets, pairs


def luma(rgba):   # at a quarter of the size, enough to find motion
    return rgba[::4, ::4, :3].astype(np.float32).mean(2)


def auto_box(prev, curr, W, H):
    """The box, near the middle, where the two real frames differ most after the picture's overall shift is taken out."""
    a, b = luma(prev), luma(curr)
    c = np.fft.rfft2(b) * np.conj(np.fft.rfft2(a))
    peak = np.fft.irfft2(c / (np.abs(c) + 1e-6), a.shape)
    dy, dx = np.unravel_index(peak.argmax(), a.shape)
    dy, dx = ((int(v) + n // 2) % n - n // 2 for v, n in ((dy, a.shape[0]), (dx, a.shape[1])))
    diff = np.abs(b - np.roll(a, (dy, dx), (0, 1)))
    m, n = abs(dy) + 2, abs(dx) + 2   # the edge the shift brought in compares nothing
    inner = np.zeros_like(diff)
    inner[m:-m, n:-n] = diff[m:-m, n:-n]
    # a third-person character stands near the middle; the sides change more in any camera turn
    v, u = (np.arange(k) / k - 0.5 for k in a.shape)
    inner *= np.exp(-((u[None, :] / 0.25) ** 2 + (v[:, None] / 0.3) ** 2))
    bw, bh = min(W, round(H * 420 / 1080)), min(H, round(H * 440 / 1080))
    w, h = max(1, min(bw // 4, a.shape[1])), max(1, min(bh // 4, a.shape[0]))
    s = np.zeros((a.shape[0] + 1, a.shape[1] + 1))
    s[1:, 1:] = inner.cumsum(0).cumsum(1)
    total = s[h:, w:] - s[:-h, w:] - s[h:, :-w] + s[:-h, :-w]
    y, x = np.unravel_index(total.argmax(), total.shape)
    return min(int(x) * 4, W - bw), min(int(y) * 4, H - bh), bw, bh


def render(program, extra, base, raws, pairs, size, bgra, ts, tmp, lock):
    """One run of the test program over every pair: out[pair][t] = RGBA picture."""
    W, H = size
    base = dict(base)
    while True:
        files = []
        for i, (p, c) in enumerate(pairs): files += [raws[p], raws[c], os.path.join(tmp, 'o%d' % i)]
        sets = ','.join(['%s=%s' % kv for kv in base.items()] + ([extra] if extra else []))
        cmd = ((['flock', lock] if lock else []) + ['nice', '-n', '15', program] + (['--bgra'] if bgra else [])
               + ['--split', '--t', ','.join(map(str, ts)), '--set', sets, str(W), str(H)] + files)
        r = subprocess.run(cmd, capture_output=True, text=True)
        if not r.returncode: break
        unknown = re.search(r'unknown setting (\w+)', r.stderr + r.stdout)
        if unknown and base.pop(unknown[1], None) is not None: continue   # an older program lacks a setting of the capture
        sys.exit('%s failed (%d):\n%s' % (program, r.returncode, (r.stdout + r.stderr)[-1500:]))
    out = []
    for i in range(len(pairs)):
        names = [os.path.join(tmp, 'o%d.%d' % (i, k)) for k in range(len(ts))]
        out.append([np.fromfile(n, np.uint8).reshape(H, W, 4) for n in names])
        for n in names: os.remove(n)
    return out


def cut(rgba, box, scale=1.0):
    x, y, w, h = box
    im = Image.fromarray(np.ascontiguousarray(rgba[y:y + h, x:x + w, :3]))
    return im if scale >= 1.0 else im.resize((int(w * scale), int(h * scale)), Image.LANCZOS)


def sheet(names, cells, heads, caption):
    """names x heads picture grid; cells[row][column] are equally sized."""
    big, small = ImageFont.load_default(30), ImageFont.load_default(24)
    probe = ImageDraw.Draw(Image.new('RGB', (1, 1)))
    label = int(max(probe.textlength(n, font=big) for n in names)) + 40
    cw, ch = cells[0][0].size
    img = Image.new('RGB', (label + len(heads) * (cw + GAP), HEAD + len(names) * (ch + GAP)), 'black')
    d = ImageDraw.Draw(img)
    d.text((14, 10), caption, fill=(150, 150, 150), font=small)
    for k, t in enumerate(heads): d.text((label + k * (cw + GAP) + 8, 48), t, fill='white', font=small)
    for r, name in enumerate(names):
        y = HEAD + r * (ch + GAP)
        d.text((14, y + ch // 2 - 16), name, fill='white', font=big)
        for k, cell in enumerate(cells[r]): img.paste(cell, (label + k * (cw + GAP), y))
    return img


def animate(path, names, loops, box, reals, pairs):
    """The versions side by side, stepping slowly through every pair: the real frame, then the generated ones."""
    font = ImageFont.load_default(28)
    w, h = box[2], box[3]
    cols = max(1, min(len(names), MAX_W // (w + GAP)))
    rows = -(-len(names) // cols)
    frames = []
    for i, (p, c) in enumerate(pairs):
        for k in range(len(LOOP) + 1):
            img = Image.new('RGB', ((w + GAP) * cols, (h + 44) * rows), 'black')
            d = ImageDraw.Draw(img)
            for r, name in enumerate(names):
                x, y = (r % cols) * (w + GAP), (r // cols) * (h + 44)
                d.text((x + 8, y + 6), name, fill='white', font=font)
                img.paste(cut(reals[p] if k == 0 else loops[r][i][k - 1], box), (x, y + 44))
            frames.append(img)
    if path.lower().endswith('.mp4'):
        with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(path))) as d:
            for n, f in enumerate(frames): f.save(os.path.join(d, '%04d.png' % n))
            subprocess.run(['ffmpeg', '-y', '-v', 'error', '-framerate', str(LOOP_FPS), '-i', os.path.join(d, '%04d.png'),
                            '-vf', 'pad=ceil(iw/2)*2:ceil(ih/2)*2', '-pix_fmt', 'yuv420p', '-crf', '14', path], check=True)
    else:
        frames[0].save(path, save_all=True, append_images=frames[1:], duration=1000 // LOOP_FPS, loop=0, lossless=True, quality=0, method=0)   # quality 0: the fastest lossless


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('capture')
    ap.add_argument('--row', action='append', required=True, metavar='Name=PROGRAM[:k=v,..]')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--pair', type=int, help='1-based; default: the pair with the most motion (not the first)')
    ap.add_argument('--box', help='x,y,w,h in pixels of the frame; default: where the pair differs most')
    ap.add_argument('--anim', help='also a slow loop over every pair (.webp, .gif or .mp4)')
    ap.add_argument('--lock', help='run the test programs under flock on this file')
    ap.add_argument('--open', action='store_true', help='xdg-open the results')
    a = ap.parse_args(argv)

    rows = []
    for spec in a.row:
        name, sep, rest = spec.partition('=')
        if not sep: sys.exit('--row needs Name=PROGRAM[:settings]: ' + spec)
        program, _, extra = rest.partition(':')
        rows.append((name, os.path.expanduser(program), extra))
    W, H, bgra, base, pairs = load_capture(a.capture)

    scratch = os.path.expanduser('~/tmp')   # not /tmp: raw frames are large
    os.makedirs(scratch, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='fg-compare-', dir=scratch) as tmp:
        reals, raws = {}, {}
        for f in {f for pair in pairs for f in pair}:
            x = np.fromfile(os.path.join(a.capture, f), np.uint8).reshape(H, W, 4)
            reals[f] = x[..., [2, 1, 0, 3]] if bgra else x
            raws[f] = os.path.join(tmp, f + '.rgba')
            reals[f].tofile(raws[f])
        if a.pair is not None:
            if not 1 <= a.pair <= len(pairs): sys.exit('--pair 1..%d' % len(pairs))
            n = a.pair - 1
        else:   # the first pair has no earlier one for the motion search to learn from, unlike in play
            n = max(range(1 if len(pairs) > 1 else 0, len(pairs)),
                    key=lambda i: np.abs(luma(reals[pairs[i][1]]) - luma(reals[pairs[i][0]])).mean())
        p, c = pairs[n]
        box = tuple(int(v) for v in a.box.split(',')) if a.box else auto_box(reals[p], reals[c], W, H)
        x, y, w, h = box
        if not (0 <= x and 0 <= y and 0 < w and 0 < h and x + w <= W and y + h <= H):
            sys.exit('the box does not fit %dx%d: %s' % (W, H, box))

        names = [r[0] for r in rows]
        probe = ImageDraw.Draw(Image.new('RGB', (1, 1)))
        label = int(max(probe.textlength(s, font=ImageFont.load_default(30)) for s in names)) + 40
        heads = ['real frame'] + ['generated %d %%' % round(t * 100) for t in STILLS] + ['next real frame']
        scale = min(1.0, (MAX_W - label - len(heads) * GAP) / (len(heads) * w))
        cells, loops = [], []
        for name, program, extra in rows:
            args = (program, extra, base, raws, pairs, (W, H), bgra)
            stills = render(*args, STILLS, tmp, a.lock)[n]
            cells.append([cut(im, box, scale) for im in [reals[p], *stills, reals[c]]])
            if a.anim: loops.append(render(*args, LOOP, tmp, a.lock))
            print('rendered', name)
        sheet(names, cells, heads, 'real frames and, between them, generated ones (%% of the way)   |   pair %d of %d, box %d,%d,%d,%d%s'
              % (n + 1, len(pairs), *box, '' if scale == 1.0 else ', shown at %d %%' % round(scale * 100))).save(a.out)
        if a.anim: animate(a.anim, names, loops, box, reals, pairs)
    print('pair %d of %d, box %d,%d,%d,%d' % (n + 1, len(pairs), *box))
    print(a.out, *([a.anim] if a.anim else []))
    if a.open:
        for f in [a.out] + ([a.anim] if a.anim else []): subprocess.Popen(['xdg-open', f])
    return n + 1, box


FAKE = """#!/usr/bin/env python3
# stands in for the test program: a plain crossfade
import sys
import numpy as np
a = sys.argv[1:]
if 'newer=1' in a[a.index('--set') + 1]: sys.exit('unknown setting newer')
ts = [float(t) for t in a[a.index('--t') + 1].split(',')]
files = a[a.index('--set') + 4:]
for p, c, o in zip(files[0::3], files[1::3], files[2::3]):
    x, y = (np.fromfile(f, np.uint8).astype(np.float32) for f in (p, c))
    for k, t in enumerate(ts): (x + (y - x) * t).astype(np.uint8).tofile('%s.%d' % (o, k))
"""


def self_test():
    W, H = 320, 240
    with tempfile.TemporaryDirectory(dir=os.path.expanduser('~/tmp')) as d:
        back = np.random.default_rng(1).integers(0, 120, (H, W, 4), np.uint8)
        frames = [back.copy() for _ in range(4)]
        frames[0][:, :] = 255                       # the first pair moves most, and is passed over
        frames[3][100:140, 200:240] = 255           # pair 3 moves a patch, pair 2 nothing
        for i, f in enumerate(frames): f.tofile(os.path.join(d, 'r%d' % i))
        with open(os.path.join(d, 'capture.txt'), 'w') as f:
            f.write('capture v=1 width=%d height=%d vk_format=44\nsetting newer=1 text=x\nsetting flowScale=2\nsetting v4Edges=3\n' % (W, H))
            for i in range(3): f.write('frame seq=%d prev_file=r%d curr_file=r%d\n' % (i, i, i + 1))
        fake = os.path.join(d, 'fake.py')
        with open(fake, 'w') as f: f.write(FAKE)
        os.chmod(fake, 0o755)
        out, anim = os.path.join(d, 'o.png'), os.path.join(d, 'o.webp')
        assert load_capture(d)[3]['v4Edges'] == 'quality'
        pair, box = main([d, '--row', 'Off=%s:v4Edges=off' % fake, '--row', 'Quality=%s' % fake, '-o', out, '--anim', anim])
        x, y, w, h = box
        assert pair == 3, pair
        assert x <= 200 and y <= 100 and x + w >= 240 and y + h >= 140, box
        assert Image.open(out).size[0] > 7 * w and Image.open(anim).n_frames > 1
    print('self-test ok')


if __name__ == '__main__':
    self_test() if sys.argv[1:] == ['--self-test'] else main(sys.argv[1:])
