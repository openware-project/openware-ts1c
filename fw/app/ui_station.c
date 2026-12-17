/*
 * The station's user interface: the home screen (home_station.c, one of eight layouts picked by the Screen item), the
 * menu, and the encoder and the buttons. At start the panel shows the OpenWare logo (logo.c) until 2 s after the main
 * loop starts. A station without an iron of its own shows the dock screen (logo.c) in place of the home screen; an iron
 * put in the dock turns its arrow into a waiting sign, and the home screen comes once the iron has passed the check and
 * its first reading is in.
 *
 * The controls, after the stock station's (docs/station.md 3.4): the encoder moves the target temperature (Work Temp
 * of the settings) by Temp Step a step, in the unit of Temp Unit; at every step, if the iron is heating, the target is
 * written to it over Bluetooth (the link sends the newest one with its next line); with the heat off the home screen shows the target for 2 s where it shows
 * OFF. A short press of button A turns the heat off (writes 0) or on (writes the target). Taking the iron out of the dock turns the heat on with the target if it is off. Neither
 * turns it on while neither the station's USB-C source (pd_source_hv()) nor the iron's (its telemetry word PD_HV) offers
 * PD above 5 V and No-PD Heat is Off: the home screen shows NO PD for 2 s where it shows OFF.
 *
 * The encoder is decoded in the TMR2 interrupt, 1 kHz, so that no step is lost while the main loop draws a frame; the
 * main loop takes the steps it has counted. The buttons are polled from the main loop. A button held past the long
 * press steps as the encoder, A down and B up, at once and every 500 ms after, for the first stations, whose encoders
 * lose steps; the steps of a held B do not go round the home screens, and a press that woke the station makes none.
 * A press of B in which the encoder turns the home screen makes no hold steps: those made before the turn are undone.
 *
 * At home, while B is held, the encoder goes round the home screens (the Screen item, saved as from the menu) and leaves
 * the target alone, the hold's steps of that B included; that B's release opens no menu.
 *
 * Three short presses of B in a row (each shorter than 525 ms, not a hold that stepped, a turn of the view or a wake-up),
 * each begun within 200 ms of the release before it (the gap of the iron's series, heat.c), release the paired iron, the stock's "Long press B to disconnect" (pair_station_release(): no link to
 * it until three presses again, an iron put in the dock or a reset), or take it back; the presses act as they do, and
 * the home screen shows after the third.
 *
 * Button B opens the menu: the stock station's items (docs/station.md 1.7) without Language and the disconnect, with
 * the Boost Temp, Screen, No-PD Heat, Beep Start, Beep Ready, Beep Low, PD, Mobile app and Reset items added; the navigation is not the stock's. The menu has two modes. In the list the encoder moves the
 * selection, one item a click, stopping at the first and the last; A starts editing the selected item, B goes home.
 * While editing, the encoder changes the value of the item at once, and A or B go back to the list with the same item
 * selected; Versions, PD and Mobile app have no value, A shows their page instead. Reset shows No or Yes (+ Yes, - No):
 * leaving it with A or B on Yes sets every setting to its default and forgets the paired iron. 10 s without input go
 * home from either mode, except on the Mobile app page, and leave Reset as it was. Every change
 * is saved (settings_station.c); a change of Preheat Temp or Boost Temp is also sent to the iron at once
 * (ble_station_send_settings(); the link sends the newest values with its next line); Idle Time, Idle Temp and Sleep Time stay on the station, which counts them (below). The temperatures are kept in deg C; in deg F the encoder steps
 * a deg F copy of each, so that a step of 1 deg F is not lost in the rounding. The menu is a list of four rows with
 * their values, a caret on the selected one and a scroll bar; the row being edited has its value between turn marks
 * and a dotted underline; "saved" in the band once a change is saved, and the ceiling named in place of the next row
 * when raising a temperature stops at the one above it, both until the next input. The Versions page shows the
 * hardware and firmware: the Miniware loader's version and this build's id on the station, the iron's build id while
 * linked. The PD page has two views, switched by the encoder while it is open (+ the iron's, - the station's; it opens on
 * the station's), named in the band (STATION PD, IRON PD): the state of the station's USB-C power source
 * (pd_status_get()), or of the iron's (the snapshot of its PD that the link carries); it redraws every 250 ms while open.
 * The Mobile app page is the whole screen: the QR code of the phone app's address (qr.c) on the left, the title and a hint
 * on the right; it stays until A or B, so that there is time to aim the phone.
 *
 * The station counts from the docking, the lift and every input at it, and out of the dock also from the moment the iron
 * stops heating: the count does not run out of the dock while the iron heats there. In the dock, after Idle Time it
 * sends the iron Idle Temp in place of Preheat Temp when it is lower. After Sleep Time, in the dock or out of it, it
 * sleeps: the heat off, the display off and the sleep in the dock word, so the iron's LED goes out. Asleep, a press or a
 * click only wakes it; the docking wakes it, the lift wakes it and, as always, turns the heat on; an iron heating out of
 * the dock wakes it too (one that comes back into the link heating: with the link up its button leaves the heat to the
 * station).
 *
 * The iron turns its heat off when the link is lost. When the link is lost while the iron heats out of the dock and is
 * back within 10 s, the iron still out of the dock and not heating, the station writes it Work Temp again, with the
 * same PD check as A and the lift; an input or the docking in between cancels it, and so do the 10 s, so that an iron
 * carried off and turned on later does not start heating by itself.
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "ble_station.h"
#include "buzzer_station.h"
#include "dock_station.h"
#include "fonts.h"
#include "home_station.h"
#include "icons.h"
#include "logo.h"
#include "oled.h"
#include "pair_station.h"
#include "pd.h"
#include "qr.h"
#include "settings_station.h"
#include "ui_station.h"
#include "version.h"

#define PIN_KEY_A           (1u << 0)   /* the buttons and the encoder phases: inputs with pull-ups, pressed = 0 */
#define PIN_KEY_B           (1u << 1)
#define PIN_ENC_A           (1u << 5)
#define PIN_ENC_B           (1u << 6)

#define DEBOUNCE_TICKS      32u         /* TMOS_GetSystemClock() ticks of 625 us: 20 ms */
#define LONG_PRESS_TICKS    840u        /* 525 ms: the stock's threshold of a long press */
#define HOLD_STEP_TICKS     800u        /* 500 ms: a button held past LONG_PRESS_TICKS steps as the encoder this often */
#define MENU_TIMEOUT_TICKS  16000u      /* 10 s without input in the menu go home, except on the Mobile app page */
#define ANIM_TICKS          400u        /* 250 ms: the redraw tick of an animated home screen */
#define SHOW_TICKS          3200u       /* 2 s: with the heat off, the target shows this long after the last step */
#define RESET_X0            30          /* the note after Reset: its frame, rows 22..53, below the yellow band */
#define RESET_Y0            22
#define RESET_X1            95
#define RESET_Y1            53
#define RESET_SHADOW        2
#define LOGO_MS             2000u       /* the start screen shows the logo this long after the main loop starts */
#define SAMPLE_TICKS        1600u       /* 1 s: the history takes one reading a second, however often the telemetry comes */
#define RESUME_TICKS        16000u      /* 10 s: an iron whose link was lost while it heated out of the dock and is back within this gets the heat again */
#define ENC_TMR_CLK         (F_SYS_HZ / 1000u)  /* TMR2 period: the encoder is sampled at 1 kHz */
#ifndef LOADER_VERSION_ADDR             /* the browser emulator points it and the NVIC registers at buffers (tools/emulator/overrides.h) */
#define LOADER_VERSION_ADDR 0x1004u     /* the Miniware loader's version string, "1.80" */
#endif

#ifndef NVIC_ISER
#define NVIC_ISER           (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR           (*(volatile uint32_t *)0xE000E280u)
#endif
#define BACKLIGHT_CONTRAST  25          /* contrast = Back Light x 25 */

#define SERIES_GAP_TICKS    320u        /* 200 ms: the longest gap between two presses of a series (heat.c's BUTTON_GAP_TICKS) */
#define SERIES_PRESSES      3u          /* presses of B in a series that release the paired iron or take it back */

#define LOW_VBAT_MV         2980        /* the iron's own low-charge threshold (REG_LOW_MV in heat.c): the Beep Low level */
#define LOW_REARM_MV        3080        /* the supercapacitor's average from this up arms Beep Low again */

#define MENU_ROWS           4           /* rows of the menu list under the band, MENU_ROW_H pixels each from MENU_Y */
#define MENU_Y              16          /* the first row under the yellow band (rows 0..15) */
#define MENU_ROW_H          12

