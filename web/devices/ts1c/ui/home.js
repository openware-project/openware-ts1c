/*
 * The station's eight home screens (fw/app/home_station.c) redrawn as SVG for a portrait phone: the same content, the
 * panel's look (the yellow band, solid yellow with dark letters while READY, and the cyan body), laid out for a panel of
 * W x H instead of 128 x 64. What is shown comes from station.js view(); this module only draws it.
 */

import {
    W, H, BAND, YELLOW, CYAN, DARK, el, text, textWidth, capHeight, rect, line, icon, iconSize, defs,
} from './svg.js';
import {
    SCREEN, POWER_FULL_DW, BUDGET_FULL_DW, SC_WORD, fmtW, fmtWhole, fmtTime, capVoltsText, tipText, unitText, phaseText,
    showsOff, offOrNolink, activeW, budgetWords, dockW,
} from '../station.js';

const PHASE_ICON = { heat: 'flame', ready: 'check', idle: 'rest', dock: 'dock', cool: 'arrowDn', nolink: 'bt' };

function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* ---- widgets ------------------------------------------------------------------------------------------------------ */

/* The Bluetooth rune, px a pixel, crossed out with a gap without a link. */
function btRune(x, y, px, linked, fg, bg) {
    const out = [icon('bt', x, y, px, fg)];

    if (!linked) {
        out.push(line(x - px, y + 9 * px, x + 6 * px, y - px, bg, 2.6 * px));
        out.push(line(x - 1.5 * px, y + 9.5 * px, x + 6.5 * px, y - 0.5 * px, fg, px));
    }
    return out;
}

/* The battery: outline, nub on the right, n of 3 cells inside; 13 x 7 pixels of px. */
function battery(x, y, px, n, fg) {
    const out = [
        rect(x + px / 2, y + px / 2, 11 * px, 6 * px, { fill: 'none', stroke: fg, 'stroke-width': px }),
        rect(x + 12 * px, y + 2 * px, px, 3 * px, { fill: fg }),
    ];

    for (let i = 0; i < n; i++) {
        out.push(rect(x + (2 + 3 * i) * px, y + 2 * px, 2 * px, 3 * px, { fill: fg }));
    }
    return out;
}

/* A row of dots from x0 to x1 on row y, one every step. */
function dots(x0, x1, y, step, fill = CYAN, size = 3) {
    return line(x0, y, x1, y, fill, size, { 'stroke-dasharray': `${size} ${step - size}` });
}

/* The setpoint: the arrow and the number s at top in font size, starting at x or ending there. */
function setpoint(x, top, size, s, anchor, fill) {
    const px = capHeight(size) * 0.45 / 5;
    const a = iconSize('arrowR', px);
    const ay = top + (capHeight(size) - a.h) / 2;

    if (anchor === 'end') {
        return [icon('arrowR', x - textWidth(s, size) - 6 - a.w, ay, px, fill), text(x, top, s, size, fill, 'end')];
    }
    return [icon('arrowR', x, ay, px, fill), text(x + a.w + 6, top, s, size, fill)];
}

/* The word that stands where the setpoint would: OFF. */
function offText(x, top, size, anchor, fill) {
    return text(x, top, 'OFF', size, fill, anchor);
}

/* The tip temperature's fill: dithered while the heat is off or there is no link. */
function tipFill(st) {
    return offOrNolink(st) ? 'url(#dither)' : CYAN;
}

const BAND_PX = 3;                      /* the band's icons, px a pixel */
const BT_X = W - 10 - 5 * BAND_PX;      /* the band's Bluetooth rune */

/* The status band's ends: the state icon and word on the left, the link on the right. */
function bandEnds(v, fg, bg) {
    const { st } = v;
    const px = BAND_PX;
    const mid = BAND / 2;
    const ic = PHASE_ICON[st.ph];
    const out = [];
    let x = 10;

    if (ic) {
        const s = iconSize(ic, px);

        out.push(icon(ic, x, mid - s.h / 2, px, fg));
        x += s.w + 9;
    }
    out.push(text(x, mid - capHeight(26) / 2, st.ph === 'off' && st.tipDc >= 500 ? 'OFF  HOT' : phaseText(st), 26, fg));
    out.push(...btRune(BT_X, mid - 4.5 * px, px, st.linked, fg, bg));
    return out;
}

/* The status band: state icon and word, the supercapacitor's voltage and level, charging, the link. */
function bandBasic(v, fg, bg) {
    const { st } = v;
    const px = BAND_PX;
    const mid = BAND / 2;
    const btX = BT_X;
    const out = bandEnds(v, fg, bg);

    if (st.linked) {
        const bx = btX - 12 - 13 * px;
        const volts = capVoltsText(st);

        out.push(...battery(bx, mid - 3.5 * px, px, v.cap3, fg));
        out.push(text(bx - 8, mid - capHeight(22) / 2, volts, 22, fg, 'end'));
        if (v.charging) {
            out.push(icon('bolt', bx - 16 - textWidth(volts, 22) - 5 * px, mid - 4 * px, px, fg));
        }
    }
    return out;
}

/* ---- Classic: the tip temperature large, the setpoint and the power under it, the power bar -------------------- */

