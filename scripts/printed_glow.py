# Draws PRINT3D's dark-mode background glows as dithered PNGs (no 8-bit banding), once, at build time.
# Run: python3 scripts/printed_glow.py resources/web/printed
import numpy as np, sys
from PIL import Image
W, H, S = 1432, 748, 1          # the app's usual page size in CSS px; drawn at 1x and scaled up smoothly (a quarter of the pixels to decode and scale)
BASE = (5, 6, 7)
def glow(layers, out):
    y, x = np.mgrid[0:H*S, 0:W*S].astype(np.float32) / S
    img = np.empty((H*S, W*S, 3), np.float32); img[:] = BASE
    for (rx, ry, px, py, col, a) in reversed(layers):      # CSS lists the top layer first
        t = np.sqrt(((x - px*W)/rx)**2 + ((y - py*H)/ry)**2) / 0.70
        al = (a * np.clip(1 - t, 0, 1))[..., None]
        img += (np.array(col, np.float32) - img) * al
    rng = np.random.default_rng(1)
    n = (rng.random(img.shape[:2], np.float32) + rng.random(img.shape[:2], np.float32) - 1)[..., None]
    img = np.clip(np.floor(img + n + 0.5), 0, 255).astype(np.uint8)
    Image.fromarray(img).save(out, optimize=True)
G, O, Wt = (91, 227, 138), (255, 138, 61), (255, 255, 255)
glow([(700, 500, .60, .55, G, .07), (600, 420, 1.0, 1.0, O, .05)], sys.argv[1] + "/glow-page.png")
glow([(620, 480, .30, .50, O, .08), (520, 420, .92, .22, G, .055)], sys.argv[1] + "/glow-printer.png")