static uint32_t shown_seq;
static uint32_t sampled_seq;            /* link->seq of the last reading looked at for the history */
static uint32_t sample_at;              /* the next reading from this tick on goes into the history */
static bool redraw;
static bool iron_docked;                /* dock_station_iron_in() at the last poll */
static bool iron_ours_docked;           /* pair_station_docked() at the last poll */
static unsigned dock_shown;             /* dock_state() at the last poll */
static bool pair_wait;                  /* the iron was paired in this stay in the dock and no reading of it came yet */
static bool released_shown;             /* pair_station_released() at the last poll */
static unsigned anim;                   /* the chevrons' phase of the home screen */
static bool show_target;                /* heat off: the home screen shows Work Temp until show_until */
static uint32_t show_until;
static bool show_nopd;                  /* heat off: the home screen shows NO PD until nopd_until */
static uint32_t nopd_until;
static bool show_reset;                 /* after Reset: the home screen shows "Settings reset" until reset_until */
static uint32_t reset_until;
static uint32_t anim_at;                /* the next redraw tick */
static bool logo_on;                    /* the start screen is up, from ui_station_init() until LOGO_MS */
static uint32_t count_since_ms;         /* SysTick ms the count of Idle Time and Sleep Time runs from (count_restart()) */
static bool dock_idle;                  /* docked and Idle Time is up, asleep too: the iron holds Idle Temp if it is the lower */
static bool asleep;                     /* Sleep Time is up: the heat and the display are off, until an input, the docking, the lift or the heat */
static bool input_seen;                 /* an input at the station since the last poll */
static bool link_seen;                  /* link->linked at the last poll */
static bool heat_seen;                  /* heat_on() at the last poll */
static bool resume_heat;                /* the link was lost while the iron heated out of the dock: its return before resume_until turns the heat on again */
static uint32_t resume_until;

/* The first TEMP_CHAIN temperatures, in this order, are each at most the one before; Boost and Idle stand apart from them. */
enum temp { TEMP_WORK, TEMP_PREHEAT, TEMP_BOOST, TEMP_IDLE, TEMP_COUNT };
#define TEMP_CHAIN          TEMP_BOOST

enum item {
    ITEM_HOME = -1,
    ITEM_WORK, ITEM_BOOST, ITEM_PREHEAT, ITEM_IDLE_TIME, ITEM_IDLE_TEMP, ITEM_SLEEP_TIME, ITEM_UNIT, ITEM_STEP,
    ITEM_LIGHT, ITEM_SCREEN, ITEM_NOPD, ITEM_BEEP_START, ITEM_BEEP_READY, ITEM_BEEP_LOW, ITEM_PD, ITEM_VERSIONS, ITEM_APP, ITEM_RESET, ITEM_COUNT
};

static const char *const item_label[ITEM_COUNT] = {
    [ITEM_WORK] = "Work Temp", [ITEM_BOOST] = "Boost Temp", [ITEM_PREHEAT] = "Preheat Temp",
    [ITEM_IDLE_TIME] = "Idle Time", [ITEM_IDLE_TEMP] = "Idle Temp", [ITEM_SLEEP_TIME] = "Sleep Time",
    [ITEM_UNIT] = "Temp Unit",
    [ITEM_STEP] = "Temp Step", [ITEM_LIGHT] = "Back Light", [ITEM_SCREEN] = "Screen",
    [ITEM_NOPD] = "No-PD Heat", [ITEM_BEEP_START] = "Beep Start", [ITEM_BEEP_READY] = "Beep Ready",
    [ITEM_BEEP_LOW] = "Beep Low", [ITEM_PD] = "PD", [ITEM_VERSIONS] = "Versions", [ITEM_APP] = "Mobile app",
    [ITEM_RESET] = "Reset",
};

/* The settings of the text commands (enum ui_set) are the menu's first items, in its order. */
_Static_assert(ITEM_WORK == (int)UI_SET_WORK && ITEM_BOOST == (int)UI_SET_BOOST && ITEM_PREHEAT == (int)UI_SET_PREHEAT
               && ITEM_IDLE_TIME == (int)UI_SET_IDLE_TIME && ITEM_IDLE_TEMP == (int)UI_SET_IDLE_TEMP
               && ITEM_SLEEP_TIME == (int)UI_SET_SLEEP_TIME && ITEM_UNIT == (int)UI_SET_UNIT && ITEM_STEP == (int)UI_SET_STEP
               && ITEM_LIGHT == (int)UI_SET_LIGHT && ITEM_SCREEN == (int)UI_SET_SCREEN && ITEM_NOPD == (int)UI_SET_NOPD
               && ITEM_BEEP_START == (int)UI_SET_BEEP_START && ITEM_BEEP_READY == (int)UI_SET_BEEP_READY
               && ITEM_BEEP_LOW == (int)UI_SET_BEEP_LOW && UI_SET_COUNT == UI_SET_BEEP_LOW + 1, "the settings' items");

static int menu_item = ITEM_HOME;       /* the selected item, ITEM_HOME outside the menu */
static bool menu_edit;                  /* the selected item is being edited, on Versions, PD and Mobile app its page shown; never at home */
static bool pd_iron;                    /* the PD page shows the iron's PD, not the station's */
static bool reset_yes;                  /* the Reset item being edited is turned to Yes: leaving it resets */
static uint32_t menu_until;             /* home at this time */
static bool menu_saved;                 /* the last change has been saved, no input since */
static bool menu_capped;                /* the last Preheat Temp step stopped at Work Temp, no input since */
static uint16_t *const temp_c[TEMP_COUNT] = {
    &station_settings.work_c, &station_settings.preheat_c, &station_settings.boost_c, &station_settings.idle_c,
};
static int temp_f[TEMP_COUNT];          /* the temperatures in deg F; the one the encoder steps while Temp Unit is deg F */

enum { KEY_A, KEY_B, KEY_COUNT };

struct key {
    uint32_t pin;
    bool pressed;                       /* debounced */
    bool raw;                           /* the last reading */
    uint32_t raw_since;
    uint32_t pressed_since;
    bool woke;                          /* this press woke the sleeping station: its release does nothing, nor does its hold */
    uint32_t step_at;                   /* held: TMOS ticks of its next hold step, as the encoder's, A -1, B +1 */
    bool forced;                        /* :SYST:KEY holds it down until forced_until, whatever the pin reads */
    uint32_t forced_until;
};

static struct key keys[KEY_COUNT] = { [KEY_A] = { .pin = PIN_KEY_A }, [KEY_B] = { .pin = PIN_KEY_B } };
static unsigned enc_state;              /* (PA5 << 1) | PA6; TMR2_IRQHandler only, after ui_station_init() */
static int enc_count;                   /* transitions since the last detent, + forward; TMR2_IRQHandler only */
static volatile int32_t enc_steps;      /* steps counted by TMR2_IRQHandler, + clockwise; only it writes */
static int32_t enc_taken;               /* the part of enc_steps the main loop has acted on */
static bool b_turned;                   /* the encoder changed the home screen while B was held: its release opens no menu */
static bool hold_step;                  /* encoder_step() runs for a held button, not for the encoder */
static uint16_t b_work_c;               /* Work Temp at B's press: back to it if the encoder turns the home screen in that press */
static int b_work_f;
static unsigned b_series;               /* presses of B in the series so far (b_released()) */
static uint32_t b_up_at;                /* the last release of B */

/* True once the time now is at or past t (ticks of TMOS_GetSystemClock(), wrap-safe). */
static bool reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static int clamp_int(int v, int min, int max)
{
    return v < min ? min : v > max ? max : v;
}

static int c_to_f(int c)
{
    return (c * 9 + 2) / 5 + 32;
}

static int f_to_c(int f)
{
    return ((f - 32) * 5 + 4) / 9;
}

/* A temperature of deg C c in the shown unit. */
static int shown_temp(int c)
{
    return station_settings.fahrenheit ? c_to_f(c) : c;
}

/* The temperature the menu item sets. */
static enum temp item_temp(int item)
{
    switch (item) {
    case ITEM_BOOST:
        return TEMP_BOOST;
    case ITEM_PREHEAT:
        return TEMP_PREHEAT;
    case ITEM_IDLE_TEMP:
        return TEMP_IDLE;
    default:
        return TEMP_WORK;
    }
}

/* The temperature i as the user set it, in the shown unit. */
static int temp_shown(enum temp i)
{
    return station_settings.fahrenheit ? temp_f[i] : *temp_c[i];
}

/*
 * Moves the temperature i one Temp Step up or down in the shown unit, within the stock's limits; raising stops at the
 * temperature above it, lowering takes the ones below down with it (Boost and Idle have neither). Then the unit that was not stepped is brought in line.
 * true if raising stopped at the temperature above.
 */
