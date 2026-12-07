/*
 * The station's home screens, see home_station.h: eight layouts of the iron's telemetry, drawn with oled.c in the fonts
 * of fonts.c. Everything is integer: temperatures in 0.1 deg C, voltages in mV, currents in mA, power in 0.1 W.
 *
 * What each input can give, the supercapacitor's power and the time left are derived from the telemetry and the iron's PD
 * snapshot: the input limits are the iron's own (protocol.h; USB-C's by its PD contract, pd_usb_limit_ma() in pd.h), the
 * dock's with a station contract of 7 V or more its budget (pd.c), the
 * supercapacitor is taken as 750 F between 2.6 V (empty, reg stops) and 4.1 V
 * (full), the converter as 90 % efficient. While the SC8815 does not answer (TS1C_TEL_SC_OK 0) its words (the node and
 * supercapacitor voltages and currents) are stale: the supercapacitor's voltage shows as "---", its level as empty, and
 * nothing is derived from them.
 *
 * Without a link the band says NO LINK and the screens that have room say the station searches; while the paired iron
 * is released (pair_station_released()) they say RELEASED and how to take it back instead.
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "ble_station.h"
#include "dial_ring.h"
#include "dock_station.h"
#include "fonts.h"
#include "home_station.h"
#include "icons.h"
#include "protocol.h"
#include "oled.h"
#include "pair_station.h"
#include "pd.h"
#include "settings_station.h"

_Static_assert(SCREEN_COUNT == SET_SCREEN_COUNT, "the Screen item picks one of the home screens");

#define VBAT_EMPTY_MV   2600            /* reg stops here */
#define VBAT_FULL_MV    4100            /* VBAT_SET VCELL */
#define POWER_FULL_DW   360             /* 36 W: 12.2 V^2 / 4.19 Ohm at 100 % duty */
#define BUDGET_FULL_DW  360             /* the right end of the budget bar, a square root scale */
#define HIST_LEN        128             /* readings kept: Trend shows 128 of them, Graph 64 */
#define READY_BELOW_DC  50              /* the tip at most 5 C under the setpoint counts as at it (READY) */
#define CAP_AVG_K       4               /* the shown supercap voltage and current: each history reading moves them by 1/4 */
#define CAP_HYST_MV     50              /* a battery cell goes on or off only this far past its boundary */
#define CAP_FLOW_ON_DW  2               /* Power flow: the charge shows flowing from 0.2 W, and stops at 0 */
#define BAND_H          16              /* rows 0..15 glow yellow, 16..63 cyan */
#define PLOT_Y0         18              /* the top of the graphs of Graph and Sources */
#define RELEASED_HINT   "3x B: link"    /* the iron released: three presses of B take it back (ui_station.c) */

/*
 * Seconds of an energy of the supercapacitor (750 F) between two voltages, as mV^2 (V1^2 - V0^2), at a power in 0.1 W:
 * E = 375 F x mV^2 / 10^6 J, so s = 3 x mV^2 / (800 x dW); through the converter (90 %), 27 x mV^2 / (8000 x dW).
 */
#define CAP_S_NUM       3
#define CAP_S_DEN       800
#define CAP_ETA_S_NUM   27
#define CAP_ETA_S_DEN   8000

#define HERO            (&font_ter24b2)
#define HERO_S          (&font_ter18b2)
#define HERO_XS         (&font_ter24b)
#define MID             (&font_ter16b)
#define SMALL           (&font_ter12b)
#define TINY            (&font_x5x7)

const char *const home_station_names[SCREEN_COUNT] = {
    "Classic", "Budget", "Power flow", "Dial", "Graph", "Sources", "Trend", "Charge"
};

/* ---- the history of the readings ---------------------------------------------------------------------------------- */

struct sample {
    int16_t tip_dc;
    uint16_t power_dw;
    uint16_t sp_c;                      /* the setpoint in force, REG_SP_C */
    uint8_t src_cap;                    /* reg ran and fed the tip from the supercapacitor (REG_SRC cap or to-cap) */
    uint8_t cap_warm;                   /* src_cap, and this run on the supercapacitor has got the tip to the setpoint */
};

static struct sample hist[HIST_LEN];
static unsigned hist_next;              /* where the next reading goes */
static unsigned hist_count;
static bool cap_warm;                   /* the current run on the supercapacitor is past its heat-up */
/*
 * The supercapacitor's voltage and current the screens show, x CAP_AVG_K: exponential averages of the history's readings
 * (a time constant of about 4 s), since a single reading lands in or between the heater's pulses and sags or not with
 * them, and near the end of a charge its current reads now about 0, now about 50 mA. The current's average holds the
 * readings of the current charge only: under the heat from the supercapacitor it reads the pulses' discharge, up to 8 A.
 */
static int32_t vbat_avg, ibat_avg;
static bool ibat_charge;                /* ibat_avg holds the readings of a charge that goes on */
static int8_t cap_shown[6] = { -1, -1, -1, -1, -1, -1 };     /* the battery level shown, per number of cells; -1 none */
static bool cap_flowing;                /* Power flow shows the charge of the supercapacitor flowing */

/* One step of such an average: v moves acc by 1/CAP_AVG_K of the way; the first reading is taken whole. */
static int32_t avg_step(int32_t acc, int32_t v, bool first)
{
    return first ? v * CAP_AVG_K : acc + v - acc / CAP_AVG_K;
}

void home_station_sample(const struct station_link *link)
{
    const int32_t *tel = link->tel;
    struct sample *s = &hist[hist_next];
    int32_t tip = tel[TS1C_TEL_TIP_DC];
    bool charge_on = tel[TS1C_TEL_CHARGE_STATE] == TS1C_TEL_CHARGE_ON;

    vbat_avg = avg_step(vbat_avg, tel[TS1C_TEL_VBAT_MV], hist_count == 0);
    ibat_avg = charge_on ? avg_step(ibat_avg, tel[TS1C_TEL_IBAT_MA], !ibat_charge) : 0;
    ibat_charge = charge_on;

    s->tip_dc = (int16_t)(tip < -32768 ? -32768 : tip > 32767 ? 32767 : tip);
    s->power_dw = (uint16_t)tel[TS1C_TEL_POWER_DW];
    s->sp_c = (uint16_t)tel[TS1C_TEL_REG_SP_C];
    /* REG_SRC reads 0 (cap) with the heat off too; REG_SP_C is non-zero exactly while reg runs */
    bool cap = tel[TS1C_TEL_REG_SP_C] != 0
               && (tel[TS1C_TEL_REG_SRC] == TS1C_TEL_SRC_CAP || tel[TS1C_TEL_REG_SRC] == TS1C_TEL_SRC_TO_CAP);

    cap_warm = cap && (cap_warm || tip >= tel[TS1C_TEL_REG_SP_C] * 10 - READY_BELOW_DC);
    s->src_cap = cap;
    s->cap_warm = cap_warm;
    hist_next = (hist_next + 1u) % HIST_LEN;
    if (hist_count < HIST_LEN) {
        hist_count++;
    }
}

void home_station_clear(void)
{
    hist_count = 0;
    cap_warm = false;
    for (unsigned i = 0; i < sizeof cap_shown; i++) {
        cap_shown[i] = -1;
    }
    ibat_charge = false;
    cap_flowing = false;
}

/* How many of the last n readings there are. */
static unsigned hist_n(unsigned n)
{
    return n < hist_count ? n : hist_count;
}

/* The i-th (0 the oldest) of the last n readings, n <= hist_count. */
static const struct sample *hist_at(unsigned n, unsigned i)
{
    return &hist[(hist_next + HIST_LEN - n + i) % HIST_LEN];
}

/* ---- numbers ------------------------------------------------------------------------------------------------------ */

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int min_int(int a, int b)
{
    return a < b ? a : b;
}

/* a / b rounded to the nearest, a half away from zero; b > 0. */
static int div_round(int a, int b)
{
    return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b);
}

/* sqrt(v) rounded to the nearest. */
static int isqrt_round(uint32_t v)
{
    uint32_t r = 0, bit = 1u << 30;

    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (int)(v > r ? r + 1u : r);     /* v is what is left above r^2: past r + 1/2 when more than r */
}

static char *put_str(char *s, const char *t)
{
    while (*t != '\0') {
        *s++ = *t++;
    }
    *s = '\0';
    return s;
}

static char *put_uint(char *s, unsigned v)
{
    char digits[10];
    unsigned n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n != 0) {
        *s++ = digits[--n];
    }
    *s = '\0';
    return s;
}

static char *put_int(char *s, int v)
{
    if (v < 0) {
        *s++ = '-';
        return put_uint(s, (unsigned)-v);
    }
    return put_uint(s, (unsigned)v);
}

/* Tenths t as "x.y". */
static char *put_tenths(char *s, int t)
{
    if (t < 0) {
        *s++ = '-';
        t = -t;
    }
    s = put_uint(s, (unsigned)t / 10u);
    *s++ = '.';
    return put_uint(s, (unsigned)t % 10u);
}

/* Watts from 0.1 W: one decimal below 10 W, whole watts from there. */
static char *put_w(char *s, int dw)
{
    if (dw < 0) {
        *s++ = '-';
        dw = -dw;
    }
    s = dw < 100 ? put_tenths(s, dw) : put_uint(s, (unsigned)(dw + 5) / 10u);
    return put_str(s, "W");
}

