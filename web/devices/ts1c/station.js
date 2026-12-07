/*
 * The station's logic without its drawing, ported from fw/app/home_station.c (the history of the readings, the averages
 * of the supercapacitor's voltage and current, its level with hysteresis, the phases, the power path model, LEFT and FULL,
 * the texts the screens show) and fw/app/ui_station.c (the heat on and off, the boost, the setpoint stepped by Temp Step
 * and written to the iron at every step while it heats, the settings sent at every change, OFF showing the setpoint for
 * 2 s after a step; the link sends the newest value waiting). Time is passed in, in ms; no DOM, no navigator.
 *
 * What the app does not have, against the station: a dock sensor (docked is the iron's own rule, its dock contacts at
 * DOCK_MIN_MV or more, read from the telemetry), a USB PD contract of its own (the dock gives what the iron takes from it
 * without the station's word, DOCK_MA at the contacts' voltage), and No-PD Heat: with a phone the iron heats from any
 * 5 V (the owner's decision, docs/SPEC.md).
 *
 * Everything is integer, as on the station: temperatures in 0.1 deg C, voltages in mV, currents in mA, power in 0.1 W.
 */

import { TEL, PDW, SW, CHARGE, SRC, DOCK_MIN_MV, DOCK_MA, pdUsbLimitMa } from './protocol.js';

/* The home screens, in the order of the Screen item. */
export const SCREEN_NAMES = Object.freeze(['Classic', 'Budget', 'Power flow', 'Dial', 'Graph', 'Sources', 'Trend', 'Charge']);
export const SCREEN = Object.freeze({ CLASSIC: 0, BUDGET: 1, FLOW: 2, DIAL: 3, GRAPH: 4, SOURCES: 5, TREND: 6, CHARGE: 7 });

export const POWER_FULL_DW = 360;       /* 36 W: 12.2 V^2 / 4.19 Ohm at 100 % duty */
export const BUDGET_FULL_DW = 360;      /* the right end of the budget bar, a square root scale */
const HIST_LEN = 128;                   /* readings kept: Trend shows 128 of them, Graph and Sources 64 */

const VBAT_EMPTY_MV = 2600;             /* reg stops here */
const VBAT_FULL_MV = 4100;              /* VBAT_SET VCELL */
const READY_BELOW_DC = 50;              /* the tip at most 5 C under the setpoint counts as at it (READY) */
const CAP_AVG_K = 4;                    /* the shown supercap voltage and current: each history reading moves them by 1/4 */
const CAP_HYST_MV = 50;                 /* a battery cell goes on or off only this far past its boundary */
const CAP_FLOW_ON_DW = 2;               /* Power flow: the charge shows flowing from 0.2 W, and stops at 0 */
/*
 * Seconds of an energy of the supercapacitor (750 F) between two voltages, as mV^2 (V1^2 - V0^2), at a power in 0.1 W:
 * s = 3 x mV^2 / (800 x dW); through the converter (90 %), 27 x mV^2 / (8000 x dW).
 */
const CAP_S_NUM = 3;
const CAP_S_DEN = 800;
const CAP_ETA_S_NUM = 27;
const CAP_ETA_S_DEN = 8000;
/* What the dock gives without the iron's contacts to go by: the iron's 1 A of a 5 V dock (dock_can_dw() without PD). */
const DOCK_CAN_DW = dwOf(5000, DOCK_MA);

const SHOW_MS = 2000;                   /* the setpoint shows this long where OFF stands */
const SAMPLE_MS = 1000;                 /* the history takes one reading a second, however often the telemetry comes */
const ANIM_MS = 250;                    /* the redraw tick of an animated page */

/* The phases of the iron as the screens show them, and their words. */
const PHASE_WORD = Object.freeze({
    nolink: 'NO LINK', off: 'OFF', dock: 'DOCK', idle: 'IDLE', heat: 'HEATING', cool: 'COOLING', ready: 'READY',
});

/* What the supercapacitor's converter does, the word under it on Power flow. */
export const SC_WORD = Object.freeze({ unknown: '', charge: 'CHG', full: 'FULL', boost: 'HEAT', stop: 'OFF', fault: 'ERR' });

/* ---- numbers --------------------------------------------------------------------------------------------------- */