static bool temp_step(enum temp i, int dir)
{
    bool f = station_settings.fahrenheit;
    bool stopped = false;
    int v[TEMP_COUNT];
    int n;

    for (unsigned j = 0; j < TEMP_COUNT; j++) {
        v[j] = temp_shown((enum temp)j);
    }
    n = clamp_int(v[i] + dir * station_settings.step, shown_temp(SET_TEMP_MIN_C), shown_temp(SET_TEMP_MAX_C));
    if (i > TEMP_WORK && i < TEMP_CHAIN && n > v[i - 1]) {
        n = v[i - 1];
        stopped = true;
    }
    v[i] = n;
    for (unsigned j = i + 1u; j < TEMP_CHAIN; j++) {
        v[j] = v[j] > n ? n : v[j];
    }
    for (unsigned j = 0; j < TEMP_COUNT; j++) {
        if (f) {
            temp_f[j] = v[j];
            *temp_c[j] = (uint16_t)clamp_int(f_to_c(v[j]), SET_TEMP_MIN_C, SET_TEMP_MAX_C);
        } else {
            *temp_c[j] = (uint16_t)v[j];
            temp_f[j] = c_to_f(v[j]);
        }
    }
    return stopped;
}

/* The iron heats, or will once the write on its way lands. */
static bool heat_on(const struct station_link *link)
{
    return link->linked && (link->write_busy ? link->write_c != 0 : link->tel[TS1C_TEL_SETPOINT_C] != 0);
}

/*
 * The iron works to Boost Temp now (its button held out of the dock): the setpoint it works to is Boost Temp and not
 * its user's. The home screen then shows Boost Temp where Work Temp stands.
 */
static bool iron_boosting(const struct station_link *link)
{
    int32_t sp = link->tel[TS1C_TEL_REG_SP_C];

    /* heat_on(): the heat just turned off keeps Work Temp where OFF would be until the telemetry catches up */
    return heat_on(link) && !dock_station_iron_in() && sp != 0 && sp == station_settings.boost_c
           && sp != link->tel[TS1C_TEL_SETPOINT_C];
}

/*
 * The heat may be turned on: the station's USB-C source offers PD above 5 V, or the iron's own does (its telemetry, while
 * linked), or No-PD Heat is On. If not, the home screen shows NO PD for 2 s where it shows OFF.
 */
static bool heat_may_start(uint32_t now)
{
    const struct station_link *link = ble_station_link();

    if (station_settings.nopd_heat || pd_source_hv() || (link->linked && link->tel[TS1C_TEL_PD_HV] != 0)) {
        return true;
    }
    show_target = false;
    show_nopd = true;
    nopd_until = now + SHOW_TICKS;
    redraw = true;
    return false;
}

static char *put_str(char *s, const char *t)
{
    while (*t != '\0') {
        *s++ = *t++;
    }
    *s = '\0';
    return s;
}

/* Appends the decimal v to s, which it returns advanced to the end, and ends the string. */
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

/* a / b rounded to the nearest, for a >= 0, b > 0. */
static int div_round(int a, int b)
{
    return (a + b / 2) / b;
}

/* The On/Off setting of the menu item: No-PD Heat and the beeps. */
static uint8_t *item_flag(int item)
{
    switch (item) {
    case ITEM_BEEP_START:
        return &station_settings.beep_start;
    case ITEM_BEEP_READY:
        return &station_settings.beep_ready;
    case ITEM_BEEP_LOW:
        return &station_settings.beep_low;
    default:
        return &station_settings.nopd_heat;
    }
}

/* How the value of a menu item is shown: a temperature (the degree sign and the unit after it), the unit itself, plain. */
enum value_kind { VALUE_NONE, VALUE_DEGREE, VALUE_UNIT, VALUE_PLAIN };

/* The value of the menu item as text: temperatures and Temp Step as numbers, the times as m:ss. */
static enum value_kind item_value(int item, char *text)
{
    const struct station_settings *set = &station_settings;
    unsigned v;

    switch (item) {
    case ITEM_WORK:
    case ITEM_BOOST:
    case ITEM_PREHEAT:
    case ITEM_IDLE_TEMP:
        put_uint(text, (unsigned)temp_shown(item_temp(item)));
        return VALUE_DEGREE;
    case ITEM_IDLE_TIME:
    case ITEM_SLEEP_TIME:
        v = item == ITEM_IDLE_TIME ? set->idle_s : set->sleep_s;
        text = put_uint(text, v / 60u);
        *text++ = ':';
        *text++ = (char)('0' + v % 60u / 10u);
        *text++ = (char)('0' + v % 10u);
        *text = '\0';
        return VALUE_PLAIN;
    case ITEM_UNIT:
        put_str(text, set->fahrenheit ? "F" : "C");
        return VALUE_UNIT;
    case ITEM_STEP:
        put_uint(text, set->step);
        return VALUE_DEGREE;
    case ITEM_LIGHT:
        put_uint(text, set->backlight);
        return VALUE_PLAIN;
    case ITEM_SCREEN:
        put_str(text, home_station_names[set->screen]);
        return VALUE_PLAIN;
    case ITEM_NOPD:
    case ITEM_BEEP_START:
    case ITEM_BEEP_READY:
    case ITEM_BEEP_LOW:
        put_str(text, *item_flag(item) ? "On" : "Off");
        return VALUE_PLAIN;
    case ITEM_RESET:
        put_str(text, reset_yes ? "Yes" : "No");
        return VALUE_PLAIN;
    default:
        *text = '\0';
        return VALUE_NONE;
    }
}

/* "saved" with a tick, right-aligned at x_right. */
static void saved_mark(int x_right, int y)
{
    oled_text(&font_x5x7, x_right, y + 1, "saved", OLED_RIGHT, OLED_TOP_DIGIT);
    oled_bitmap(x_right - oled_text_width(&font_x5x7, "saved") - 9, y, &icon_check, OLED_FILL);
}

/* "vX.Y.Z" of a version_word() at s, a "+" after it for a build that is not exactly a tagged release; ends the string. */
static char *put_version(char *s, uint32_t word)
{
    s = version_put(s, word);
    if ((word & TS1C_VERSION_DEV) != 0) {
        *s++ = '+';
        *s = '\0';
    }
    return s;
}

/* Versions: its row on top, under it the hardware and firmware: the Miniware loader and this build, the iron's build. */
static void draw_versions(const struct station_link *link)
{
    const struct font *small = &font_ter12b;
    const char *loader = (const char *)LOADER_VERSION_ADDR;
    char text[24];
    char *end;

    oled_bitmap(0, MENU_Y + 3, &icon_arrow_r, OLED_FILL);
    oled_text(small, 6, MENU_Y + 2, item_label[ITEM_VERSIONS], OLED_LEFT, OLED_TOP_CAP);
    oled_text(small, 6, MENU_Y + MENU_ROW_H + 2, "HW / FW", OLED_LEFT, OLED_TOP_CAP);
    end = put_str(text, "S: ");
    for (unsigned i = 0; i < 3; i++) {
        *end++ = loader[i];
    }
    *end++ = ' ';
    put_version(end, version_word());
    oled_text(small, 6, MENU_Y + 2 * MENU_ROW_H + 2, text, OLED_LEFT, OLED_TOP_CAP);
    end = put_str(text, "P: ");
    if (link->linked) {
        put_version(end, (uint32_t)link->tel[TS1C_TEL_VERSION]);
    } else {
        put_str(end, "--");
    }
    oled_text(small, 6, MENU_Y + 3 * MENU_ROW_H + 2, text, OLED_LEFT, OLED_TOP_CAP);
}

#define QR_MODULE_PX        2           /* pixels a side of a QR module, and of the quiet zone around the code */
#define QR_TEXT_X           66          /* the text right of the code, which with its quiet zone is 62 pixels square */

/*
 * The Mobile app page, the whole screen: the QR code lit on dark in normal polarity (the light modules and the quiet zone
 * lit, the dark modules cleared), its title in the yellow band and a hint under it. The modules are on even rows, so the
 * glass stripe between rows 15 and 16 falls between two module rows.
 */
