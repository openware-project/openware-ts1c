/*
 * Bluetooth of the application: the WCH BLE library V2.10 (vendor/wch/ble/) with the HAL of the WCH
 * examples ported here (ble.c), and the board's role on top of it: both boards are peripherals that serve their text
 * commands over the Nordic UART Service and stream their log (ble_peripheral.c, cmd_iron.c, cmd_station.c), the station
 * is also the central that finds the iron and polls it with them (ble_station.c). The debug build (make BTLOG=1) has
 * ble_log.c in place of both: the log broadcast in advertising, no link.
 */

#ifndef BLE_H
#define BLE_H

#include <stdbool.h>

/* The library's buffer for one link-layer data packet's payload: the stock firmware's, ATT MTU up to 146 on both boards. */
#define BLE_BUF_MAX_LEN     150u
/* The ATT MTU that fits it: less the L2CAP header of 4 bytes. */
#define BLE_ATT_MTU         (BLE_BUF_MAX_LEN - 4u)

/*
 * Links as peripheral: on the iron two (the station or a phone, and a log client), on the station one (a computer or a
 * phone; its link to the iron is its one link as central).
 */
#if defined(BOARD_IRON)
#define BLE_PERIPHERAL_LINKS    2u
#else
#define BLE_PERIPHERAL_LINKS    1u
#endif

/*
 * Start the 32768 Hz crystal and the RTC from it, initialise the library and its HAL task, then the
 * board's role. Call once from main() after cdc_init() and the SysTick setup; it serves USB and feeds
 * the watchdog while it waits for the crystal. false (and a log line): Bluetooth stays off.
 */
bool ble_init(void);

/* Run the library's pending events; call from the main loop when ble_init() returned true. */
void ble_poll(void);

/*
 * The board's role, called by ble_init() once the library runs (ble_peripheral.c on the iron, ble_station.c; ble_log.c
 * with BTLOG=1).
 */
void ble_role_init(void);

/*
 * The peripheral of both boards (ble_peripheral.c): its services, advertising and links. Call from ble_role_init() after
 * GAPRole_PeripheralInit() (and on the station GAPRole_CentralInit(), as the SDK's CentPeri example orders them).
 */
void ble_peripheral_init(void);

/*
 * Iron only (ble_peripheral.c; always false in ble_log.c): a central (the station, a phone) holds the control link now,
 * the link that runs the text commands; a log client alone does not count.
 */
bool ble_iron_linked(void);

#endif
