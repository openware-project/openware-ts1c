#!/usr/bin/env python3
"""Draw the station's screens on the computer with the firmware's own code (make screens).

  python3 tools/screens.py HARNESS OUT_DIR

HARNESS is tools/screens/harness.c built for the host: it draws the frames on its stdin with ui_station.c,
home_station.c, oled.c, fonts.c, logo.c and qr.c and writes the framebuffer. Every home screen (Classic, Budget, Power flow, Dial,
Graph, Sources, Trend, Charge) is drawn in every state below, Charge in a few more of its own (CHARGE_STATES), and the menu, in the list and in edit mode, with the PD page, the station's and the iron's, and the Mobile app page; each picture goes to
OUT_DIR/<screen>_<state>.png in the panel's colours (rows 0..15 yellow, 16..63 cyan), 4 times the size, and all of
them to OUT_DIR/sheet.png. The start screen, the logo, goes to OUT_DIR/logo.png and the home screen of a station without an
iron of its own to OUT_DIR/noiron.png (noiron_wait.png while an iron in the dock is being checked, reset.png under the
note after Reset), not to the sheet.

The states are the iron's telemetry as the station receives it, built from a bench run of the iron
(tools/screens/bench.log, one "heat: reg" line a second): the words of one second and the readings of the 127 seconds
before it as the history. The power path words (the switches, the charge state, the inputs) are set per state; where
they differ from the bench run, the comment says so. The heater power is duty x Vnode^2 / 4.19 Ohm, as heat.c computes
TS1C_TEL_POWER_DW.
"""

import os
import re
import subprocess
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BENCH_LOG = os.path.join(ROOT, 'tools', 'screens', 'bench.log')
PROTOCOL_H = os.path.join(ROOT, 'fw', 'app', 'protocol.h')
UI_STATION_C = os.path.join(ROOT, 'fw', 'app', 'ui_station.c')


def menu_items():
    """The menu items by name (WORK, PD, ...) to their index, in the order of enum item in ui_station.c."""
    text = open(UI_STATION_C).read()
    body = text[text.index('enum item {'):]
    body = body[body.index('ITEM_HOME = -1,') + len('ITEM_HOME = -1,'):body.index('ITEM_COUNT')]
    return {n: i for i, n in enumerate(re.findall(r'ITEM_(\w+)', body))}


ITEM = menu_items()

SCREENS = ['classic', 'budget', 'flow', 'dial', 'graph', 'sources', 'trend', 'charge']     # enum screen in home_station.h
STATES = ['heat', 'hold', 'dock', 'idle', 'off', 'nolink', 'released']
CHARGE_STATES = ['cool', 'low', 'full', 'fahrenheit']   # Charge only: the phase left out above, its level's ends, deg F
# name, item, edit, saved, capped
MENU = [('menu_list', ITEM['WORK'], 0, 0, 0), ('menu_list_end', ITEM['RESET'], 0, 0, 0), ('menu_work', ITEM['WORK'], 1, 0, 0),
        ('menu_limit', ITEM['PREHEAT'], 1, 0, 1), ('menu_saved', ITEM['WORK'], 1, 1, 0), ('menu_time', ITEM['IDLE_TIME'], 1, 0, 0),
        ('menu_nopd', ITEM['NOPD'], 1, 0, 0), ('menu_pd', ITEM['PD'], 1, 0, 0),
        ('menu_pd_iron', ITEM['PD'], 1, 0, 0), ('menu_app', ITEM['APP'], 1, 0, 0)]
IRON_PD_VIEW = {'menu_pd_iron'}                         # the PD page on the iron's view (its snapshot is in the harness)
WORK_C = 300                                            # Work Temp of the firmware's default settings
HEATER_OHM = 4.19
HIST_LEN = 128
SCALE = 4
BAND_ROWS = 16                                          # the panel glows yellow in rows 0..15, cyan below
YELLOW, CYAN, DARK = (255, 220, 40), (70, 200, 255), (8, 8, 8)