static void draw_app_page(void)
{
    const int side = (QR_SIZE + 2) * QR_MODULE_PX;

    oled_rect(0, 0, side - 1, side - 1, OLED_FILL);
    for (int r = 0; r < QR_SIZE; r++) {
        for (int c = 0; c < QR_SIZE; c++) {
            if (qr_rows[r] >> c & 1u) {
                int x = (c + 1) * QR_MODULE_PX;
                int y = (r + 1) * QR_MODULE_PX;

                oled_rect(x, y, x + QR_MODULE_PX - 1, y + QR_MODULE_PX - 1, OLED_CLEAR);
            }
        }
    }
    oled_text(&font_ter12b, QR_TEXT_X, 4, item_label[ITEM_APP], OLED_LEFT, OLED_TOP_CAP);
    oled_text(&font_x5x7, QR_TEXT_X, 24, "Scan with", OLED_LEFT, OLED_TOP_CAP);
    oled_text(&font_x5x7, QR_TEXT_X, 34, "the phone", OLED_LEFT, OLED_TOP_CAP);
}

/* v, in thousandths, with at most two decimals and without trailing zeros: 3000 is "3", 3250 "3.25", 1500 "1.5". */
static char *put_milli(char *s, uint32_t v)
{
    unsigned hundredths = v % 1000u / 10u;

    s = put_uint(s, v / 1000u);
    if (hundredths != 0) {
        *s++ = '.';
        *s++ = (char)('0' + hundredths / 10u);
        if (hundredths % 10u != 0) {
            *s++ = (char)('0' + hundredths % 10u);
        }
        *s = '\0';
    }
    return s;
}

/* A source PDO as text: a fixed one "9V 3A", a PPS one "PPS 3.3-21V 3A", the other kinds by name. */
static char *put_pdo(char *s, uint32_t pdo)
{
    switch (pd_pdo_kind(pdo)) {
    case PD_PDO_FIXED:
        s = put_milli(s, pd_pdo_mv(pdo));
        s = put_str(s, "V ");
        s = put_milli(s, pd_pdo_ma(pdo));
        return put_str(s, "A");
    case PD_PDO_AUGMENTED:
        if (((pdo >> 28) & 3u) != 0) {
            return put_str(s, "AVS");
        }
        s = put_str(s, "PPS ");
        s = put_milli(s, (pdo >> 8 & 0xFFu) * 100u);
        *s++ = '-';
        s = put_milli(s, (pdo >> 17 & 0xFFu) * 100u);
        s = put_str(s, "V ");
        s = put_milli(s, (pdo & 0x7Fu) * 50u);
        return put_str(s, "A");
    case PD_PDO_BATTERY:
        return put_str(s, "BAT");
    default:
        return put_str(s, "VAR");
    }
}

#define PD_ROWS             6           /* rows of the PD page: 8 pixels of the 5x7 font from MENU_Y */
#define PD_PDO_ROWS         3           /* of them the source's PDOs may take, from the third row */
#define PD_ROW_CHARS        25          /* 5 pixels each: a row ends before the scroll bar */

static const char *const pd_state_word[] = {
    [PD_ST_NO_CHIP] = "NO CHIP", [PD_ST_NO_SOURCE] = "NO SOURCE", [PD_ST_NO_PD] = "NO PD", [PD_ST_WAIT_CAPS] = "WAIT CAPS",
    [PD_ST_NEGOTIATING] = "NEGOTIATING", [PD_ST_READY] = "READY",
};

/* One row of the PD page, left text at x 0, right text ending at x 122. */
static void pd_row(unsigned row, const char *left, const char *right)
{
    int y = MENU_Y + (int)row * 8 + 1;

    oled_text(&font_x5x7, 0, y, left, OLED_LEFT, OLED_TOP_CAP);
    oled_text(&font_x5x7, 122, y, right, OLED_RIGHT, OLED_TOP_CAP);
}

/*
 * PD of one board (the station's own or the iron's): the state of its USB-C power source (while a voltage change runs,
 * that) and the PD revision of the caps with the CC taken and its Type-C current, the contract and the budget under
 * budget_label (or the request on its way), the source's PDOs packed into rows (those that do not fit three rows are
 * not shown: the last shown item becomes +N, N the number not shown), the 5 V-only block and the longest service of the
 * PD interrupt.
 */
static void draw_pd(const struct pd_status *st, const char *budget_label)
{
    char left[PD_ROW_CHARS + 1], right[24], pdo_row[PD_PDO_ROWS][PD_ROW_CHARS + 1];
    unsigned rows = 0, used = 0, item_at = 0;
    char *end;

    for (unsigned r = 0; r < PD_PDO_ROWS; r++) {
        pdo_row[r][0] = '\0';
    }
    end = right;
    *end = '\0';
    if (st->rev != 0) {
        end = put_str(put_uint(put_str(end, "PD"), st->rev), " ");
    }
    if (st->cc != 0) {
        end = put_str(put_uint(put_str(end, "CC"), st->cc), " ");
        if (st->bc_lvl != 0) {
            put_str(end, st->bc_lvl == 1 ? "USB" : st->bc_lvl == 2 ? "1.5A" : "3A");
        }
    }
    pd_row(0, st->transition ? "V CHANGE" : pd_state_word[st->state], right);
    if (st->contract_mv != 0) {
        end = put_str(put_milli(put_str(put_milli(left, st->contract_mv), "V "), st->contract_ma), "A");
        if (st->budget_ma != 0) {
            put_str(put_milli(put_str(put_str(end, " "), budget_label), st->budget_ma), "A");
        }
    } else if (st->state == PD_ST_NEGOTIATING && st->req_mv != 0) {
        put_str(put_milli(put_str(put_milli(put_str(left, "req "), st->req_mv), "V "), st->req_ma), "A");
    } else {
        put_str(left, "---");
    }
    pd_row(1, left, "");
    for (unsigned i = 0; i < st->pdo_count && i < PD_MAX_PDO; i++) {
        char pdo[24];
        unsigned len = (unsigned)(put_pdo(pdo, st->pdo[i]) - pdo);

        if (used != 0 && used + 1u + len > PD_ROW_CHARS) {
            if (++rows == PD_PDO_ROWS) {
                put_uint(put_str(&pdo_row[PD_PDO_ROWS - 1u][item_at], "+"), st->pdo_count - (i - 1u));
                break;
            }
            used = 0;
        }
        if (used != 0) {
            pdo_row[rows][used++] = ' ';
        }
        item_at = used;
        put_str(&pdo_row[rows][used], pdo);
        used += len;
    }
    for (unsigned r = 0; r < PD_PDO_ROWS; r++) {
        pd_row(2u + r, pdo_row[r], "");
    }
    end = put_uint(put_str(right, "svc max "), st->longest_us);
    put_str(end, "us");
    pd_row(PD_ROWS - 1u, st->hv_block ? "5V ONLY" : "", right);
}

/* The iron's PD words of the link as a struct pd_status; the snapshot has no 5 V-only block and no voltage change. */
static void iron_pd_status(struct pd_status *st, const struct station_link *link)
{
    const int32_t *w = link->pd;

    st->state = (uint8_t)w[TS1C_PDW_STATE];
    st->cc = (uint8_t)w[TS1C_PDW_CC];
    st->bc_lvl = (uint8_t)w[TS1C_PDW_BC_LVL];
    st->rev = (uint8_t)w[TS1C_PDW_REV];
    st->pdo_count = (uint8_t)w[TS1C_PDW_PDO_COUNT];
    st->req_pos = 0;
    st->hv_block = false;
    st->transition = false;
    for (unsigned i = 0; i < PD_MAX_PDO; i++) {
        st->pdo[i] = (uint32_t)w[TS1C_PDW_PDO + i];
    }
    st->req_mv = (uint32_t)w[TS1C_PDW_REQ_MV];
    st->req_ma = (uint32_t)w[TS1C_PDW_REQ_MA];
    st->contract_mv = (uint32_t)w[TS1C_PDW_CONTRACT_MV];
    st->contract_ma = (uint32_t)w[TS1C_PDW_CONTRACT_MA];
    st->budget_ma = st->contract_mv != 0 ? pd_budget_of(st->contract_ma) : 0;     /* the iron's USB-C input limit */
    st->longest_us = (uint32_t)w[TS1C_PDW_LONGEST_US];
}

/* The PD page: the station's view, or the iron's, which without a link says so and with one but no snapshot yet likewise. */
static void draw_pd_page(const struct station_link *link)
{
    struct pd_status st;

    if (!pd_iron) {
        pd_status_get(&st);
        draw_pd(&st, "dock ");
    } else if (!link->linked || !link->pd_valid) {
        pd_row(0, link->linked ? "NO DATA" : "NO LINK", "");
    } else {
        iron_pd_status(&st, link);
        draw_pd(&st, "in ");
    }
}

/*
 * The menu: four rows, a caret on the selected one, a scroll bar. The selected row being edited also has its value
 * between turn marks and a dotted underline; Versions or PD being edited is its page instead of the rows, Mobile app
 * being edited is its page instead of the whole menu.
 */
