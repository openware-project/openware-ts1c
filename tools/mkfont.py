#!/usr/bin/env python3
"""Generate fw/app/fonts.c and fw/app/fonts.h, the station screens' fonts, from the sources in vendor/fonts/.

  python3 tools/mkfont.py          (make fonts)

The fonts are pixel-drawn BDF fonts, taken as they are or doubled pixel for pixel (the largest digits: no pixel
font comes that big; outline fonts rasterized to one bit came out with stray pixels). Every glyph becomes a 1-bit
bitmap cropped to its ink, with its offset from the pen and the baseline and its advance. Only the characters listed in STRINGS below
are kept: the ones the screens draw (fw/app/home_station.c, the menu in fw/app/ui_station.c). A font's digit height is
the top of '0' above the baseline, its capital height the top of 'X': the screens place text by either (oled_text(),
OLED_TOP_DIGIT and OLED_TOP_CAP).
"""

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'vendor', 'fonts')
OUT_C = os.path.join(ROOT, 'fw', 'app', 'fonts.c')
OUT_H = os.path.join(ROOT, 'fw', 'app', 'fonts.h')

DIGITS = '0123456789'

# The characters each font must have: every string the screens draw in it, numbers as their digits and signs.
STRINGS = {
    'big': [DIGITS, '-'],                                       # the tip temperature, '---' with no link
    'ter16b': [DIGITS, '-.W', 'OFF', 'CF'],                     # temperatures, watts, OFF, the unit letter
    'ter12b': [DIGITS, ':/W', 'CF', 'v+',                       # the Versions rows' "vX.Y.Z" and the mark of a dev build
               'NO LINK', 'OFF  HOT', 'DOCK ', 'IDLE ', 'HEATING', 'COOLING', 'READY', 'waiting for data',
               'RELEASED', '3x B: link',                        # the paired iron released, and how to take it back
               'SETTINGS', 'STATION PD', 'IRON PD', 'Work Temp', 'Boost Temp', 'Preheat Temp',
               'Idle Time', 'Idle Temp', 'Sleep Time', 'Temp Unit', 'Temp Step', 'Back Light', 'Screen', 'No-PD Heat', 'PD', 'Versions',
               'NO PD', 'Off', 'On',                            # NO PD in place of OFF; the No-PD Heat item's values
               'Classic', 'Budget', 'Power flow', 'Dial', 'Graph', 'Sources', 'Trend', 'Charge',  # the Screen item's values
               'HW / FW', 'S: 1.80', 'P: --',                  # the Versions rows; the loader's version is "1.80"
               'Mobile app',                                    # a menu item, the title of its QR page
               'Beep Start', 'Beep Ready', 'Beep Low',          # the beep items
               'Reset', 'No', 'Yes', 'Settings', 'reset'],      # the last item, its values and the note after it
    'x5x7': [DIGITS, '.:+-mVW', '---',
             'A: on', 'search', 'searching', 'DOCK ', 'IDLE ', 'COOLING', 'COLD', 'HEATING', 'READY',
             'NO LINK', 'RELEASED', '3x B: link',
             'SC', 'CHG', 'FULL', 'HEAT', 'OFF', 'ERR', 'TIP ', 'LEFT ', 'FULL ', 'USB ', 'CAP ONLY',
             'NO INPUT', 'CAP FULL', 'CAP +', 'SET', 'saved', 'max = Work Temp',
             'NO CHIP', 'NO SOURCE', 'NO PD', 'WAIT CAPS', 'NEGOTIATING', 'CC1 USB', 'CC2 1.5A', '3A',  # the PD page
             ' dock ', ' in ', 'NO DATA', 'PPS ', 'AVS', 'BAT', 'VAR', '5V ONLY', 'svc max ', 'us', 'PD3 ', 'V CHANGE', 'req ', '+',
             'Scan with', 'the phone'],                         # the Mobile app page
}


def charset(key):
    return ''.join(sorted(set(''.join(STRINGS[key]))))


TER = 'SIL OFL 1.1, vendor/fonts/Terminus-OFL.TXT'