/* A time: m:ss below 10 min, whole minutes from there; a negative one as 0:00. */
static char *put_time(char *s, int secs)
{
    secs = secs < 0 ? 0 : secs;
    if (secs < 600) {
        s = put_int(s, secs / 60);
        *s++ = ':';
        *s++ = (char)('0' + secs % 60 / 10);
        *s++ = (char)('0' + secs % 10);
        *s = '\0';
        return s;
    }
    s = put_int(s, div_round(secs, 60));
    return put_str(s, "m");
}

/* ---- the state, as the station derives it from the telemetry ---------------------------------------------------- */

static const char *const phase_word[] = {
    [PH_NOLINK] = "NO LINK", [PH_OFF] = "OFF", [PH_DOCK] = "DOCK", [PH_IDLE] = "IDLE",
    [PH_HEAT] = "HEATING", [PH_COOL] = "COOLING", [PH_READY] = "READY",
};

struct st {
    bool linked;
    bool released;                      /* no link: the paired iron is released (pair_station.c) */
    bool fahrenheit;
    bool docked;                        /* the station's own dock sensor, known without a link too */
    bool sc_ok;                         /* the SC8815's words are current */
    bool show_work;                     /* heat off: Work Temp shown in place of OFF */
    bool no_pd;                         /* heat off: NO PD shown in place of OFF, the heat was refused without PD */
    int tip_dc;
    int sp_user;                        /* deg C: Work Temp, 0 while the heat is off */
    int sp_shown;                       /* Work Temp as shown, Boost Temp while the iron works to it */
    int sp_force;                       /* deg C: the setpoint the iron works to now */
    int power_dw;
    int duty;                           /* per mille */
    int vbat_mv, vbus_mv, ibat_ma, ibus_ma, vin_mv, dock_mv, vinreg_mv;
    int src, cs, bc_lvl;
    unsigned switches;
    int pd_mv, pd_budget_ma;            /* the station's own USB PD contract and the dock's budget (pd.c), 0 without PD */
    int usb_ma;                         /* what the iron's USB-C can give: its PD budget while it has a contract, else by its BC_LVL */
    int p_cap_avg_dw;                   /* the tip's average power on the supercapacitor: since the tip first got to the
                                         * setpoint, over the heat-up until then */
    enum phase ph;
};

static enum phase phase(const struct st *st)
{
    if (!st->linked) {
        return PH_NOLINK;
    }
    if (st->sp_user == 0) {
        return PH_OFF;
    }
    if (st->docked && st->sp_force < st->sp_user) {
        return PH_DOCK;
    }
    /*
     * "Out of the dock" from the same reading as the source: just after a lift the station's sensor already says
     * out while the last reading still has the docked iron on its usb source.
     */
    if (!st->docked && st->dock_mv < TS1C_DOCK_MIN_MV && st->sp_force < st->sp_user
        && (st->src == TS1C_TEL_SRC_USB || st->src == TS1C_TEL_SRC_TO_USB)) {
        return PH_IDLE;
    }
    int d = st->tip_dc - st->sp_force * 10;

    if (d < -READY_BELOW_DC) {
        return PH_HEAT;
    }
    if (d > 80) {
        return PH_COOL;
    }
    return PH_READY;
}

static void state(struct st *st, const struct station_link *link, bool heat_on, int sp_shown, bool show_work,
                  bool no_pd)
{
    const int32_t *tel = link->tel;      /* meaningful while linked; the screens do not read it without a link */

    st->linked = link->linked;
    st->released = pair_station_released();
    st->fahrenheit = station_settings.fahrenheit != 0;
    st->docked = dock_station_iron_in();
    st->sp_user = link->linked && !heat_on ? 0 : station_settings.work_c;
    st->sp_shown = sp_shown;
    st->show_work = show_work;
    st->no_pd = no_pd;
    st->tip_dc = tel[TS1C_TEL_TIP_DC];
    /* reg has not started yet (about 1 s after the heat went on): it is about to work to the user's setpoint */
    st->sp_force = tel[TS1C_TEL_REG_SP_C] != 0 ? (int)tel[TS1C_TEL_REG_SP_C] : st->sp_user;
    st->sc_ok = tel[TS1C_TEL_SC_OK] != 0;
    st->power_dw = tel[TS1C_TEL_POWER_DW];
    st->duty = tel[TS1C_TEL_DUTY_PERMILLE];
    st->vbat_mv = hist_count != 0 ? home_station_vbat_mv() : (int)tel[TS1C_TEL_VBAT_MV];
    st->vbus_mv = tel[TS1C_TEL_VBUS_MV];
    st->ibat_ma = ibat_charge ? div_round(ibat_avg, CAP_AVG_K) : (int)tel[TS1C_TEL_IBAT_MA];
    st->ibus_ma = tel[TS1C_TEL_IBUS_MA];
    st->vin_mv = tel[TS1C_TEL_VIN_MV];
    st->dock_mv = tel[TS1C_TEL_DOCK_MV];
    st->vinreg_mv = tel[TS1C_TEL_VINREG_MV];
    st->src = tel[TS1C_TEL_REG_SRC];
    st->cs = tel[TS1C_TEL_CHARGE_STATE];
    st->bc_lvl = tel[TS1C_TEL_BC_LVL];
    st->switches = (unsigned)tel[TS1C_TEL_SWITCHES];
    st->pd_mv = (int)pd_contract_mv();
    st->pd_budget_ma = (int)pd_budget_ma();
    /* the iron's own USB-C input limit (charge.c), by the contract of its PD snapshot */
    st->usb_ma = (int)pd_usb_limit_ma(link->pd_valid ? (uint32_t)link->pd[TS1C_PDW_CONTRACT_MA] : 0u, (unsigned)st->bc_lvl);
    /*
     * The average for LEFT: the newest readings with cap_warm, i.e. of the current run on the supercapacitor without the
     * heat-up that opened it, so the joints count and the waiting between them, not only the last seconds; while the run
     * is still in that heat-up, its readings.
     */
    unsigned n = 0;
    int sum = 0;

    while (n < hist_count && hist_at(n + 1u, 0)->cap_warm) {
        sum += hist_at(n + 1u, 0)->power_dw;
        n++;
    }
    /* still heating up in the current run (a boost started from cold never gets within READY_BELOW_DC of 400 C under a
     * short hold): its heat-up is all there is, so LEFT goes by it until a warm reading comes */
    if (n == 0) {
        while (n < hist_count && hist_at(n + 1u, 0)->src_cap) {
            sum += hist_at(n + 1u, 0)->power_dw;
            n++;
        }
    }
    st->p_cap_avg_dw = n != 0 ? div_round(sum, (int)n) : 0;
    st->ph = phase(st);
}

enum phase home_station_phase(const struct station_link *link, bool heat_on)
{
    struct st st;

    state(&st, link, heat_on, 0, false, false);
    return st.ph;
}

int home_station_vbat_mv(void)
{
    return hist_count != 0 ? div_round(vbat_avg, CAP_AVG_K) : 0;
}

static bool off_or_nolink(const struct st *st)
{
    return st->ph == PH_OFF || st->ph == PH_NOLINK;
}

/* OFF stands where the setpoint would: the heat is off and Work Temp is not being turned. */
static bool shows_off(const struct st *st)
{
    return st->ph == PH_OFF && !st->show_work;
}

/*
 * The word that stands there: OFF in font f, or NO PD for 2 s after the heat was refused for want of PD, which is longer
 * and so one size smaller than MID: it must not run into what is beside it.
 */
static void off_text(const struct st *st, const struct font *f, int x, int y, enum oled_align align)
{
    if (st->no_pd) {
        const struct font *small = f == MID ? SMALL : f;

        oled_text_clear_around(small, x, y, "NO PD", align, OLED_TOP_CAP);     /* off the dial's ring and the like */
        oled_text(small, x, y, "NO PD", align, OLED_TOP_CAP);
    } else {
        oled_text(f, x, y, "OFF", align, OLED_TOP_CAP);
    }
}

/* The level of a supercapacitor voltage in 0..n steps, by energy (V^2), not by voltage. */
static int cap_steps(int mv, int n)
{
    const int full = VBAT_FULL_MV * VBAT_FULL_MV - VBAT_EMPTY_MV * VBAT_EMPTY_MV;

    return clamp(div_round((mv * mv - VBAT_EMPTY_MV * VBAT_EMPTY_MV) * n, full), 0, n);
}

/*
 * The supercapacitor's level shown in n cells (n < 6): it moves only once the voltage is CAP_HYST_MV past the boundary,
 * so a voltage that sits on one does not blink a cell; 0 while the voltage is not known.
 */
static int cap_level(const struct st *st, int n)
{
    int8_t *shown = &cap_shown[n];
    int up = cap_steps(st->vbat_mv - CAP_HYST_MV, n);
    int down = cap_steps(st->vbat_mv + CAP_HYST_MV, n);

    if (!st->sc_ok) {
        *shown = -1;
        return 0;
    }
    if (*shown < 0) {
        *shown = (int8_t)cap_steps(st->vbat_mv, n);
    } else if (up > *shown) {
        *shown = (int8_t)up;
    } else if (down < *shown) {
        *shown = (int8_t)down;
    }
    return *shown;
}

