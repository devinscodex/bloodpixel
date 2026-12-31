# Numeral-free dials for the art pack's faces, for Show > Numerals:
#   blank_dials.py <styles folder> <the pack's skins folder> <output folder>
# For each face found it writes `<name>.blank` (the dial as a PNG without its
# numerals, ticks kept) and `<name>.ini` (the face's own, plus the Numeral keys
# numerals.blood reads). Install both beside the face. Needs Pillow.
import math, os, statistics, sys
from PIL import Image, ImageDraw

FACES = {
    'Abyss Porthole': 'bk-abyss-porthole', 'Ashen Runes': 'ashen-reliquary',
    'Ashen Cistercian': 'ashen-reliquary', 'Ashen Pentadic': 'ashen-reliquary',
    'Ashen Kanji': 'ashen-reliquary', 'Black Mirror': 'bk-black-mirror',
    'Blood Glass': 'bk-blood-glass', 'Blueprint': 'bk-blueprint',
    'Bone Roman': 'bk-bone-and-pitch', 'Cinder Coin': 'bk-cinder-coin',
    'Dark Blood Glass': 'bk-clotted-glass', 'Copper': 'copper-still-v2',
    'Eclipse': 'bk-eclipse', 'Garnet Glass': 'bk-garnet-glass',
    'Tide Runes': 'hollow-tide-v2', 'Tide Cistercian': 'hollow-tide-v2',
    'Tide Pentadic': 'hollow-tide-v2', 'Tide Kanji': 'hollow-tide-v2',
    'Inkwell Brass': 'inkwell-brass-v2', 'Meridian': 'bk-meridian',
    'Dots Dark': 'bk-minimal-dots', 'Dots Light': 'bk-minimal-dots-light',
    'Dots with Drop': 'bk-minimal-drop', 'Moonwell': 'bk-moonwell',
    'Orrery': 'bk-orrery', 'Oxblood Iron': 'bk-oxblood-iron',
    'Station': 'bk-platform', 'Porcelain': 'porcelain-frost',
    'Slate': 'slate-hour', 'Sea Chart': 'bk-sounding-chart',
    'Verdigris': 'bk-verdigris'}
# Painted sets the app redraws, sharp, even "as painted".
PAINTED = {'Runes': 'runes', 'Cistercian': 'cistercian', 'Pentadic': 'pentadic', 'Kanji': 'kanji'}
# Lengths below are fractions of the dial's width. Marks inside CUT are numerals.
CUT = {'bk-platform': .292, 'bk-blood-glass': .42, 'bk-clotted-glass': .42, 'bk-oxblood-iron': .318,
       'ashen-reliquary': .342, 'hollow-tide-v2': .342, 'bk-black-mirror': 0, 'bk-cinder-coin': 0, 'bk-eclipse': 0, 'bk-garnet-glass': 0, 'bk-moonwell': 0}
# Where the drawn numerals stand, in thousandths.
RADIUS = {'bk-platform': 245, 'bk-blood-glass': 320, 'bk-clotted-glass': 320,
          'bk-minimal-dots': 255, 'bk-minimal-dots-light': 255, 'bk-minimal-drop': 255}
# See-through dials: ink and outline, as RGB.
OUTLINED = {'bk-minimal-dots': ((26, 16, 18), (255, 255, 255)), 'bk-minimal-drop': ((26, 16, 18), (255, 255, 255)),
            'bk-minimal-dots-light': ((245, 240, 235), (30, 18, 22))}


def bgr(c):
    return '0x%02X%02X%02X' % (c[2], c[1], c[0])


def erased(marks, skin):
    """The marks layer without its numerals."""
    w = marks.width
    mid = w / 2
    mask = Image.new('L', marks.size, 0)
    draw = ImageDraw.Draw(mask)
    if skin == 'bk-sounding-chart':  # the chart's lines are on this layer too
        for hour in range(12):
            a = hour * math.pi / 6
            x, y, r = mid + math.sin(a) * .285 * w, mid - math.cos(a) * .285 * w, .05 * w
            draw.ellipse((x - r, y - r, x + r, y + r), fill=255)
    elif (r := CUT.get(skin, .333) * w):
        draw.ellipse((mid - r, mid - r, mid + r, mid + r), fill=255)
    out = marks.copy()
    out.paste((0, 0, 0, 0), (0, 0), mask)
    return out