function classicTop(v, fg, bg) {
    const { st } = v;
    const top = 84;
    const row = 222;
    const out = bandBasic(v, fg, bg);

    out.push(text(282, top, st.linked ? tipText(st) : '---', 150, tipFill(st), 'end'));
    out.push(icon('deg', 288, top, 4, CYAN), text(308, top, unitText(st), 44, CYAN));
    /* the user's setpoint (Boost Temp while the iron works to it) and the power */
    if (showsOff(st)) {
        out.push(offText(12, row, 50, 'start', CYAN));
    } else {
        out.push(...setpoint(12, row, 50, String(st.spShown), 'start', CYAN));
    }
    if (st.linked && st.ph !== 'off') {
        out.push(text(W - 12, row, fmtW(st.powerDw), 50, CYAN, 'end'));
    } else if (!st.linked) {
        out.push(text(W - 12, row + capHeight(50) - capHeight(20), 'searching', 20, CYAN, 'end'));
    }
    return out;
}

/* The power bar, 0..36 W, segmented, ticks every 10 W. */
function powerBar(dw, x0, x1, y0, y1) {
    const seg = 8;
    const gap = 3;
    const litTo = x0 + dw * (x1 - x0) / POWER_FULL_DW;
    const out = [];

    for (let x = x0; x + seg <= x1; x += seg + gap) {
        out.push(x + seg <= litTo ? rect(x, y0, seg, y1 - y0, { fill: CYAN }) : rect(x + seg / 2 - 1.5, y1 - 3, 3, 3, { fill: CYAN }));
    }
    for (let t = 100; t <= 300; t += 100) {
        const x = x0 + t * (x1 - x0) / POWER_FULL_DW;

        out.push(line(x, y1 + 6, x, y1 + 14, CYAN, 3));
    }
    return out;
}

function classic(v, fg, bg) {
    return [...classicTop(v, fg, bg), ...powerBar(v.st.linked ? v.st.powerDw : 0, 12, W - 12, 290, 312)];
}

/* ---- Budget: Classic with the budget bar: what the input can give, what the tip spends, what the supercap gets ---- */

/*
 * One bar on a square root scale to 36 W: solid, the tip fed by the input; hatched, the tip fed by the supercap; outline,
 * what goes into the supercap; a tall tick at what the active input can give, a dotted one at an input there but not
 * used. Without a link only the empty track.
 */
function budgetBar(v, x0, x1, y0, y1) {
    const { st, m } = v;

    if (!st.linked) {
        return [dots(x0, x1, y1 - 1.5, 11)];
    }
    const bx = (dw) => x0 + Math.sqrt(clamp(dw, 0, BUDGET_FULL_DW) / BUDGET_FULL_DW) * (x1 - x0);
    const { can } = activeW(m);
    const xa = bx(can !== 0 ? Math.min(m.pTip, can) : 0);
    const xb = bx(m.pTip);
    const out = [];

    if (xa > x0) {
        out.push(rect(x0, y0, xa - x0, y1 - y0, { fill: CYAN }));
    }
    if (xb > xa) {
        out.push(rect(xa, y0, xb - xa, y1 - y0, { fill: 'url(#dither)' }));
    }
    if (m.pCap > 0) {
        const xc = bx(m.pTip + m.pCap);

        out.push(el('polyline', {
            points: `${xb},${y0 + 1.25} ${xc - 1.25},${y0 + 1.25} ${xc - 1.25},${y1 - 1.25} ${xb},${y1 - 1.25}`,
            fill: 'none', stroke: CYAN, 'stroke-width': 2.5,
        }));
    }
    out.push(dots(Math.max(xb, x0) + 6, x1, y1 - 1.5, 11));
    if (can !== 0) {
        out.push(rect(bx(can) - 2.5, y0 - 6, 5, y1 - y0 + 9, { fill: CYAN }));
    }
    for (const [present, w] of [[m.usb === 'present' && m.usbWOk, m.usbW], [m.dock === 'present' && m.dockWOk, m.dockW]]) {
        if (present && w !== 0) {
            out.push(line(bx(w), y0 - 6, bx(w), y1 + 6, CYAN, 2.5, { 'stroke-dasharray': '3 3' }));
        }
    }
    return out;
}

function budget(v, fg, bg) {
    const out = [...classicTop(v, fg, bg), ...budgetBar(v, 12, W - 12, 286, 304)];

    if (v.st.linked) {
        const [left, right] = budgetWords(v.m);

        out.push(text(12, 318, left, 18, CYAN), text(W - 12, 318, right, 18, CYAN, 'end'));
    }
    return out;
}

/* ---- Power flow: the Prius energy monitor ------------------------------------------------------------------------- */
/*
 * The iron side-on with its power path inside, the dock under it, in the station's coordinates (FX, FY map them to the
 * panel): everything meets at the node; the USB-C wire comes from the port at the rear along the top through its
 * switch, the dock's from the pads through its switch below, and the only way to the tip is the heater switch on the
 * axis. The SC8815 and the supercap hang off the node towards the rear. Chevrons show where the energy goes; a solid
 * wire has voltage and no current, a dotted one has none.
 */

const FX = (x) => x * 2.8;
const FY = (y) => 90 + (y - 17) * 4.5;
const BODY_X0 = 7;
const BODY_Y0 = 17;
const BODY_Y1 = 48;
const AXIS_Y = 33;
const USB_Y = 23;
const NODE_X = 70;
const HEAT_SW_X = NODE_X + 4;
const DOCK_SW_Y = 37;
const CAP_X = 10;
const SC_X = 45;
const WIRE = 2.5;

/* A wire from x0,y0 to x1,y1 (panel coordinates): live solid, dead dotted, not known sparse dots. */
function wire(x0, y0, x1, y1, mode) {
    const dash = mode === 'dead' ? '2.8 2.8' : mode === 'none' ? '2.5 8.7' : null;

    return line(x0, y0, x1, y1, CYAN, WIRE, { 'stroke-dasharray': dash });
}

