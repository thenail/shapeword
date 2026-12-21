"""Draws the Shapeword icon (a shaded cube with a rounded outline) as packaging/shapeword.ico, and
the Microsoft Store package's logos in packaging/store/Images (see packaging/store/README.md)."""
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

S = 1024
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)

cx, cy, r = S / 2, S / 2 + 20, S * 0.42
top = (cx, cy - r)
right_up = (cx + r * math.cos(math.radians(30)), cy - r / 2)
right_down = (cx + r * math.cos(math.radians(30)), cy + r / 2)
bottom = (cx, cy + r)
left_down = (cx - r * math.cos(math.radians(30)), cy + r / 2)
left_up = (cx - r * math.cos(math.radians(30)), cy - r / 2)
center = (cx, cy)

faces = [
    ([top, right_up, center, left_up], (122, 168, 236)),      # lit top
    ([left_up, center, bottom, left_down], (63, 111, 181)),   # left
    ([center, right_up, right_down, bottom], (39, 72, 128)),  # right, in shade
]
for points, color in faces:
    d.polygon(points, fill=color + (255,))

# Round the silhouette a little: blur the alpha and cut it again.
alpha = img.getchannel("A").filter(ImageFilter.GaussianBlur(28)).point(lambda a: 255 if a > 128 else 0)
img.putalpha(alpha)

# A small warm sphere resting on the top face.
sx, sy, sr = cx, cy - r * 0.5, S * 0.12
for i in range(int(sr), 0, -1):
    t = i / sr
    shade = (int(240 - 60 * t), int(140 - 50 * t), int(60 - 30 * t), 255)
    off = (1 - t) * sr * 0.35
    d2 = ImageDraw.Draw(img)
    d2.ellipse([sx - i - off, sy - i - off - sr * 0.6, sx + i - off, sy + i - off - sr * 0.6], fill=shade)

out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "shapeword.ico"
sizes = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
img.save(out, sizes=sizes)
img.resize((256, 256), Image.LANCZOS).save(Path(__file__).resolve().parent / "preview.png")
print("wrote", out)

# The Store package's logos: the same picture on a transparent background, a little smaller than
# the tile so that Start leaves a margin round it. Square44x44Logo also comes in the sizes the
# taskbar, Start and Alt+Tab ask for (targetsize-N), unplated so that they are drawn without a
# coloured square behind them; build.ps1 -Store indexes them in the package's resources.pri.
store = Path(__file__).resolve().parent.parent / "store" / "Images"
store.mkdir(parents=True, exist_ok=True)


def logo(size, fill=1.0):
    canvas = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    inner = max(1, round(size * fill))
    picture = img.resize((inner, inner), Image.LANCZOS)
    canvas.alpha_composite(picture, ((size - inner) // 2, (size - inner) // 2))
    return canvas


logo(150, 0.66).save(store / "Square150x150Logo.png")
logo(300, 0.66).save(store / "Square150x150Logo.scale-200.png")
logo(44).save(store / "Square44x44Logo.png")
logo(88).save(store / "Square44x44Logo.scale-200.png")
logo(50).save(store / "StoreLogo.png")
logo(100).save(store / "StoreLogo.scale-200.png")
for n in (16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 256):
    for form in ("", "_altform-unplated", "_altform-lightunplated"):
        logo(n).save(store / f"Square44x44Logo.targetsize-{n}{form}.png")
print("wrote", store)
