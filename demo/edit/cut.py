"""Cuts the movie: clips + event logs -> frames -> ffmpeg. python cut.py CLIPS OUT.mp4 [only shot numbers]"""
import bisect, json, subprocess, sys, os
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from PIL import Image
import look as L
from shots import SHOTS
FPS = 60
VK = {0x10: 'Shift', 0x11: 'Ctrl', 0x5B: 'Win', 0x25: '←', 0x26: '↑', 0x27: '→', 0x28: '↓', 0x4A: 'J', 0x5A: 'Z', 0x4C: 'L'}

class Clip:
    def __init__(s, folder, name):
        s.path = f'{folder}/{name}.mp4'; d = json.load(open(f'{folder}/{name}.json')); s.rate = d['rate']; s.log = d['log']; s.new = sorted({max(0, -int(-(t * d['rate'] - .5) // 1)) for t in d['frames']})
        m = [(e[0], e[2], e[3]) for e in s.log if e[1] == 'm']; s.mt = [a[0] for a in m]; s.m = m
        s.btn = [(e[0], e[1] == 'down') for e in s.log if e[1] in ('down', 'up')]
        s.key = [(e[0], VK.get(e[2]), e[1] == 'keydown') for e in s.log if e[1] in ('keydown', 'keyup')]
        s.wheel = [e[0] for e in s.log if e[1] == 'wheel']
    def cursor(s, t):
        i = bisect.bisect_right(s.mt, t)
        if i == 0: return s.m[0][1:]
        if i == len(s.m): return s.m[-1][1:]
        a, b = s.m[i - 1], s.m[i]; k = (t - a[0]) / max(1e-6, b[0] - a[0])
        if b[0] - a[0] > .05: k = 0
        return a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k
    def down(s, t):
        d = False
        for a, v in s.btn:
            if a > t: break
            d = v
        return d
    def lit(s, t):
        on = set()
        for a, k, v in s.key:
            if a > t + .001: break
            if k: (on.add if v else on.discard)(k)
        # a tap stays lit long enough to be seen
        on |= {k for a, k, v in s.key if v and k and 0 <= t - a < .32}
        if any(0 <= t - a < .16 for a in s.wheel): on.add('Wheel')
        if s.down(t): on.add('Drag'); on.add('Click')
        on |= {'Click'} if any(v and 0 <= t - a < .25 for a, v in s.btn) else set()
        return on

def at(track, t):
    """Eased value of [(time, value...)...] at t"""
    if not track or t <= track[0][0]: return track[0][1:] if track else None
    for a, b in zip(track, track[1:]):
        if t < b[0]:
            k = L.ease((t - a[0]) / (b[0] - a[0])); return tuple(x + (y - x) * k for x, y in zip(a[1:], b[1:]))
    return track[-1][1:]

def source_frames(shot, clip):
    """The clip's frame for every frame of the movie: whole steps only, so motion never stutters"""
    out = []
    for a, b, step in shot['cuts']:
        a, b = int(a * clip.rate), int(b * clip.rate)
        # 'each': every picture once. The overview moves a share of the way per picture, so on a machine that draws only
        # 30 a second it takes twice as long; this gives it the speed it has on a 60 Hz display.
        out += [f for f in clip.new if a <= f < b] if step == 'each' else list(range(a, b, step))
    return out

def render(args):
    folder, n, out = args; shot = SHOTS[n]
    enc = subprocess.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{L.CW}x{L.CH}', '-r', str(FPS), '-i', '-', '-threads', '1', '-vf', 'scale=out_color_matrix=bt709:out_range=tv,format=yuv444p', '-c:v', 'libx264', '-preset', 'ultrafast', '-qp', '4', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709', '-color_range', 'tv', out], stdin=subprocess.PIPE)
    if 'title' in shot:
        for i in range(int(shot['title'] * FPS)): enc.stdin.write(L.title(i / FPS, shot.get('end', False)).tobytes())
        enc.stdin.close(); enc.wait(); return n
    clip = Clip(folder, shot['clip']); frames = source_frames(shot, clip); want = max(frames) + 1
    dec = subprocess.Popen(['ffmpeg', '-v', 'error', '-threads', '1', '-i', clip.path, '-vf', 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], stdout=subprocess.PIPE)
    size = L.RW * L.RH * 3; have = -1; buf = None
    for i, f in enumerate(frames):
        while have < f:
            b = dec.stdout.read(size)
            if len(b) < size: break
            buf = b; have += 1
        t = f / clip.rate
        rec = Image.frombuffer('RGB', (L.RW, L.RH), buf, 'raw', 'RGB', 0, 1).copy()
        zoom, zx, zy = at(shot['camera'], t) if shot.get('camera') else (1, 960, 540)
        x, y = clip.cursor(t); down = clip.down(t)
        if zoom > 1.0005:
            w, h = L.RW / zoom, L.RH / zoom; x0 = min(max(0, zx - w / 2), L.RW - w); y0 = min(max(0, zy - h / 2), L.RH - h)
            rec = rec.resize((L.RW, L.RH), Image.BICUBIC, box=(x0, y0, x0 + w, y0 + h)); x, y = (x - x0) * zoom, (y - y0) * zoom
        if not shot.get('no_cursor'):
            c = L.cursor(int(150 * min(zoom, 1.3)), down); rec.paste(c, (round(x) - 5, round(y) - 5), c)
        im = L.backdrop().copy(); im.paste(rec, (L.RX, L.RY), L.screen_mask())
        for a, b, keys, words in shot['say']:
            if a <= t < b:
                k = min(L.ease((t - a) / .22), L.ease((b - t) / .18)); cap = L.caption(tuple(keys), words, tuple(sorted(clip.lit(t) & set(keys))))
                if k < 1: cap = cap.copy(); cap.putalpha(cap.getchannel('A').point(lambda v: int(v * k)))
                im.paste(cap, (0, int(L.RY + L.RH + 28 + (1 - k) * 10)), cap)
        enc.stdin.write(im.tobytes())
    dec.kill(); enc.stdin.close(); enc.wait(); return n

if __name__ == '__main__':
    folder, out = sys.argv[1:3]; which = [int(a) for a in sys.argv[3:]] or list(range(len(SHOTS))); tmp = '/tmp/shots'; os.makedirs(tmp, exist_ok=True)
    with ProcessPoolExecutor(4) as p: # JOIN=1: the shots are there already
        for n in p.map(render, [(folder, n, f'{tmp}/{n:02}.mp4') for n in ([] if os.environ.get('JOIN') else which)]): print('shot', n, flush=True)
    if os.environ.get('ONLY_SHOTS'): sys.exit()
    # A short dissolve between shots
    X = .25; files = [f'{tmp}/{n:02}.mp4' for n in which]
    dur = [float(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', f])) for f in files]
    chain, last, pos = [], '0:v', dur[0]
    for i in range(1, len(files)):
        chain.append(f'[{last}][{i}:v]xfade=transition=fade:duration={X}:offset={pos - X:.4f}[v{i}]'); last = f'v{i}'; pos += dur[i] - X
    chain.append(f'[{last}]format=yuv420p[o]' if len(files) > 1 else '[0:v]format=yuv420p[o]')
    subprocess.check_call(['ffmpeg', '-v', 'error', '-y', *sum((['-i', f] for f in files), []), '-filter_complex', ';'.join(chain), '-map', '[o]', '-c:v', 'libx264', '-preset', 'slow', '-crf', '17', '-profile:v', 'high', '-tune', 'animation', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709', '-color_range', 'tv', '-movflags', '+faststart', out])
    print('length', round(pos, 2))
