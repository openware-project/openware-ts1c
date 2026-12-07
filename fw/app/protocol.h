/*
 * The iron's protocol over Bluetooth, shared by the iron's server (ble_peripheral.c, cmd_iron.c) and the station's client
 * (ble_station.c): text commands (fw/common/scpi.h, docs/development.md, "Bluetooth demo") over the Nordic UART
 * Service, and the fields of their replies and parameters, named as the enums below without their prefix
 * (ts1c_*_names[]). The station serves its own commands (cmd_station.c) over the same service, and both boards the log.
 */

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

/*
 * The Nordic UART Service, 6e4000NN-b5a3-f393-e0a9-e50e24dcca9e, in the byte order of the air and of the WCH library
 * (little-endian): the service, RX (the client writes command lines, with or without response) and TX (the iron
 * notifies its reply lines).
 */
#define NUS_UUID(n)     { 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, (n), 0x00, 0x40, 0x6e }
#define NUS_SERVICE     0x01u
#define NUS_RX          0x02u
#define NUS_TX          0x03u

/*
 * The log service of both boards (ble_peripheral.c), e9d800NN-e737-4626-b0b6-5270d3335568 in the same byte order: the
 * service and its one characteristic, notify only, which streams the log ring to a client that turns its notifications on.
 */
#define LOG_UUID(n)     { 0x68, 0x55, 0x33, 0xd3, 0x70, 0x52, 0xb6, 0xb0, 0x26, 0x46, 0x37, 0xe7, (n), 0x00, 0xd8, 0xe9 }
#define LOG_SERVICE     0x01u
#define LOG_STREAM      0x02u

/* The iron's Bluetooth name: this and 8 hex digits. */
#define TS1C_NAME_PREFIX    "TS1C-"
/*
 * The station's Bluetooth name: this and 8 hex digits. It must not begin with TS1C_NAME_PREFIX: the station's own scan
 * and the phone app (web/devices/ts1c/protocol.js) take a name that does for an iron.
 */
#define TS1C_STATION_NAME_PREFIX    "TS1CS-"

/*
 * The telemetry, the fields of :MEAS?, one snapshot: integers, signed but for the words of TS1C_TEL_UNSIGNED, which
 * are 32-bit words (the station keeps all of them as int32_t).
 */
enum ts1c_tel {
    TS1C_TEL_UPTIME_DS,             /* uptime, 0.1 s */
    TS1C_TEL_VIN_MV,                /* USB-C VBUS, PA5, mV */
    TS1C_TEL_DOCK_MV,               /* dock contacts, PA12, mV */
    TS1C_TEL_VBUS_MV,               /* SC8815 node, mV */
    TS1C_TEL_VBAT_MV,               /* supercapacitor, mV */
    /* SC8815 IBUS, the current on the VBUS node side, mA, a magnitude without sign: in while charging, also in reg
     * from USB; out to the node in the reverse mode (otg, reg from the supercapacitor) */
    TS1C_TEL_IBUS_MA,
    TS1C_TEL_IBAT_MA,               /* SC8815 IBAT, the supercapacitor current, mA, a magnitude without sign */
    TS1C_TEL_SC_OK,                 /* 1 if the SC8815 answered at the last reading, so the four words above are current */
    TS1C_TEL_TIP_DC,                /* tip temperature, 0.1 deg C, signed */
    TS1C_TEL_TIP_UV,                /* thermocouple amplifier output at PA15, uV */
    TS1C_TEL_HANDLE_DC,             /* handle (cold junction), 0.1 deg C */
    TS1C_TEL_SUPERCAP_DC,           /* NTC on the supercapacitor, 0.1 deg C */
    TS1C_TEL_CHIP_DC,               /* the chip's own sensor, 0.1 deg C */
    TS1C_TEL_BC_LVL,                /* BC_LVL of the CC line the PD sink took: the source's advertised current, 0 none */
    TS1C_TEL_CHARGE_STATE,          /* 0 off, 1 on, 2 eoc, 3 hot, 4 fail, 5 otg */
    TS1C_TEL_VINREG_MV,             /* SC8815 VINREG, mV; 0 unless the charge is on */
    TS1C_TEL_IBUS_LIM_MA,           /* SC8815 IBUS limit, mA; 0 unless the charge is on */
    TS1C_TEL_HEAT_MODE,             /* HEAT_OFF 0, HEAT_RTIP 1, HEAT_OTG 2, HEAT_REG 4 */
    TS1C_TEL_REG_SRC,               /* reg's power source: 0 cap, 1 to-usb, 2 usb, 3 to-cap; 0 unless reg runs */
    TS1C_TEL_SETPOINT_C,            /* the user's setpoint, deg C; 0 unless reg is the mode or pending */
    TS1C_TEL_REG_SP_C,              /* the setpoint the controller works to now, deg C; 0 unless reg runs */
    TS1C_TEL_PULSE_US,              /* the last pulse length, us; 0 unless reg runs */
    TS1C_TEL_DUTY_PERMILLE,         /* heater on-time over the last full second, per mille; 0 unless reg runs */
    TS1C_TEL_POWER_DW,              /* estimated heater power, 0.1 W; 0 unless reg runs */
    TS1C_TEL_TIP_MOHM,              /* the last tip resistance rtip measured since the reset, mOhm; 0 if none */
    TS1C_TEL_IMAGE_ID,              /* the iron's build id (IMAGE_ID, the word at 0x601C) */
    TS1C_TEL_SWITCHES,              /* the power switches as the pins and timers are at the snapshot (TS1C_SW_SC8815: see it): TS1C_SW_* bits */
    /* 1 if the iron's USB-C source can give more than 5 V (its caps hold a fixed PDO that pd_caps_power_hv() takes above
     * 5 V) and the latch of two failed transitions above 5 V is not set, else 0; the station allows the heat by it */
    TS1C_TEL_PD_HV,
    /* the iron's firmware version: major << 16 | minor << 8 | patch, bit 31 set for a build that is not exactly a tagged
     * release (version_word(), version.h) */
    TS1C_TEL_VERSION,
    TS1C_TEL_COUNT
};

