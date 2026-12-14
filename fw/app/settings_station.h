/*
 * The station's settings, those of the stock station's menu (docs/station.md 1.7): kept in the DataFlash page
 * 0x3E800 as a record with a CRC, the page erased and written 3 s after the last change, and the address of the paired
 * iron. The iron gets the settings over Bluetooth at every link (ble_station.c). Station only.
 */

#ifndef SETTINGS_STATION_H
#define SETTINGS_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

/* The ranges, as the stock menu's; the times are multiples of SET_TIME_STEP_S. */
#define SET_TEMP_MIN_C      100
#define SET_TEMP_MAX_C      400
#define SET_IDLE_MIN_S      30
#define SET_IDLE_MAX_S      2400        /* the stock stops at 900 */
#define SET_TIME_STEP_S     30
#define SET_STEP_MIN        1
#define SET_STEP_MAX        25
#define SET_LIGHT_MIN       1
#define SET_LIGHT_MAX       10
#define SET_SCREEN_COUNT    8           /* the home screens, enum screen in home_station.h */

struct station_settings {
    uint16_t work_c;            /* Work Temp: the home screen's setpoint */
    uint16_t boost_c;           /* Boost Temp: the setpoint while the iron's button is held out of the dock */
    uint16_t preheat_c;         /* Preheat Temp, <= work_c */
    uint16_t idle_s;            /* Idle Time: how long in the dock, from the docking or the last input, to Idle Temp */
    uint16_t idle_c;            /* Idle Temp: what the iron holds in the dock after Idle Time, if lower than Preheat Temp */
    uint16_t sleep_s;           /* Sleep Time: how long in the dock, or out of it without heat, to the sleep of the station and the iron's LED */
    uint8_t fahrenheit;         /* Temp Unit: 1 = deg F; the temperatures above stay in deg C */
    uint8_t step;               /* Temp Step, in the shown unit */
    uint8_t backlight;          /* Back Light: the display contrast is 25 times this */
    uint8_t screen;             /* Screen: the home screen, enum screen in home_station.h, < SET_SCREEN_COUNT */
    uint8_t nopd_heat;          /* No-PD Heat: 1 = the heat may be turned on while the USB-C source offers no PD above 5 V */
    uint8_t iron_addr[6];       /* the paired iron's BLE address as the scan reports it (pair_station.c); all zero = none */
    uint8_t beep_start;         /* Beep Start: 1 = one beep when the station starts */
    uint8_t beep_ready;         /* Beep Ready: 1 = one beep when the heat-up ends (the home screen's HEATING to READY) */
    uint8_t beep_low;           /* Beep Low: 1 = three beeps when the iron's supercapacitor is nearly empty */
};

/* The values in use; change them, then call settings_station_changed(). */
extern struct station_settings station_settings;

/* Load the record, or the defaults if there is none or it is not valid. */
void settings_station_init(void);

/* The settings changed at now (ticks of TMOS_GetSystemClock()): they are saved 3 s after the last call. */
void settings_station_changed(uint32_t now);

/* The menu's Reset at now: every setting back to its default, the paired iron forgotten with them; saved as a change. */
void settings_station_reset(uint32_t now);

/* Save the settings if the 3 s are up; call from the main loop. true if it saved them now and read them back as written. */
bool settings_station_poll(uint32_t now);

#endif

#endif