# Bits of TS1C_TEL_SWITCHES (protocol.h).
SW_USB, SW_DOCK, SW_SC8815, SW_REVERSE, SW_HEATER = 1, 2, 4, 8, 16
SRC_CODE = {'cap': 0, 'to-usb': 1, 'usb': 2, 'to-cap': 3}


def tel_names():
    """The telemetry words in the order of enum ts1c_tel."""
    text = open(PROTOCOL_H).read()
    body = text[text.index('enum ts1c_tel {'):]
    body = body[:body.index('TS1C_TEL_COUNT')]
    return re.findall(r'^\s*TS1C_TEL_(\w+),', body, re.M)


TEL = tel_names()
T = {n: i for i, n in enumerate(TEL)}

_rx = re.compile(r'^heat: reg (\d+)s src (\S+) sp (\d+)C pv ([\d.]+)C out (\d+)ms duty (\d+)% '
                 r'vbus (\d+)mV vbat (\d+)mV ibat (\d+)mA')


def load_bench():
    recs = {}
    for ln in open(BENCH_LOG):
        m = _rx.match(ln.strip())
        if not m:
            continue
        t, src, sp, pv, _, duty, vbus, vbat, ibat = m.groups()
        vb = int(vbus) / 1000
        recs[int(t)] = dict(src=src, sp=int(sp), tip=float(pv), duty=int(duty), vbus=vb, vbat=int(vbat) / 1000,
                            ibat=int(ibat) / 1000, power=int(duty) / 100 * vb * vb / HEATER_OHM,
                            src_cap=1 if src in ('cap', 'to-cap') else 0)
    return recs


R = load_bench()


def series(t_end, n, key):
    """n values of key ending at second t_end; a second missing from the log is interpolated between its neighbours."""
    out = []
    for t in range(t_end - n + 1, t_end + 1):
        if t in R:
            out.append(R[t][key])
            continue
        a = max((k for k in R if k < t), default=None)
        b = min((k for k in R if k > t), default=None)
        if a is None or b is None:
            out.append(out[-1] if out else R[a if a is not None else b][key])
        else:
            out.append(R[a][key] + (R[b][key] - R[a][key]) * (t - a) / (b - a))
    return out


def q(x, k):
    return int(round(x * k))


def state(t, docked, cs, switches, bc_lvl, vin, dock_v, sp_user=WORK_C, ibus=0.0, **over):
    """The station's view of the bench second t with the power path given: docked is the station's own dock sensor."""
    r = dict(R[t])
    r.update(over)
    if 'vbus' in over:
        r['power'] = r['duty'] / 100 * r['vbus'] ** 2 / HEATER_OHM      # the heater power follows the node voltage
    vinreg = min(4.5, max(3.72, r['vbat'] + 0.32))                       # charge.c vinreg_set(): ~0.3 V above the supercap
    tel = [0] * len(TEL)
    words = dict(TIP_DC=q(r['tip'], 10), SETPOINT_C=sp_user, REG_SP_C=r['sp'], POWER_DW=q(r['power'], 10),
                 DUTY_PERMILLE=r['duty'] * 10, VBAT_MV=q(r['vbat'], 1000), VBUS_MV=q(r['vbus'], 1000),
                 IBAT_MA=q(r['ibat'], 1000), IBUS_MA=q(ibus, 1000), VIN_MV=q(vin, 1000), DOCK_MV=q(dock_v, 1000),
                 VINREG_MV=q(vinreg, 1000), REG_SRC=SRC_CODE.get(r['src'], 0), CHARGE_STATE=cs, BC_LVL=bc_lvl,
                 SWITCHES=switches, SC_OK=1, HEAT_MODE=4 if sp_user else 0)
    for k, v in words.items():
        tel[T[k]] = v
    hist = [(q(a, 10), q(b, 10), int(c), 0 if d else 2)
            for a, b, c, d in zip(series(t, HIST_LEN, 'tip'), series(t, HIST_LEN, 'power'), series(t, HIST_LEN, 'sp'),
                                  series(t, HIST_LEN, 'src_cap'))]
    # the station samples the reading it shows: the newest reading is the telemetry itself
    hist[-1] = (tel[T['TIP_DC']], tel[T['POWER_DW']], tel[T['REG_SP_C']], tel[T['REG_SRC']])
    return dict(linked=True, docked=docked, tel=tel, hist=hist)