function chevron(points) {
    return el('polyline', { points, fill: 'none', stroke: CYAN, 'stroke-width': WIRE, 'stroke-linejoin': 'miter' });
}

/* A wire on row y from x0 to x1 (station units): chevrons in direction d moved by phase every step, or wire(). */
function laneH(x0, x1, y, mode, d, phase, step) {
    const yy = FY(y);

    if (mode !== 'flow') {
        return [wire(FX(x0), yy, FX(x1), yy, mode)];
    }
    const off = d > 0 ? phase % step : (step - (phase % step)) % step;
    const out = [];

    for (let x = x0 + 1 + off; x + 3 <= x1; x += step) {
        const a = FX(x);
        const b = FX(x + 2);

        out.push(chevron(d > 0 ? `${a},${yy - 7} ${b},${yy} ${a},${yy + 7}` : `${b},${yy - 7} ${a},${yy} ${b},${yy + 7}`));
    }
    return out;
}

/* A vertical wire; the chevrons point up (d -1) or down (d 1). */
function laneV(x, y0, y1, mode, d, phase, step) {
    const xx = FX(x);

    if (mode !== 'flow') {
        return [wire(xx, FY(y0), xx, FY(y1), mode)];
    }
    const off = d < 0 ? (step - (phase % step)) % step : phase % step;
    const out = [];

    for (let y = y0 + 1 + off; y + 3 <= y1; y += step) {
        const a = FY(y);
        const b = FY(y + 2);

        out.push(chevron(d < 0 ? `${xx - 7},${b} ${xx},${a} ${xx + 7},${b}` : `${xx - 7},${a} ${xx},${b} ${xx + 7},${a}`));
    }
    return out;
}

function terminal(x, y) {
    return el('circle', { cx: x, cy: y, r: 3.2, fill: 'none', stroke: CYAN, 'stroke-width': 2 });
}

/* A horizontal switch 11 units wide, terminals at x+1 and x+9 on row y; the open lever rises; -1: not known. */
function switchH(x, y, closed) {
    const yy = FY(y);
    const out = [terminal(FX(x + 1), yy), terminal(FX(x + 9), yy)];

    if (closed < 0) {
        out.push(rect(FX(x + 5) - 1.5, yy - 1.5, 3, 3, { fill: CYAN }));
    } else if (closed) {
        out.push(line(FX(x + 1) + 3.2, yy, FX(x + 9) - 3.2, yy, CYAN, WIRE));
    } else {
        out.push(line(FX(x + 2), yy - 3, FX(x + 8), yy - 14, CYAN, WIRE));
    }
    return out;
}

/* A vertical switch 11 units tall, terminals at y+1 and y+9 on column x; the open lever swings left. */
function switchV(x, y, closed) {
    const xx = FX(x);
    const out = [terminal(xx, FY(y + 1)), terminal(xx, FY(y + 9))];

    if (closed < 0) {
        out.push(rect(xx - 1.5, FY(y + 5) - 1.5, 3, 3, { fill: CYAN }));
    } else if (closed) {
        out.push(line(xx, FY(y + 1) + 3.2, xx, FY(y + 9) - 3.2, CYAN, WIRE));
    } else {
        out.push(line(xx - 3, FY(y + 2), xx - 14, FY(y + 8), CYAN, WIRE));
    }
    return out;
}

function ironBody(dotted) {
    const stroke = { stroke: CYAN, 'stroke-width': WIRE, fill: 'none', 'stroke-dasharray': dotted ? '2.5 5' : null };
    const tipY = FY(AXIS_Y);

    return [
        rect(FX(BODY_X0), FY(BODY_Y0), FX(95) - FX(BODY_X0), FY(BODY_Y1) - FY(BODY_Y0), { rx: 10, ...stroke }),
        el('polyline', {
            points: `${FX(95)},${FY(BODY_Y0)} ${FX(112)},${FY(AXIS_Y - 4)} ${FX(127)},${tipY} ${FX(112)},${FY(AXIS_Y + 4)} `
                + `${FX(95)},${FY(BODY_Y1)}`,
            ...stroke,
        }),
        line(FX(112), FY(AXIS_Y - 4), FX(112), FY(AXIS_Y + 4), CYAN, WIRE, { 'stroke-dasharray': stroke['stroke-dasharray'] }),
    ];
}

/* The metal tip in the cone: solid when hot (>= 200 C), dithered when warm (>= 50 C). */
function tipMetal(tipDc) {
    if (tipDc < 500) {
        return [];
    }
    return [el('polygon', {
        points: `${FX(112) + 3},${FY(AXIS_Y - 4) + 4} ${FX(127) - 5},${FY(AXIS_Y)} ${FX(112) + 3},${FY(AXIS_Y + 4) - 4}`,
        fill: tipDc >= 2000 ? CYAN : 'url(#dither)',
    })];
}