/* The telemetry words printed as unsigned. */
#define TS1C_TEL_UNSIGNED           ((1u << TS1C_TEL_IMAGE_ID) | (1u << TS1C_TEL_VERSION))

static const char *const ts1c_tel_names[TS1C_TEL_COUNT] = {
    [TS1C_TEL_UPTIME_DS] = "UPTIME_DS", [TS1C_TEL_VIN_MV] = "VIN_MV", [TS1C_TEL_DOCK_MV] = "DOCK_MV",
    [TS1C_TEL_VBUS_MV] = "VBUS_MV", [TS1C_TEL_VBAT_MV] = "VBAT_MV", [TS1C_TEL_IBUS_MA] = "IBUS_MA",
    [TS1C_TEL_IBAT_MA] = "IBAT_MA", [TS1C_TEL_SC_OK] = "SC_OK", [TS1C_TEL_TIP_DC] = "TIP_DC", [TS1C_TEL_TIP_UV] = "TIP_UV",
    [TS1C_TEL_HANDLE_DC] = "HANDLE_DC", [TS1C_TEL_SUPERCAP_DC] = "SUPERCAP_DC", [TS1C_TEL_CHIP_DC] = "CHIP_DC",
    [TS1C_TEL_BC_LVL] = "BC_LVL", [TS1C_TEL_CHARGE_STATE] = "CHARGE_STATE", [TS1C_TEL_VINREG_MV] = "VINREG_MV",
    [TS1C_TEL_IBUS_LIM_MA] = "IBUS_LIM_MA", [TS1C_TEL_HEAT_MODE] = "HEAT_MODE", [TS1C_TEL_REG_SRC] = "REG_SRC",
    [TS1C_TEL_SETPOINT_C] = "SETPOINT_C", [TS1C_TEL_REG_SP_C] = "REG_SP_C", [TS1C_TEL_PULSE_US] = "PULSE_US",
    [TS1C_TEL_DUTY_PERMILLE] = "DUTY_PERMILLE", [TS1C_TEL_POWER_DW] = "POWER_DW", [TS1C_TEL_TIP_MOHM] = "TIP_MOHM",
    [TS1C_TEL_IMAGE_ID] = "IMAGE_ID", [TS1C_TEL_SWITCHES] = "SWITCHES", [TS1C_TEL_PD_HV] = "PD_HV",
    [TS1C_TEL_VERSION] = "VERSION",
};