def states():
    s = {}
    # heating right after the lift from the dock (the second lift of the run: held at 100 C in the dock, lifted at 480 s,
    # 100 -> 300 C in 10 s on 12 V). No input: the run's USB-C cable is taken out, all comes from the supercapacitor
    s['heat'] = state(486, False, cs=5, switches=SW_SC8815 | SW_REVERSE | SW_HEATER, bc_lvl=0, vin=0.0, dock_v=0.3)
    # holding the setpoint out of the dock, the USB-C cable plugged in but not used (reverse mode: both input switches
    # open), as on the bench at 506 s
    s['hold'] = state(506, False, cs=5, switches=SW_SC8815 | SW_REVERSE, bc_lvl=1, vin=4.95, dock_v=0.3)
    # in the dock, charging from the dock, holding 150 C from the input (REG_SRC usb). The charge current and the duty
    # are the run's at 173 s; the input is the dock as measured in docs/iron.md (contacts 4639 mV, IBUS 930 mA at the
    # 984 mA limit), the run itself charged from USB-C
    s['dock'] = state(173, True, cs=1, switches=SW_DOCK | SW_SC8815, bc_lvl=0, vin=0.0, dock_v=4.64, vbus=4.45,
                      ibus=0.93, sp=150)
    # the rest out of the dock on USB-C: reg holds 150 C from the input while the supercapacitor charges
    # from USB-C (the run's 175 s, which was in the dock: 300 C, back on USB, cooled to 150 C)
    idle = state(175, False, cs=1, switches=SW_USB | SW_SC8815, bc_lvl=1, vin=4.95, dock_v=0.3)
    s['idle'] = idle
    # heat off, in the dock with the USB-C cable plugged in: USB-C wins, the dock is present but not used. The run's
    # 159 s: the node at 4.325 V, i.e. at VINREG, so the A->C cable gives all it can (~3 W); the history is the
    # cooling from 97 s with nothing heating
    off = state(159, True, cs=1, switches=SW_USB | SW_SC8815, bc_lvl=1, vin=4.40, dock_v=4.93, sp_user=0, sp=0,
                duty=0, power=0.0, ibat=0.70, src=None)
    tips = series(159, 63, 'tip')
    tips = [tips[0]] * (HIST_LEN - len(tips)) + tips
    off['hist'] = [(q(t, 10), 0, 0, 0) for t in tips]     # the heat off: REG_SRC 0, as the iron sends it
    off['tel'][T['TIP_DC']] = off['hist'][-1][0]
    s['off'] = off
    for st in (idle, off):
        tel = st['tel']
        tel[T['IBUS_MA']] = q(tel[T['VBAT_MV']] * tel[T['IBAT_MA']] / 0.91 / tel[T['VBUS_MV']], 1)
    # no link: the station has nothing from the iron; the dock sensor is its own
    s['nolink'] = dict(linked=False, docked=True, tel=[0] * len(TEL), hist=[])
    # the paired iron released (three presses of B) and taken out of the dock, by a phone say: no link, none sought
    s['released'] = dict(linked=False, docked=False, released=True, tel=[0] * len(TEL), hist=[])
    # Charge's own. Cooling: the hold's second with the tip at 345 C, coming down to 300 after a boost (made up)
    s['cool'] = state(506, False, cs=5, switches=SW_SC8815 | SW_REVERSE | SW_HEATER, bc_lvl=0, vin=0.0, dock_v=0.3,
                      tip=345.0)
    # the hold's second with the supercapacitor nearly empty, 2.95 V: one fifth of its energy left (made up)
    s['low'] = state(506, False, cs=5, switches=SW_SC8815 | SW_REVERSE, bc_lvl=0, vin=0.0, dock_v=0.3, vbat=2.95)
    # the dock's second with the charge at its end: the supercapacitor at 4.1 V, the SC8815 in EOC (made up)
    s['full'] = state(173, True, cs=2, switches=SW_DOCK | SW_SC8815, bc_lvl=0, vin=0.0, dock_v=4.64, vbus=4.45,
                      ibus=0.2, sp=150, vbat=4.10, ibat=0.0)
    # the hold in deg F: the tip and the setpoints in deg F
    s['fahrenheit'] = dict(s['hold'], fahrenheit=True)
    return s