function flow(v, fg, bg) {
    const { st, m } = v;
    const linked = st.linked;
    const tipDc = linked ? st.tipDc : 0;
    const phase = v.anim;
    const out = [];
    /* ---- band: tip temperature, state, setpoint, link */
    const tip = linked ? tipText(st) : '---';
    const tw = textWidth(tip, 56);
    const ix = 8 + tw + 32;
    const ic = PHASE_ICON[st.ph];

    out.push(text(8, 6, tip, 56, fg), icon('deg', 12 + tw, 6, 4, fg));
    if (ic && st.ph !== 'nolink') {
        out.push(icon(ic, ix, 6, 2.5, fg));
    }
    out.push(text(ix, 38, st.ph === 'off' ? (tipDc >= 500 ? 'COOLING' : 'COLD') : phaseText(st), 18, fg));
    out.push(...btRune(W - 10 - 12.5, 18, 2.5, linked, fg, bg));
    if (showsOff(st)) {
        out.push(offText(W - 34, 12, 40, 'end', fg));
    } else {
        out.push(...setpoint(W - 34, 12, 40, String(st.spShown), 'end', fg));
    }
    /* ---- the iron and its power path */
    out.push(...ironBody(!linked));
    const docked = st.docked;
    const node = m.live < 0 ? 'none' : m.live ? 'live' : 'dead';
    const usbThere = m.usb === 'active' || m.usb === 'present';
    const usbFlow = m.swUsb > 0 && m.pIn > 0;
    const usbMode = usbFlow ? 'flow' : node;

    /* USB-C: the port at the rear (filled when a source is on CC) with what it can give over it, outside the iron */
    out.push(rect(FX(0) + 1.25, FY(USB_Y - 4), FX(5) - 2.5, FY(USB_Y + 4) - FY(USB_Y - 4), usbThere
        ? { fill: CYAN } : { fill: 'none', stroke: CYAN, 'stroke-width': WIRE }));
    if (m.usbWOk) {
        out.push(text(0, FY(BODY_Y0) - 22, fmtW(m.usbW), 16, CYAN));
    }
    out.push(...laneH(5, BODY_X0 + 2, USB_Y, usbThere ? 'live' : linked ? 'dead' : 'none', 1, 0, 5));
    out.push(...switchH(BODY_X0 + 2, USB_Y, m.swUsb));
    if (usbFlow) {
        /* the chevrons only along the top: a solid wire turns the corner and goes down to the node */
        out.push(...laneH(BODY_X0 + 13, NODE_X - 4, USB_Y, 'flow', 1, phase, 5));
        out.push(el('polyline', {
            points: `${FX(NODE_X - 3)},${FY(USB_Y)} ${FX(NODE_X)},${FY(USB_Y)} ${FX(NODE_X)},${FY(AXIS_Y - 1)}`,
            fill: 'none', stroke: CYAN, 'stroke-width': WIRE,
        }));
    } else {
        out.push(...laneH(BODY_X0 + 12, NODE_X, USB_Y, usbMode, 1, phase, 5));
        out.push(...laneV(NODE_X, USB_Y, AXIS_Y - 1, usbMode, 1, phase, 3));
    }
    /* the node, and the dock switch under it down to the contact pads */
    out.push(rect(FX(NODE_X) - 4.5, FY(AXIS_Y) - 4.5, 9, 9, { fill: CYAN }));
    out.push(...laneV(NODE_X, AXIS_Y + 1, DOCK_SW_Y + 1, node, -1, 0, 4));
    out.push(...switchV(NODE_X, DOCK_SW_Y, m.swDock));
    out.push(wire(FX(NODE_X), FY(DOCK_SW_Y + 9), FX(NODE_X), FY(BODY_Y1), node));
    /* the pads, down to the dock's contacts: only while docked, the connection */
    if (docked) {
        out.push(rect(FX(NODE_X - 2.5), FY(BODY_Y1) + 2, FX(5), FY(50.5) - FY(BODY_Y1), { fill: CYAN }));
        out.push(rect(FX(NODE_X - 12.5), FY(BODY_Y1) + 2, FX(5), FY(50.5) - FY(BODY_Y1), { fill: CYAN }));
    }
    /* the SC8815 and the supercap towards the rear: charging moves the energy left, the boost right */
    const d = m.sc === 'charge' ? -1 : m.sc === 'boost' ? 1 : 0;
    const capFlow = d !== 0 && (m.sc !== 'charge' || v.capFlowing);
    const axis = FY(AXIS_Y);

    out.push(...laneH(SC_X + 12, NODE_X - 1, AXIS_Y, capFlow ? 'flow' : node, d, phase, 4));
    out.push(rect(FX(SC_X), FY(AXIS_Y - 5), FX(12), FY(AXIS_Y + 5) - FY(AXIS_Y - 5), {
        fill: 'none', stroke: CYAN, 'stroke-width': WIRE,
        'stroke-dasharray': m.sc === 'stop' || m.sc === 'unknown' ? '2.5 4' : null,
    }));
    out.push(text(FX(SC_X + 6), axis - capHeight(18) / 2, 'SC', 18, CYAN, 'middle'));
    out.push(...laneH(CAP_X + 23, SC_X, AXIS_Y, capFlow ? 'flow' : linked ? 'live' : 'none', d, phase, 4));
    out.push(rect(FX(CAP_X), FY(AXIS_Y - 5), FX(22), FY(AXIS_Y + 5) - FY(AXIS_Y - 5), {
        fill: 'none', stroke: CYAN, 'stroke-width': WIRE,
    }));
    out.push(rect(FX(CAP_X + 22), FY(AXIS_Y - 2), FX(1.2), FY(AXIS_Y + 2) - FY(AXIS_Y - 2), { fill: CYAN }));
    if (linked) {
        for (let i = 0; i < 5; i++) {
            const x0 = FX(CAP_X + 2 + i * 4);
            const cell = [x0, FY(AXIS_Y - 3), FX(3), FY(AXIS_Y + 3) - FY(AXIS_Y - 3)];

            if (i < v.cap5) {
                out.push(rect(...cell, { fill: CYAN }));
            } else if (i === v.cap5 && m.sc === 'charge' && st.scOk) {
                out.push(rect(...cell, { fill: 'url(#dither)' }));
            }
        }
    }
    out.push(text(FX(CAP_X + 11), FY(AXIS_Y + 7), SC_WORD[m.sc], 18, CYAN, 'middle'));
    if (linked && m.pCap !== 0) {
        out.push(text(FX(SC_X + 6), FY(AXIS_Y + 7), `${m.pCap > 0 ? '+' : ''}${fmtW(m.pCap)}`, 18, CYAN, 'middle'));
    }
    /* the heater: the only way to the tip, from the node along the axis through its switch and the cone */
    out.push(...laneH(NODE_X + 1, HEAT_SW_X + 1, AXIS_Y, node, 1, 0, 5));
    out.push(...switchH(HEAT_SW_X, AXIS_Y, m.swHeat));
    out.push(...laneH(HEAT_SW_X + 9, 112, AXIS_Y, m.swHeat > 0 ? 'flow' : linked ? 'dead' : 'none', 1, phase, 5));
    out.push(...tipMetal(tipDc));
    /* ---- the dock, its contacts while the iron is in it, and what it can give either way */
    out.push(rect(FX(14), FY(BODY_Y1 + 4), FX(NODE_X + 4) - FX(14), FY(63) - FY(BODY_Y1 + 4), {
        fill: 'none', stroke: CYAN, 'stroke-width': WIRE,
    }));
    if (docked) {
        out.push(rect(FX(NODE_X - 1.5), FY(BODY_Y1 + 3) - 2, FX(3), 4, { fill: CYAN }));
        out.push(rect(FX(NODE_X - 11.5), FY(BODY_Y1 + 3) - 2, FX(3), 4, { fill: CYAN }));
    }
    const dockFlow = m.swDock > 0 && m.pIn > 0;

    out.push(...laneV(NODE_X, BODY_Y1 + 4, 63, docked && dockFlow ? 'flow'
        : docked && (m.dock === 'active' || m.dock === 'present') ? 'live' : linked ? 'dead' : 'none', -1, phase, 4));
    out.push(text(FX(17), FY(57.5) - capHeight(20) / 2, 'DOCK', 20, CYAN));
    out.push(text(FX(NODE_X - 4), FY(57.5) - capHeight(20) / 2, fmtW(dockW(m)), 20, CYAN, 'end'));
    /* ---- tip watts and time, bottom right */
    if (linked) {
        out.push(text(W - 6, FY(52), `TIP ${fmtW(m.pTip)}`, 22, CYAN, 'end'));
        if (m.tLeftOk) {
            out.push(text(W - 6, FY(58.5), `LEFT ${fmtTime(m.tLeft)}`, 22, CYAN, 'end'));
        } else if (m.tFullOk) {
            out.push(text(W - 6, FY(58.5), `FULL ${fmtTime(m.tFull)}`, 22, CYAN, 'end'));
        }
    } else {
        out.push(text(W - 6, FY(52), 'searching', 22, CYAN, 'end'));
    }
    return out;
}

