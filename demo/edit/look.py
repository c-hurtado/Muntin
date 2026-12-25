"""Drawing for the Muntin movie: frame, captions with key caps, cursor, title cards."""
from functools import lru_cache
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter, ImageChops
CW, CH = 2240, 1260          # canvas
RW, RH = 1920, 1080          # recording, shown pixel for pixel
RX, RY = (CW - RW) // 2, 40
F = '/usr/share/fonts/opentype/inter/'
@lru_cache(None)
def font(name, size): return ImageFont.truetype(F + name + '.otf', size)

def mask_round(w, h, r, s=4):
    m = Image.new('L', (w * s, h * s)); ImageDraw.Draw(m).rounded_rectangle((0, 0, w * s - 1, h * s - 1), r * s, fill=255)
    return m.resize((w, h), Image.LANCZOS)

@lru_cache(None)
def backdrop():
    y, x = np.mgrid[0:CH, 0:CW].astype(np.float32); x /= CW; y /= CH
    img = np.empty((CH, CW, 3), np.float32); img[:] = (.045, .055, .09)
    for cx, cy, r, col, a in ((.0, 1.05, .38, (.50, .16, .66), .5), (1.0, 1.05, .34, (.80, .38, .18), .38), (1.0, -.05, .34, (.14, .48, .80), .42), (0, 0, .25, (.75, .12, .55), .25)):
        k = (a * np.exp(-(((x - cx) * 16 / 9) ** 2 + (y - cy) ** 2) / (2 * r * r)))[..., None]; img = img * (1 - k) + np.array(col, np.float32) * k
    img = img * 255 + np.random.default_rng(3).uniform(-.8, .8, (CH, CW, 1))
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))
    sh = Image.new('L', (CW, CH)); ImageDraw.Draw(sh).rounded_rectangle((RX - 2, RY + 10, RX + RW + 2, RY + RH + 14), 20, fill=170)
    im.paste((4, 5, 10), mask=sh.filter(ImageFilter.GaussianBlur(24)))
    ImageDraw.Draw(im).rounded_rectangle((RX - 2, RY - 2, RX + RW + 1, RY + RH + 1), 16, fill=(52, 58, 80))
    return im
@lru_cache(None)
def screen_mask(): return mask_round(RW, RH, 14)