function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* a / b rounded to the nearest, a half away from zero; b > 0; integer division as C's. */
function divRound(a, b) {
    const h = Math.trunc(b / 2);

    return a >= 0 ? Math.trunc((a + h) / b) : -Math.trunc((-a + h) / b);
}

/* mV x mA in 0.1 W. */
function dwOf(mv, ma) {
    return divRound(mv * ma, 100000);
}

/* Tenths t as "x.y". */
function fmtTenths(t) {
    const a = Math.abs(t);

    return `${t < 0 ? '-' : ''}${Math.trunc(a / 10)}.${a % 10}`;
}

/* Watts from 0.1 W: one decimal below 10 W, whole watts from there. */
export function fmtW(dw) {
    const a = Math.abs(dw);

    return `${dw < 0 ? '-' : ''}${a < 100 ? fmtTenths(a) : Math.trunc((a + 5) / 10)}W`;
}

/* Whole watts from 0.1 W, as Dial shows them. */
export function fmtWhole(dw) {
    return `${divRound(dw, 10)}W`;
}

/* The supercapacitor's voltage as the band shows it: "---" while the SC8815's words are stale. */
export function capVoltsText(st) {
    return st.scOk ? `${fmtTenths(divRound(st.vbatMv, 100))}V` : '---';
}

/* A time: m:ss below 10 min, whole minutes from there; a negative one as 0:00. */
export function fmtTime(secs) {
    const s = Math.max(secs, 0);

    if (s < 600) {
        return `${Math.trunc(s / 60)}:${Math.trunc((s % 60) / 10)}${s % 10}`;
    }
    return `${divRound(s, 60)}m`;
}

/* A temperature of deg C c in the shown unit. */
function shownC(st, c) {
    return st.fahrenheit ? Math.trunc((c * 9 + 2) / 5) + 32 : c;
}

/* The tip temperature in the shown unit, whole degrees. */
export function tipText(st) {
    return String(st.fahrenheit ? divRound(st.tipDc * 9 + 1600, 50) : divRound(st.tipDc, 10));
}

export function unitText(st) {
    return st.fahrenheit ? 'F' : 'C';
}

/* The state word: DOCK and IDLE with the setpoint they hold. */
export function phaseText(st) {
    const word = PHASE_WORD[st.ph];

    return st.ph === 'dock' || st.ph === 'idle' ? `${word} ${shownC(st, st.spForce)}` : word;
}

/* OFF stands where the setpoint would: the heat is off and Work Temp is not being turned. */
export function showsOff(st) {
    return st.ph === 'off' && !st.showWork;
}

/* The tip temperature is dimmed: the heat is off or there is no link. */
export function offOrNolink(st) {
    return st.ph === 'off' || st.ph === 'nolink';
}

/* What the active input can give (0 if none or not known), and whether there is an active one. */
export function activeW(m) {
    if (m.usb === 'active') {
        return { active: true, can: m.usbWOk ? m.usbW : 0 };
    }
    if (m.dock === 'active') {
        return { active: true, can: m.dockWOk ? m.dockW : 0 };
    }
    return { active: false, can: 0 };
}

/* Left: where the tip's energy comes from and what that input can give; right: the supercap. Linked only. */
export function budgetWords(m) {
    let left;
    let right = '';

    if (m.usb === 'active') {
        left = `USB ${m.usbWOk ? fmtW(m.usbW) : ''}`;
    } else if (m.dock === 'active') {
        left = `DOCK ${m.dockWOk ? fmtW(m.dockW) : ''}`;
    } else if (m.sc === 'boost') {
        left = 'CAP ONLY';
    } else {
        left = 'NO INPUT';
    }
    if (m.sc === 'full') {
        right = 'CAP FULL';
    } else if (m.pCap > 0) {
        right = `CAP +${fmtW(m.pCap)}`;
    } else if (m.pCap < 0) {
        right = `${fmtW(m.pCap)} ${m.tLeftOk ? fmtTime(m.tLeft) : ''}`;
    }
    return [left, right];
}

/* What the dock can give, in 0.1 W: by its contacts while the iron reads them, else a 5 V dock's. */
export function dockW(m) {
    return m.dockWOk ? m.dockW : DOCK_CAN_DW;
}

