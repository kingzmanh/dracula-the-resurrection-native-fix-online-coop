"""Makes coop_art.h: alpha masks for the co-op texts, in the menu's lettering
(Palace Script MT, made a little heavier, more upright, wider and shorter to
match the pause menu's "New Game / Load / Save / Quit").
usage: python make_coop_art.py   (needs Pillow and the Palace Script MT font)
"""
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = 'C:/Windows/Fonts/PALSCRI.TTF'
BOLD = 'C:/Windows/Fonts/arialbd.ttf'
TEXT_FONT = 'C:/Windows/Fonts/palai.ttf'
TEXT_SIZE = 19
S = 8   # supersampling


def script_text(text, size, stroke=0.55, shear=-0.16, sx=1.14, sy=0.87):
    fn = ImageFont.truetype(SCRIPT, int(size * S))
    m = Image.new('L', (1400 * S, 160 * S), 0)
    ImageDraw.Draw(m).text((80 * S, 30 * S), text, font=fn, fill=255,
                           stroke_width=int(stroke * S), stroke_fill=255)
    m = m.transform(m.size, Image.AFFINE, (1, shear, -shear * m.height / 2, 0, 1, 0), Image.BICUBIC)
    m = m.crop(m.getbbox())
    return m.resize((max(1, round(m.width * sx / S)), max(1, round(m.height * sy / S))), Image.LANCZOS)


def plain_text(text, size):
    fn = ImageFont.truetype(BOLD, size * S)
    m = Image.new('L', (200 * S, 60 * S), 0)
    ImageDraw.Draw(m).text((10 * S, 5 * S), text, font=fn, fill=255)
    m = m.crop(m.getbbox())
    return m.resize((max(1, round(m.width / S)), max(1, round(m.height / S))), Image.LANCZOS)


ART = [
    ('menu_coop', script_text('Co-op', 50)),
    # the co-op page
    ('pg_title', script_text('Play together', 56)),
    ('pg_title_host', script_text('Hosting', 56)),
    ('pg_title_join', script_text('Join a game', 56)),
    ('pg_host', script_text('Host a game', 44)),
    ('pg_join', script_text('Join a game', 44)),
    ('pg_router_auto', script_text('Router port: automatic', 32)),
    ('pg_router_hand', script_text('Router port: by hand', 32)),
    ('pg_back', script_text('Back', 44)),
    ('pg_copy', script_text('Copy address', 44)),
    ('pg_stop', script_text('Stop playing together', 44)),
    ('pg_connect', script_text('Connect', 44)),
    ('pg_paste', script_text('Paste', 32)),
    ('pg_leave', script_text('Leave the game', 44)),
    ('pg_your_address', script_text('Your address', 32)),
    ('pg_title_hostset', script_text('Host a game', 56)),
    ('pg_port', script_text('Port', 32)),
    ('pg_start', script_text('Start hosting', 44)),
    ('pg_another', script_text('Another address', 32)),
    ('pg_p1_address', script_text("Player 1's address", 32)),
    ('msg_p2_turn', script_text('Player 2, your vote', 36)),
    ('msg_p1_turn', script_text('Player 1, your vote', 36)),
    ('msg_agreed', script_text('Agreed', 36)),
    ('msg_differ', script_text('Different choices...', 36)),
    ('msg_follow_p1', script_text("Following Player 1's choice", 36)),
    ('msg_follow_p2', script_text("Following Player 2's choice", 36)),
    ('msg_nothing', script_text('Nothing there', 36)),
    ('msg_wait_p2', script_text('Waiting for Player 2...', 36)),
    ('msg_wait_p1', script_text('Waiting for Player 1...', 36)),
    ('msg_p2_joined', script_text('Player 2 joined', 36)),
    ('msg_connected', script_text('Connected to Player 1', 36)),
    ('msg_p2_left', script_text('Player 2 left', 36)),
    ('msg_p1_left', script_text('Player 1 left', 36)),
    ('msg_version', script_text('Not the same game version', 36)),
    ('msg_skip_p1', script_text('Player 1 wants to skip', 36)),
    ('msg_skip_p2', script_text('Player 2 wants to skip', 36)),
    ('digit_1', plain_text('1', 15)),
    ('digit_2', plain_text('2', 15)),
]

with open(os.path.join(HERE, 'coop_art.h'), 'w') as f:
    f.write('/* made by make_coop_art.py: 8-bit alpha masks */\n')
    f.write('typedef struct { int w, h; const unsigned char *a; } coop_mask;\n\n')
    for name, im in ART:
        data = im.tobytes()
        f.write('static const unsigned char %s_a[%d] = {\n' % (name, len(data)))
        for i in range(0, len(data), 32):
            f.write('    ' + ','.join(str(b) for b in data[i:i + 32]) + ',\n')
        f.write('};\n')
        f.write('static const coop_mask %s = { %d, %d, %s_a };\n\n' % (name, im.width, im.height, name))
        print('%-12s %3dx%-3d' % (name, im.width, im.height))

    # a small text font for things that change (addresses, status lines):
    # Palatino Linotype italic, one mask per printable ASCII character
    fn = ImageFont.truetype(TEXT_FONT, TEXT_SIZE)
    ascent, descent = fn.getmetrics()
    f.write('/* text font: Palatino Linotype italic %dpx, characters 32..126 */\n' % TEXT_SIZE)
    f.write('typedef struct { int w, h, x, y, adv; const unsigned char *a; } coop_glyph;\n')
    f.write('#define TEXT_LINE %d\n' % (ascent + descent))
    names = []
    for c in range(32, 127):
        ch = chr(c)
        x0, y0, x1, y1 = fn.getbbox(ch)
        adv = round(fn.getlength(ch))
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        if w and h:
            m = Image.new('L', (w + 4, h + 4), 0)
            ImageDraw.Draw(m).text((2 - x0, 2 - y0), ch, font=fn, fill=255)
            bb = m.getbbox() or (0, 0, 1, 1)
            m = m.crop(bb)
            ox, oy = x0 + bb[0] - 2, y0 + bb[1] - 2
            data = m.tobytes()
            f.write('static const unsigned char gl_%d[%d] = {%s};\n' % (c, len(data), ','.join(str(b) for b in data)))
            names.append('{ %d, %d, %d, %d, %d, gl_%d }' % (m.width, m.height, ox, oy, adv, c))
        else:
            names.append('{ 0, 0, 0, 0, %d, 0 }' % adv)
    f.write('static const coop_glyph text_glyphs[95] = {\n    ' + ',\n    '.join(names) + '\n};\n')
    print('text font: %d glyphs, line %d px' % (len(names), ascent + descent))
