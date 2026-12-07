/*
 * The station's home screens (home_station.c): eight layouts of the iron's telemetry, the one shown chosen by the
 * Screen item of the menu (station_settings.screen); the history of the readings for the graphs. Station only.
 */

#ifndef HOME_STATION_H
#define HOME_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>

#include "ble_station.h"

/* The home screens, in the order of the Screen item; the value is what station_settings.screen holds. */
enum screen {
    SCREEN_CLASSIC, /* the tip temperature large, the setpoint and the power beside it, a power bar */
    SCREEN_BUDGET,  /* Classic with the power budget bar: what the input can give against what the tip and the supercapacitor take */
    SCREEN_FLOW,    /* the "Prius dash": the iron's power path with its switches, the energy flowing as chevrons */
    SCREEN_DIAL,    /* a dial 0..450 deg C */
    SCREEN_GRAPH,   /* a graph of the tip temperature, the setpoint and the power over 64 s */
    SCREEN_SOURCES, /* Graph with the power budget, the power comb split by the source */
    SCREEN_TREND,   /* the temperature large and a 128 s strip of the temperature and the power */
    SCREEN_CHARGE,  /* the supercapacitor's level as one big battery, the tip temperature large inside it */
    SCREEN_COUNT
};

/*
 * What the iron is doing, as the home screens show it in their band. PH_IDLE: the rest, reg holds the tip from the USB
 * input (REG_SRC usb or to-usb) out of the dock (the station's sensor and the contacts of the same reading both say so)
 * below the user's setpoint; on the 9-12 V wire it holds the user's and is heating or ready.
 */
enum phase { PH_NOLINK, PH_OFF, PH_DOCK, PH_IDLE, PH_HEAT, PH_COOL, PH_READY };

/* The name of each, as the menu shows it. */
extern const char *const home_station_names[];

/*
 * One telemetry reading of link (linked), one a second (ui_station.c): appended to the history of the graphs and of LEFT,
 * and moves the average of the supercapacitor's voltage the screens show.
 */
void home_station_sample(const struct station_link *link);

/* The phase the home screens show for link now, whichever screen or menu is up; heat_on as for home_station_draw(). */
enum phase home_station_phase(const struct station_link *link, bool heat_on);

/* The average of the supercapacitor's voltage the screens show, in mV; 0 while there is no history. */
int home_station_vbat_mv(void);

/* The link is gone: the history and that average are emptied, the battery level shown is forgotten. */
void home_station_clear(void);

/* The home screen changes by itself: Power flow with a link (the chevrons move). */
bool home_station_animated(const struct station_link *link);

/*
 * Draws the home screen station_settings.screen into the framebuffer (oled_fb, not sent). heat_on: the iron heats or
 * will once the write on its way lands; sp_shown: Work Temp in the shown unit, Boost Temp while the iron works to it
 * (its button held); show_work: with the heat off, Work Temp
 * is shown where OFF would be (it has just been turned); no_pd: with the heat off, NO PD is shown where OFF would be
 * (the heat was refused for want of PD); anim: the chevrons' phase, one more every redraw tick.
 */
void home_station_draw(const struct station_link *link, bool heat_on, int sp_shown, bool show_work, bool no_pd,
                       unsigned anim);

#endif

#endif
