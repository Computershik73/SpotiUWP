"""Makes the Windows Phone 8.1 tile, logo and splash images from the Windows
10 Mobile app's hand-drawn ones.

Windows Phone 8.1 picks images by its own scale factors -- 100, 140 and 240
(480p, 720p, 1080p phones) -- where Windows 10 has 100 to 400, and its splash
screen is a whole portrait screen (480x800 at 100) rather than a 620x300
picture on a colour. Each 8.1 image is the Windows 10 one at scale 400,
resized; the splash is the Windows 10 splash, centred on a transparent
portrait screen (the manifest's background colour shows around it, as on
Windows 10).

Usage: make-wp81-assets.py <Windows 10 Assets dir> <out dir>
"""
import os
import sys

from PIL import Image

SCALES = (100, 140, 240)
# name -> size at scale 100
SIZES = {
    "Square44x44Logo": (44, 44),
    "Square71x71Logo": (71, 71),
    "Square150x150Logo": (150, 150),
    "Wide310x150Logo": (310, 150),
    "StoreLogo": (50, 50),
}
SPLASH = (480, 800)
SPLASH_W10 = (620, 300)


def scaled(size, scale):
    return tuple(int(round(v * scale / 100)) for v in size)


def main(src, out):
    os.makedirs(out, exist_ok=True)
    for name, size in SIZES.items():
        source = Image.open(os.path.join(src, name + ".scale-400.png")).convert("RGBA")
        for scale in SCALES:
            source.resize(scaled(size, scale), Image.LANCZOS).save(
                os.path.join(out, "%s.scale-%d.png" % (name, scale)))
    splash = Image.open(os.path.join(src, "SplashScreen.scale-400.png")).convert("RGBA")
    for scale in SCALES:
        w, h = scaled(SPLASH, scale)
        picture = splash.resize(scaled(SPLASH_W10, scale), Image.LANCZOS)
        screen = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        screen.alpha_composite(picture, ((w - picture.width) // 2, (h - picture.height) // 2))
        screen.save(os.path.join(out, "SplashScreen.scale-%d.png" % scale))
    print("Windows Phone 8.1 images written to", out)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