static bool charging(const struct st *st)
{
    return st->linked && st->sc_ok && st->cs == TS1C_TEL_CHARGE_ON && st->ibat_ma > 100;
}

/* A temperature of deg C c in the shown unit. */
static int shown_c(const struct st *st, int c)
{
    return st->fahrenheit ? (c * 9 + 2) / 5 + 32 : c;
}

/* The tip temperature in the shown unit, whole degrees. */
static char *put_tip(char *s, const struct st *st)
{
    return put_int(s, st->fahrenheit ? div_round(st->tip_dc * 9 + 1600, 50) : div_round(st->tip_dc, 10));
}

static const char *unit(const struct st *st)
{
    return st->fahrenheit ? "F" : "C";
}

/* The word of the phase; RELEASED in place of NO LINK while the paired iron is released. */
static const char *phase_name(const struct st *st)
{
    return st->ph == PH_NOLINK && st->released ? "RELEASED" : phase_word[st->ph];
}

/* What the screens say in place of the iron's readings without a link: it is searched for, or released. */
static const char *nolink_hint(const struct st *st, const char *searching)
{
    return st->released ? RELEASED_HINT : searching;
}

/* The state word: DOCK and IDLE with the setpoint they hold. */
static char *put_phase(char *s, const struct st *st)
{
    s = put_str(s, phase_name(st));
    if (st->ph == PH_DOCK || st->ph == PH_IDLE) {
        s = put_int(put_str(s, " "), shown_c(st, st->sp_force));
    }
    return s;
}

static const struct oled_icon *phase_icon(enum phase ph)
{
    switch (ph) {
    case PH_HEAT:
        return &icon_flame;
    case PH_READY:
        return &icon_check;
    case PH_IDLE:
        return &icon_rest;
    case PH_DOCK:
        return &icon_dock;
    case PH_COOL:
        return &icon_arrow_dn;
    case PH_NOLINK:
        return &icon_bt_off;
    default:
        return 0;
    }
}

/* ---- the power path ----------------------------------------------------------------------------------------------- */

enum input { IN_UNKNOWN, IN_ABSENT, IN_PRESENT, IN_ACTIVE };
enum sc { SC_UNKNOWN, SC_CHARGE, SC_FULL, SC_BOOST, SC_STOP, SC_FAULT };

struct model {
    uint8_t usb, dock;                  /* enum input */
    bool usb_w_ok, dock_w_ok;
    int usb_w, dock_w;                  /* 0.1 W: what each input can give */
    int8_t sw_usb, sw_dock, sw_heat, live;  /* -1: not known */
    uint8_t sc;                         /* enum sc */
    int p_in, p_tip, p_cap;             /* 0.1 W, known while linked; p_cap < 0 out of the supercapacitor */
    bool t_left_ok, t_full_ok;
    int t_left, t_full;                 /* s on the supercapacitor, s to full */
};

/* mV x mA in 0.1 W. */
static int dw_of(int mv, int ma)
{
    return div_round(mv * ma, 100000);
}

/*
 * What the dock can give by the station's side alone, for when the iron's contacts say nothing (out of the dock, no
 * link): the station's PD contract (5 V without one) times the dock's budget at 9 or 12 V, else the iron's 1 A of a 5 V
 * dock, as the model takes the contacts' voltage.
 */
static int dock_can_dw(const struct st *st)
{
    int mv = st->pd_mv != 0 ? st->pd_mv : 5000;

    return dw_of(mv, mv >= TS1C_DOCK_HV_MV ? st->pd_budget_ma : TS1C_DOCK_MA);
}

static void model(struct model *m, const struct st *st)
{
    m->usb = m->dock = IN_UNKNOWN;
    m->usb_w_ok = m->dock_w_ok = m->t_left_ok = m->t_full_ok = false;
    m->usb_w = m->dock_w = m->p_in = m->p_tip = m->p_cap = m->t_left = m->t_full = 0;
    m->sw_usb = m->sw_dock = m->sw_heat = m->live = -1;
    m->sc = SC_UNKNOWN;
    if (!st->linked) {
        return;
    }
    unsigned sw = st->switches;
    bool usb_present = st->bc_lvl >= 1;
    bool dock_present = st->dock_mv >= TS1C_DOCK_MIN_MV;
    bool on = st->cs == TS1C_TEL_CHARGE_ON || st->cs == TS1C_TEL_CHARGE_EOC;
    enum { ACT_NONE, ACT_USB, ACT_DOCK } act;

    m->sw_usb = (sw & TS1C_SW_USB) != 0;
    m->sw_dock = (sw & TS1C_SW_DOCK) != 0;
    act = m->sw_usb ? ACT_USB : m->sw_dock ? ACT_DOCK : ACT_NONE;
    m->usb = act == ACT_USB ? IN_ACTIVE : usb_present ? IN_PRESENT : IN_ABSENT;
    m->dock = act == ACT_DOCK ? IN_ACTIVE : dock_present ? IN_PRESENT : IN_ABSENT;
    /* what each input can give: the iron's own limit for it times its voltage (the USB-C one by the iron's PD contract
     * when it has one, else by the CC resistor), a 9 or 12 V dock's budget for the dock ... */
    if (usb_present) {
        m->usb_w_ok = true;
        m->usb_w = dw_of(st->vin_mv, st->usb_ma);
    }
    if (dock_present) {
        m->dock_w_ok = true;
        m->dock_w = dw_of(st->dock_mv, st->pd_mv >= TS1C_DOCK_HV_MV ? st->pd_budget_ma : TS1C_DOCK_MA);
    }
    m->p_tip = st->power_dw;
    m->sw_heat = st->duty > 0;          /* DUTY_PERMILLE, not the 1 Hz snapshot TS1C_SW_HEATER */
    if (sw & TS1C_SW_SC8815) {
        m->sc = (sw & TS1C_SW_REVERSE) ? SC_BOOST : st->cs == TS1C_TEL_CHARGE_EOC ? SC_FULL : SC_CHARGE;
    } else {
        m->sc = st->cs == TS1C_TEL_CHARGE_HOT || st->cs == TS1C_TEL_CHARGE_FAIL ? SC_FAULT : SC_STOP;
    }
    m->live = (sw & (TS1C_SW_USB | TS1C_SW_DOCK | TS1C_SW_REVERSE)) != 0;
    if (act != ACT_NONE && on) {
        if (!st->sc_ok) {
            return;                     /* the input and the supercapacitor flows are not known */
        }
        /* ... unless the node has sagged to VINREG: then the source gives all it can, the SC8815's IBUS and the heater */
        m->p_in = dw_of(st->ibus_ma, st->vbus_mv) + (st->src == TS1C_TEL_SRC_USB ? m->p_tip : 0);
        if (st->cs == TS1C_TEL_CHARGE_ON && st->vbus_mv <= st->vinreg_mv + 20) {
            if (act == ACT_USB) {
                m->usb_w_ok = true;
                m->usb_w = m->p_in;
            } else {
                m->dock_w_ok = true;
                m->dock_w = m->p_in;
            }
        }
        m->p_cap = st->cs == TS1C_TEL_CHARGE_ON ? dw_of(st->vbat_mv, st->ibat_ma) : 0;
        int e = VBAT_FULL_MV * VBAT_FULL_MV - st->vbat_mv * st->vbat_mv;

        if (st->cs == TS1C_TEL_CHARGE_ON && m->p_cap > 0 && e > 0) {
            m->t_full_ok = true;
            m->t_full = div_round(CAP_S_NUM * e, CAP_S_DEN * m->p_cap);
        }
    } else if (st->cs == TS1C_TEL_CHARGE_OTG) {
        m->p_cap = -div_round(m->p_tip * 10, 9);       /* the tip's power out of the supercapacitor, through 90 % */
        int e = st->vbat_mv * st->vbat_mv - VBAT_EMPTY_MV * VBAT_EMPTY_MV;

        if (st->sc_ok && st->p_cap_avg_dw > 0 && e > 0) {
            m->t_left_ok = true;
            m->t_left = div_round(CAP_ETA_S_NUM * e, CAP_ETA_S_DEN * st->p_cap_avg_dw);
        }
    }
}

/* ---- widgets ------------------------------------------------------------------------------------------------------ */

/* 13x7 battery: outline, nub on the right, n of 3 cells of 2 px inside. */
static void battery(int x, int y, int n)
{
    oled_rect(x, y, x + 11, y + 6, OLED_STROKE);
    oled_line_v(x + 12, y + 2, y + 4, OLED_FILL);
    for (int i = 0; i < n; i++) {
        oled_rect(x + 2 + i * 3, y + 2, x + 3 + i * 3, y + 4, OLED_FILL);
    }
}

/* The Bluetooth rune, crossed out with a diagonal gap without a link. */
static void bt(int x, int y, bool linked)
{
    oled_bitmap(x, y, &icon_bt, OLED_FILL);
    if (!linked) {
        oled_line(x - 1, y + 9, x + 5, y - 1, OLED_CLEAR);
        oled_line(x - 1, y + 8, x + 5, y - 2, OLED_CLEAR);
        oled_line(x - 2, y + 9, x + 6, y - 1, OLED_FILL);
    }
}