# ---- cursor: a plain arrow, drawn large enough to follow
@lru_cache(None)
def cursor(scale100, down):
    s = 4; k = scale100 / 100 * s * (0.92 if down else 1)
    pts = [(0, 0), (0, 17.2), (4.1, 13.4), (6.9, 19.8), (9.7, 18.6), (6.9, 12.4), (12.6, 12.2)]
    W = int(34 * scale100 / 100) * s
    a = Image.new('L', (W, W)); off = 5 * s
    p = [(x * k + off, y * k + off) for x, y in pts]
    ImageDraw.Draw(a).polygon(p, fill=255); outer = Image.new('L', (W, W)); d = ImageDraw.Draw(outer)
    d.line(p + p[:2], fill=255, width=int(2.6 * k), joint='curve'); d.polygon(p, fill=255)
    im = Image.new('RGBA', (W, W), (0, 0, 0, 0))
    sh = outer.filter(ImageFilter.GaussianBlur(3 * s)).point(lambda v: int(v * .55)); im.paste((0, 0, 0, 255), (0, 2 * s), sh)
    im.paste((255, 255, 255, 255), mask=outer); im.paste((18, 20, 30, 255), mask=a)
    return im.resize((W // s, W // s), Image.LANCZOS)

# ---- captions
def cap_size(label): return max(58, int(font('Inter-SemiBold', 27).getlength(label)) + 36)
def draw_cap(d, x, y, label, on):
    w, h = cap_size(label), 56; dy = 4 if on else 0
    face, edge, text = ((56, 189, 248), (14, 116, 170), (6, 20, 34)) if on else ((45, 50, 72), (24, 27, 42), (236, 239, 250))
    d.rounded_rectangle((x, y + 6, x + w, y + h + 6), 12, fill=edge)
    d.rounded_rectangle((x, y + dy, x + w, y + h + dy), 12, fill=face, outline=None if on else (78, 85, 114), width=2)
    f = font('Inter-SemiBold', 27)
    if label in '←→↑↓':
        cx, cy = x + w / 2, y + dy + h / 2; k = 9; v = {'←': (-1, 0), '→': (1, 0), '↑': (0, -1), '↓': (0, 1)}[label]; n = (-v[1], v[0])
        tip = (cx + v[0] * k * 1.2, cy + v[1] * k * 1.2); d.line((cx - v[0] * k * 1.2, cy - v[1] * k * 1.2, *tip), fill=text, width=4)
        for s in (-1, 1): d.line((*tip, tip[0] - v[0] * k + n[0] * s * k, tip[1] - v[1] * k + n[1] * s * k), fill=text, width=4)
    else: d.text((x + w / 2, y + dy + h / 2 + 1), label, font=f, fill=text, anchor='mm')
    return w

@lru_cache(256)
def caption(keys, text, on):
    """keys: tuple of labels ('+' between is drawn plain), on: which are lit. Returns an RGBA strip as wide as the canvas."""
    s = 1; H = 90; im = Image.new('RGBA', (CW, H), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    f = font('InterDisplay-Medium', 40); gap = 12
    kw = sum(cap_size(k) + gap for k in keys); tw = f.getlength(text)
    x = (CW - kw - (22 if keys else 0) - tw) / 2
    for k in keys: x += draw_cap(d, x, 10, k, k in on) + gap
    if keys: x += 22
    d.text((x, 42), text, font=f, fill=(244, 246, 255), anchor='lm')
    return im

# ---- the icon, as three panes that can come in one by one
PANES = [((0.055, .055, .445, .945), ((247, 37, 172), (94, 53, 177))), ((.525, .055, .945, .445), ((72, 219, 251), (59, 159, 240))), ((.525, .555, .945, .945), ((243, 146, 55), (214, 84, 48)))]
def icon(size, t=(1, 1, 1)):
    s = 3; S = size * s; im = Image.new('RGBA', (S, S), (0, 0, 0, 0)); m = mask_round(S, S, int(S * .2), 1); im.paste((30, 41, 59, 255), mask=m)
    clip = Image.new('L', (S, S)); ImageDraw.Draw(clip).rounded_rectangle((S * .055, S * .055, S * .945, S * .945), S * .16, fill=255)
    for (box, (c1, c2)), k in zip(PANES, t):
        if k <= 0: continue
        x0, y0, x1, y1 = [v * S for v in box]; cx, cy = (x0 + x1) / 2, (y0 + y1) / 2; q = .55 + .45 * k
        x0, x1, y0, y1 = cx + (x0 - cx) * q, cx + (x1 - cx) * q, cy + (y0 - cy) * q, cy + (y1 - cy) * q
        g = np.linspace(0, 1, S)[:, None]; b = (box[1] * S, box[3] * S); g = np.clip((np.arange(S)[:, None] - b[0]) / (b[1] - b[0]), 0, 1)
        col = np.repeat((np.array(c1) * (1 - g) + np.array(c2) * g)[:, None, :], S, 1).astype(np.uint8)
        pm = Image.new('L', (S, S)); ImageDraw.Draw(pm).rounded_rectangle((x0, y0, x1, y1), S * .035, fill=int(255 * min(1, k)))
        im.paste(Image.fromarray(col).convert('RGBA'), mask=ImageChops.multiply(pm, clip))
    return im.resize((size, size), Image.LANCZOS)

def ease(t): t = min(1, max(0, t)); return t * t * (3 - 2 * t)
def spring(t):
    if t <= 0: return 0
    return 1 - np.exp(-9 * t) * np.cos(11 * t) if t < 1 else 1 - np.exp(-9 * t) * np.cos(11 * t)

@lru_cache(None)
def glow_bg():
    y, x = np.mgrid[0:CH, 0:CW].astype(np.float32); x /= CW; y /= CH
    img = np.empty((CH, CW, 3), np.float32); img[:] = (.045, .055, .09)
    for cx, cy, r, col, a in ((.08, .95, .42, (.42, .16, .70), .75), (0, .55, .28, (.88, .14, .62), .5), (.98, .05, .40, (.16, .56, .92), .7), (1, 1.02, .36, (.93, .45, .18), .55), (.5, .5, .30, (.05, .06, .11), .55)):
        k = (a * np.exp(-(((x - cx) * 16 / 9) ** 2 + (y - cy) ** 2) / (2 * r * r)))[..., None]; img = img * (1 - k) + np.array(col, np.float32) * k
    return Image.fromarray(np.clip(img * 255 + np.random.default_rng(3).uniform(-.8, .8, (CH, CW, 1)), 0, 255).astype(np.uint8))

def text(im, xy, s, f, fill, alpha, anchor='mm'):
    if alpha <= 0: return
    l = Image.new('RGBA', im.size, fill + (0,)); ImageDraw.Draw(l).text(xy, s, font=f, fill=fill + (int(255 * min(1, alpha)),), anchor=anchor); im.alpha_composite(l)

def title(t, end=False):
    im = glow_bg().convert('RGBA'); size = 250
    ic = icon(size, tuple(float(spring((t - .1 - i * .16) * 1.3)) if not end else 1 for i in range(3)))
    a0 = ease(t / .25); y = 400 if not end else 330
    if a0 < 1: ic.putalpha(ic.getchannel('A').point(lambda v: int(v * a0)))
    im.alpha_composite(ic, (CW // 2 - size // 2, y - size // 2))
    a = ease((t - .45) / .4); up = (1 - ease((t - .45) / .5)) * 18
    text(im, (CW / 2, y + 260 + up), 'Muntin', font('InterDisplay-Bold', 150), (250, 251, 255), a)
    b = ease((t - .7) / .4)
    if not end: text(im, (CW / 2, y + 400), 'Drop windows next to each other. They fit.', font('InterDisplay-Medium', 56), (188, 197, 224), b)
    else:
        text(im, (CW / 2, y + 395), 'Free and open source, for Windows 10 and 11', font('InterDisplay-Medium', 54), (188, 197, 224), b)
        text(im, (CW / 2, y + 500), 'github.com/c-hurtado/Muntin', font('InterDisplay-SemiBold', 60), (86, 204, 250), ease((t - .9) / .4))
    return im.convert('RGB')
if __name__ == '__main__':
    import sys
    title(2).save('/tmp/t1.png'); title(2, True).save('/tmp/t2.png')
    b = backdrop().copy(); c = caption(('Win', 'Shift', '→'), 'Swap a window with its neighbor', ('Win', '→')); b.paste(c, (0, RY + RH + 26), c); cu = cursor(150, False); b.paste(cu, (900, 500), cu); b.save('/tmp/t3.png')