# name, file, scale (1, or 2: every pixel doubled), character set, source and licence for the header comment
FONTS = [
    ('ter24b2', 'ter-u24b.bdf', 2, charset('big'), 'Terminus Bold 12x24, doubled', TER),
    ('ter18b2', 'ter-u18b.bdf', 2, charset('big'), 'Terminus Bold 10x18, doubled', TER),
    ('ter24b', 'ter-u24b.bdf', 1, charset('big'), 'Terminus Bold 12x24', TER),
    ('ter16b', 'ter-u16b.bdf', 1, charset('ter16b'), 'Terminus Bold 8x16', TER),
    ('ter12b', 'ter-u12b.bdf', 1, charset('ter12b'), 'Terminus Bold 6x12', TER),
    ('x5x7', 'x11-5x7.bdf', 1, charset('x5x7'), 'X11 misc-fixed 5x7', 'public domain, vendor/fonts/misc-misc-COPYING'),
]


class Glyph:
    def __init__(self, w, h, xoff, yoff, adv, rows):
        self.w, self.h, self.xoff, self.yoff, self.adv, self.rows = w, h, xoff, yoff, adv, rows


def trim(rows):
    """Crops blank rows and columns; returns (rows, dx, dy) of the cropped box in the uncropped one."""
    h = len(rows)
    w = len(rows[0]) if rows else 0
    ys = [y for y in range(h) if '#' in rows[y]]
    if not ys:
        return [], 0, 0
    xs = [x for x in range(w) if any(rows[y][x] == '#' for y in range(h))]
    y0, y1, x0, x1 = ys[0], ys[-1], xs[0], xs[-1]
    return [rows[y][x0:x1 + 1] for y in range(y0, y1 + 1)], x0, y0


def load_bdf(path):
    """All glyphs of a BDF font by code point, cropped to their ink."""
    glyphs = {}
    with open(path, encoding='latin-1') as f:
        lines = f.read().splitlines()
    i = 0
    while i < len(lines):
        if lines[i].startswith('STARTCHAR'):
            enc = adv = bbx = None
            rows = []
            i += 1
            while not lines[i].startswith('ENDCHAR'):
                t = lines[i]
                if t.startswith('ENCODING'):
                    enc = int(t.split()[1])
                elif t.startswith('DWIDTH'):
                    adv = int(t.split()[1])
                elif t.startswith('BBX'):
                    bbx = tuple(int(v) for v in t.split()[1:5])
                elif t.startswith('BITMAP'):
                    i += 1
                    while not lines[i].startswith('ENDCHAR'):
                        hexrow = lines[i].strip()
                        nbits = len(hexrow) * 4
                        v = int(hexrow, 16)
                        rows.append(''.join('#' if (v >> (nbits - 1 - b)) & 1 else '.' for b in range(nbits)))
                        i += 1
                    break
                i += 1
            if enc is not None and enc >= 0 and bbx:
                w, h, xo, yo = bbx
                cropped, dx, dy = trim([r[:w] for r in rows])
                if cropped:
                    tw, th = len(cropped[0]), len(cropped)
                    glyphs[enc] = Glyph(tw, th, xo + dx, yo + (h - dy - th), adv, cropped)
                else:
                    glyphs[enc] = Glyph(0, 0, 0, 0, adv, [])
        i += 1
    return glyphs


def scale(glyphs, k):
    """The glyphs with every pixel turned into a k x k square, metrics multiplied alike."""
    if k == 1:
        return glyphs
    return {c: Glyph(g.w * k, g.h * k, g.xoff * k, g.yoff * k, g.adv * k,
                     [''.join(p * k for p in row) for row in g.rows for _ in range(k)]) for c, g in glyphs.items()}


def heights(glyphs):
    """The top of the digits and of the capitals above the baseline, by '0' and 'X'."""
    z = glyphs[ord('0')]
    x = glyphs[ord('X')]
    return z.yoff + z.h, x.yoff + x.h


def pack(rows, w, h):
    """Row-major bits, the first pixel in bit 0 of the first byte."""
    bits = [1 if rows[y][x] == '#' else 0 for y in range(h) for x in range(w)]
    out = []
    for k in range(0, len(bits), 8):
        out.append(sum(b << j for j, b in enumerate(bits[k:k + 8])))
    return out


