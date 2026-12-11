#!/usr/bin/env python3
"""x14: CameraGl's fragment shader (packing + rotation + fit), transcribed, against xdesk-camera.c's part()/convert().
The 'texture' returns the sensor pixel it hits; each output byte must name the same sensor pixel as the C code's
lookup tables (within one pixel: the GPU samples centres, the C code truncates). Usage: python3 -I this.py"""
import math

def fit(W, H, w, h, rot):  # geometry() / CameraGl.frame()
    rw, rh = (h, w) if rot % 180 else (w, h)
    if W * rh <= H * rw: cw, ch = W, max(1, rh * W // rw)
    else: ch, cw = H, max(1, rw * H // rh)
    return (W - cw) // 2, (H - ch) // 2, cw, ch

def shader_at(p, f, rot, w, h):  # at(): the sensor pixel under output point p, None for a black bar
    ux, uy = (p[0] - f[0]) / f[2], (p[1] - f[1]) / f[3]
    if ux < 0 or uy < 0 or ux > 1 or uy > 1: return None
    q = rot // 90
    bx, by = [(ux, uy), (uy, 1 - ux), (1 - ux, 1 - uy), (1 - uy, ux)][q]
    return (min(w - 1, int(bx * w)), min(h - 1, int(by * h)))

def shader_frame(W, H, fmt, rot, w, h):  # the bytes main() writes, each a ('Y'|'U'|'V', sensor pixel)
    f = fit(W, H, w, h, rot)
    Y = lambda p: ('Y', shader_at(p, f, rot, w, h))
    C = lambda p: (('U', shader_at(p, f, rot, w, h)), ('V', shader_at(p, f, rot, w, h)))
    tw, th = (W // 2, H) if fmt == 'YUY2' else (W // 4, H * 3 // 2)
    out = []
    for fy in range(th):
        for fx in range(tw):
            if fmt == 'YUY2':
                px, py = fx * 2.0, fy
                u, v = C((px + 1, py + 0.5))
                out += [Y((px + .5, py + .5)), u, Y((px + 1.5, py + .5)), v]
            elif fy < H:
                p = (fx * 4 + .5, fy + .5)
                out += [Y((p[0] + i, p[1])) for i in range(4)]
            elif fmt == 'NV12':
                p = (fx * 4 + 1.0, (fy - H) * 2 + 1.0)
                out += [*C(p), *C((p[0] + 2, p[1]))]
            else:
                k = fy - H
                vv = 1 if k >= H / 4 else 0
                k -= vv * H / 4
                p = (math.fmod(fx * 4, W / 2) * 2 + 1, (k * 2 + math.floor(fx * 4 / (W / 2))) * 2 + 1)
                cs = [C((p[0] + 2 * i, p[1]))[vv] for i in range(4)]
                out += cs
    return out

def part(g, o, vertical, sub):  # xdesk-camera.c part(), returning sensor (x, y) components instead of offsets
    w, h, rot, rw, rh, ox, oy, cw, ch = g
    if vertical:
        if o < oy or o >= oy + ch: return None
        u = (o - oy) * rh // ch
        return {0: ('y', u), 180: ('y', h - 1 - u), 90: ('x', u), 270: ('x', w - 1 - u)}[rot]
    if o < ox or o >= ox + cw: return None
    u = (o - ox) * rw // cw
    return {0: ('x', u), 180: ('x', w - 1 - u), 90: ('y', h - 1 - u), 270: ('y', u)}[rot]

def c_frame(W, H, fmt, rot, w, h):  # what convert() writes, as ('Y'|'U'|'V', sensor pixel in luma units)
    ox, oy, cw, ch = fit(W, H, w, h, rot)
    g = (w, h, rot, h if rot % 180 else w, w if rot % 180 else h, ox, oy, cw, ch)
    def px(a, b, sub):
        if a is None or b is None: return None
        d = dict([a, b])
        return (d['x'] // sub * sub, d['y'] // sub * sub)
    yuy2 = fmt == 'YUY2'
    Yp = lambda x, y: ('Y', px(part(g, y, 1, 1), part(g, x, 0, 1), 1))
    Cp = lambda c, x, y: (c, px(part(g, y if yuy2 else 2 * y, 1, 2), part(g, 2 * x, 0, 2), 2))
    if fmt == 'YUY2':
        out = []
        for y in range(H):
            for x in range(W // 2):
                out += [Yp(2 * x, y), Cp('U', x, y), Yp(2 * x + 1, y), Cp('V', x, y)]
        return out
    out = [Yp(x, y) for y in range(H) for x in range(W)]
    if fmt == 'NV12':
        for y in range(H // 2):
            for x in range(W // 2): out += [Cp('U', x, y), Cp('V', x, y)]
    else:
        for c in 'UV': out += [Cp(c, x, y) for y in range(H // 2) for x in range(W // 2)]
    return out

bad = 0
for (W, H, w, h) in [(64, 48, 64, 48), (64, 36, 80, 60), (32, 24, 40, 30)]:
    for fmt in ('NV12', 'I420', 'YUY2'):
        for rot in (0, 90, 180, 270):
            a, b = shader_frame(W, H, fmt, rot, w, h), c_frame(W, H, fmt, rot, w, h)
            assert len(a) == len(b) == (W * H * 2 if fmt == 'YUY2' else W * H * 3 // 2), (len(a), len(b))
            worst = 0
            edges = 0
            fx, fy, fw, fh = fit(W, H, w, h, rot)
            scale = math.ceil(max((h if rot % 180 else w) / fw, (w if rot % 180 else h) / fh))  # sensor px per output px
            for x, y in zip(a, b):
                if x[0] != y[0]: worst = 99; break
                if (x[1] is None) != (y[1] is None): edges += 1  # a bar's edge a pixel off (centre vs truncation)
                if x[1] is None or y[1] is None: continue
                tol = scale * (1 if x[0] == 'Y' else 2)  # one output pixel: centre sampling vs truncation
                d = max(abs(x[1][0] - y[1][0]), abs(x[1][1] - y[1][1]))
                if d > tol + 1: worst = max(worst, d)
            if edges > 4 * (W + H): worst = max(worst, 98)  # more than a bar edge: the bars are wrong
            if worst:
                bad += 1
                print('MISMATCH', W, H, w, h, fmt, rot, worst)
print('layout OK' if not bad else f'{bad} mismatches')