/* ---- the station ----------------------------------------------------------------------------------------------- */

/* link: createLink()'s object; settings: createSettings()'s. */
export function createStation(link, settings) {
    const ls = link.state;

    /* The history: { tipDc, powerDw, spC (REG_SP_C), srcCap (reg fed the tip from the supercapacitor), capWarm }. */
    const hist = new Array(HIST_LEN);
    let histNext = 0;
    let histCount = 0;
    let capWarm = false;                /* the current run on the supercapacitor is past its heat-up */
    /* The supercapacitor's voltage and current the screens show, x CAP_AVG_K: exponential averages of the history's readings. */
    let vbatAvg = 0;
    let ibatAvg = 0;
    let ibatCharge = false;             /* ibatAvg holds the readings of a charge that goes on */
    const capShown = [-1, -1, -1, -1, -1, -1];  /* the battery level shown, per number of cells; -1 none */
    let capFlowing = false;             /* Power flow shows the charge of the supercapacitor flowing */

    let shownSeq = 0;
    let sampledSeq = 0;                 /* link seq of the last reading looked at for the history */
    let sampleAt = 0;                   /* the next reading from this time on goes into the history */
    let showTarget = false;             /* heat off: the home screen shows Work Temp until showUntil */
    let showUntil = 0;
    let anim = 0;                       /* the chevrons' phase */
    let animAt = 0;
    let redraw = true;

    /* One step of an average: v moves acc by 1/CAP_AVG_K of the way; the first reading is taken whole. */
    function avgStep(acc, v, first) {
        return first ? v * CAP_AVG_K : acc + v - Math.trunc(acc / CAP_AVG_K);
    }

    /* One reading into the history (home_station_sample()). */
    function sample() {
        const tel = ls.tel;
        const tip = tel[TEL.TIP_DC];
        const chargeOn = tel[TEL.CHARGE_STATE] === CHARGE.ON;

        vbatAvg = avgStep(vbatAvg, tel[TEL.VBAT_MV], histCount === 0);
        ibatAvg = chargeOn ? avgStep(ibatAvg, tel[TEL.IBAT_MA], !ibatCharge) : 0;
        ibatCharge = chargeOn;
        /* REG_SRC reads 0 (cap) with the heat off too; REG_SP_C is non-zero exactly while reg runs */
        const cap = tel[TEL.REG_SP_C] !== 0
            && (tel[TEL.REG_SRC] === SRC.CAP || tel[TEL.REG_SRC] === SRC.TO_CAP);

        capWarm = cap && (capWarm || tip >= tel[TEL.REG_SP_C] * 10 - READY_BELOW_DC);
        hist[histNext] = {
            tipDc: clamp(tip, -32768, 32767),
            powerDw: tel[TEL.POWER_DW] & 0xFFFF,
            spC: tel[TEL.REG_SP_C] & 0xFFFF,
            srcCap: cap,
            capWarm,
        };
        histNext = (histNext + 1) % HIST_LEN;
        if (histCount < HIST_LEN) {
            histCount++;
        }
    }

    /* The link is gone: the history and the averages are emptied (home_station_clear()). */
    function clear() {
        histCount = 0;
        capWarm = false;
        capShown.fill(-1);
        ibatCharge = false;
        capFlowing = false;
    }

    /* The last n readings there are, the oldest first. */
    function history(n) {
        const k = Math.min(n, histCount);
        const out = [];

        for (let i = 0; i < k; i++) {
            out.push(hist[(histNext + HIST_LEN - k + i) % HIST_LEN]);
        }
        return out;
    }

    /* The iron sits in the dock: its contacts read the dock's power (the iron's own rule without the station's word). */
    function docked() {
        return ls.linked && ls.tel[TEL.DOCK_MV] >= DOCK_MIN_MV;
    }

    /* The iron heats, or will once the write on its way lands. */
    function heatOn() {
        return ls.linked && (ls.writeBusy ? ls.writeC !== 0 : ls.tel[TEL.SETPOINT_C] !== 0);
    }

    /* The iron works to Boost Temp now (its button held out of the dock): the screens show it where Work Temp stands. */
    function ironBoosting() {
        const sp = ls.tel[TEL.REG_SP_C];

        return heatOn() && !docked() && sp !== 0 && sp === settings.values.boostC && sp !== ls.tel[TEL.SETPOINT_C];
    }

    /* A setting changed: it is saved, and sent to the iron at once if the iron's side of it (iron) did. */
    function settingsTouched(iron) {
        settings.save();
        if (iron) {
            link.sendSettings();
        }
        redraw = true;
    }

    /* Work Temp changed: if the iron heats, it gets it at once. It is none of the iron's settings, which are not sent. */
    function workChanged() {
        if (heatOn()) {
            link.setTemperature(settings.values.workC);
        }
        settingsTouched(false);
    }

    /* Writes c (0 = off) to the iron at once, dropping the setpoint on show. */
    function heatWrite(c) {
        showTarget = false;
        link.setTemperature(c);
        redraw = true;
    }

    /* The phase (home_station.c phase()). */
    function phase(st) {
        if (!st.linked) {
            return 'nolink';
        }
        if (st.spUser === 0) {
            return 'off';
        }
        if (st.docked && st.spForce < st.spUser) {
            return 'dock';
        }
        if (!st.docked && st.spForce < st.spUser && (st.src === SRC.USB || st.src === SRC.TO_USB)) {
            return 'idle';
        }
        const d = st.tipDc - st.spForce * 10;

        if (d < -READY_BELOW_DC) {
            return 'heat';
        }
        if (d > 80) {
            return 'cool';
        }
        return 'ready';
    }

    /* The state the screens show (home_station.c state()). */
    function state() {
        const tel = ls.tel;             /* meaningful while linked; the screens do not read it without a link */
        const heat = heatOn();
        const st = {
            linked: ls.linked,
            problem: ls.problem,
            step: ls.step,
            fahrenheit: settings.values.fahrenheit,
            docked: docked(),
            showWork: showTarget,
            spUser: ls.linked && !heat ? 0 : settings.values.workC,
            spShown: settings.shownTemp(ironBoosting() ? 'boostC' : 'workC'),
            tipDc: tel[TEL.TIP_DC],
            scOk: tel[TEL.SC_OK] !== 0,
            powerDw: tel[TEL.POWER_DW],
            duty: tel[TEL.DUTY_PERMILLE],
            vbatMv: histCount !== 0 ? divRound(vbatAvg, CAP_AVG_K) : tel[TEL.VBAT_MV],
            vbusMv: tel[TEL.VBUS_MV],
            ibatMa: ibatCharge ? divRound(ibatAvg, CAP_AVG_K) : tel[TEL.IBAT_MA],
            ibusMa: tel[TEL.IBUS_MA],
            vinMv: tel[TEL.VIN_MV],
            dockMv: tel[TEL.DOCK_MV],
            vinregMv: tel[TEL.VINREG_MV],
            src: tel[TEL.REG_SRC],
            cs: tel[TEL.CHARGE_STATE],
            bcLvl: tel[TEL.BC_LVL],
            switches: tel[TEL.SWITCHES],
            /* the iron's own USB-C input limit, by the contract of its PD snapshot */
            usbMa: pdUsbLimitMa(ls.pdValid ? ls.pd[PDW.CONTRACT_MA] : 0, tel[TEL.BC_LVL]),
        };

        /* reg has not started yet (about 1 s after the heat went on): it is about to work to the user's setpoint */
        st.spForce = tel[TEL.REG_SP_C] !== 0 ? tel[TEL.REG_SP_C] : st.spUser;
        /*
         * The average for LEFT: the newest readings with capWarm, i.e. of the current run on the supercapacitor without
         * the heat-up that opened it; while the run is still in that heat-up, its readings.
         */
        const newest = history(histCount).reverse();
        let n = 0;
        let sum = 0;

        while (n < newest.length && newest[n].capWarm) {
            sum += newest[n++].powerDw;
        }
        if (n === 0) {
            while (n < newest.length && newest[n].srcCap) {
                sum += newest[n++].powerDw;
            }
        }
        st.pCapAvgDw = n !== 0 ? divRound(sum, n) : 0;
        st.ph = phase(st);
        return st;
    }

    /* The level of a supercapacitor voltage in 0..n steps, by energy (V^2), not by voltage. */
    function capSteps(mv, n) {
        const full = VBAT_FULL_MV * VBAT_FULL_MV - VBAT_EMPTY_MV * VBAT_EMPTY_MV;

        return clamp(divRound((mv * mv - VBAT_EMPTY_MV * VBAT_EMPTY_MV) * n, full), 0, n);
    }

    /* The level shown in n cells: it moves only once the voltage is CAP_HYST_MV past the boundary; 0 while not known. */
    function capLevel(st, n) {
        const up = capSteps(st.vbatMv - CAP_HYST_MV, n);
        const down = capSteps(st.vbatMv + CAP_HYST_MV, n);

        if (!st.scOk) {
            capShown[n] = -1;
            return 0;
        }
        if (capShown[n] < 0) {
            capShown[n] = capSteps(st.vbatMv, n);
        } else if (up > capShown[n]) {
            capShown[n] = up;
        } else if (down < capShown[n]) {
            capShown[n] = down;
        }
        return capShown[n];
    }

    /*
     * The power path (home_station.c model()): each input 'unknown', 'absent', 'present' or 'active'; what each can give
     * (0.1 W); the switches (-1 not known); the converter; the input, tip and supercapacitor powers (0.1 W, pCap < 0 out
     * of the supercapacitor); the time left on the supercapacitor and to full, s.
     */
    function model(st) {
        const m = {
            usb: 'unknown', dock: 'unknown', usbWOk: false, dockWOk: false, usbW: 0, dockW: 0,
            swUsb: -1, swDock: -1, swHeat: -1, live: -1, sc: 'unknown',
            pIn: 0, pTip: 0, pCap: 0, tLeftOk: false, tFullOk: false, tLeft: 0, tFull: 0,
        };

        if (!st.linked) {
            return m;
        }
        const sw = st.switches;
        const usbPresent = st.bcLvl >= 1;
        const dockPresent = st.dockMv >= DOCK_MIN_MV;
        const on = st.cs === CHARGE.ON || st.cs === CHARGE.EOC;

        m.swUsb = (sw & SW.USB) !== 0 ? 1 : 0;
        m.swDock = (sw & SW.DOCK) !== 0 ? 1 : 0;
        const act = m.swUsb ? 'usb' : m.swDock ? 'dock' : null;

        m.usb = act === 'usb' ? 'active' : usbPresent ? 'present' : 'absent';
        m.dock = act === 'dock' ? 'active' : dockPresent ? 'present' : 'absent';
        /* what each input can give: the iron's own limit for it times its voltage ... */
        if (usbPresent) {
            m.usbWOk = true;
            m.usbW = dwOf(st.vinMv, st.usbMa);
        }
        if (dockPresent) {
            m.dockWOk = true;
            m.dockW = dwOf(st.dockMv, DOCK_MA);
        }
        m.pTip = st.powerDw;
        m.swHeat = st.duty > 0 ? 1 : 0;     /* DUTY_PERMILLE, not the 1 Hz snapshot SW.HEATER */
        if (sw & SW.SC8815) {
            m.sc = (sw & SW.REVERSE) ? 'boost' : st.cs === CHARGE.EOC ? 'full' : 'charge';
        } else {
            m.sc = st.cs === CHARGE.HOT || st.cs === CHARGE.FAIL ? 'fault' : 'stop';
        }
        m.live = (sw & (SW.USB | SW.DOCK | SW.REVERSE)) !== 0 ? 1 : 0;
        if (act !== null && on) {
            if (!st.scOk) {
                return m;               /* the input and the supercapacitor flows are not known */
            }
            /* ... unless the node has sagged to VINREG: then the source gives all it can, the SC8815's IBUS and the heater */
            m.pIn = dwOf(st.ibusMa, st.vbusMv) + (st.src === SRC.USB ? m.pTip : 0);
            if (st.cs === CHARGE.ON && st.vbusMv <= st.vinregMv + 20) {
                if (act === 'usb') {
                    m.usbWOk = true;
                    m.usbW = m.pIn;
                } else {
                    m.dockWOk = true;
                    m.dockW = m.pIn;
                }
            }
            m.pCap = st.cs === CHARGE.ON ? dwOf(st.vbatMv, st.ibatMa) : 0;
            const e = VBAT_FULL_MV * VBAT_FULL_MV - st.vbatMv * st.vbatMv;

            if (st.cs === CHARGE.ON && m.pCap > 0 && e > 0) {
                m.tFullOk = true;
                m.tFull = divRound(CAP_S_NUM * e, CAP_S_DEN * m.pCap);
            }
        } else if (st.cs === CHARGE.OTG) {
            m.pCap = -divRound(m.pTip * 10, 9);      /* the tip's power out of the supercapacitor, through 90 % */
            const e = st.vbatMv * st.vbatMv - VBAT_EMPTY_MV * VBAT_EMPTY_MV;

            if (st.scOk && st.pCapAvgDw > 0 && e > 0) {
                m.tLeftOk = true;
                m.tLeft = divRound(CAP_ETA_S_NUM * e, CAP_ETA_S_DEN * st.pCapAvgDw);
            }
        }
        return m;
    }

    return {
        heatOn,

        /* The home screen changes by itself: Power flow with a link (the chevrons move). */
        animated() {
            return ls.linked && settings.values.screen === SCREEN.FLOW;
        },

        /*
         * The main loop's part (ui_station_poll()) at now, ms: the shows running out, the history; animate: the page on
         * show changes by itself, a redraw every 250 ms. true when the page is to be drawn again.
         */
        poll(now, animate) {
            if (showTarget && now >= showUntil) {
                showTarget = false;
                redraw = true;
            }
            if (ls.seq !== sampledSeq) {
                sampledSeq = ls.seq;
                if (!ls.linked) {
                    clear();
                } else if (now >= sampleAt) {
                    /* the first new reading of each second; a cadence fallen behind (a link just up) starts again from now */
                    sampleAt = now >= sampleAt + SAMPLE_MS ? now + SAMPLE_MS : sampleAt + SAMPLE_MS;
                    sample();
                }
            }
            if (animate && now >= animAt) {
                animAt = now + ANIM_MS;
                anim++;
                redraw = true;
            }
            if (ls.seq === shownSeq && !redraw) {
                return false;
            }
            shownSeq = ls.seq;
            redraw = false;
            return true;
        },

        /*
         * What the screens show: st, the state; m, the power path; the battery levels in 3 and 5 cells; whether it
         * charges (the bolt); whether Power flow shows the charge flowing; the chevrons' phase; the history.
         */
        view() {
            const st = state();
            const m = model(st);

            capFlowing = m.sc === 'charge' && (m.pCap >= CAP_FLOW_ON_DW || (capFlowing && m.pCap > 0));
            return {
                st,
                m,
                cap3: st.linked ? capLevel(st, 3) : 0,
                cap5: st.linked ? capLevel(st, 5) : 0,
                charging: st.linked && st.scOk && st.cs === CHARGE.ON && st.ibatMa > 100,
                capFlowing,
                anim,
                history,
            };
        },

        /* The setpoint control at home, one step +1 or -1: Work Temp by Temp Step, shown for 2 s where OFF stands. */
        stepWork(dir, now) {
            settings.stepTemp('workC', dir);
            showTarget = true;
            showUntil = now + SHOW_MS;
            workChanged();
        },

        /* The heat button (the station's A): off, or on with Work Temp; nothing without a link. */
        pressHeat() {
            if (ls.linked) {
                heatWrite(heatOn() ? 0 : settings.values.workC);
            }
        },

        /* The next (+1) or the previous (-1) home screen, round (the station's B held and the encoder). */
        stepScreen(dir) {
            settings.setScreen((settings.values.screen + SCREEN_NAMES.length + dir) % SCREEN_NAMES.length);
            settingsTouched(false);
        },

        /* The settings page's items (the station's menu edits). */
        editWork(dir) {
            settings.stepTemp('workC', dir);
            workChanged();
        },
        editBoost(dir) {
            settings.stepTemp('boostC', dir);
            settingsTouched(true);
        },
        setFahrenheit(on) {
            settings.setFahrenheit(on);
            settingsTouched(false);
        },
        editStep(dir) {
            settings.stepStep(dir);
            settingsTouched(false);
        },
        setScreen(screen) {
            settings.setScreen(screen);
            settingsTouched(false);
        },
    };
}