def blank(dial, skins, skin):
    def layer(n):
        return Image.open(f'{skins}/{skin}/{n}.png').convert('RGBA').resize(dial.size, Image.LANCZOS)
    if skin.startswith('bk-minimal'):  # nothing but dots, numerals and the drop
        w = dial.width
        mask = Image.new('L', dial.size, 0)
        draw = ImageDraw.Draw(mask)
        for r, fill in ((CUT.get(skin, .333) * w, 255), (.14 * w, 0)):
            draw.ellipse((w / 2 - r, w / 2 - r, w / 2 + r, w / 2 + r), fill=fill)
        out = dial.copy()
        out.paste((0, 0, 0, 0), (0, 0), mask)
        return out
    # The even fill the faces were built with: the bezel, full of liquid when
    # dark, the second orb and its socket hidden.
    liquid = layer('02_liquid_texture')
    box = liquid.getchannel('A').point(lambda a: 255 if a > 128 else 0).getbbox()
    cx, cy, radius = (box[0] + box[2]) / 2, (box[1] + box[3]) / 2, (box[2] - box[0]) / 2
    bezel = layer('01_bezel_socket')
    light = sum(bezel.getpixel((int(cx), int(cy - radius * .45)))[:3]) / 3 > 150
    face = bezel.copy()
    orb = layer('12_second_orb').getchannel('A').point(lambda a: 255 if a > 60 else 0).getbbox()
    if not light:
        face.alpha_composite(liquid)
    elif orb:
        hole = Image.new('L', dial.size, 0)
        ImageDraw.Draw(hole).ellipse((orb[0] - 22, orb[1] - 22, orb[2] + 22, orb[3] + 22), fill=255)
        face.paste(bezel.transpose(Image.FLIP_LEFT_RIGHT), (0, 0), hole)
    glass = layer('04_glass_highlight')
    if orb:
        ImageDraw.Draw(glass).ellipse((orb[0] - 6, orb[1] - 6, orb[2] + 6, orb[3] + 6), fill=(0, 0, 0, 0))
    face.alpha_composite(glass)
    face.alpha_composite(erased(layer('05_numerals_hour_marks'), skin))
    face.alpha_composite(layer('09_center_cap'))
    mask = Image.new('L', (dial.width * 4, dial.height * 4), 0)
    r = radius - 1
    ImageDraw.Draw(mask).ellipse(((cx - r) * 4, (cy - r) * 4, (cx + r) * 4, (cy + r) * 4), fill=255)
    out = dial.copy()
    out.paste(face, (0, 0), mask.resize(dial.size, Image.LANCZOS))
    return out


def ink(skins, skin):
    """The colour the pack painted this face's marks in."""
    marks = Image.open(f'{skins}/{skin}/05_numerals_hour_marks.png').convert('RGBA')
    solid = [p for p in marks.getdata() if p[3] > 230]
    return tuple(int(statistics.median(p[i] for p in solid)) for i in range(3))


def main(styles, skins, out):
    os.makedirs(out, exist_ok=True)
    done = 0
    for name, skin in FACES.items():
        if not os.path.exists(f'{styles}/{name}.png'):
            print('no face', name)
            continue
        dial = Image.open(f'{styles}/{name}.png').convert('RGBA')
        blank(dial, skins, skin).save(f'{out}/{name}.blank', 'PNG')
        with open(f'{styles}/{name}.ini', 'rb') as f:
            lines = [l for l in f.read().splitlines() if not l.startswith(b'Numeral')]
        colour, halo = OUTLINED.get(skin, (None, None))
        keys = [f'NumeralRadius={RADIUS.get(skin, 275)}', f'NumeralColor={bgr(colour or ink(skins, skin))}']
        if halo:
            keys.append(f'NumeralHalo={bgr(halo)}')
        painted = PAINTED.get(name.split()[-1])
        if painted:
            keys.append(f'Numerals={painted}')
        with open(f'{out}/{name}.ini', 'wb') as f:
            f.write(b'\n'.join(lines + [k.encode() for k in keys]) + b'\n')
        print(f'{name}: {" ".join(keys)}')
        done += 1
    print(done, 'faces')


if __name__ == '__main__':
    main(*sys.argv[1:])