/* Segmented horizontal bar lit to num / den: cells of seg px with gap px; a dotted track where empty. */
static void seg_bar(int x0, int x1, int y0, int y1, int num, int den, int seg, int gap)
{
    int lit_to = x0 + div_round(num * (x1 - x0 + 1), den);

    for (int x = x0; x + seg - 1 <= x1; x += seg + gap) {
        if (x + seg - 1 < lit_to) {
            oled_rect(x, y0, x + seg - 1, y1, OLED_FILL);
        } else {
            oled_dot(x + seg / 2, y1, OLED_FILL);
        }
    }
}

/* The status band's ends (rows 0..15, centred on row 8): the state icon and word on the left, the link on the right. */
static void band_ends(const struct st *st)
{
    const struct oled_icon *ic = phase_icon(st->ph);
    char s[16];
    int x = 0;

    if (ic != 0) {
        oled_bitmap(0, 8 - (ic->h + 1) / 2, ic, OLED_FILL);
        x = ic->w + 3;
    }
    if (st->ph == PH_OFF && st->tip_dc >= 500) {
        put_str(s, "OFF  HOT");
    } else {
        put_phase(s, st);
    }
    oled_text(SMALL, x, 4, s, OLED_LEFT, OLED_TOP_CAP);
    bt(122, 3, st->linked);
}

/* The status band: state icon and word, supercapacitor voltage and level, charging, link. */
static void band_basic(const struct st *st)
{
    char s[16];

    band_ends(st);
    if (st->linked) {
        battery(104, 4, cap_level(st, 3));
        if (st->sc_ok) {
            put_str(put_tenths(s, div_round(st->vbat_mv, 100)), "V");
        } else {
            put_str(s, "---");
        }
        oled_text(TINY, 101, 5, s, OLED_RIGHT, OLED_TOP_DIGIT);
        if (charging(st)) {
            oled_bitmap(76, 4, &icon_bolt, OLED_FILL);
        }
    }
}

/* ---- Classic: the tip temperature large, setpoint and power beside, power bar below ------------------------------- */

