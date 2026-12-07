/*
 * Stub application of the TS1C station or iron: on the station powers the dock while the iron sits in it
 * (dock_station.c); on the iron holds the power (PA9) and releases it after 7 s without external power on PA5 or PA12
 * and without a Bluetooth control link,
 * or, with the link, once the supercapacitor reads below 2.6 V (power_hold_poll). It feeds
 * the watchdog and serves its text commands (cmd_iron.c, cmd_station.c, the shared ones fw/common/cmd_sys.c) on a USB
 * serial port (fw/common/cdc.c), so that tools/ts1c.py reads and writes memory, reads the log, feeds the controls and resets it,
 * into the loader too to replace it. It logs to the NOINIT ring (tools/ts1c.py log) and a fault ends in
 * the loader with the exception state recorded (fault.c). The image id (build
 * time) is in the vector table, see startup.S.
 *
 * Bluetooth (ble.c): both boards serve their text commands over the Nordic UART Service and stream their log
 * (ble_peripheral.c), the station also finds the iron and polls it with them; the station shows what it reads on its
 * display (ui_station.c); the debug build (make BTLOG=1) only
 * broadcasts the log instead (ble_log.c). Everything is polled from the main loop but the BLE link layer interrupt and, on the iron in the
 * reg mode of heat.c, the TMR1 interrupt that ends each heater pulse and, on the station, the GPIO interrupt of
 * the dock's over-current signal PA9 (dock_station.c), the TMR2 interrupt that decodes the encoder at 1 kHz
 * (ui_station.c) and the interrupt of USB PD at 1 kHz, the lowest priority (pd.c; TMR3 on the station, which asks its
 * USB-C source for up to 12 V and powers the dock with it, TMR2 on the iron, which asks for 5 V and takes its USB-C limit
 * from the contract).
 *
 * The iron also measures (sense.c), logs its values once a minute instead of "alive" and charges its
 * supercapacitor from USB-C or the dock (charge.c); its tail LED shows the supercapacitor's level (led_iron.c). :HEAT:MODE (heat.c) measures the tip resistance, runs the
 * SC8815 in reverse mode at 12 V and, in that mode, fires one 100 ms heater pulse or holds the tip at a setpoint.
 */

#include "../common/board.h"
#include "../common/cdc.h"
#include "../common/cmd_sys.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "ble.h"
#include "charge.h"
#include "buzzer_station.h"
#include "cmd_iron.h"
#include "cmd_station.h"
#include "dock_station.h"
#include "heat.h"
#include "protocol.h"
#include "led_iron.h"
#include "pair_station.h"
#include "pd.h"
#include "sense.h"
#include "ui_station.h"
#include "version.h"

#define TICK_HZ             10u
#define ALIVE_PERIOD_S      5u

#define STACK_BASE          (NOINIT_BASE + NOINIT_SIZE)     /* the stack: 2 KB from here up to RAM_END */
#define STACK_PAINT         0x5354434Bu                     /* "KCTS" in memory */

/* The session of the USB serial port, set up by main(): no initial values in flash. */
static struct scpi usb_scpi;
#if defined(BOARD_STATION)
static char usb_reply[CMD_STATION_REPLY_SIZE];     /* :DISP:DATA?'s BMP is longer than a :MEM:READ? */
#else
static char usb_reply[CMD_REPLY_SIZE];
#endif

static void usb_error_log(int16_t code, const char *text, const char *head, unsigned head_len)
{
    log_printf("usb: error %d \"%s\" at \"", code, text);
    log_write(head, head_len);
    log_write("\"\n", 2);
}

/*
 * Fill the stack below the current frame with STACK_PAINT, so that its deepest use can be read back
 * over USB: tools/ts1c.py read 0x20007800 0x800, the painted words left at the bottom are unused.
 */
static void stack_paint(void)
{
    uint32_t sp;

    __asm__ volatile("mov %0, sp" : "=r"(sp));
    for (volatile uint32_t *p = (volatile uint32_t *)STACK_BASE; (uint32_t)p < sp - 32u; p++) {
        *p = STACK_PAINT;
    }
}

#if defined(BOARD_IRON)
#define HOLD_VBAT_MIN_MV    2600    /* heat.c's reg stops here too; the supercapacitor's minimum is 2.5 V */
#define PIN_POWER_HOLD      (1u << 9)

/*
 * The iron lets go of its power hold (PA9) after POWER_OFF_MS with no external power on PA5 (USB-C) or PA12 (the
 * dock) and, while a Bluetooth control link exists (ble_iron_linked(): a client that only reads the log does not
 * count), the supercapacitor not read at HOLD_VBAT_MIN_MV or more by an answering SC8815.
 * Heating alone does not hold it: in use the heat is commanded over Bluetooth and ends with the link, the commands
 * over USB are for debugging. External power is the stock's criterion for the USB-C
 * input and the dock and the link is its other one (autoOff_Task 0x1ABA0), not USB suspended that long as the loader does (power_poll): a charger with no USB host suspends
 * the bus, and the iron must stay on to charge. The station holds its link all the time, so with the link
 * alone the iron goes off once the supercapacitor runs down, or 7 s after the SC8815 stops answering.
 */
