"""Draws the co-op pages over the real pause menu picture, the way coop.c lays
them out (draw_page / page_layout), to look at them without starting the game.
usage: python preview_page.py <Interface.png> <out.png>
"""
import sys
from PIL import Image, ImageDraw, ImageFont

S = 8
SCRIPT = 'C:/Windows/Fonts/PALSCRI.TTF'
TEXT = ImageFont.truetype('C:/Windows/Fonts/palai.ttf', 19)
NORMAL, HOVER, TEXTC = (152, 136, 112), (232, 214, 170), (196, 182, 152)


def script_text(text, size, stroke=0.55, shear=-0.16, sx=1.14, sy=0.87):
    fn = ImageFont.truetype(SCRIPT, int(size * S))
    m = Image.new('L', (1400 * S, 160 * S), 0)
    ImageDraw.Draw(m).text((80 * S, 30 * S), text, font=fn, fill=255, stroke_width=int(stroke * S), stroke_fill=255)
    m = m.transform(m.size, Image.AFFINE, (1, shear, -shear * m.height / 2, 0, 1, 0), Image.BICUBIC)
    m = m.crop(m.getbbox())
    return m.resize((max(1, round(m.width * sx / S)), max(1, round(m.height * sy / S))), Image.LANCZOS)


def wrap(d, text, width=560):
    words, lines, cur = text.split(), [], ''
    for w in words:
        t = (cur + ' ' + w).strip()
        if d.textlength(t, font=TEXT) > width and cur:
            lines.append(cur); cur = w
        else:
            cur = t
    return lines + [cur]


def page(base, title, items, texts, hover=None, fields=()):
    im = Image.blend(base.copy(), Image.new('RGB', base.size, (0, 0, 0)), 236 / 255)
    m = script_text(title, 56)
    im.paste(Image.new('RGB', m.size, NORMAL), (320 - m.width // 2, 60), m)
    for text, size, y in items:
        m = script_text(text, size)
        im.paste(Image.new('RGB', m.size, HOVER if text == hover else NORMAL), (320 - m.width // 2, y), m)
    d = ImageDraw.Draw(im)
    for x0, x1, y, text, focus in fields:
        d.rectangle((x0, y, x1, y + 28), outline=NORMAL if focus else (100, 90, 74), fill=(14, 12, 10))
        d.text((x0 + 8, y + 4), text + ('_' if focus else ''), font=TEXT, fill=HOVER)
    for text, y, col in texts:
        for line in wrap(d, text):
            d.text((320 - d.textlength(line, font=TEXT) / 2, y), line, font=TEXT, fill=col)
            y += 22
    return im


base = Image.open(sys.argv[1]).convert('RGB')
pages = [
    page(base, 'Play together', [('Host a game', 44, 160), ('Join a game', 44, 230), ('Back', 44, 330)],
         [('Player 1 hosts and plays as usual. Player 2 joins from another PC and has a cursor of their own. '
           'Every choice is a vote.', 404, TEXTC)], hover='Host a game'),
    page(base, 'Host a game', [('Port', 32, 126), ('Router port: automatic', 32, 200), ('Start hosting', 44, 256), ('Back', 44, 340)],
         [('Player 2 needs your address and this port. With "automatic", the game asks your router to open the port.', 404, TEXTC)],
         hover='Start hosting', fields=[(270, 370, 150, '27500', True)]),
    page(base, 'Join a game', [("Player 1's address", 32, 118), ('Port', 32, 182), ('Paste', 32, 244), ('Connect', 44, 282), ('Back', 44, 350)],
         [('Type or paste the address player 1 sent you. Click a box to type in it.', 404, TEXTC)],
         hover='Connect', fields=[(196, 444, 142, '85.12.3.4', True), (270, 370, 206, '27500', False)]),
    page(base, 'Hosting', [('Your address', 32, 124), ('Copy address', 44, 240), ('Stop playing together', 44, 296), ('Back', 44, 352)],
         [('Port 27500', 182, TEXTC), ('Waiting for player 2...', 206, TEXTC),
          ("Using a VPN? Put its address here. Can't connect? Forward the port on your router, "
           "or both use a free VPN (ZeroTier, Radmin VPN).", 408, TEXTC)],
         hover='Copy address', fields=[(196, 444, 148, '192.168.4.26', True)]),
]
out = Image.new('RGB', (650 * 2, 490 * 2), (0, 0, 0))
for i, im in enumerate(pages):
    out.paste(im, ((i % 2) * 650, (i // 2) * 490))
out.save(sys.argv[2])
print('saved', sys.argv[2])
