/*
 * The iron's text commands (docs/development.md, "Text commands"): the table fw/common/scpi.c runs a command line
 * against. Their transports are ble_peripheral.c and the USB serial port (fw/common/cdc.c, main.c), a session each. Iron only.
 */

#ifndef CMD_IRON_H
#define CMD_IRON_H

#if defined(BOARD_IRON)

#include <stdint.h>

#include "../common/scpi.h"

extern const struct scpi_cmd cmd_iron[];
extern const uint8_t cmd_iron_count;

/*
 * The name ble_peripheral.c gives its session (struct scpi's name): a command from the session with this very name came over
 * Bluetooth, which the heat commands go by (heat_cmd_*()); any other session's is USB.
 */
extern const char cmd_iron_ble_name[];

#endif

#endif