static void power_hold_poll(uint32_t now_ms)
{
    static bool low;
    static uint32_t since;
    const struct sense *s = sense_values();

    if (s->vin_mv >= TS1C_EXT_POWER_MV || s->dock_mv >= TS1C_EXT_POWER_MV
        || (ble_iron_linked() && sense_sc_ok() && s->sc_vbat_mv >= HOLD_VBAT_MIN_MV)) {
        low = false;
    } else if (!low) {
        low = true;
        since = now_ms;
    } else if (now_ms - since >= POWER_OFF_MS) {
        R32_PA_CLR = PIN_POWER_HOLD;
    }
}
#endif

/*
 * The main loop step running now, its name kept in NOINIT, so that the start after a watchdog reset logs the step that
 * was running when the watchdog fired and :SYST:INFO? reports it as STEP (the start's own lines overwrite that line in
 * the 1 KB ring: on both boards it was gone 10 s after the reset); a hang in an interrupt handler shows as the step it
 * interrupted.
 */
static void step(const char *name)
{
    noinit.loop_step = (uint32_t)name;
}

int main(void)
{
    board_init();                           /* first: on the iron it holds the power */
    uint32_t last_step = noinit.loop_step;  /* the step of the run before this start */

    step("start");                          /* a hang before the main loop shows as this, not as the last run's step */
    stack_paint();
    log_init();
#if defined(BOARD_IRON)
    usb_scpi.cmds = cmd_iron;
    usb_scpi.ncmds = cmd_iron_count;
#else
    usb_scpi.cmds = cmd_station;
    usb_scpi.ncmds = cmd_station_count;
#endif
    usb_scpi.out.buf = usb_reply;
    usb_scpi.out.size = sizeof(usb_reply);
    usb_scpi.name = "usb";
    usb_scpi.on_error = usb_error_log;
    cdc_init(&usb_scpi);
    log_printf("app start: %s, image %lu, reset flag %u\n", version_string(),
               *(const volatile uint32_t *)APP_IMAGE_ID_ADDR, (unsigned)reset_flag());
    if (reset_flag() == RST_FLAG_WTR) {
        cmd_sys_watchdog_step = last_step >= APP_BASE && last_step < APP_END ? (const char *)last_step : "unknown";
        log_printf("app: the watchdog reset the chip, main loop in %s\n", cmd_sys_watchdog_step);
    }
    step("init");
#if defined(BOARD_IRON)
    sense_init();
    charge_init();
    heat_init();
    led_init();
#else
    dock_station_init();
    buzzer_init();
    ui_station_init();
#endif
    pd_init();

    SYST_RVR = F_SYS_HZ / TICK_HZ - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
    pd_start();                             /* PD runs while ble_init() waits up to 3 s for the 32768 Hz crystal */
    uint32_t ticks = 0;                     /* SysTick wraps since start, TICK_HZ a second */
    bool ble = ble_init();

    for (;;) {
        wdog_feed();
        step("cdc_poll");
        cdc_poll();
        step("cmd_sys_poll");
        cmd_sys_poll();
        if (ble) {
            step("ble_poll");
            ble_poll();
        }
        if (SYST_CSR & SYST_CSR_COUNTFLAG) {
            ticks++;
#if defined(BOARD_IRON)
            step("sense_tick");
            sense_tick(ticks);
            step("charge_tick");
            charge_tick(ticks);
            step("heat_tick");
            heat_tick(ticks);
#else
            step("dock_station_tick");
            dock_station_tick();
            if (ticks % (ALIVE_PERIOD_S * TICK_HZ) == 0) {
                log_printf("alive %lu\n", ticks / TICK_HZ);
            }
#endif
        }
#if defined(BOARD_IRON)
        step("heat_poll");
        heat_poll();
        step("led_poll");
        led_poll();
        step("pd_poll");
        pd_poll();
        step("power_hold_poll");
        power_hold_poll(ticks * (1000u / TICK_HZ));
#else
        step("pair_station_poll");
        pair_station_poll(ticks * (1000u / TICK_HZ));
        step("buzzer_poll");
        buzzer_poll(ticks * (1000u / TICK_HZ));
        step("ui_station_poll");
        ui_station_poll(ticks * (1000u / TICK_HZ));
        step("pd_poll");
        pd_poll();
        step("power_poll");
        power_poll(ticks * (1000u / TICK_HZ));
#endif
    }
}
