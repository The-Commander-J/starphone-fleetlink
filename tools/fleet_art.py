# Makes the fleet tile's picture (variant C: desaturated, cool, darker) from assets/fleet-tile-source.png and
# writes it into src/core/fleet_art.inc as bytes (the DLL carries it). The fades, grid and corners are drawn live.
#   python tools/fleet_art.py
import io, pathlib
from PIL import Image, ImageEnhance
root = pathlib.Path(__file__).resolve().parent.parent
im = Image.open(root / "assets/fleet-tile-source.png").convert("RGB")
W, H = 800, 640
r = max(W / im.width, H / im.height)
im = im.resize((round(im.width * r), round(im.height * r)), Image.LANCZOS)
l, t = (im.width - W) // 2, (im.height - H) // 2
im = im.crop((l, t, l + W, t + H))
im = ImageEnhance.Brightness(ImageEnhance.Color(im).enhance(0.25)).enhance(0.75)
px = im.load()
for y in range(H):
    for x in range(W):
        p = px[x, y]
        px[x, y] = (min(255, int(p[0] * 0.85)), min(255, int(p[1] * 0.97)), min(255, int(p[2] * 1.1)))
buf = io.BytesIO()
im.save(buf, "JPEG", quality=88, optimize=True)
data = buf.getvalue()
lines = []
for i in range(0, len(data), 24):
    lines.append("\t" + ", ".join(f"0x{b:02X}" for b in data[i:i + 24]) + ",")
(root / "src/core/fleet_art.inc").write_text(
    "// made by tools/fleet_art.py from assets/fleet-tile-source.png (do not edit)\n" + "\n".join(lines) + "\n")
print(len(data), "bytes")