/* ---- Dial: a half ring 0..450 C lit up to the tip temperature, the setpoint marker, the number inside ------------ */

const DIAL_CX = W / 2;
const DIAL_CY = 254;
const DIAL_RO = 166;
const DIAL_RI = 138;
const DIAL_MAX_C = 450;
const DIAL_GAP_C = 2;                   /* each side of the radial gap every 50 C */

function dialPoint(c, r) {
    const a = Math.PI * (1 - clamp(c / DIAL_MAX_C, 0, 1));

    return `${DIAL_CX + r * Math.cos(a)} ${DIAL_CY - r * Math.sin(a)}`;
}

/* The ring: lit from 0 up to tip_dc, a dotted outer edge for the rest, a radial gap every 50 C. */
function ring(tipDc, linked) {
    const tip = linked ? tipDc / 10 : 0;
    const out = [];

    for (let s = 0; s < DIAL_MAX_C; s += 50) {
        const t0 = s + DIAL_GAP_C;
        const t1 = s + 50 - DIAL_GAP_C;
        const lit = clamp(tip, t0, t1);

        if (lit > t0) {
            out.push(el('path', {
                d: `M${dialPoint(t0, DIAL_RO)}A${DIAL_RO} ${DIAL_RO} 0 0 1 ${dialPoint(lit, DIAL_RO)}`
                    + `L${dialPoint(lit, DIAL_RI)}A${DIAL_RI} ${DIAL_RI} 0 0 0 ${dialPoint(t0, DIAL_RI)}Z`,
                fill: CYAN,
            }));
        }
        if (lit < t1) {
            const r = DIAL_RO - 1.5;

            out.push(el('path', {
                d: `M${dialPoint(lit, r)}A${r} ${r} 0 0 1 ${dialPoint(t1, r)}`,
                fill: 'none', stroke: CYAN, 'stroke-width': 3, 'stroke-dasharray': '3 5',
            }));
        }
    }
    return out;
}

/* The setpoint marker at sp deg C: a triangle just inside the ring, pointing at it. */
function wedge(sp) {
    const half = 0.09 * DIAL_MAX_C / Math.PI;       /* 0.09 rad either side, in deg C of the dial */

    return el('polygon', {
        points: `${dialPoint(sp, DIAL_RI - 4)} ${dialPoint(sp - half, DIAL_RI - 24)} ${dialPoint(sp + half, DIAL_RI - 24)}`,
        fill: CYAN,
    });
}

