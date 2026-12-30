# SPDX-FileCopyrightText: Copyright 2026 Deformers Port
# SPDX-License-Identifier: GPL-2.0-or-later
"""Draws the REform logo. Writes logo.png for the launcher, and menu_logo.bc7 for the main menu.

The menu picture covers 1792x192 pixels at 144,288 of the game's sheet of logos, which is stretched to
about twice its width. Needs Pillow and NumPy."""
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 4  # drawn larger than needed
FONT = sys.argv[1] if len(sys.argv) > 1 else "C:/Windows/Fonts/ARLRDBD.TTF"
WHITE, SHADE, YELLOW, DARK = (255, 255, 255), (76, 56, 76), (232, 211, 112), (28, 18, 34)


def rounded(mask, radius):
    """Softens the corners of a shape and makes its edge a little uneven, like cut paper."""
    a = np.asarray(mask.filter(ImageFilter.GaussianBlur(radius)), np.float32) / 255
    noise = np.random.default_rng(7).random((mask.height // 26 + 2, mask.width // 26 + 2)) * 255
    n = np.asarray(Image.fromarray(noise.astype(np.uint8)).resize(mask.size, Image.BICUBIC), np.float32) / 255 - 0.5
    return Image.fromarray((np.clip((a - 0.46 + n * 0.16) * 9 + 0.5, 0, 1) * 255).astype(np.uint8))


def letter(char, height, wide, turn):
    font = ImageFont.truetype(FONT, int(height * 1.38))
    box = font.getbbox(char, stroke_width=int(height * 0.075))
    m = Image.new("L", (box[2] - box[0] + 80, int(height * 2.2)), 0)
    ImageDraw.Draw(m).text((40 - box[0], height * 1.6), char, 255, font, "ls", stroke_width=int(height * 0.075), stroke_fill=255)
    m = m.resize((int(m.width * wide), m.height), Image.LANCZOS)
    return m.rotate(turn, Image.BICUBIC, center=(m.width / 2, height * 1.1))


def draw(width, height):
    w, h = width * S, height * S
    letters = Image.new("L", (w, h), 0)
    x, cap = 0, int(h * 0.60)
    base = int(h * 0.80)
    parts = [("R", 1.12, 3, -4), ("E", 1.12, -2, 0), None, ("f", 1.3, 3, 6), ("o", 1.16, 0, -4), ("r", 1.24, -3, -12), ("m", 1.08, -3, -24)]
    images, eyes = [], None
    for p in parts:
        if p is None:
            eyes = x; x += int(h * 0.60); continue
        m = letter(p[0], cap, p[1], p[2]); b = m.getbbox(); images.append((m, x - b[0], base - int(cap * 1.6) + p[3] * S)); x += b[2] - b[0] + int(h * 0.035)
    left = (w - x) // 2
    for m, at, top in images:
        letters.paste(255, (left + at, top), m)
    letters = rounded(letters, h * 0.012)
    out = Image.new("RGBA", (w, h), WHITE + (0,))
    down = int(h * 0.028)
    shade = Image.new("L", (w, h), 0); shade.paste(letters, (0, down))
    out.paste(SHADE + (255,), (0, 0), shade); out.paste(WHITE + (255,), (0, 0), letters)
    # A little blob looks out between the two halves.
    d = ImageDraw.Draw(out); cx, cy, r = left + eyes + int(h * 0.27), int(h * 0.55), int(h * 0.25)

    def ball(x, y, rx, ry, color, edge=True):
        if edge:
            d.ellipse((x - rx, y - ry + down * 0.8, x + rx, y + ry + down * 0.8), fill=SHADE + (255,))
        d.ellipse((x - rx, y - ry, x + rx, y + ry), fill=color + (255,))
    ball(cx, cy, r, r * 0.92, YELLOW)
    for side, size, up in ((-1, 0.60, 0.30), (1, 0.70, 0.12)):
        ex, ey, er = cx + side * r * 0.62, cy - r * up, r * size
        ball(ex, ey, er, er, WHITE); ball(ex + er * 0.25, ey + er * 0.12, er * 0.34, er * 0.38, DARK, False)
    return out


def bc7(image):
    """Encodes with mode 6: one line of 16 colors per block of 4x4 pixels."""
    a = np.asarray(image, np.float32); h, w, _ = a.shape
    blocks = a.reshape(h // 4, 4, w // 4, 4, 4).swapaxes(1, 2).reshape(-1, 16, 4)
    mean = blocks.mean(1, keepdims=True); c = blocks - mean
    axis = np.linalg.eigh(np.einsum("bij,bik->bjk", c, c))[1][:, :, -1]
    t = np.einsum("bij,bj->bi", c, axis)
    ends = np.clip(np.stack([mean[:, 0] + axis * t.min(1)[:, None], mean[:, 0] + axis * t.max(1)[:, None]], 1), 0, 255)
    best = None
    weights = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64])
    for bits in range(4):  # the lowest bit of all channels of an end is shared
        p = np.array([bits & 1, bits >> 1])[None, :, None]
        q = np.clip(np.round((ends - p) / 2), 0, 127).astype(np.int64); full = q * 2 + p
        line = (full[:, :1] * (64 - weights)[None, :, None] + full[:, 1:] * weights[None, :, None] + 32) >> 6
        error = ((blocks[:, :, None] - line[:, None]) ** 2).sum(3); index = error.argmin(2); total = error.min(2).sum(1)
        pp = np.broadcast_to(p[:, :, 0], (len(q), 2))
        if best is None:
            best = [total, q, pp.copy(), index]
        else:
            m = total < best[0]
            for old, new in zip(best, (total, q, pp, index)):
                old[m] = new[m]
    _, q, p, index = best
    flip = index[:, 0] > 7  # the first index has no room for its highest bit
    q[flip] = q[flip][:, ::-1]; p[flip] = p[flip][:, ::-1]; index[flip] = 15 - index[flip]
    out = bytearray()
    for e, s, i in zip(q.tolist(), p.tolist(), index.tolist()):
        v, at = 1 << 6, 7
        for channel in range(4):
            for end in range(2):
                v |= e[end][channel] << at; at += 7
        v |= s[0] << 63 | s[1] << 64; at = 65
        for n, k in enumerate(i):
            v |= k << at; at += 3 if n == 0 else 4
        out += v.to_bytes(16, "little")
    return bytes(out)


big = draw(1012, 192)
big.crop(big.getbbox()).resize([n // 2 for n in (big.getbbox()[2] - big.getbbox()[0], big.getbbox()[3] - big.getbbox()[1])], Image.HAMMING).save("logo.png", optimize=True)
menu = big.resize((1792, 192), Image.HAMMING)
menu.save(sys.argv[2]) if len(sys.argv) > 2 else None
open("menu_logo.bc7", "wb").write(bc7(menu))