/* Bits of TS1C_TEL_SWITCHES: each is set while that switch conducts (TS1C_SW_SC8815 also while a heater pulse holds the charging converter). */
#define TS1C_SW_USB                 (1u << 0)   /* USB-C VBUS onto the SC8815 node: PB4 reads 1 */
#define TS1C_SW_DOCK                (1u << 1)   /* the dock contacts onto the node: TMR3 PWM on PA2 runs, the PB8 latch reads 0 */
#define TS1C_SW_SC8815              (1u << 2)   /* the converter enabled: PSTOP (PB14) reads 0, or a heater pulse holds it at 1 while the charge is on; at EOC (charge state 2) it does not switch */
#define TS1C_SW_REVERSE             (1u << 3)   /* ... in reverse mode, 12 V onto the node (charge state otg) */
#define TS1C_SW_HEATER              (1u << 4)   /* a heater pulse is on: TMR0 PWM on PA3 runs */

/*
 * The iron's settings, :SETT:<name> <value> and the fields of :SETT?. The iron keeps them in RAM, factory values after
 * a reset; the station writes them at every link and on every change.
 */
enum ts1c_set {
    TS1C_SET_PREHEAT_C,             /* the setpoint in the dock, deg C (from 5 V at most 150); the station sends Idle Temp here when it is lower, after Idle Time in the dock */
    TS1C_SET_OFF_S,                 /* this long after the start of reg, the lift or the last press of the button, not counting the time in the dock with the station linked: the heat off; 0 never */
    TS1C_SET_BOOST_C,               /* the setpoint while the button is held out of the dock, deg C */
    TS1C_SET_COUNT
};

static const char *const ts1c_set_names[TS1C_SET_COUNT] = {
    [TS1C_SET_PREHEAT_C] = "PREHEAT", [TS1C_SET_OFF_S] = "OFF", [TS1C_SET_BOOST_C] = "BOOST",
};

/*
 * The station's dock word, the parameters of :DOCK in this order and the fields of :DOCK?, sent by the station at every
 * link, at every change of its dock sensor, of its USB PD contract (pd.c) and of its sleep; the iron forgets it at the
 * link's end.
 */
enum ts1c_dockw {
    TS1C_DOCKW_IN,                  /* a boolean: ON while the station's dock sensor sees the iron in the dock */
    TS1C_DOCKW_MV,                  /* the station's PD contract, mV; 0 without PD or while not known */
    TS1C_DOCKW_BUDGET_MA,           /* what the dock may take, mA: the contract's current less 200; 0 without PD */
    TS1C_DOCKW_SLEEP,               /* a boolean: ON while the station sleeps: the iron's tail LED is off */
    TS1C_DOCKW_COUNT
};

static const char *const ts1c_dockw_names[TS1C_DOCKW_COUNT] = {
    [TS1C_DOCKW_IN] = "IN", [TS1C_DOCKW_MV] = "MV", [TS1C_DOCKW_BUDGET_MA] = "BUDGET_MA", [TS1C_DOCKW_SLEEP] = "SLEEP",
};

/* A station contract from this voltage up (9 or 12 V) is an HV dock: the iron's budget rules (charge.c) and the screens' dock power. */
#define TS1C_DOCK_HV_MV             7000

/*
 * The iron's USB PD snapshot, the fields of :PD?, unsigned integers (the PDOs in hex, 0x and 8 digits): pd_status_get()
 * of the iron's sink (pd.h).
 */
#define TS1C_PDW_PDOS               7u              /* the raw source PDOs: PD_MAX_PDO */

enum ts1c_pdw {
    TS1C_PDW_STATE,                 /* enum pd_state: 0 no chip, 1 no source, 2 no PD, 3 waiting for caps, 4 negotiating, 5 ready */
    TS1C_PDW_CC,                    /* the CC taken, 1 or 2, 0 none yet */
    TS1C_PDW_BC_LVL,                /* its BC_LVL: 1 default USB, 2 1.5 A, 3 3 A; 0 none */
    TS1C_PDW_REV,                   /* the major PD revision of the caps, 0 none */
    TS1C_PDW_PDO_COUNT,             /* the caps' PDO count, 0 none */
    TS1C_PDW_PDO,                   /* TS1C_PDW_PDOS words from here: the raw source PDOs, in order */
    TS1C_PDW_REQ_MV = TS1C_PDW_PDO + TS1C_PDW_PDOS, /* the last Request: voltage, mV, 0 none */
    TS1C_PDW_REQ_MA,                /* ... current, mA */
    TS1C_PDW_CONTRACT_MV,           /* the contract, mV; 0 without one */
    TS1C_PDW_CONTRACT_MA,           /* ... mA */
    TS1C_PDW_LONGEST_US,            /* the longest service of the PD interrupt since the start, us */
    TS1C_PDW_COUNT
};