function dial(v, fg, bg) {
    const { st } = v;
    const out = bandBasic(v, fg, bg);
    const ringNodes = ring(st.tipDc, st.linked);

    out.push(st.ph === 'off' ? el('g', { mask: 'url(#dither-mask)' }, ringNodes) : el('g', {}, ringNodes));
    /* the setpoint in force */
    const sp = st.linked && st.ph !== 'off' ? st.spForce : st.ph !== 'off' ? st.spUser : 0;

    if (sp !== 0) {
        out.push(wedge(sp));
    }
    /* the number stands clear of the ring and the wedge */
    out.push(text(DIAL_CX, DIAL_CY - 14 - capHeight(96), st.linked ? tipText(st) : '---', 96, tipFill(st), 'middle', true));
    /* under the ring: the power left, the user's setpoint right (Boost Temp while the iron boosts) */
    if (st.linked && st.ph !== 'off') {
        out.push(text(12, 290, fmtWhole(st.powerDw), 40, CYAN));
    }
    if (showsOff(st)) {
        out.push(offText(W - 12, 290, 40, 'end', CYAN));
    } else {
        out.push(text(W - 12, 268, 'SET', 16, CYAN, 'end'), text(W - 12, 290, String(st.spShown), 40, CYAN, 'end'));
    }
    return out;
}

/* ---- Graph, Sources: graphs --------------------------------------------------------------------------------------- */

const PLOT_X0 = 4;
const PLOT_X1 = W - 4;
const PLOT_Y1 = H - 12;
const PLOT_MAX_DC = 4500;

/* The y of t_dc on a graph from lo at y1 up to hi at y0, clamped to it. */
function graphY(t, y0, y1, lo, hi) {
    return y1 - (clamp(t, lo, hi) - lo) * (y1 - y0) / (hi - lo);
}

/*
 * The temperature line, the setpoint in force dashed, if comb the power comb (16/44 of the height at 36 W) over the last
 * n readings, the newest at x1, 0..450 C; a dotted grid every 100 C with its labels and a time tick every 10 readings.
 */
function plot(v, x0, x1, y0, y1, n, comb) {
    const hist = v.history(n);
    const step = (x1 - x0) / (n - 1);
    const x = (i) => x1 - (hist.length - 1 - i) * step;
    const gy = (t) => graphY(t, y0, y1, 0, PLOT_MAX_DC);
    const out = [];

    for (let g = 100; g <= 400; g += 100) {
        const y = gy(g * 10);

        out.push(dots(x0, x1, y, 8, CYAN, 2.5));
        if (y - 22 >= y0) {
            out.push(text(x0, y - 6 - capHeight(16), String(g), 16, CYAN));
        }
    }
    for (let k = 0; k < n; k += 10) {
        out.push(rect(x1 - k * step - 1.5, y1 + 4, 3, 3, { fill: CYAN }));
    }
    if (comb) {
        const rows = (y1 - y0) * 16 / 44;

        hist.forEach((s, i) => {
            const h = Math.min(s.powerDw, POWER_FULL_DW) * rows / POWER_FULL_DW;

            if (h > 0) {
                out.push(rect(x(i) - 1.5, y1 - h, 3, h, { fill: CYAN }));
            }
        });
    }
    hist.forEach((s, i) => {
        if (s.spC !== 0) {
            out.push(line(x(i), gy(s.spC * 10), Math.min(x(i) + step, x1), gy(s.spC * 10), CYAN, 2.5,
                { 'stroke-dasharray': '3 3' }));
        }
    });
    if (hist.length > 1) {
        out.push(el('polyline', {
            points: hist.map((s, i) => `${x(i)},${gy(s.tipDc) - 1}`).join(' '),
            fill: 'none', stroke: CYAN, 'stroke-width': 4, 'stroke-linejoin': 'round',
        }));
    }
    return out;
}

/* Without a link: the grid and "waiting for data" over it. */
function plotWaiting(y0) {
    const out = [];

    for (let g = 100; g <= 400; g += 100) {
        out.push(dots(PLOT_X0, PLOT_X1, graphY(g * 10, y0, PLOT_Y1, 0, PLOT_MAX_DC), 8, CYAN, 2.5));
    }
    const mid = (y0 + PLOT_Y1) / 2;

    out.push(rect(30, mid - 26, W - 60, 52, { fill: DARK }));
    out.push(text(W / 2, mid - capHeight(22) / 2, 'waiting for data', 22, CYAN, 'middle'));
    return out;
}

/*
 * The band of Graph and Sources with its top at top in font size: the tip, the setpoint, the power (Sources: always);
 * without a link the user's setpoint.
 */
function graphBand(v, top, size, fg, bg, sources) {
    const { st } = v;
    const mid = top + capHeight(size) / 2;
    const px = size / 12;
    const ic = PHASE_ICON[st.ph];
    const out = [];
    let x = 8;

    if (!st.linked) {
        out.push(...btRune(x, mid - 4.5 * px, px, false, fg, bg));
        out.push(text(x + 5 * px + 12, mid - capHeight(size * 0.67) / 2, 'NO LINK', size * 0.67, fg));
        out.push(...setpoint(W - 8, top, size, String(st.spShown), 'end', fg));
        return out;
    }
    if (ic) {
        const s = iconSize(ic, px);

        out.push(icon(ic, x, mid - s.h / 2, px, fg));
        x += s.w + 6;
    }
    const tip = tipText(st);

    out.push(text(x, top, tip, size, fg));
    x += textWidth(tip, size) + 2;
    out.push(icon('deg', x, top, size / 12, fg));
    x += size / 3 + 8;
    if (showsOff(st)) {
        out.push(offText(x, top, size, 'start', fg));
    } else {
        out.push(...setpoint(x, top, size, String(st.spShown), 'start', fg));
    }
    if (sources || st.ph !== 'off') {
        out.push(text(W - 8, top, fmtW(st.powerDw), size, fg, 'end'));
    }
    return out;
}

