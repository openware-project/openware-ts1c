/*
 * The station's text commands (docs/development.md, "Text commands"): the table fw/common/scpi.c runs a command line
 * against, everything the controls do and the state of the station and its iron. Their transports are the USB serial port
 * (fw/common/cdc.c, main.c) and Bluetooth (ble_peripheral.c), a session each. Station only.
 */

#ifndef CMD_STATION_H
#define CMD_STATION_H

#if defined(BOARD_STATION)

#include <stdint.h>

#include "oled.h"
#include "../common/scpi.h"

#define CMD_STATION_BMP_SIZE    (62u + OLED_WIDTH * OLED_HEIGHT / 8u)   /* :DISP:DATA?: the headers, then 1 bit a pixel */
/* The reply text of either transport: the longest reply, :DISP:DATA?'s block, its header, ;:SYST:ERR? and the LF. */
#define CMD_STATION_REPLY_SIZE  (CMD_STATION_BMP_SIZE + 64u)

extern const struct scpi_cmd cmd_station[];
extern const uint8_t cmd_station_count;

#endif

#endif