static void home_classic(const struct st *st)
{
    const int y = 19;
    char s[16];

    band_basic(st);
    if (st->linked) {
        put_tip(s, st);
    } else {
        put_str(s, "---");
    }
    oled_text(HERO, 70, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
    if (off_or_nolink(st)) {
        oled_dither(0, y, 72, y + 31);
    }
    oled_bitmap(74, y, &icon_deg4, OLED_FILL);
    oled_text(MID, 79, y, unit(st), OLED_LEFT, OLED_TOP_CAP);
    /* right column: the user's setpoint (what the encoder moves; Boost Temp while the iron works to it) and the power */
    if (shows_off(st)) {
        off_text(st, MID, 127, y, OLED_RIGHT);
    } else {
        oled_bitmap(95, y + 2, &icon_arrow_r, OLED_FILL);
        put_int(s, st->sp_shown);
        oled_text(MID, 127, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
    }
    if (st->linked && st->ph != PH_OFF) {
        put_w(s, st->power_dw);
        oled_text(MID, 127, y + 15, s, OLED_RIGHT, OLED_TOP_DIGIT);
    } else if (st->ph == PH_OFF) {
        oled_text(TINY, 127, y + 16, "A: on", OLED_RIGHT, OLED_TOP_DIGIT);
    } else {
        oled_text(TINY, 127, y + 16, nolink_hint(st, "search"), OLED_RIGHT, OLED_TOP_DIGIT);
    }
    /* power bar, 0..36 W, segmented, ticks every 10 W */
    seg_bar(0, 127, 56, 60, st->linked ? st->power_dw : 0, POWER_FULL_DW, 3, 1);
    for (int dw = 100; dw <= 300; dw += 100) {
        oled_line_v(div_round(dw * OLED_WIDTH, POWER_FULL_DW), 62, 63, OLED_FILL);
    }
}

/* ---- the power budget: what the input can give, what the tip spends, what the supercap gets --------------------- */

/* The column of a power on the budget bar from x0 to x1: square root scale up to BUDGET_FULL_DW. */
static int budget_x(int dw, int x0, int x1)
{
    int c = clamp(dw, 0, BUDGET_FULL_DW);

    return x0 + isqrt_round((uint32_t)(c * (x1 - x0) * (x1 - x0) / BUDGET_FULL_DW));
}

/* What the active input can give (0 if none or not known) and whether there is an active one. */
static int active_w(const struct model *m, bool *active)
{
    *active = m->usb == IN_ACTIVE || m->dock == IN_ACTIVE;
    if (m->usb == IN_ACTIVE) {
        return m->usb_w_ok ? m->usb_w : 0;
    }
    if (m->dock == IN_ACTIVE) {
        return m->dock_w_ok ? m->dock_w : 0;
    }
    return 0;
}

/*
 * One bar: solid -- the tip fed by the input, hatched -- the tip fed by the supercap, outline -- what goes into the
 * supercap; a tall tick at what the input can give (dotted when the input is there but not used). false without a link.
 */
static bool budget_bar(const struct st *st, struct model *m, int x0, int x1, int y0, int y1)
{
    model(m, st);
    if (!st->linked) {
        for (int x = x0; x <= x1; x += 4) {
            oled_dot(x, y1, OLED_FILL);
        }
        return false;
    }
    bool active;
    int can = active_w(m, &active);
    int p_tip = m->p_tip;
    int p_in_tip = can != 0 ? min_int(p_tip, can) : 0;
    int xa = budget_x(p_in_tip, x0, x1);
    int xb = budget_x(p_tip, x0, x1);

    if (xa > x0) {
        oled_rect(x0, y0, xa, y1, OLED_FILL);
    }
    if (xb > xa) {
        oled_checker(xa + 1, y0, xb, y1);
    }
    if (m->p_cap > 0) {
        int xc = budget_x(p_tip + m->p_cap, x0, x1);

        oled_line_h(y0, xb, xc, OLED_FILL);
        oled_line_h(y1, xb, xc, OLED_FILL);
        oled_line_v(xc, y0, y1, OLED_FILL);
    }
    /* the empty track */
    for (int x = (xb > x0 ? xb : x0) + 2; x <= x1; x += 4) {
        oled_dot(x, y1, OLED_FILL);
    }
    if (can != 0) {
        int xt = budget_x(can, x0, x1);

        oled_line_v(xt, y0 - 2, y1 + 1, OLED_FILL);
        oled_line_v(xt + 1, y0 - 2, y1 + 1, OLED_FILL);
    }
    for (int k = 0; k < 2; k++) {
        bool present = k == 0 ? m->usb == IN_PRESENT && m->usb_w_ok : m->dock == IN_PRESENT && m->dock_w_ok;
        int w = k == 0 ? m->usb_w : m->dock_w;

        if (present && w != 0) {
            int xt = budget_x(w, x0, x1);

            for (int y = y0 - 2; y < y1 + 2; y += 2) {
                oled_dot(xt, y, OLED_FILL);
            }
        }
    }
    return true;
}

/* Left: where the tip's energy comes from and what that input can give; right: the supercap. Linked only. */
static void budget_words(const struct model *m, char *left, char *right)
{
    if (m->usb == IN_ACTIVE) {
        left = put_str(left, "USB ");
        if (m->usb_w_ok) {
            put_w(left, m->usb_w);
        }
    } else if (m->dock == IN_ACTIVE) {
        left = put_str(left, "DOCK ");
        if (m->dock_w_ok) {
            put_w(left, m->dock_w);
        }
    } else if (m->sc == SC_BOOST) {
        put_str(left, "CAP ONLY");
    } else {
        put_str(left, "NO INPUT");
    }
    *right = '\0';
    if (m->sc == SC_FULL) {
        put_str(right, "CAP FULL");
    } else if (m->p_cap > 0) {
        put_w(put_str(right, "CAP +"), m->p_cap);
    } else if (m->p_cap < 0) {
        right = put_str(put_w(right, m->p_cap), " ");
        if (m->t_left_ok) {
            put_time(right, m->t_left);
        }
    }
}

/* Budget: Classic with the budget bar instead of the power bar */
static void home_budget(const struct st *st)
{
    struct model m;
    char left[24], right[24];

    left[0] = right[0] = '\0';
    home_classic(st);
    oled_rect(0, 52, 127, 63, OLED_CLEAR);
    if (budget_bar(st, &m, 0, 127, 53, 56)) {
        budget_words(&m, left, right);
    }
    oled_text(TINY, 0, 58, left, OLED_LEFT, OLED_TOP_CAP);
    oled_text(TINY, 127, 58, right, OLED_RIGHT, OLED_TOP_CAP);
}

/* ---- Power flow: the Prius energy monitor ------------------------------------------------------------------------- */
/*
 * The iron drawn side-on (as the Prius draws the car) with its power path inside it, and the dock under it. Everything
 * meets at the node (the SC8815's input side) on the axis: the USB-C wire comes from the port at the rear along the top
 * through its switch, the dock's from the contact pads through its switch below, and the only way to the tip is the
 * heater switch on the axis in front of the node. The SC8815 and the supercap hang off the node towards the rear, so
 * the supercap's energy reaches the tip only through the SC8815 and the node. Chevrons show where the energy goes; a
 * solid wire has voltage and no current, a dotted one has none.
 */

#define BODY_X0         7               /* the iron's outline: rows BODY_Y0..BODY_Y1, columns BODY_X0..95; left of it the
                                         * USB-C port and, under it, what USB-C can give, turned up the column */
#define BODY_Y0         17
#define BODY_Y1         48
#define AXIS_Y          33              /* the supercap, the SC8815, the node, the heater wire and the tip */
#define USB_Y           23              /* the USB-C wire */
#define NODE_X          70
#define HEAT_SW_X       (NODE_X + 4)    /* the heater switch, 11 px, as close to the node as the dock switch under it */
#define DOCK_SW_Y       37              /* the dock switch under the node, 11 px */
#define CAP_X           10              /* the supercap: a 23 x 11 battery of 5 cells, its terminal towards the SC8815 */
#define SC_X            45              /* the SC8815: a 13 x 11 box */

enum lane { LANE_NONE, LANE_FLOW, LANE_LIVE, LANE_DEAD };    /* LANE_NONE: not known, sparse dots */

/* A switch terminal: a 3x3 'o'. */
static void term(int cx, int cy)
{
    oled_dot(cx, cy - 1, OLED_FILL);
    oled_dot(cx - 1, cy, OLED_FILL);
    oled_dot(cx + 1, cy, OLED_FILL);
    oled_dot(cx, cy + 1, OLED_FILL);
}

/* Horizontal switch 11 px wide, terminals at x+1 and x+9 on row y; the open lever rises 4 rows; -1: unknown. */
static void switch_h(int x, int y, int closed)
{
    term(x + 1, y);
    term(x + 9, y);
    if (closed < 0) {
        oled_dot(x + 5, y, OLED_FILL);
    } else if (closed) {
        oled_line_h(y, x + 3, x + 7, OLED_FILL);
    } else {
        oled_line(x + 2, y - 1, x + 8, y - 4, OLED_FILL);
    }
}

/* Vertical switch 11 px tall, terminals at y+1 and y+9 on column x; the open lever swings 4 px left. */
static void switch_v(int x, int y, int closed)
{
    term(x, y + 1);
    term(x, y + 9);
    if (closed < 0) {
        oled_dot(x, y + 5, OLED_FILL);
    } else if (closed) {
        oled_line_v(x, y + 3, y + 7, OLED_FILL);
    } else {
        oled_line(x - 1, y + 2, x - 4, y + 8, OLED_FILL);
    }
}

/* A wire on row y: chevrons in direction d moved by phase, solid, dotted, or sparse dots. */
static void lane_h(int x0, int x1, int y, enum lane mode, int d, unsigned phase, int step)
{
    if (mode == LANE_FLOW) {
        int off = d > 0 ? (int)(phase % (unsigned)step) : (step - (int)(phase % (unsigned)step)) % step;

        oled_rect(x0, y - 2, x1, y + 2, OLED_CLEAR);
        /* 1 px left free at each end, so a chevron never touches the element the wire runs into */
        for (int x = x0 + 1 + off; x + 3 <= x1; x += step) {
            oled_bitmap(x, y - 2, d > 0 ? &icon_chev_r : &icon_chev_l, OLED_FILL);
        }
    } else if (mode == LANE_LIVE) {
        oled_line_h(y, x0, x1, OLED_FILL);
    } else if (mode == LANE_DEAD) {
        for (int x = x0; x <= x1; x++) {
            if ((x & 1) == 0) {
                oled_dot(x, y, OLED_FILL);
            }
        }
    } else {
        for (int x = x0; x <= x1; x += 4) {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

/* A vertical wire; the chevrons point up (d -1) or down (d 1). */
static void lane_v(int x, int y0, int y1, enum lane mode, int d, unsigned phase, int step)
{
    if (mode == LANE_FLOW) {
        int off = d < 0 ? (step - (int)(phase % (unsigned)step)) % step : (int)(phase % (unsigned)step);

        oled_rect(x - 2, y0, x + 2, y1, OLED_CLEAR);
        for (int y = y0 + 1 + off; y + 3 <= y1; y += step) {
            oled_bitmap(x - 2, y, d < 0 ? &icon_chev_up : &icon_chev_dn, OLED_FILL);
        }
    } else if (mode == LANE_LIVE) {
        oled_line_v(x, y0, y1, OLED_FILL);
    } else if (mode == LANE_DEAD) {
        for (int y = y0; y <= y1; y++) {
            if ((y & 1) == 0) {
                oled_dot(x, y, OLED_FILL);
            }
        }
    } else {
        for (int y = y0; y <= y1; y += 4) {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

static void iron_body(bool dotted)
{
    oled_dotted = dotted;
    oled_rrect(BODY_X0, BODY_Y0, 95, BODY_Y1);
    oled_line(95, BODY_Y0, 112, AXIS_Y - 4, OLED_FILL);
    oled_line(95, BODY_Y1, 112, AXIS_Y + 4, OLED_FILL);
    oled_line(112, AXIS_Y - 4, 127, AXIS_Y, OLED_FILL);
    oled_line(112, AXIS_Y + 4, 127, AXIS_Y, OLED_FILL);
    oled_line_v(112, AXIS_Y - 3, AXIS_Y + 3, OLED_FILL);
    oled_dotted = false;
}

/* The metal tip, the cone from column 112 to the point at 127: solid when hot (>= 200 C), dithered when warm (>= 50 C). */
static void tip_metal(int tip_dc)
{
    if (tip_dc < 500) {
        return;
    }
    for (int x = 113; x < 127; x++) {
        int k = x - 112;
        int top = AXIS_Y - 4 + k * 4 / 15;
        int bot = div_round((AXIS_Y + 4) * 15 - k * 4, 15);

        for (int y = top + 1; y < bot; y++) {
            if (tip_dc >= 2000 || ((x + y) & 1) == 0) {
                oled_dot(x, y, OLED_FILL);
            }
        }
    }
}

static void home_flow(const struct st *st, unsigned phase)
{
    struct model m;
    bool linked = st->linked;
    int tip_dc = linked ? st->tip_dc : 0;
    char s[24];

    model(&m, st);
    /* ---- band: tip temperature, state, setpoint, link */
    if (linked) {
        put_tip(s, st);
    } else {
        put_str(s, "---");
    }
    /* the digits and the phase word end on row 14: row 15 stays lit under them while READY inverts the band */
    oled_text(HERO_XS, 41, 0, s, OLED_RIGHT, OLED_TOP_DIGIT);
    oled_bitmap(43, 0, &icon_deg4, OLED_FILL);     /* solid with the heat off too: dithered, 2 px strokes fall apart */
    const struct oled_icon *ic = phase_icon(st->ph);

    /*
     * Centred on row 3, from row 0 down, its bottom at most row 7 for a dark row above the word at row 9: an 8 px icon
     * (the rest's Zz) fills rows 0-7 whole; the 9 px flame and dock lose their top row here.
     */
    if (ic != 0 && st->ph != PH_NOLINK) {
        int y = 3 - ic->h / 2 < 0 ? 0 : 3 - ic->h / 2;

        oled_bitmap(50, y > 8 - ic->h ? 8 - ic->h : y, ic, OLED_FILL);
    }
    if (st->ph == PH_OFF) {
        put_str(s, tip_dc >= 500 ? "COOLING" : "COLD");
    } else {
        put_phase(s, st);
    }
    oled_text(TINY, 50, 9, s, OLED_LEFT, OLED_TOP_CAP);
    bt(122, 1, linked);
    if (shows_off(st)) {
        off_text(st, MID, 117, 1, OLED_RIGHT);
    } else {
        put_int(s, st->sp_shown);
        oled_text(MID, 117, 1, s, OLED_RIGHT, OLED_TOP_DIGIT);
        oled_bitmap(117 - oled_text_width(MID, s) - 5, 3, &icon_arrow_r, OLED_FILL);
    }
    /* ---- the iron and its power path */
    iron_body(!linked);
    /* the iron sits in the dock by the station's own sensor, with a link or without: its pads touch the dock's contacts
     * even while the dock's power is held off (after the iron is put in, after an overcurrent) */
    bool docked = st->docked;
    enum lane node = m.live < 0 ? LANE_NONE : m.live ? LANE_LIVE : LANE_DEAD;
    bool usb_there = m.usb == IN_ACTIVE || m.usb == IN_PRESENT;
    bool usb_flow = m.sw_usb > 0 && m.p_in > 0;
    enum lane usb_mode = usb_flow ? LANE_FLOW : node;

    /* USB-C: the port at the rear (filled when a source is on CC) with what it can give under it, outside the iron;
     * switch PB4, the wire along the top and down to the node */
    oled_rect(0, USB_Y - 4, 5, USB_Y + 4, usb_there ? OLED_FILL : OLED_STROKE);
    if (m.usb_w_ok) {
        put_w(s, m.usb_w);
        oled_text_up(TINY, 0, USB_Y + 7, s, OLED_RIGHT, OLED_TOP_CAP);
    }
    lane_h(6, BODY_X0 + 2, USB_Y, usb_there ? LANE_LIVE : linked ? LANE_DEAD : LANE_NONE, 1, 0, 5);
    switch_h(BODY_X0 + 2, USB_Y, m.sw_usb);
    if (usb_flow) {
        /* the chevrons only along the top: a solid wire turns the corner and goes down to the node */
        lane_h(BODY_X0 + 13, NODE_X - 4, USB_Y, LANE_FLOW, 1, phase, 5);
        oled_line_h(USB_Y, NODE_X - 3, NODE_X, OLED_FILL);
        oled_line_v(NODE_X, USB_Y, AXIS_Y - 2, OLED_FILL);
    } else {
        lane_h(BODY_X0 + 13, NODE_X, USB_Y, usb_mode, 1, phase, 5);
        lane_v(NODE_X, USB_Y + 1, AXIS_Y - 2, usb_mode, 1, phase, 3);
    }
    /* the node, and the dock switch under it down to the contact pads */
    oled_rect(NODE_X - 1, AXIS_Y - 1, NODE_X + 1, AXIS_Y + 1, OLED_FILL);
    lane_v(NODE_X, AXIS_Y + 2, DOCK_SW_Y, node, -1, 0, 4);
    switch_v(NODE_X, DOCK_SW_Y, m.sw_dock);
    oled_dot(NODE_X, BODY_Y1, OLED_FILL);
    /* the pads, down to the dock's contacts (row BODY_Y1 + 3): only while docked, the connection */
    if (docked) {
        oled_rect(NODE_X - 2, BODY_Y1 + 1, NODE_X + 2, BODY_Y1 + 2, OLED_FILL);
        oled_rect(NODE_X - 12, BODY_Y1 + 1, NODE_X - 8, BODY_Y1 + 2, OLED_FILL);
    }
    /* the SC8815 and the supercap towards the rear: charging moves the energy left, the boost right */
    int d = m.sc == SC_CHARGE ? -1 : m.sc == SC_BOOST ? 1 : 0;

    cap_flowing = m.sc == SC_CHARGE && (m.p_cap >= CAP_FLOW_ON_DW || (cap_flowing && m.p_cap > 0));
    bool cap_flow = d != 0 && (m.sc != SC_CHARGE || cap_flowing);

    lane_h(SC_X + 13, NODE_X - 2, AXIS_Y, cap_flow ? LANE_FLOW : node, d, phase, 4);
    oled_dotted = m.sc == SC_STOP || m.sc == SC_UNKNOWN;
    oled_rect(SC_X, AXIS_Y - 5, SC_X + 12, AXIS_Y + 5, OLED_STROKE);
    oled_dotted = false;
    oled_text(TINY, SC_X + 6, AXIS_Y - 3, "SC", OLED_MID, OLED_TOP_CAP);
    lane_h(CAP_X + 24, SC_X - 1, AXIS_Y, cap_flow ? LANE_FLOW : linked ? LANE_LIVE : LANE_NONE, d, phase, 4);
    oled_rect(CAP_X, AXIS_Y - 5, CAP_X + 22, AXIS_Y + 5, OLED_STROKE);
    oled_line_v(CAP_X + 23, AXIS_Y - 2, AXIS_Y + 2, OLED_FILL);
    if (linked) {
        int n = cap_level(st, 5);

        for (int i = 0; i < 5; i++) {
            int x0 = CAP_X + 2 + i * 4;

            if (i < n) {
                oled_rect(x0, AXIS_Y - 3, x0 + 2, AXIS_Y + 3, OLED_FILL);
            } else if (i == n && m.sc == SC_CHARGE && st->sc_ok) {
                oled_checker(x0, AXIS_Y - 3, x0 + 2, AXIS_Y + 3);
            }
        }
    }
    static const char *const mode_word[] = {
        [SC_UNKNOWN] = "", [SC_CHARGE] = "CHG", [SC_FULL] = "FULL", [SC_BOOST] = "HEAT", [SC_STOP] = "OFF", [SC_FAULT] = "ERR",
    };

    oled_text(TINY, CAP_X + 11, AXIS_Y + 7, mode_word[m.sc], OLED_MID, OLED_TOP_CAP);
    if (linked && m.p_cap != 0) {
        put_w(put_str(s, m.p_cap > 0 ? "+" : ""), m.p_cap);
        oled_text(TINY, SC_X + 6, AXIS_Y + 7, s, OLED_MID, OLED_TOP_CAP);
    }
    /* the heater: the only way to the tip, from the node along the axis through its switch and the cone */
    bool heat_flow = m.sw_heat > 0;

    lane_h(NODE_X + 2, HEAT_SW_X, AXIS_Y, node, 1, 0, 5);  /* the chevrons only after the switch: one run to the tip */
    switch_h(HEAT_SW_X, AXIS_Y, m.sw_heat);
    lane_h(HEAT_SW_X + 11, 111, AXIS_Y, heat_flow ? LANE_FLOW : linked ? LANE_DEAD : LANE_NONE, 1, phase, 5);
    tip_metal(tip_dc);
    /* ---- the dock, its contacts at the box's right end while the iron is in it, and what it can give either way */
    oled_rect(14, BODY_Y1 + 4, NODE_X + 4, 63, OLED_STROKE);
    if (docked) {
        oled_rect(NODE_X - 1, BODY_Y1 + 3, NODE_X + 1, BODY_Y1 + 3, OLED_FILL);
        oled_rect(NODE_X - 11, BODY_Y1 + 3, NODE_X - 9, BODY_Y1 + 3, OLED_FILL);
    }
    bool dock_flow = m.sw_dock > 0 && m.p_in > 0;

    /* the wire follows the station's sensor too: the last reading may still have the lifted iron on the dock's power */
    lane_v(NODE_X, BODY_Y1 + 5, 62, docked && dock_flow ? LANE_FLOW
           : docked && (m.dock == IN_ACTIVE || m.dock == IN_PRESENT) ? LANE_LIVE
           : linked ? LANE_DEAD : LANE_NONE, -1, phase, 4);
    oled_text(TINY, 17, 55, "DOCK", OLED_LEFT, OLED_TOP_CAP);
    put_w(s, m.dock_w_ok ? m.dock_w : dock_can_dw(st));
    oled_text(TINY, NODE_X - 5, 55, s, OLED_RIGHT, OLED_TOP_CAP);
    /* ---- tip watts and time, bottom right */
    if (linked) {
        put_w(put_str(s, "TIP "), m.p_tip);
        oled_text(TINY, 127, 51, s, OLED_RIGHT, OLED_TOP_CAP);
        if (m.t_left_ok) {
            put_time(put_str(s, "LEFT "), m.t_left);
            oled_text(TINY, 127, 58, s, OLED_RIGHT, OLED_TOP_CAP);
        } else if (m.t_full_ok) {
            put_time(put_str(s, "FULL "), m.t_full);
            oled_text(TINY, 127, 58, s, OLED_RIGHT, OLED_TOP_CAP);
        }
    } else {
        oled_text(TINY, 127, 51, nolink_hint(st, "searching"), OLED_RIGHT, OLED_TOP_CAP);
    }
}

/* ---- Graph, Sources: graphs --------------------------------------------------------------------------------------- */

/* The row of t_dc on a graph from lo_dc at row y1 up to hi_dc at row y0, clamped to it. */
static int graph_y(int t_dc, int y0, int y1, int lo_dc, int hi_dc)
{
    return y1 - div_round((clamp(t_dc, lo_dc, hi_dc) - lo_dc) * (y1 - y0), hi_dc - lo_dc);
}

/* The height of a power column: rows at POWER_FULL_DW and above, none at 0. */
static int comb_h(int dw, int rows)
{
    return div_round(min_int(dw, POWER_FULL_DW) * rows, POWER_FULL_DW);
}

/* The same on the square root scale of the budget. */
static int comb_h_sqrt(int dw, int rows)
{
    return isqrt_round((uint32_t)(clamp(dw, 0, BUDGET_FULL_DW) * rows * rows / BUDGET_FULL_DW));
}

/*
 * The temperature line (2 px thick), the setpoint in force dotted, if comb the power comb (16 rows at POWER_FULL_DW)
 * over the last readings, px_per columns each, the newest at x1, from tmin to tmax deg C; a dotted grid every 100 deg C
 * with its labels and a time tick every 10 readings on the row under y1.
 */
static void plot(int x0, int x1, int y0, int y1, int tmin, int tmax, int px_per, bool comb)
{
    unsigned n_max = (unsigned)((x1 - x0) / px_per + 1);
    unsigned n = hist_n(n_max);
    int lo = tmin * 10, hi = tmax * 10;
    char s[8];
    int xa = 0, ya = 0;

    for (int g = 100; g <= 400; g += 100) {
        if (tmin < g && g < tmax) {
            int y = graph_y(g * 10, y0, y1, lo, hi);

            oled_dots_h(x0, x1, y, 4);
            if (y - 7 >= y0) {
                put_int(s, g);
                oled_text(TINY, x0, y - 7, s, OLED_LEFT, OLED_TOP_DIGIT);
            }
        }
    }
    for (unsigned k = 0; k < n_max; k += 10) {
        oled_dot(x1 - (int)k * px_per, y1 + 1, OLED_FILL);
    }
    for (unsigned i = 0; comb && i < n; i++) {
        int x = x1 - (int)(n - 1 - i) * px_per;
        int h = comb_h(hist_at(n, i)->power_dw, 16);

        if (h > 0) {
            oled_line_v(x, y1 - h + 1, y1, OLED_FILL);
        }
    }
    for (unsigned i = 0; i < n; i++) {
        int x = x1 - (int)(n - 1 - i) * px_per;
        int sp = hist_at(n, i)->sp_c;

        if (sp != 0) {
            int y = graph_y(sp * 10, y0, y1, lo, hi);

            for (int dx = 0; dx < px_per; dx++) {
                if (((x + dx) & 3) < 2) {
                    oled_dot(x + dx, y, OLED_FILL);
                }
            }
        }
    }
    for (unsigned i = 0; i < n; i++) {
        int xb = x1 - (int)(n - 1 - i) * px_per;
        int yb = graph_y(hist_at(n, i)->tip_dc, y0, y1, lo, hi);

        if (i != 0) {
            oled_line(xa, ya, xb, yb, OLED_FILL);
            oled_line(xa, ya - 1, xb, yb - 1, OLED_FILL);
        }
        xa = xb;
        ya = yb;
    }
}

/* Without a link: the grid and "waiting for data" over it, or how to take the released iron back. */
static void plot_waiting(const struct st *st)
{
    for (int g = 100; g <= 400; g += 100) {
        oled_dots_h(0, 126, graph_y(g * 10, PLOT_Y0, 62, 0, 4500), 4);
    }
    oled_rect(10, 33, 117, 47, OLED_CLEAR);
    oled_text(SMALL, 64, 37, nolink_hint(st, "waiting for data"), OLED_MID, OLED_TOP_CAP);
}

/*
 * The band of Graph and Sources at row y in font f (MID, or SMALL for Sources, whose band holds the budget words under
 * it): the tip, the setpoint, the power; without a link the user's setpoint.
 */
static void graph_band(const struct st *st, int y, const struct font *f, bool sources)
{
    const struct oled_icon *ic = phase_icon(st->ph);
    int arrow_y = y + (f->digit_h - icon_arrow_r.h) / 2;
    char s[16];
    int x = 0;

    if (ic != 0 && st->ph != PH_NOLINK) {
        oled_bitmap(0, y + (f->digit_h - ic->h) / 2, ic, OLED_FILL);
        x = ic->w + 2;
    }
    if (st->linked) {
        put_tip(s, st);
        x = oled_text(f, x, y, s, OLED_LEFT, OLED_TOP_DIGIT);
        oled_bitmap(x, y, &icon_deg4, OLED_FILL);
        x += 7;
        if (shows_off(st)) {
            off_text(st, f, x + 3, y, OLED_LEFT);
        } else {
            oled_bitmap(x + 2, arrow_y, &icon_arrow_r, OLED_FILL);
            put_int(s, st->sp_shown);
            oled_text(f, x + 7, y, s, OLED_LEFT, OLED_TOP_DIGIT);
        }
        if (sources || st->ph != PH_OFF) {
            put_w(s, st->power_dw);
            oled_text(f, 127, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
        }
    } else {
        bt(0, y, false);
        oled_text(SMALL, 10, y + (f->digit_h - SMALL->cap_h) / 2, phase_name(st), OLED_LEFT, OLED_TOP_CAP);
        put_int(s, st->sp_shown);
        oled_text(f, 127, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
        oled_bitmap(127 - oled_text_width(f, s) - 6, arrow_y, &icon_arrow_r, OLED_FILL);
    }
}

/* Graph: numbers in the band, temperature line + power comb over the last 64 readings, 2 px each */
static void home_graph(const struct st *st)
{
    graph_band(st, 3, MID, false);
    if (st->linked) {
        plot(0, 126, PLOT_Y0, 62, 0, 450, 2, true);
    } else {
        plot_waiting(st);
    }
}

/* Sources: Graph with the budget in the band and the power comb split by source */
static void home_sources(const struct st *st)
{
    const int x0 = 0, x1 = 126, y1 = 62, rows = 20;
    struct model m;

    graph_band(st, 1, SMALL, true);           /* rows 1-8 and 9-14: clear of both edges when READY inverts the band */
    if (!st->linked) {
        plot_waiting(st);
        return;
    }
    char left[24], right[24];

    left[0] = right[0] = '\0';
    model(&m, st);
    budget_words(&m, left, right);
    oled_text(TINY, 0, 9, left, OLED_LEFT, OLED_TOP_CAP);
    oled_text(TINY, 127, 9, right, OLED_RIGHT, OLED_TOP_CAP);
    /* the power comb on a square-root scale, 20 rows for 36 W: solid when the input fed the tip, every other row when
     * the supercap did */
    unsigned n = hist_n(64);

    for (unsigned i = 0; i < n; i++) {
        int xx = x1 - (int)(n - 1 - i) * 2;
        int h = comb_h_sqrt(hist_at(n, i)->power_dw, rows);
        bool cap = hist_at(n, i)->src_cap;

        for (int yy = y1 - h + 1; yy <= y1; yy++) {
            if (!cap || (yy & 1) == 0) {
                oled_dot(xx, yy, OLED_FILL);
            }
        }
    }
    /* what the active input can give, as a dashed level over the comb */
    bool active;
    int can = active_w(&m, &active);

    if (active && (m.usb == IN_ACTIVE ? m.usb_w_ok : m.dock_w_ok)) {
        oled_line_h_dashed(y1 - comb_h_sqrt(can, rows), x0, x1, 3);
    }
    plot(x0, x1, PLOT_Y0, y1, 0, 450, 2, false);
}

/* ---- Trend: number + strip ---------------------------------------------------------------------------------------- */

/*
 * Two lanes, 1 px per reading (128): the temperature auto-scaled to the window (at least 60 C tall, so holding stays
 * flat) with the setpoint dashed, and the power as a comb below, py1 - py0 + 1 rows; the newest reading at x1.
 */
static void strip(int x0, int x1, int y0, int y1, int py0, int py1)
{
    unsigned n = hist_n((unsigned)(x1 - x0 + 1));
    int lo, hi, sp_lo = 0, sp_hi = 0;
    bool sp_any = false;

    if (n == 0) {
        return;
    }
    lo = hi = hist_at(n, 0)->tip_dc;
    for (unsigned i = 0; i < n; i++) {
        int t = hist_at(n, i)->tip_dc;
        int sp = hist_at(n, i)->sp_c * 10;

        lo = t < lo ? t : lo;
        hi = t > hi ? t : hi;
        if (i == 0 || sp > sp_hi) {
            sp_hi = sp;
        }
        if (sp != 0 && (!sp_any || sp < sp_lo)) {
            sp_lo = sp;
            sp_any = true;
        }
    }
    if (!sp_any) {
        sp_lo = hist_at(n, n - 1)->tip_dc;
    }
    lo = (sp_lo < lo ? sp_lo : lo) - 50;
    hi = (sp_hi > hi ? sp_hi : hi) + 50;
    if (hi - lo < 600) {
        int mid = (hi + lo) / 2;

        lo = mid - 300;
        hi = mid + 300;
    }
    int xa = 0, ya = 0;

    for (unsigned i = 0; i < n; i++) {
        int x = x1 - (int)(n - 1 - i);
        int sp = hist_at(n, i)->sp_c;

        if (sp != 0 && (x & 3) < 2) {
            oled_dot(x, graph_y(sp * 10, y0, y1, lo, hi), OLED_FILL);
        }
    }
    for (unsigned i = 0; i < n; i++) {
        int xb = x1 - (int)(n - 1 - i);
        int yb = graph_y(hist_at(n, i)->tip_dc, y0, y1, lo, hi);

        if (i != 0) {
            oled_line(xa, ya, xb, yb, OLED_FILL);
            oled_line(xa, ya - 1, xb, yb - 1, OLED_FILL);
        }
        xa = xb;
        ya = yb;
    }
    for (unsigned i = 0; i < n; i++) {
        int h = comb_h(hist_at(n, i)->power_dw, py1 - py0 + 1);

        if (h > 0) {
            oled_line_v(x1 - (int)(n - 1 - i), py1 - h + 1, py1, OLED_FILL);
        }
    }
    for (int k = 0; k < x1 - x0 + 1; k += 30) {
        oled_dot(x1 - k, py1, OLED_FILL);
    }
}

static void home_trend(const struct st *st)
{
    const int y = 19;
    char s[16];

    band_basic(st);
    if (st->linked) {
        put_tip(s, st);
    } else {
        put_str(s, "---");
    }
    oled_text(HERO_S, 56, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
    if (off_or_nolink(st)) {
        oled_dither(0, y, 57, y + 23);
    }
    oled_bitmap(59, y, &icon_deg4, OLED_FILL);
    oled_text(SMALL, 64, y, unit(st), OLED_LEFT, OLED_TOP_CAP);
    if (shows_off(st)) {
        off_text(st, MID, 127, y, OLED_RIGHT);
    } else {
        oled_bitmap(89, y + 2, &icon_arrow_r, OLED_FILL);
        put_int(s, st->sp_shown);
        oled_text(MID, 127, y, s, OLED_RIGHT, OLED_TOP_DIGIT);
    }
    if (st->linked && st->ph != PH_OFF) {
        put_w(s, st->power_dw);
        oled_text(MID, 127, y + 13, s, OLED_RIGHT, OLED_TOP_DIGIT);
    }
    oled_dots_h(0, 127, 44, 2);
    if (st->linked) {
        strip(0, 127, 47, 57, 59, 63);
    }
}

/* ---- Dial: a 180-degree ring 0..450 C filled up to the tip temperature, setpoint marker, number inside ------------ */

/* The setpoint marker at sp deg C (dial_wedge): a triangle filled by lines from its tip to points along its base. */
static void wedge(int sp)
{
    sp = clamp(sp, 0, DIAL_MAX_C);
    bool right = sp > DIAL_MAX_C / 2;
    const int8_t *w = dial_wedge[right ? DIAL_MAX_C - sp : sp];
    int sx = right ? -1 : 1;
    int tx = DIAL_CX + sx * w[0], ty = DIAL_CY - w[1];
    int ax = DIAL_CX + sx * w[2], ay = DIAL_CY - w[3];
    int bx = DIAL_CX + sx * w[4], by = DIAL_CY - w[5];

    for (int k = 0; k <= 16; k++) {
        oled_line(tx, ty, ax + div_round((bx - ax) * k, 16), ay + div_round((by - ay) * k, 16), OLED_FILL);
    }
}

/* The ring: lit from 0 up to tip_dc, a dotted outer edge for the rest, radial gaps every 50 C (dial_ring). */
static void ring(int tip_dc, bool linked)
{
    int d = clamp(tip_dc, 0, DIAL_MAX_C * 10);
    unsigned k = 0;

    for (int y = DIAL_CY - DIAL_RO; y <= DIAL_CY; y++) {
        for (int x = DIAL_CX - DIAL_RO; x <= DIAL_CX + DIAL_RO; x++) {
            int dx = x - DIAL_CX, dy = DIAL_CY - y;
            int r2 = dx * dx + dy * dy;

            if (r2 < DIAL_RI * DIAL_RI || r2 > DIAL_RO * DIAL_RO + DIAL_RO) {
                continue;
            }
            unsigned lit_from = dial_ring[k++];

            if (lit_from == DIAL_RING_GAP) {
                continue;
            }
            if (linked && (unsigned)d >= lit_from) {
                oled_dot(x, y, OLED_FILL);
            } else if (r2 >= (DIAL_RO - 1) * (DIAL_RO - 1) && ((x + y) & 1) == 0) {
                oled_dot(x, y, OLED_FILL);
            }
        }
    }
}

static void home_dial(const struct st *st)
{
    char s[16];
    int sp;

    band_basic(st);
    ring(st->linked ? st->tip_dc : 0, st->linked);
    if (st->ph == PH_OFF) {
        oled_dither(0, BAND_H, 127, 63);
    }
    /* the setpoint in force: a wedge just inside the ring, pointing at it */
    sp = st->linked && st->ph != PH_OFF ? st->sp_force : st->ph != PH_OFF ? st->sp_user : 0;
    if (sp != 0) {
        wedge(sp);
    }
    if (st->linked) {
        put_tip(s, st);
    } else {
        put_str(s, "---");
    }
    /* the number stands clear of the ring and the wedge, which reach it below about 160 C */
    oled_text_clear_around(HERO_S, DIAL_CX, 41, s, OLED_MID, OLED_TOP_DIGIT);
    oled_text(HERO_S, DIAL_CX, 41, s, OLED_MID, OLED_TOP_DIGIT);
    if (off_or_nolink(st)) {
        oled_dither(34, 41, 94, 63);
    }
    /* bottom corners, outside the ring: power left, the user's setpoint right (Boost Temp while the iron boosts) */
    if (st->linked && st->ph != PH_OFF) {
        put_str(put_int(s, div_round(st->power_dw, 10)), "W");
        oled_text(SMALL, 0, 56, s, OLED_LEFT, OLED_TOP_CAP);
    }
    if (shows_off(st)) {
        off_text(st, SMALL, 127, 56, OLED_RIGHT);
    } else {
        put_int(s, st->sp_shown);
        oled_text(SMALL, 127, 56, s, OLED_RIGHT, OLED_TOP_CAP);
        oled_text(TINY, 127, 49, "SET", OLED_RIGHT, OLED_TOP_DIGIT);
    }
}

/* ---- Charge: the supercapacitor's level as one big battery, the tip temperature large inside it ------------------- */
/*
 * For reading across the bench: the battery fills the cyan rows, lit in fifths by the level Power flow's supercap shows
 * (cap_level() of 5); the tip's digits stand in it, dark where it is lit. The band has the common phase word (OFF with
 * the heat off, where Power flow says COLD or COOLING) and, as the band of Power flow, the charging bolt and the user's
 * setpoint (OFF in its place with the heat off); no voltage and no small battery: the big one shows the level.
 */

#define CHG_X1          122             /* the battery's body: columns 0..CHG_X1, rows CHG_Y0..63, a 2 px outline */
#define CHG_Y0          18
#define CHG_IN_X0       4               /* the inside the level lights, 2 px clear of the outline: 5 x 23 columns */
#define CHG_IN_X1       118
#define CHG_IN_Y0       22
#define CHG_IN_Y1       59
#define CHG_CELLS       5

static void home_charge(const struct st *st)
{
    const int y = 26;                   /* the digits' top: centred on the inside, rows 26..55 */
    const char *u = unit(st);
    char s[16];

    band_ends(st);
    if (charging(st)) {
        oled_bitmap(76, 4, &icon_bolt, OLED_FILL);
    }
    if (shows_off(st)) {
        off_text(st, MID, 117, 3, OLED_RIGHT);
    } else {
        put_int(s, st->sp_shown);
        oled_text(MID, 117, 3, s, OLED_RIGHT, OLED_TOP_DIGIT);
        oled_bitmap(117 - oled_text_width(MID, s) - 5, 5, &icon_arrow_r, OLED_FILL);
    }
    /* the body, dotted while the level is not known, a 1 px corner cut off it, and the terminal on the right */
    oled_dotted = !st->linked || !st->sc_ok;
    oled_rrect(0, CHG_Y0, CHG_X1, 63);
    oled_rect(1, CHG_Y0 + 1, CHG_X1 - 1, 62, OLED_STROKE);
    oled_rect(CHG_X1 + 1, 32, CHG_X1 + 4, 49, OLED_FILL);
    oled_dotted = false;
    /* the tip and its unit centred on the inside, the digits dimmed as Classic's */
    if (st->linked) {
        put_tip(s, st);
    } else {
        put_str(s, "---");
    }
    int w = oled_text_width(HERO, s);
    int x = (CHG_IN_X0 + CHG_IN_X1 + 1 - (w + 8 + oled_text_width(MID, u))) / 2;

    oled_text(HERO, x, y, s, OLED_LEFT, OLED_TOP_DIGIT);
    if (off_or_nolink(st)) {
        oled_dither(x, y, x + w, y + 29);
    }
    oled_bitmap(x + w + 3, y, &icon_deg4, OLED_FILL);
    oled_text(MID, x + w + 8, y, u, OLED_LEFT, OLED_TOP_CAP);
    /* the level: what is drawn inside turns over, so the digits stay readable on it */
    int n = st->linked ? cap_level(st, CHG_CELLS) : 0;
    int lit_to = CHG_IN_X0 + n * (CHG_IN_X1 - CHG_IN_X0 + 1) / CHG_CELLS - 1;

    if (n > 0) {
        oled_rect(CHG_IN_X0, CHG_IN_Y0, lit_to, CHG_IN_Y1, OLED_XOR);
    }
}

/* ---- the screen --------------------------------------------------------------------------------------------------- */

bool home_station_animated(const struct station_link *link)
{
    return link->linked && station_settings.screen == SCREEN_FLOW;
}

void home_station_draw(const struct station_link *link, bool heat_on, int sp_shown, bool show_work, bool no_pd,
                       unsigned anim)
{
    struct st st;

    state(&st, link, heat_on, sp_shown, show_work, no_pd);
    switch (station_settings.screen) {
    case SCREEN_CLASSIC:
        home_classic(&st);
        break;
    case SCREEN_BUDGET:
        home_budget(&st);
        break;
    case SCREEN_DIAL:
        home_dial(&st);
        break;
    case SCREEN_GRAPH:
        home_graph(&st);
        break;
    case SCREEN_SOURCES:
        home_sources(&st);
        break;
    case SCREEN_TREND:
        home_trend(&st);
        break;
    case SCREEN_CHARGE:
        home_charge(&st);
        break;
    default:
        home_flow(&st, anim);
        break;
    }
    /* READY: the band glows solid yellow with dark letters for as long as the tip is at the setpoint */
    if (st.ph == PH_READY) {
        oled_rect(0, 0, OLED_WIDTH - 1, BAND_H - 1, OLED_XOR);
    }
}

#endif