/* Graph: numbers in the band, the temperature line and the power comb over the last 64 readings */
function graph(v, fg, bg) {
    const out = graphBand(v, 14, 36, fg, bg, false);
    const y0 = BAND + 12;

    return [...out, ...(v.st.linked ? plot(v, PLOT_X0, PLOT_X1, y0, PLOT_Y1, 64, true) : plotWaiting(y0))];
}

/* Sources: Graph with the budget in the band and the power comb split by source */
function sources(v, fg, bg) {
    const out = graphBand(v, 7, 26, fg, bg, true);
    const y0 = BAND + 12;

    if (!v.st.linked) {
        return [...out, ...plotWaiting(y0)];
    }
    const [left, right] = budgetWords(v.m);

    out.push(text(8, 40, left, 16, fg), text(W - 8, 40, right, 16, fg, 'end'));
    /* the power comb on a square-root scale, 20/44 of the height for 36 W: solid when the input fed the tip, every
     * other row when the supercap did */
    const rows = (PLOT_Y1 - y0) * 20 / 44;
    const hist = v.history(64);
    const step = (PLOT_X1 - PLOT_X0) / 63;
    const combH = (dw) => Math.sqrt(clamp(dw, 0, BUDGET_FULL_DW) / BUDGET_FULL_DW) * rows;

    hist.forEach((s, i) => {
        const h = combH(s.powerDw);

        if (h > 0) {
            out.push(rect(PLOT_X1 - (hist.length - 1 - i) * step - 1.5, PLOT_Y1 - h, 3, h,
                { fill: s.srcCap ? 'url(#rows)' : CYAN }));
        }
    });
    /* what the active input can give, as a dashed level over the comb */
    const { active, can } = activeW(v.m);

    if (active && (v.m.usb === 'active' ? v.m.usbWOk : v.m.dockWOk)) {
        const y = PLOT_Y1 - combH(can);

        out.push(line(PLOT_X0, y, PLOT_X1, y, CYAN, 2.5, { 'stroke-dasharray': '9 6' }));
    }
    return [...out, ...plot(v, PLOT_X0, PLOT_X1, y0, PLOT_Y1, 64, false)];
}

/* ---- Trend: the number and a strip ------------------------------------------------------------------------------ */

/*
 * Two lanes, a reading a column over the last 128: the temperature auto-scaled to the window (at least 60 C tall, so
 * holding stays flat) with the setpoint dashed, and the power as a comb below, py0..py1; the newest reading at x1.
 */
function strip(v, x0, x1, y0, y1, py0, py1) {
    const hist = v.history(128);
    const n = hist.length;
    const out = [];

    if (n === 0) {
        return out;
    }
    const step = (x1 - x0) / 127;
    const x = (i) => x1 - (n - 1 - i) * step;
    let lo = hist[0].tipDc;
    let hi = lo;
    let spLo = 0;
    let spHi = 0;
    let spAny = false;

    hist.forEach((s, i) => {
        const sp = s.spC * 10;

        lo = Math.min(lo, s.tipDc);
        hi = Math.max(hi, s.tipDc);
        if (i === 0 || sp > spHi) {
            spHi = sp;
        }
        if (sp !== 0 && (!spAny || sp < spLo)) {
            spLo = sp;
            spAny = true;
        }
    });
    if (!spAny) {
        spLo = hist[n - 1].tipDc;
    }
    lo = Math.min(spLo, lo) - 50;
    hi = Math.max(spHi, hi) + 50;
    if (hi - lo < 600) {
        const mid = Math.trunc((hi + lo) / 2);

        lo = mid - 300;
        hi = mid + 300;
    }
    const gy = (t) => graphY(t, y0, y1, lo, hi);

    hist.forEach((s, i) => {
        if (s.spC !== 0) {
            out.push(line(x(i), gy(s.spC * 10), x(i) + step, gy(s.spC * 10), CYAN, 2.5, { 'stroke-dasharray': '3 3' }));
        }
    });
    if (n > 1) {
        out.push(el('polyline', {
            points: hist.map((s, i) => `${x(i)},${gy(s.tipDc) - 1}`).join(' '),
            fill: 'none', stroke: CYAN, 'stroke-width': 4, 'stroke-linejoin': 'round',
        }));
    }
    hist.forEach((s, i) => {
        const h = Math.min(s.powerDw, POWER_FULL_DW) * (py1 - py0) / POWER_FULL_DW;

        if (h > 0) {
            out.push(rect(x(i) - step / 2, py1 - h, Math.max(step - 0.6, 1.5), h, { fill: CYAN }));
        }
    });
    for (let k = 0; k < 128; k += 30) {
        out.push(rect(x1 - k * step - 1.5, py1 + 3, 3, 3, { fill: CYAN }));
    }
    return out;
}

