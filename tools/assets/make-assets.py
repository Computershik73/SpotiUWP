"""Draws the package's tile and splash images (tools/build.sh runs it when
app/SpotifyWP81/Assets is missing any of them).

The mark is a green disc with an equaliser -- in Spotify's colours, but not
Spotify's logo, which this unofficial client has no right to use.
"""
import math
import os
import sys

from PIL import Image, ImageDraw

GREEN = (29, 185, 84, 255)
DARK = (18, 18, 18, 255)
WHITE = (255, 255, 255, 255)


def mark(size, pad=0.0):
    """The disc with four bars, `size` px square, `pad` of it empty margin."""
    ss = 4  # supersampled, then reduced: smooth edges without antialiasing APIs
    big = size * ss
    img = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    m = int(big * pad)
    d.ellipse([m, m, big - m, big - m], fill=GREEN)
    inner = big - 2 * m
    bar_w = inner * 0.09
    gap = inner * 0.06
    heights = [0.30, 0.52, 0.40, 0.22]
    total = len(heights) * bar_w + (len(heights) - 1) * gap
    x = m + (inner - total) / 2
    base = m + inner * 0.70
    for h in heights:
        top = base - inner * h
        d.rounded_rectangle([x, top, x + bar_w, base], radius=bar_w / 2, fill=WHITE)
        x += bar_w + gap
    return img.resize((size, size), Image.LANCZOS)


def tile(w, h, mark_frac, bg=None):
    img = Image.new("RGBA", (w, h), bg or (0, 0, 0, 0))
    s = int(min(w, h) * mark_frac)
    img.alpha_composite(mark(s), ((w - s) // 2, (h - s) // 2))
    return img


def liked(size):
    """The cover of "Liked songs": a violet-to-blue gradient with a heart."""
    img = Image.new("RGBA", (size, size))
    top, bottom = (69, 12, 245), (196, 239, 217)
    for y in range(size):
        t = y / (size - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t * 0.55) for i in range(3)) + (255,)
        ImageDraw.Draw(img).line([(0, y), (size, y)], fill=c)
    ss = 4
    big = Image.new("RGBA", (size * ss, size * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    s = size * ss
    # The classic parametric heart, scaled to a third of the cover.
    pts = []
    for i in range(360):
        t = math.radians(i)
        x = 16 * math.sin(t) ** 3
        y = 13 * math.cos(t) - 5 * math.cos(2 * t) - 2 * math.cos(3 * t) - math.cos(4 * t)
        pts.append((s / 2 + x * s * 0.0115, s * 0.49 - y * s * 0.0115))
    d.polygon(pts, fill=WHITE)
    img.alpha_composite(big.resize((size, size), Image.LANCZOS))
    return img


def dj(size):
    """The DJ's cover: blue into green, as the DJ's colours are."""
    from PIL import ImageFont
    img = Image.new("RGBA", (size, size))
    top, bottom = (10, 89, 184), (25, 230, 140)
    d = ImageDraw.Draw(img)
    for y in range(size):
        t = y / (size - 1)
        d.line([(0, y), (size, y)], fill=tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
    try:
        font = ImageFont.truetype("arialbd.ttf", int(size * 0.34))
    except OSError:
        font = ImageFont.load_default()
    box = d.textbbox((0, 0), "DJ", font=font)
    w, h = box[2] - box[0], box[3] - box[1]
    d.text(((size - w) / 2 - box[0], (size - h) / 2 - box[1]), "DJ", font=font, fill=WHITE)
    return img


def offline(size):
    """"Без интернета": green into teal, a down arrow in a ring (downloaded)."""
    img = Image.new("RGBA", (size, size))
    top, bottom = (16, 110, 60), (20, 160, 150)
    d = ImageDraw.Draw(img)
    for y in range(size):
        t = y / (size - 1)
        d.line([(0, y), (size, y)], fill=tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
    ss = 4
    s = size * ss
    big = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    b = ImageDraw.Draw(big)
    r = s * 0.24
    c = s / 2
    b.ellipse([c - r, c - r, c + r, c + r], outline=WHITE, width=int(s * 0.035))
    w = s * 0.035
    b.rectangle([c - w / 2, c - r * 0.55, c + w / 2, c + r * 0.35], fill=WHITE)
    a = r * 0.42
    b.polygon([(c - a, c + r * 0.05), (c + a, c + r * 0.05), (c, c + r * 0.52)], fill=WHITE)
    img.alpha_composite(big.resize((size, size), Image.LANCZOS))
    return img


def main(out):
    os.makedirs(out, exist_ok=True)
    # The icons, tiles and splash screen are the Windows 10 Mobile app's,
    # drawn by hand and resized to Windows Phone 8.1's scales by
    # make-wp81-assets.py; only the covers of the app's own lists are made here.
    liked(300).save(os.path.join(out, "Liked.png"))
    dj(300).save(os.path.join(out, "DJ.png"))
    offline(300).save(os.path.join(out, "Offline.png"))
    print("assets written to", out)


if __name__ == "__main__":
    main(sys.argv[1])