def main():
    c = []
    h = []
    total = 0
    for name, file, k, chars, desc, lic in FONTS:
        glyphs = scale(load_bdf(os.path.join(SRC, file)), k)
        digit_h, cap_h = heights(glyphs)
        missing = [ch for ch in chars if ord(ch) not in glyphs]
        if missing:
            sys.exit('%s has no glyph for %r' % (file, ''.join(missing)))
        bitmap = []
        entries = []
        for ch in chars:
            g = glyphs[ord(ch)]
            if not -128 <= g.xoff <= 127 or not -128 <= g.yoff <= 127 or g.w > 255 or g.h > 255 or g.adv > 255:
                sys.exit('%s %r: metrics out of range' % (name, ch))
            entries.append((ch, g.w, g.h, g.xoff, g.yoff, g.adv, len(bitmap)))
            bitmap += pack(g.rows, g.w, g.h)
        size_b = len(bitmap) + len(entries) * 8
        total += size_b
        c.append('/* %s (%s): %d glyphs, %d bytes of bitmap */' % (desc, lic, len(entries), len(bitmap)))
        c.append('static const uint8_t %s_bits[] = {' % name)
        for k in range(0, len(bitmap), 16):
            c.append('    ' + ', '.join('0x%02x' % b for b in bitmap[k:k + 16]) + ',')
        c.append('};')
        c.append('')
        c.append('static const struct font_glyph %s_glyphs[] = {' % name)
        for ch, w, gh, xo, yo, adv, off in entries:
            c.append("    { %-6s %2d, %2d, %3d, %3d, %2d, %4d },"
                     % ("'\\''," if ch == "'" else ("'\\\\'," if ch == '\\' else "'%s'," % ch), w, gh, xo, yo, adv, off))
        c.append('};')
        c.append('')
        c.append('const struct font font_%s = { %s_glyphs, %s_bits, %d, %d, %d };'
                 % (name, name, name, len(entries), digit_h, cap_h))
        c.append('')
        h.append('extern const struct font font_%s;%s/* %s */' % (name, ' ' * (8 - len(name)), desc))

    header = '/* Generated by tools/mkfont.py from vendor/fonts/ (make fonts): do not edit. */\n'
    with open(OUT_H, 'w') as f:
        f.write(header + '''
/*
 * The station screens' fonts: 1-bit glyphs cropped to their ink, only the characters the screens draw. A glyph's
 * bitmap is its w x h box row by row, the first pixel in bit 0 of its first byte; its top left pixel is xoff right of
 * the pen and its bottom row yoff above the baseline (the BDF convention). Station only.
 */

#ifndef FONTS_H
#define FONTS_H

#if defined(BOARD_STATION)

#include <stdint.h>

struct font_glyph {
    char ch;
    uint8_t w, h;
    int8_t xoff, yoff;
    uint8_t adv;                /* the pen moves this far after the glyph */
    uint16_t offset;            /* of the glyph's first byte in the font's bitmap */
};

struct font {
    const struct font_glyph *glyphs;
    const uint8_t *bitmap;
    uint8_t count;
    uint8_t digit_h;            /* the top of '0' above the baseline */
    uint8_t cap_h;              /* the top of 'X' above the baseline */
};

''' + '\n'.join(h) + '''

#endif

#endif
''')
    with open(OUT_C, 'w') as f:
        f.write(header + '''
/*
 * Sources and licences: vendor/fonts/. Terminus Bold is under the SIL Open Font License 1.1 (the glyphs below are
 * bitmaps of the Font Software, some doubled, and the licence text is kept with it); X11 misc-fixed is in the public
 * domain.
 */

#if defined(BOARD_STATION)

#include "fonts.h"

''' + '\n'.join(c) + '''
#endif
''')
    print('%s, %s: %d bytes of glyph data' % (os.path.relpath(OUT_C, ROOT), os.path.relpath(OUT_H, ROOT), total))


if __name__ == '__main__':
    main()