function trend(v, fg, bg) {
    const { st } = v;
    const top = 82;
    const out = bandBasic(v, fg, bg);

    out.push(text(184, top, st.linked ? tipText(st) : '---', 96, tipFill(st), 'end'));
    out.push(icon('deg', 189, top, 4, CYAN), text(208, top, unitText(st), 34, CYAN));
    if (showsOff(st)) {
        out.push(offText(W - 12, top, 44, 'end', CYAN));
    } else {
        out.push(...setpoint(W - 12, top, 44, String(st.spShown), 'end', CYAN));
    }
    if (st.linked && st.ph !== 'off') {
        out.push(text(W - 12, top + 46, fmtW(st.powerDw), 40, CYAN, 'end'));
    }
    out.push(dots(0, W, 180, 6));
    if (st.linked) {
        out.push(...strip(v, 4, W - 4, 196, 282, 292, 326));
    }
    return out;
}

/* ---- Charge: the supercapacitor's level as one big battery, the tip temperature large inside it ------------------ */

const CHG_X0 = 8;                       /* the battery's body, its outline's middle */
const CHG_X1 = W - 26;
const CHG_Y0 = BAND + 18;
const CHG_Y1 = H - 10;
const CHG_LINE = 6;                     /* the outline */
const CHG_IN = CHG_LINE + 6;            /* the inside the level lights, this far inside the outline's middle */
const CHG_CELLS = 5;
const CHG_SIZE = 120;                   /* the digits */

/*
 * The battery fills the panel under the band, lit in fifths by the level Power flow's supercap shows (cap5); the tip's
 * digits stand in it, dark where it is lit. The band has the common phase word (OFF with the heat off, where Power flow
 * says COLD or COOLING) and, as the band of Power flow, the charging bolt and the user's setpoint (OFF in its place with
 * the heat off); no voltage and no small battery: the big one shows the level.
 */
function charge(v, fg, bg) {
    const { st } = v;
    const mid = BAND / 2;
    const out = bandEnds(v, fg, bg);
    const spRight = BT_X - 14;

    if (v.charging) {
        out.push(icon('bolt', spRight - 140, mid - 4 * BAND_PX, BAND_PX, fg));
    }
    if (showsOff(st)) {
        out.push(offText(spRight, mid - capHeight(40) / 2, 40, 'end', fg));
    } else {
        out.push(...setpoint(spRight, mid - capHeight(40) / 2, 40, String(st.spShown), 'end', fg));
    }
    /* the body, dotted while the level is not known, and the terminal on the right */
    const known = st.linked && st.scOk;
    const cy = (CHG_Y0 + CHG_Y1) / 2;

    out.push(rect(CHG_X0, CHG_Y0, CHG_X1 - CHG_X0, CHG_Y1 - CHG_Y0, {
        rx: 8, fill: 'none', stroke: CYAN, 'stroke-width': CHG_LINE, 'stroke-dasharray': known ? null : '6 6',
    }));
    out.push(rect(CHG_X1 + CHG_LINE / 2 + 2, cy - 36, 12, 72, { fill: known ? CYAN : 'url(#dither)' }));
    /* the tip and its unit centred on the inside; the level lit under them, the digits dark on it */
    const ix0 = CHG_X0 + CHG_IN;
    const ix1 = CHG_X1 - CHG_IN;
    const iy0 = CHG_Y0 + CHG_IN;
    const iy1 = CHG_Y1 - CHG_IN;
    const tip = st.linked ? tipText(st) : '---';
    const tw = textWidth(tip, CHG_SIZE);
    const x = (ix0 + ix1 - (tw + 30 + textWidth(unitText(st), 44))) / 2;
    const top = cy - capHeight(CHG_SIZE) / 2;
    const unit = (fill) => [icon('deg', x + tw + 6, top, 4, fill), text(x + tw + 26, top, unitText(st), 44, fill)];
    const lit = (st.linked ? v.cap5 : 0) * (ix1 - ix0) / CHG_CELLS;

    out.push(text(x, top, tip, CHG_SIZE, tipFill(st)), ...unit(CYAN));
    if (lit > 0) {
        /* the dark copy where it is lit; the digits dimmed as the lit ones are */
        const dark = text(x, top, tip, CHG_SIZE, DARK);

        out.push(
            el('clipPath', { id: 'charge-lit' }, [rect(ix0, iy0, lit, iy1 - iy0)]),
            rect(ix0, iy0, lit, iy1 - iy0, { fill: CYAN }),
            el('g', { 'clip-path': 'url(#charge-lit)' }, [
                offOrNolink(st) ? el('g', { mask: 'url(#dither-mask)' }, [dark]) : dark, ...unit(DARK),
            ]),
        );
    }
    return out;
}

/* ---- the panel ---------------------------------------------------------------------------------------------------- */

const SCREENS = {
    [SCREEN.CLASSIC]: classic,
    [SCREEN.BUDGET]: budget,
    [SCREEN.FLOW]: flow,
    [SCREEN.DIAL]: dial,
    [SCREEN.GRAPH]: graph,
    [SCREEN.SOURCES]: sources,
    [SCREEN.TREND]: trend,
    [SCREEN.CHARGE]: charge,
};

/* Draws the home screen into svg from the view v (station.js view()). */
export function drawHome(svg, v, screen) {
    /* READY: the band glows solid yellow with dark letters for as long as the tip is at the setpoint */
    const ready = v.st.ph === 'ready';
    const fg = ready ? DARK : YELLOW;
    const bg = ready ? YELLOW : DARK;

    svg.replaceChildren(
        defs(),
        rect(0, 0, W, H, { fill: DARK }),
        rect(0, 0, W, BAND, { fill: bg }),
        ...SCREENS[screen](v, fg, bg),
    );
}