static void draw_menu(const struct station_link *link)
{
    const struct font *small = &font_ter12b;
    int idx = menu_item;
    int first = idx - 1 < ITEM_COUNT - MENU_ROWS ? idx - 1 : ITEM_COUNT - MENU_ROWS;
    bool page = menu_edit && (idx == ITEM_VERSIONS || idx == ITEM_PD);
    char text[24];

    if (menu_edit && idx == ITEM_APP) {
        draw_app_page();
        return;
    }
    first = first < 0 ? 0 : first;
    oled_text(small, 0, 4, page && idx == ITEM_PD ? (pd_iron ? "IRON PD" : "STATION PD") : "SETTINGS", OLED_LEFT,
              OLED_TOP_CAP);
    if (menu_saved) {
        saved_mark(127, 4);
    } else {
        char *end = put_uint(text, (unsigned)idx + 1u);

        *end++ = '/';
        put_uint(end, ITEM_COUNT);
        oled_text(small, 127, 4, text, OLED_RIGHT, OLED_TOP_CAP);
    }
    for (int row = 0; row < MENU_ROWS && !page; row++) {
        int i = first + row;
        int y = MENU_Y + row * MENU_ROW_H;
        bool cur = i == idx;
        bool editing = cur && menu_edit;
        int xr = 120;
        int tw;

        if (cur) {
            oled_bitmap(0, y + 3, &icon_arrow_r, OLED_FILL);
        }
        oled_text(small, 6, y + 2, item_label[i], OLED_LEFT, OLED_TOP_CAP);
        enum value_kind kind = item_value(i, text);

        if (kind == VALUE_NONE) {
            continue;
        }
        if (editing) {
            oled_bitmap(xr - 2, y + 3, &icon_arrow_r, OLED_FILL);
            xr -= 6;
        }
        if (kind == VALUE_DEGREE || kind == VALUE_UNIT) {
            const char *u = kind == VALUE_UNIT ? text : station_settings.fahrenheit ? "F" : "C";
            int cw = oled_text_width(small, u);

            oled_text(small, xr, y + 2, u, OLED_RIGHT, OLED_TOP_CAP);
            oled_bitmap(xr - cw - 4, y + 2, &icon_deg_small, OLED_FILL);
            if (kind == VALUE_DEGREE) {
                oled_text(small, xr - cw - 6, y + 2, text, OLED_RIGHT, OLED_TOP_CAP);
                tw = oled_text_width(small, text) + cw + 6;
            } else {
                tw = cw + 4;
            }
        } else {
            oled_text(small, xr, y + 2, text, OLED_RIGHT, OLED_TOP_CAP);
            tw = oled_text_width(small, text);
        }
        if (editing) {
            oled_bitmap(xr - tw - 5, y + 3, &icon_arrow_l, OLED_FILL);
            oled_dots_h(6, 121, y + 11, 2);         /* the row being edited: a dotted underline */
        }
    }
    if (page && idx == ITEM_PD) {
        draw_pd_page(link);
    } else if (page) {
        draw_versions(link);
    }
    /* the scroll bar */
    const int list_h = MENU_ROWS * MENU_ROW_H;
    int th = div_round(list_h * MENU_ROWS, ITEM_COUNT);
    int ty0 = MENU_Y + div_round((list_h - th) * first, ITEM_COUNT - MENU_ROWS);

    oled_line_v_dashed(126, MENU_Y, MENU_Y + list_h - 1, 1);
    oled_rect(125, ty0, 127, ty0 + th - 1, OLED_FILL);
    if (menu_capped) {
        /* the ceiling: a hint in place of the row below */
        int y = MENU_Y + (idx - first + 1) * MENU_ROW_H;

        oled_rect(0, y, 123, y + MENU_ROW_H - 1, OLED_CLEAR);
        oled_text(&font_x5x7, 7, y + 3, "max = Work Temp", OLED_LEFT, OLED_TOP_CAP);
        oled_bitmap(0, y + 3, &icon_lock, OLED_FILL);
    }
}

/*
 * The home screen gives way to the dock screen while the station has no iron of its own, and after the iron put in the
 * dock has been paired until its first reading comes (pair_wait), so that the home screen comes with the link.
 */
static bool dock_screen(void)
{
    return !pair_station_paired() || pair_wait;
}

/* The dock screen shows the waiting sign in place of its arrow: an iron in the dock is being checked, or has passed. */
static bool dock_waiting(void)
{
    return pair_station_checking() || pair_station_docked();
}

/* 0: the home screen; 1: the dock screen; 2: the dock screen with the waiting sign. */
static unsigned dock_state(void)
{
    return dock_screen() ? (dock_waiting() ? 2u : 1u) : 0u;
}

