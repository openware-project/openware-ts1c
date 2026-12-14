/*
 * The station's user interface on its display (oled.c): the home screen of the iron's telemetry from ble_station.c
 * (home_station.c) and the menu of the settings; and the encoder and the buttons: the encoder sets the iron's
 * temperature, button A turns its heat on and off, button B opens the menu. Station only.
 */

#ifndef UI_STATION_H
#define UI_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

/*
 * Set the buttons (PA0, PA1) and the encoder (PA5, PA6) as inputs with pull-ups, initialise the display and show the
 * start screen, the OpenWare logo. Call once from main() after board_init().
 */
void ui_station_init(void);

/*
 * Poll the encoder and the buttons, send the setpoint or the heat on/off to the iron when due, and redraw and send the
 * screen if it has changed since the last one, once the logo's 2 s are over; call from the main loop with the
 * milliseconds since it started (SysTick).
 */
void ui_station_poll(uint32_t now_ms);

/*
 * :SYST:KEY A|B (cmd_station.c): button A or, with b, B as if pressed on the board: a short press and release
 * (hold_ms 0), or held down hold_ms through the polling of the buttons, as the pin.
 */
void ui_station_key(bool b, uint16_t hold_ms);

/* :SYST:ENC: steps of the encoder, + clockwise, as if turned. */
void ui_station_encoder(int32_t steps);

/*
 * The settings of the menu that the text commands read and write (cmd_station.c), its first items in its order: the
 * temperatures in deg C, the times in s, Temp Unit 1 for deg F, No-PD Heat and the beeps 1 for On, the others as the
 * menu counts them (Screen: enum screen of home_station.h).
 */
enum ui_set {
    UI_SET_WORK, UI_SET_BOOST, UI_SET_PREHEAT, UI_SET_IDLE_TIME, UI_SET_IDLE_TEMP, UI_SET_SLEEP_TIME, UI_SET_UNIT,
    UI_SET_STEP, UI_SET_LIGHT, UI_SET_SCREEN, UI_SET_NOPD, UI_SET_BEEP_START, UI_SET_BEEP_READY, UI_SET_BEEP_LOW,
    UI_SET_COUNT
};

int32_t ui_station_setting(enum ui_set which);

/*
 * :SETT:<name> (cmd_station.c): the setting set to v as the menu's edit sets it: saved, sent to the iron if it is the
 * iron's, the screen redrawn; Work Temp set below Preheat Temp takes it down with it. false, with nothing changed, for
 * a value the menu cannot give: out of its range, a time not a multiple of 30 s, Preheat Temp above Work Temp. Not an
 * input at the station: it does not wake it.
 */
bool ui_station_setting_set(enum ui_set which, int32_t v);

/* :SETT:RES: what the Reset item left on Yes does. */
void ui_station_settings_reset(void);

/*
 * :HEAT ON|OFF: as a short press of A at home, an input at the station that also wakes it: the heat on at Work Temp
 * with the heat off, off with it on, nothing otherwise. false for an ON with no iron linked or refused by the No-PD Heat
 * rule (the home screen then shows NO PD, as for A).
 */
bool ui_station_heat(bool on);

/* :HEAT?: the iron heats, or will once the write on its way lands. */
bool ui_station_heat_on(void);

/*
 * The station sleeps: for Sleep Time the iron has stood in the dock, or been out of it without heating, with no input
 * at the station. The heat is off, the display is off, the dock word tells the iron to put its LED out. Any input at
 * the station, putting the iron in the dock or taking it out, or the iron heating out of the dock wakes it.
 */
bool ui_station_asleep(void);

/* The iron has stood in the dock for Idle Time with no input at the station: it holds Idle Temp if that is lower than Preheat Temp. */
bool ui_station_dock_idle(void);

#endif

#endif