#define TS1C_PDW_HEX                (((1u << TS1C_PDW_PDOS) - 1u) << TS1C_PDW_PDO)  /* the words given in hex: the PDOs */

_Static_assert(TS1C_PDW_PDOS == 7u, "ts1c_pdw_names[] names 7 PDOs");

static const char *const ts1c_pdw_names[TS1C_PDW_COUNT] = {
    [TS1C_PDW_STATE] = "STATE", [TS1C_PDW_CC] = "CC", [TS1C_PDW_BC_LVL] = "BC_LVL", [TS1C_PDW_REV] = "REV",
    [TS1C_PDW_PDO_COUNT] = "PDO_COUNT", [TS1C_PDW_PDO] = "PDO1", [TS1C_PDW_PDO + 1] = "PDO2", [TS1C_PDW_PDO + 2] = "PDO3",
    [TS1C_PDW_PDO + 3] = "PDO4", [TS1C_PDW_PDO + 4] = "PDO5", [TS1C_PDW_PDO + 5] = "PDO6", [TS1C_PDW_PDO + 6] = "PDO7",
    [TS1C_PDW_REQ_MV] = "REQ_MV", [TS1C_PDW_REQ_MA] = "REQ_MA", [TS1C_PDW_CONTRACT_MV] = "CONTRACT_MV",
    [TS1C_PDW_CONTRACT_MA] = "CONTRACT_MA", [TS1C_PDW_LONGEST_US] = "LONGEST_US",
};

/* Values of TS1C_TEL_CHARGE_STATE. */
#define TS1C_TEL_CHARGE_OFF         0
#define TS1C_TEL_CHARGE_ON          1
#define TS1C_TEL_CHARGE_EOC         2
#define TS1C_TEL_CHARGE_HOT         3
#define TS1C_TEL_CHARGE_FAIL        4
#define TS1C_TEL_CHARGE_OTG         5

/* Values of TS1C_TEL_REG_SRC. */
#define TS1C_TEL_SRC_CAP            0
#define TS1C_TEL_SRC_TO_USB         1
#define TS1C_TEL_SRC_USB            2
#define TS1C_TEL_SRC_TO_CAP         3

/*
 * The iron's inputs as its charge (charge.c) treats them, which the station's screens show as what each input can give.
 * The dock counts as present from TS1C_DOCK_MIN_MV on its contacts (dock_PowerTask 0x10F3C takes it above 4 V, PA12 x 11)
 * and gets the input current limit TS1C_DOCK_MA. USB-C gets, with a PD contract, its current less 200 mA (pd_usb_limit_ma()
 * in pd.h; the station takes the contract from the iron's PD snapshot, :PD?), without one ts1c_source_ma() by BC_LVL
 * 1..3 (default USB, 1.5 A, 3 A).
 * Default USB is taken as 2 A, not 0.5 A: a USB-A to USB-C cable announces it through the resistor in its plug whatever
 * the port can give (docs/SPEC.md). Any other default USB source gets 2 A too: one that cannot give it either sags, and
 * VINREG holds the node, or cuts its output on overcurrent.
 */
#define TS1C_DOCK_MIN_MV            4000
/* USB-C VBUS (PA5 x 11) or the dock contacts (PA12 x 11) below this are no external power (autoOff_Task 0x1ABA0); on USB-C also no source. */
#define TS1C_EXT_POWER_MV           3500
#define TS1C_DOCK_MA                1000

static inline uint16_t ts1c_source_ma(unsigned bc_lvl)
{
    static const uint16_t ma[4] = { 0, 2000, 1500, 3000 };

    return ma[bc_lvl & 3u];
}

#endif
