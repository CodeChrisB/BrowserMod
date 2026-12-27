"""Controls in the style of the game's button hints (bottom right), transparent
-> pictures/controls-keyboard.png, controls-controller.png, controls-both.png"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).parent.parent / 'pictures'
ROW, KEY, GAP, W = 104, 68, 12, 1100
def font(size):
    f = ImageFont.truetype('C:/Windows/Fonts/bahnschrift.ttf', size); f.set_variation_by_name('Bold Condensed'); return f
BIG, SMALL, CAP, HEAD = font(64), font(42), font(46), font(80)
# "[x]" = key cap, "(x)" = round button, anything else = small text
KEYS = [('MOVE CURSOR', '[←] [↑] [↓] [→]'), ('CLICK', '[ENTER]'), ('SCROLL', '[PAGE UP] [PAGE DOWN]'), ('ZOOM IN', '[CTRL] [+]'), ('ZOOM OUT', '[CTRL] [-]'),
        ('BACK', '[BACKSPACE]'), ('MENU', '[HOME]'), ('NEW TAB', '[CTRL] [T]'), ('CLOSE BROWSER', '[END]'), ('LEAVE & KEEP BROWSER', 'HOLD [Y]')]
PAD = [('MOVE CURSOR', 'STICK (L)'), ('CLICK', '(A)'), ('SELECT TEXT', 'HOLD (A) STICK (L)'), ('SCROLL', 'STICK (R)'), ('ZOOM IN', '[RB]'), ('ZOOM OUT', '[LB]'),
       ('BACK', '(B)'), ('MENU', '(Y)'), ('CLOSE BROWSER', 'HOLD (B)'), ('LEAVE & KEEP BROWSER', 'HOLD (Y)')]

def arrow(d, cx, cy, c):
    dx, dy = {'←': (-1, 0), '→': (1, 0), '↑': (0, -1), '↓': (0, 1)}[c]; p = lambda a, s: (cx + dx * a - dy * s, cy + dy * a + dx * s)
    d.line([p(-17, 0), p(4, 0)], fill='black', width=9); d.polygon([p(20, 0), p(0, 16), p(0, -16)], fill='black')

def sheet(title, rows):
    im = Image.new('RGBA', (W, 120 + ROW * len(rows))); d = ImageDraw.Draw(im)
    d.text((W - 10, 56), title, font=HEAD, fill='white', stroke_width=6, stroke_fill='black', anchor='rm')
    for i, (name, spec) in enumerate(rows):
        x, y = W - 10, 120 + ROW * i + ROW / 2
        for part in reversed(__import__('re').findall(r'\[.+?\]|\(.+?\)|\w+', spec)):
            t = part[1:-1]
            if part[0] in '[(':
                w = KEY if len(t) == 1 else max(KEY, int(d.textlength(t, font=CAP)) + 30); r = KEY / 2 if part[0] == '(' else 15
                d.rounded_rectangle((x - w - 4, y - KEY / 2 - 4, x + 4, y + KEY / 2 + 4), r + 4, fill='black')
                d.rounded_rectangle((x - w, y - KEY / 2, x, y + KEY / 2), r, fill='white')
                if t in '←→↑↓': arrow(d, x - w / 2, y, t)
                else: d.text((x - w / 2, y + 1), t, font=CAP, fill='black', anchor='mm')
            else:
                w = int(d.textlength(part, font=SMALL)); d.text((x, y), part, font=SMALL, fill='white', stroke_width=4, stroke_fill='black', anchor='rm')
            x -= w + GAP
        d.text((x - 10, y), name, font=BIG, fill='white', stroke_width=5, stroke_fill='black', anchor='rm')
    return im

a, b = sheet('KEYBOARD', KEYS), sheet('CONTROLLER', PAD)
both = Image.new('RGBA', (W * 2 + 60, a.height)); both.paste(a, (0, 0)); both.paste(b, (W + 60, 0))
for n, im in (('keyboard', a), ('controller', b), ('both', both)):
    im = im.crop(im.getbbox()); im.save(OUT / f'controls-{n}.png', optimize=True); print(n, im.size, im.getpixel((0, im.height - 1)))