/* The waiting sign: eight dots on a ring in the arrow's box, three of them bigger, going round by one each anim step. */
static void draw_waiting(void)
{
    static const int8_t ring[8][2] = { { 0, -5 }, { 4, -4 }, { 5, 0 }, { 4, 4 }, { 0, 5 }, { -4, 4 }, { -5, 0 }, { -4, -4 } };
    int cx = (dock_arrow[0] + dock_arrow[2]) / 2;
    int cy = (dock_arrow[1] + dock_arrow[3]) / 2;

    oled_rect(dock_arrow[0], dock_arrow[1], dock_arrow[2], dock_arrow[3], OLED_CLEAR);
    for (unsigned i = 0; i < 8u; i++) {
        int x = cx + ring[i][0];
        int y = cy + ring[i][1];

        if (((anim + 8u - i) & 7u) < 3u) {
            oled_rect(x - 1, y - 1, x, y, OLED_FILL);   /* the head and the two behind it */
        } else {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

/*
 * After Reset: a modal note over the home screen, which is then the dock screen (the iron is forgotten). The screen under
 * it is dimmed to half its pixels; the note is a frame with a shadow, a cleared pixel around both.
 */
static void draw_reset_note(void)
{
    oled_dither(0, 0, OLED_WIDTH - 1, OLED_HEIGHT - 1);
    oled_rect(RESET_X0 - 1, RESET_Y0 - 1, RESET_X1 + RESET_SHADOW + 1, RESET_Y1 + RESET_SHADOW + 1, OLED_CLEAR);
    oled_rect(RESET_X0 + RESET_SHADOW, RESET_Y0 + RESET_SHADOW, RESET_X1 + RESET_SHADOW, RESET_Y1 + RESET_SHADOW, OLED_FILL);
    oled_rect(RESET_X0, RESET_Y0, RESET_X1, RESET_Y1, OLED_CLEAR);
    oled_rrect(RESET_X0, RESET_Y0, RESET_X1, RESET_Y1);
    oled_text(&font_ter12b, (RESET_X0 + RESET_X1) / 2, RESET_Y0 + 8, "Settings", OLED_MID, OLED_TOP_CAP);
    oled_text(&font_ter12b, (RESET_X0 + RESET_X1) / 2, RESET_Y0 + 20, "reset", OLED_MID, OLED_TOP_CAP);
}

static void draw(const struct station_link *link)
{
    oled_clear();
    if (menu_item != ITEM_HOME) {
        draw_menu(link);
        return;
    }
    if (dock_screen()) {
        for (unsigned i = 0; i < sizeof(oled_fb); i++) {
            oled_fb[i] = dock_frame[i];         /* the image has no memcpy */
        }
        if (dock_waiting()) {
            draw_waiting();
        }
    } else {
        home_station_draw(link, heat_on(link), temp_shown(iron_boosting(link) ? TEMP_BOOST : TEMP_WORK), show_target,
                          show_nopd, anim);
    }
    if (show_reset) {
        draw_reset_note();
    }
}

static void show(const struct station_link *link)
{
    shown_seq = link->seq;
    redraw = false;
    draw(link);
    oled_flush();
}

/* A setting changed: it is saved, and sent to the iron at once if the iron's side of it (iron) did. */
static void settings_touched(uint32_t now, bool iron)
{
    settings_station_changed(now);
    if (iron) {
        ble_station_send_settings();
    }
    redraw = true;
}

/*
 * The Reset item left on Yes: every setting back to its default and the paired iron forgotten (the station drops the
 * link and takes the iron put in its dock next); the deg F copies and the contrast follow the defaults. The menu goes
 * home, which shows "Settings reset" for SHOW_TICKS.
 */
static void factory_reset(uint32_t now)
{
    settings_station_reset(now);
    for (unsigned i = 0; i < TEMP_COUNT; i++) {
        temp_f[i] = c_to_f(*temp_c[i]);
    }
    oled_contrast((uint8_t)(station_settings.backlight * BACKLIGHT_CONTRAST));
    menu_item = ITEM_HOME;
    menu_edit = false;
    reset_yes = false;
    show_reset = true;
    reset_until = now + SHOW_TICKS;
    redraw = true;
}

/*
 * Work Temp changed: if the iron heats, it gets it at once. The iron's settings go only when Preheat Temp has moved
 * with it (it is at most Work Temp) since the last look here: a turn of the encoder would otherwise send them, and log
 * them on both boards, at every step. A stale look only sends them once more.
 */
static void work_changed(uint32_t now)
{
    static uint16_t preheat_seen;

    if (heat_on(ble_station_link())) {
        ble_station_set_temperature(station_settings.work_c);
    }
    settings_touched(now, station_settings.preheat_c != preheat_seen);
    preheat_seen = station_settings.preheat_c;
}

/*
 * The setting of the menu item changed, by the menu's edit or a text command: saved, sent to the iron if it is the
 * iron's (Boost Temp, Preheat Temp; Work Temp to the iron that heats), Back Light on the panel at once, the screen redrawn.
 */
static void setting_changed(int item, uint32_t now)
{
    if (item == ITEM_WORK) {
        work_changed(now);
        return;
    }
    if (item == ITEM_LIGHT) {
        oled_contrast((uint8_t)(station_settings.backlight * BACKLIGHT_CONTRAST));
    }
    settings_touched(now, item == ITEM_BOOST || item == ITEM_PREHEAT);
}

/* One encoder step, +1 or -1, while editing: changes the value of the selected item. */
static void menu_encoder_step(int dir, uint32_t now)
{
    struct station_settings *set = &station_settings;

    switch (menu_item) {
    case ITEM_WORK:
    case ITEM_BOOST:
    case ITEM_IDLE_TEMP:
        temp_step(item_temp(menu_item), dir);
        break;
    case ITEM_PREHEAT:
        menu_capped = temp_step(TEMP_PREHEAT, dir);
        break;
    case ITEM_IDLE_TIME:
        set->idle_s = (uint16_t)clamp_int(set->idle_s + dir * SET_TIME_STEP_S, SET_IDLE_MIN_S, SET_IDLE_MAX_S);
        break;
    case ITEM_SLEEP_TIME:
        set->sleep_s = (uint16_t)clamp_int(set->sleep_s + dir * SET_TIME_STEP_S, SET_IDLE_MIN_S, SET_IDLE_MAX_S);
        break;
    case ITEM_UNIT:
        set->fahrenheit = dir < 0;                  /* + sets deg C, - sets deg F */
        break;
    case ITEM_STEP:
        set->step = (uint8_t)clamp_int(set->step + dir, SET_STEP_MIN, SET_STEP_MAX);
        break;
    case ITEM_LIGHT:
        set->backlight = (uint8_t)clamp_int(set->backlight + dir, SET_LIGHT_MIN, SET_LIGHT_MAX);
        break;
    case ITEM_SCREEN:
        set->screen = (uint8_t)clamp_int(set->screen + dir, 0, SET_SCREEN_COUNT - 1);
        break;
    case ITEM_NOPD:
    case ITEM_BEEP_START:
    case ITEM_BEEP_READY:
    case ITEM_BEEP_LOW:
        *item_flag(menu_item) = dir > 0;
        break;
    case ITEM_PD:
        pd_iron = dir > 0;                          /* + the iron's PD, - the station's; nothing to save */
        return;
    case ITEM_RESET:
        reset_yes = dir > 0;                        /* + Yes, - No; nothing happens until the item is left */
        return;
    default:
        return;
    }
    setting_changed(menu_item, now);
}

/* Input in the menu: another 10 s before home, the "saved" mark and the ceiling hint go. */
static void menu_input(uint32_t now)
{
    menu_until = now + MENU_TIMEOUT_TICKS;
    menu_saved = false;
    menu_capped = false;
    redraw = true;
}

/* An input at the station: while the station sleeps it only wakes it, and true is returned; the count starts again in ui_station_poll(). */
static bool input_wakes(void)
{
    input_seen = true;
    return asleep;
}

/*
 * One encoder step, +1 or -1: in the menu list it moves the selection, editing it changes the value of the item; at home
 * it moves the target, shown for 2 s, or with B held (the encoder's own steps, not a held button's) the next or the
 * previous home screen, round; the first such turn in a press of B undoes the target steps of that B's hold. While the
 * station sleeps it only wakes it.
 */
static void encoder_step(int dir, uint32_t now)
{
    if (input_wakes()) {
        return;
    }
    if (menu_item != ITEM_HOME) {
        menu_input(now);
        if (menu_edit) {
            menu_encoder_step(dir, now);
        } else {
            menu_item = clamp_int(menu_item + dir, 0, ITEM_COUNT - 1);
        }
        return;
    }
    if (dock_screen()) {
        return;                                     /* the dock screen shows neither the target nor the home screen picked */
    }
    if (keys[KEY_B].pressed && !hold_step) {
        if (!b_turned && (station_settings.work_c != b_work_c || temp_f[TEMP_WORK] != b_work_f)) {
            station_settings.work_c = b_work_c;     /* B is held to pick the screen: its hold's steps are undone */
            temp_f[TEMP_WORK] = b_work_f;
            show_target = false;
            work_changed(now);
        }
        station_settings.screen = (uint8_t)((station_settings.screen + SET_SCREEN_COUNT + dir) % SET_SCREEN_COUNT);
        b_turned = true;
        settings_touched(now, false);
        return;
    }
    temp_step(TEMP_WORK, dir);
    show_target = true;
    show_until = now + SHOW_TICKS;
    show_nopd = false;
    work_changed(now);
}

/* Writes c (0 = off) to the iron at once, in place of a setpoint not sent yet, and drops the target on show. */
static void heat_write(uint16_t c)
{
    show_target = false;
    show_nopd = false;
    ble_station_set_temperature(c);
    redraw = true;
}

/*
 * A short press and release of a button. At home B opens the menu on its first item, and A turns the heat off, or on
 * with the target. In the menu list A starts editing
 * the selected item and B goes home; while editing A and B go back to the list. While the station sleeps a press only wakes it.
 */
static void key_pressed(unsigned key, uint32_t now)
{
    const struct station_link *link = ble_station_link();

    if (input_wakes()) {
        return;
    }
    if (menu_item != ITEM_HOME) {
        menu_input(now);
        if (menu_edit) {
            menu_edit = false;
            if (menu_item == ITEM_RESET && reset_yes) {
                factory_reset(now);
            }
            reset_yes = false;
        } else if (key == KEY_A) {
            menu_edit = true;
            pd_iron = false;                        /* the PD page opens on the station's view */
        } else {
            menu_item = ITEM_HOME;
        }
        return;
    }
    if (key == KEY_B) {
        menu_item = 0;
        menu_input(now);
        show_target = false;
        return;
    }
    if (!link->linked) {
        return;
    }
    if (heat_on(link)) {
        heat_write(0);
    } else if (heat_may_start(now)) {
        heat_write(station_settings.work_c);
    }
}

/*
 * The encoder, sampled at 1 kHz: a change of the phases one step on the way 0, 1, 3, 2, 0 counts forward, one step back
 * counts back, a jump of two is ignored. A click is a full cycle, four counts, from rest at ENC_DETENT to rest at it
 * (both phases high, read on the bench at rest), so a step is counted on the return to ENC_DETENT when the net count
 * since the last return is 2 or more either way: 4 for a click, 2 when a transition fell between two samples of a fast
 * turn, 0 for a bounce or a half turn and back. The main loop takes the steps (encoder_poll()).
 */
#define ENC_DETENT      3u
void TMR2_IRQHandler(void)
{
    static const uint8_t forward[4] = { 1, 3, 0, 2 };   /* the next state on the way 0, 1, 3, 2, 0 */
    uint32_t pins = R32_PA_PIN;
    unsigned state = ((pins & PIN_ENC_A) ? 2u : 0u) | ((pins & PIN_ENC_B) ? 1u : 0u);

    R8_TMR2_INT_FLAG = RB_TMR_IF_CYC_END;
    if (state == enc_state) {
        return;
    }
    if (state == forward[enc_state]) {
        enc_count++;
    } else if (enc_state == forward[state]) {
        enc_count--;
    }
    enc_state = state;
    if (state == ENC_DETENT) {
        if (enc_count >= 2 || enc_count <= -2) {
            enc_steps += enc_count > 0 ? 1 : -1;
        }
        enc_count = 0;
    }
}

/* Acts on the steps the encoder interrupt has counted since the last call, one by one. */
static void encoder_poll(uint32_t now)
{
    int32_t counted = enc_steps;        /* one word: read whole even if the interrupt comes between */

    while (enc_taken != counted) {
        int dir = counted - enc_taken > 0 ? 1 : -1;

        enc_taken += dir;
        encoder_step(dir, now);
    }
}

/*
 * A release of B, after it has acted as it does: three short presses of B in a row (each acted as a press, not as a
 * hold that stepped, a turn of the home screen view or a wake-up), each begun within SERIES_GAP_TICKS of the release
 * before it (the gap of the iron's series that turns its heat off, heat.c), release the paired iron or take it back
 * (pair_station_release()), and the home screen shows over whatever the presses opened.
 */
static void b_released(bool click, uint32_t now)
{
    b_up_at = now;
    b_series = click ? b_series + 1u : 0u;
    if (b_series < SERIES_PRESSES) {
        return;
    }
    b_series = 0;
    if (pair_station_release(!pair_station_released(), "three presses of B")) {
        menu_item = ITEM_HOME;
        menu_edit = false;
        reset_yes = false;
        redraw = true;
    }
}

static void keys_poll(uint32_t now)
{
    uint32_t pins = R32_PA_PIN;

    for (unsigned i = 0; i < KEY_COUNT; i++) {
        struct key *k = &keys[i];
        bool forced = k->forced && !reached(now, k->forced_until);
        bool raw = (pins & k->pin) == 0 || forced;

        k->forced = forced;                         /* the hold ran out: the pin again */
        if (raw != k->raw) {
            k->raw = raw;
            k->raw_since = now;
        } else if (raw != k->pressed && now - k->raw_since >= DEBOUNCE_TICKS) {
            k->pressed = raw;
            if (raw) {
                k->pressed_since = now;
                k->step_at = now + LONG_PRESS_TICKS;
                k->woke = input_wakes();            /* asleep, the press itself wakes, a long one too */
                if (i == KEY_B) {
                    b_turned = false;
                    b_work_c = station_settings.work_c;
                    b_work_f = temp_f[TEMP_WORK];
                    if (now - b_up_at > SERIES_GAP_TICKS) {
                        b_series = 0;               /* too late for the series before */
                    }
                }
            } else {
                bool click = false;                 /* it acted as a short press: one of a series of B */

                if (k->woke) {
                    k->woke = false;
                } else if (i == KEY_B && b_turned) {
                    b_turned = false;
                } else if (now - k->pressed_since < LONG_PRESS_TICKS) {
                    key_pressed(i, now);
                    click = true;
                }
                if (i == KEY_B) {
                    b_released(click, now);
                }
            }
        }
        if (k->pressed && !k->woke && !(i == KEY_B && b_turned) && reached(now, k->step_at)) {
            k->step_at += HOLD_STEP_TICKS;          /* held: A steps as the encoder turned down, B as turned up */
            hold_step = true;
            encoder_step(i == KEY_A ? -1 : 1, now);
            hold_step = false;
        }
    }
}

void ui_station_init(void)
{
    R32_PA_DIR &= ~(PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B);
    R32_PA_PD_DRV &= ~(PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B);  /* on an input it is the pull-down */
    R32_PA_PU |= PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B;
    enc_state = ((R32_PA_PIN & PIN_ENC_A) ? 2u : 0u) | ((R32_PA_PIN & PIN_ENC_B) ? 1u : 0u);
    R8_TMR2_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R32_TMR2_CNT_END = ENC_TMR_CLK;
    R8_TMR2_INT_FLAG = RB_TMR_IF_CYC_END;
    R8_TMR2_INTER_EN = RB_TMR_IE_CYC_END;
    R8_TMR2_CTRL_MOD = RB_TMR_COUNT_EN;         /* timer mode: counts up to CNT_END and over again */
    NVIC_ICPR = 1u << TMR2_IRQn;
    NVIC_ISER = 1u << TMR2_IRQn;
    settings_station_init();
    for (unsigned i = 0; i < TEMP_COUNT; i++) {
        temp_f[i] = c_to_f(*temp_c[i]);
    }
    oled_init();
    oled_contrast((uint8_t)(station_settings.backlight * BACKLIGHT_CONTRAST));
    for (unsigned i = 0; i < sizeof(oled_fb); i++) {
        oled_fb[i] = logo_frame[i];             /* the start screen; the image has no memcpy */
    }
    oled_flush();
    logo_on = true;
    if (station_settings.beep_start) {
        log_printf("beep: start\n");
        buzzer_beep(1);
    }
}

/* The count starts at now_ms; Idle Time's Idle Temp and the sleep end, the iron and the display are told. */
static void count_restart(uint32_t now_ms)
{
    bool was_idle = dock_idle;
    bool was_asleep = asleep;

    count_since_ms = now_ms;
    dock_idle = false;
    asleep = false;
    if (was_asleep) {
        log_printf("ui: awake\n");
        oled_display(true);
        ble_station_send_dock();                    /* the iron's LED comes on */
        redraw = true;
    }
    if (was_idle) {
        ble_station_send_settings();                /* Preheat Temp again */
    }
}

/* Idle Time in the dock sends the iron Idle Temp; Sleep Time, in the dock or out of it, turns the heat and the display off. */
static void idle_timers_poll(const struct station_link *link, uint32_t now_ms)
{
    uint32_t held = now_ms - count_since_ms;

    if (asleep) {
        return;
    }
    if (iron_docked && !dock_idle && held >= (uint32_t)station_settings.idle_s * 1000u) {
        dock_idle = true;
        log_printf("ui: %lus in the dock, Idle Temp %u C\n", (unsigned long)(held / 1000u), (unsigned)station_settings.idle_c);
        ble_station_send_settings();
    }
    if (held >= (uint32_t)station_settings.sleep_s * 1000u) {
        asleep = true;
        log_printf("ui: %lus %s, asleep\n", (unsigned long)(held / 1000u),
                   iron_docked ? "in the dock" : "out of the dock without heat");
        if (heat_on(link)) {
            heat_write(0);
        }
        oled_display(false);
        ble_station_send_dock();                    /* the iron's LED goes out */
    }
}

bool ui_station_asleep(void)
{
    return asleep;
}

bool ui_station_dock_idle(void)
{
    return dock_idle;
}

/*
 * The beeps that follow the iron, from each new reading of it: one when the heat-up ends, three when the supercapacitor
 * is nearly empty. The ready beep comes once a heat-up: it is armed while the heat is off, the iron is docked or resting
 * or not linked, or when the setpoint in force goes up (a new Work Temp, the boost), and disarmed by any reading at
 * the setpoint or above it, so a joint that pulls the tip more than 5 deg C below the setpoint does not beep when the
 * tip is back. The low-charge beep comes once a discharge,
 * and is armed again by a charge or by the supercapacitor back well above the threshold.
 */
static void beeps_poll(const struct station_link *link)
{
    static enum phase last_phase = PH_NOLINK;
    static bool ready_armed;
    static int32_t last_sp;
    static bool low_armed = true;
    enum phase ph = home_station_phase(link, heat_on(link));
    int32_t sp = link->linked ? link->tel[TS1C_TEL_REG_SP_C] : 0;
    int vbat_mv = home_station_vbat_mv();

    if (ph == PH_NOLINK || ph == PH_OFF || ph == PH_DOCK || ph == PH_IDLE || sp > last_sp) {
        ready_armed = true;
    }
    last_sp = sp;
    if (ph == PH_READY || ph == PH_COOL) {
        if (ready_armed && last_phase == PH_HEAT && ph == PH_READY && station_settings.beep_ready) {
            log_printf("beep: ready\n");
            buzzer_beep(1);
        }
        ready_armed = false;            /* at the setpoint, by a heat-up or without one: the next beep needs a new one */
    }
    last_phase = ph;
    if ((link->linked && link->tel[TS1C_TEL_CHARGE_STATE] == TS1C_TEL_CHARGE_ON) || vbat_mv >= LOW_REARM_MV) {
        low_armed = true;
    } else if (low_armed && link->linked && heat_on(link) && link->tel[TS1C_TEL_REG_SRC] == TS1C_TEL_SRC_CAP
               && vbat_mv != 0 && vbat_mv < LOW_VBAT_MV) {
        low_armed = false;
        if (station_settings.beep_low) {
            log_printf("beep: low supercap %dmV\n", vbat_mv);
            buzzer_beep(3);
        }
    }
}

void ui_station_poll(uint32_t now_ms)
{
    const struct station_link *link = ble_station_link();
    uint32_t now = TMOS_GetSystemClock();

    encoder_poll(now);
    keys_poll(now);
    bool moved = dock_station_iron_in() != iron_docked;

    /*
     * The iron turns its heat off when the link is lost (a watchdog reset of the iron, a supervision timeout): when it
     * was heating out of the dock and the link is back within RESUME_TICKS, the iron still out of the dock, the station
     * writes it Work Temp again. An input or the docking meanwhile cancels it.
     */
    if (link_seen && !link->linked && heat_seen && !dock_station_iron_in()) {
        resume_heat = true;
        resume_until = now + RESUME_TICKS;
        log_printf("ui: link lost while heating\n");
    }
    if (resume_heat && (input_seen || moved || reached(now, resume_until))) {
        resume_heat = false;
    }
    if (resume_heat && link->linked) {
        resume_heat = false;
        if (!heat_on(link) && heat_may_start(now)) {
            log_printf("ui: link back, the heat on again\n");
            heat_write(station_settings.work_c);
        }
    }
    link_seen = link->linked;
    heat_seen = heat_on(link);

    /* an input, the docking, the lift, or the heat out of the dock: the count starts again, the sleep ends */
    if (input_seen || moved || (!dock_station_iron_in() && heat_on(link))) {
        count_restart(now_ms);
        input_seen = false;
    }
    if (moved) {
        ble_station_send_dock();                    /* the iron decides where to heat from by this word */
        redraw = true;                              /* the home screens show the sensor, also without a link */
    }
    if (iron_ours_docked && !dock_station_iron_in() && link->linked && !heat_on(link) && heat_may_start(now)) {
        heat_write(station_settings.work_c);        /* taken out of the dock: soldering starts, the heat comes on */
    }
    iron_docked = dock_station_iron_in();
    iron_ours_docked = pair_station_docked();
    idle_timers_poll(link, now_ms);
    if (!pair_station_paired()) {
        pair_wait = true;                           /* a pairing now ends in the dock, held until the iron's reading */
    } else if (link->linked || !pair_station_docked()) {
        pair_wait = false;                          /* read, or the paired iron left the dock or the link */
    }
    if (dock_state() != dock_shown) {
        dock_shown = dock_state();
        redraw = true;                              /* the dock screen or its waiting sign comes or goes */
    }
    if (pair_station_released() != released_shown) {
        released_shown = !released_shown;
        redraw = true;                              /* the home screens say RELEASED, or that the iron is searched for */
    }
    if (menu_item != ITEM_HOME && !(menu_edit && menu_item == ITEM_APP) && reached(now, menu_until)) {
        menu_item = ITEM_HOME;
        menu_edit = false;
        reset_yes = false;                          /* a Reset left by the timeout does nothing */
        redraw = true;
    }
    if (show_target && reached(now, show_until)) {
        show_target = false;
        redraw = true;
    }
    if (show_nopd && reached(now, nopd_until)) {
        show_nopd = false;
        redraw = true;
    }
    if (show_reset && reached(now, reset_until)) {
        show_reset = false;
        redraw = true;
    }
    if (settings_station_poll(now) && menu_item != ITEM_HOME) {
        menu_saved = true;
        redraw = true;
    }
    if (link->seq != sampled_seq) {
        sampled_seq = link->seq;
        if (!link->linked) {
            home_station_clear();                   /* the link is gone */
        } else if (reached(now, sample_at)) {
            /* the first new reading of each second; a cadence fallen behind (a link just up) starts again from now */
            sample_at = reached(now, sample_at + SAMPLE_TICKS) ? now + SAMPLE_TICKS : sample_at + SAMPLE_TICKS;
            home_station_sample(link);
        }
        beeps_poll(link);
    }
    if ((menu_item == ITEM_HOME ? (dock_screen() ? dock_waiting() : home_station_animated(link))
                                : menu_edit && menu_item == ITEM_PD) && reached(now, anim_at)) {
        anim_at = now + ANIM_TICKS;
        anim++;
        redraw = true;
    }
    if (logo_on) {
        if (now_ms < LOGO_MS) {                     /* SysTick time: it runs also when Bluetooth, and TMOS with it, is off */
            return;
        }
        logo_on = false;
        redraw = true;
    }
    if (link->seq != shown_seq || redraw) {
        show(link);
    }
}

void ui_station_key(bool b, uint16_t hold_ms)
{
    uint32_t now = TMOS_GetSystemClock();

    if (hold_ms == 0) {
        key_pressed(b ? KEY_B : KEY_A, now);
    } else {
        struct key *k = &keys[b ? KEY_B : KEY_A];

        k->forced = true;                           /* held down hold_ms, through keys_poll() as the pin */
        k->forced_until = now + (uint32_t)hold_ms * 8u / 5u;
    }
}

int32_t ui_station_setting(enum ui_set which)
{
    const struct station_settings *set = &station_settings;

    switch ((int)which) {
    case ITEM_WORK:
    case ITEM_BOOST:
    case ITEM_PREHEAT:
    case ITEM_IDLE_TEMP:
        return *temp_c[item_temp((int)which)];
    case ITEM_IDLE_TIME:
        return set->idle_s;
    case ITEM_SLEEP_TIME:
        return set->sleep_s;
    case ITEM_UNIT:
        return set->fahrenheit;
    case ITEM_STEP:
        return set->step;
    case ITEM_LIGHT:
        return set->backlight;
    case ITEM_SCREEN:
        return set->screen;
    default:
        return *item_flag((int)which);
    }
}

static bool within(int32_t v, int32_t min, int32_t max)
{
    return v >= min && v <= max;
}

bool ui_station_setting_set(enum ui_set which, int32_t v)
{
    struct station_settings *set = &station_settings;
    int item = (int)which;

    switch (item) {
    case ITEM_WORK:
    case ITEM_BOOST:
    case ITEM_PREHEAT:
    case ITEM_IDLE_TEMP: {
        enum temp i = item_temp(item);

        /* the menu's raising of Preheat Temp stops at Work Temp; lowering Work Temp takes Preheat Temp down with it */
        if (!within(v, SET_TEMP_MIN_C, SET_TEMP_MAX_C) || (i == TEMP_PREHEAT && v > set->work_c)) {
            return false;
        }
        *temp_c[i] = (uint16_t)v;
        temp_f[i] = c_to_f(v);
        if (i == TEMP_WORK && *temp_c[TEMP_PREHEAT] > v) {
            *temp_c[TEMP_PREHEAT] = (uint16_t)v;
            temp_f[TEMP_PREHEAT] = c_to_f(v);
        }
        break;
    }
    case ITEM_IDLE_TIME:
    case ITEM_SLEEP_TIME:
        if (!within(v, SET_IDLE_MIN_S, SET_IDLE_MAX_S) || v % SET_TIME_STEP_S != 0) {
            return false;
        }
        *(item == ITEM_IDLE_TIME ? &set->idle_s : &set->sleep_s) = (uint16_t)v;
        break;
    case ITEM_STEP:
        if (!within(v, SET_STEP_MIN, SET_STEP_MAX)) {
            return false;
        }
        set->step = (uint8_t)v;
        break;
    case ITEM_LIGHT:
        if (!within(v, SET_LIGHT_MIN, SET_LIGHT_MAX)) {
            return false;
        }
        set->backlight = (uint8_t)v;
        break;
    case ITEM_SCREEN:
        if (!within(v, 0, SET_SCREEN_COUNT - 1)) {
            return false;
        }
        set->screen = (uint8_t)v;
        break;
    default:                                        /* Temp Unit, No-PD Heat and the beeps: 0 or 1 */
        if (!within(v, 0, 1)) {
            return false;
        }
        *(item == ITEM_UNIT ? &set->fahrenheit : item_flag(item)) = (uint8_t)v;
        break;
    }
    setting_changed(item, TMOS_GetSystemClock());
    return true;
}

void ui_station_settings_reset(void)
{
    factory_reset(TMOS_GetSystemClock());
}

bool ui_station_heat(bool on)
{
    const struct station_link *link = ble_station_link();

    input_seen = true;                              /* as a press: the count starts again, a sleep ends */
    if (on == heat_on(link)) {
        return true;
    }
    if (!on) {
        heat_write(0);
        return true;
    }
    if (!link->linked || !heat_may_start(TMOS_GetSystemClock())) {
        return false;
    }
    heat_write(station_settings.work_c);
    return true;
}

bool ui_station_heat_on(void)
{
    return heat_on(ble_station_link());
}

void ui_station_encoder(int32_t steps)
{
    uint32_t now = TMOS_GetSystemClock();

    for (; steps > 0; steps--) {
        encoder_step(1, now);
    }
    for (; steps < 0; steps++) {
        encoder_step(-1, now);
    }
}

#endif
