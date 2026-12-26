"""Draws the phone app icon -> ..\\scripts\\browser\\icon.png (256x256, drawn 8x larger and scaled down)."""
from math import cos, sin, radians
from pathlib import Path
from PIL import Image, ImageDraw
S = 2048; C = S / 2; R = S * .385; W = R * .5  # logo radius, radius of the white disc
RED, YELLOW, GREEN, BLUE = "#EA4335", "#FBBC04", "#34A853", "#4285F4"
at = lambda deg, r=1: (C + r * cos(radians(deg)), C + r * sin(radians(deg)))  # 0 = right, 90 = down
disc = Image.new("L", (S, S)); ImageDraw.Draw(disc).ellipse((C - R, C - R, C + R, C + R), fill=255)
logo = Image.new("RGB", (S, S), RED); d = ImageDraw.Draw(logo)
# Every colour ends in a straight edge that touches the white disc: from the touching point `t` along the tangent.
far = R * (1 - .25) ** .5  # distance from the touching point to the outer rim
def edge(t):
    x, y = at(t, W); return (x, y), (x + far * cos(radians(t + 90)), y + far * sin(radians(t + 90)))
# touching points: top (red | yellow), lower right (yellow | green), lower left (green | red)
def sector(t, a0, a1, colour):  # from the rim end of edge t round to a1, back over the next touching point
    p, q = edge(t); d.polygon([p, q, *[at(a, R * 1.2) for a in range(a0, a1 + 1)], edge(t + 120)[1], edge(t + 120)[0], (C, C)], fill=colour)
sector(-90, -30, 90, YELLOW); sector(30, 90, 210, GREEN)
d.ellipse((C - W, C - W, C + W, C + W), fill="white"); w = W * .8; d.ellipse((C - w, C - w, C + w, C + w), fill=BLUE)
tile = Image.new("RGB", (S, S), "#EBE4DE"); tile.paste(logo, (0, 0), disc)
mask = Image.new("L", (S, S)); m = 0; ImageDraw.Draw(mask).ellipse((m, m, S - m, S - m), fill=255); tile.putalpha(mask)
tile.resize((256, 256), Image.LANCZOS).save(Path(__file__).parent / "../scripts/browser/icon.png")