def frame(st, screen, item=-1, edit=0, saved=0, capped=0, anim=0, iron=0):
    lines = ['%d %d %d %d %d %d %d %d %d %d %d' % (screen, item, edit, saved, capped, anim, st['linked'], st['docked'], iron,
                                                  st.get('released', False), st.get('fahrenheit', False)),
             ' '.join(map(str, st['tel'])), str(len(st['hist']))]
    lines += ['%d %d %d %d' % h for h in st['hist']]
    return '\n'.join(lines) + '\n'


def draw(harness, frames, args=()):
    out = subprocess.run([harness, *args], input=''.join(frames).encode(), capture_output=True, check=True).stdout
    if len(out) != 1024:
        sys.exit('%s wrote %d bytes, not a framebuffer' % (harness, len(out)))
    return out


def picture(fb):
    """The framebuffer as the panel shows it, SCALE times the size."""
    im = Image.new('RGB', (128, 64))
    im.putdata([(YELLOW if y < BAND_ROWS else CYAN) if (fb[(y >> 3) * 128 + x] >> (y & 7)) & 1 else DARK
                for y in range(64) for x in range(128)])
    return im.resize((128 * SCALE, 64 * SCALE), Image.NEAREST)


def sheet(pics, path):
    """All the pictures at half their size: a row per state, a column per screen, Charge's own states and the menu last."""
    w, h, gap, left, top = 64 * SCALE, 32 * SCALE, 8, 56, 18
    rows = STATES + ['charge', 'menu']
    columns = max(len(SCREENS), len(MENU))
    im = Image.new('RGB', (left + columns * (w + gap), top + len(rows) * (h + gap)), (48, 48, 48))
    d = ImageDraw.Draw(im)
    for j, name in enumerate(SCREENS):
        d.text((left + j * (w + gap) + w // 2 - 3 * len(name), 3), name, fill=(230, 230, 230))
    for i, row in enumerate(rows):
        y = top + i * (h + gap)
        d.text((4, y + h // 2 - 6), row, fill=(230, 230, 230))
        names = ([m[0] for m in MENU] if row == 'menu' else ['charge_' + st for st in CHARGE_STATES] if row == 'charge'
                 else ['%s_%s' % (s, row) for s in SCREENS])
        for j, name in enumerate(names):
            im.paste(pics[name].resize((w, h), Image.NEAREST), (left + j * (w + gap), y))
    im.save(path)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    harness, out_dir = sys.argv[1], sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    s = states()
    pics = {}
    for k, name in enumerate(SCREENS):
        for st in STATES + (CHARGE_STATES if name == 'charge' else []):
            pics['%s_%s' % (name, st)] = picture(draw(harness, [frame(s[st], k)]))
    for name, item, edit, saved, capped in MENU:
        pics[name] = picture(draw(harness, [frame(s['hold'], 0, item, edit, saved, capped, iron=name in IRON_PD_VIEW)]))
    for name, im in pics.items():
        im.save(os.path.join(out_dir, name + '.png'))
    sheet(pics, os.path.join(out_dir, 'sheet.png'))
    picture(draw(harness, [], ['logo'])).save(os.path.join(out_dir, 'logo.png'))
    for arg in ('noiron', 'noiron-wait', 'reset'):
        picture(draw(harness, [], [arg])).save(os.path.join(out_dir, arg.replace('-', '_') + '.png'))
    print('%s: %d screens, logo.png, noiron.png, noiron_wait.png, reset.png and sheet.png' % (out_dir, len(pics)))


if __name__ == '__main__':
    main()
