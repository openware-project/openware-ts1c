/*
 * The station as the iron's central (role of Central/APP/central.c of the WCH SDK, reworked). It scans for a device
 * named TS1C-... (protocol.h) whose scan response lists the Nordic UART Service (NUS), connects, asks for the ATT MTU of
 * BLE_ATT_MTU, finds the service, its RX and TX characteristics and TX's CCCD, and turns TX's notifications on. Then it
 * polls the iron with lines of text commands (docs/development.md, "Bluetooth demo"), each written to RX without response:
 * the writes waiting first (the dock word, the settings, the setpoint), then :MEAS?, then :PD? if PD_PERIOD has passed
 * since the last line that asked it, then :SYST:ERR? if the line writes; the first line of a link also asks *IDN?. The
 * iron's reply comes back as one line in TX's notifications and is taken apart by the names of its fields into the
 * state the user interface reads (ble_station.h); the identity is kept for the link (:IRON:IDN?, asked again with the
 * line's writes when its reply is lost), it and the first telemetry of a link go to the log, so does an error the iron
 * reports. The next line goes TEL_PERIOD after a reply ends, at once if a write waits; a reply that
 * has not come REPLY_TIMEOUT after its line is given up, and the line's writes wait again.
 * The setpoint (:TEMP) and the settings (settings_station.h: :SETT:PREHEAT, :SETT:OFF, :SETT:BOOST) are sent on the user
 * interface's request, and the settings at every link. The dock sensor (dock_station_iron_in()), the USB PD contract
 * (pd.c: its voltage and the dock's budget) and the station's sleep go as :DOCK before the settings at every link and,
 * on the user interface's and pd_poll()'s request, at every change. Each is read when its line is made.
 * Which iron it connects to is decided by pair_station.c: the paired one, or, while an iron in the dock is looked for, any
 * one not turned down; the iron that is not the paired one gets no writes and no :PD? and is disconnected on
 * pair_station.c's request (ble_station_disconnect()).
 * After a disconnect it scans again.
 * The station is a peripheral at the same time (ble_peripheral.c: its own commands and its log for a computer or a
 * phone), as the SDK's CentPeri example: the library hands this role the events of the link as central only.
 */

#if defined(BOARD_STATION)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "ble_station.h"
#include "dock_station.h"
#include "pair_station.h"
#include "pd.h"
#include "protocol.h"
#include "settings_station.h"
#include "ui_station.h"
#include "../common/log.h"
#include "../common/scpi.h"

#define SCAN_DURATION       2400u       /* 625 us units: 1.5 s per scan */
#define CONN_INTERVAL_MIN   20u         /* 1.25 ms units, as the WCH example */
#define CONN_INTERVAL_MAX   100u
#define CONN_TIMEOUT        100u        /* 10 ms units: 1 s */
#define LINK_TIMEOUT        3200u       /* 625 us units: give up connecting after 2 s */
#define TEL_PERIOD          400u        /* 625 us units: the next line goes 0.25 s after a reply ends */
#define IRON_OFF_S          2400u       /* the iron's off timer out of the dock, s: 40 min from the start, the lift or a press of its button, not a setting */
#define PD_PERIOD           1600u       /* 625 us units: :PD? again in the first line 1 s after the last line that asked it */
#define REPLY_TIMEOUT       3200u       /* 625 us units: a reply that has not come 2 s after its line is given up */
#define SEND_RETRY          16u         /* 625 us units: 10 ms, the next try of a write that found no buffer */
#define LINE_SIZE           160u        /* a command line: all the writes and queries take about 110 bytes */
#define REPLY_SIZE          1024u       /* a reply line: *IDN?, :MEAS?, :PD? and :SYST:ERR? take about 800 bytes */

#define START_DEVICE_EVT    0x0001u
#define LINK_TIMEOUT_EVT    0x0002u
#define POLL_EVT            0x0004u     /* the next line, if none is out */
#define SEND_EVT            0x0008u     /* the rest of the line out */
#define REPLY_TIMEOUT_EVT   0x0010u

enum step {
    STEP_IDLE,              /* no GATT procedure: before the link is ready, or ready */
    STEP_MTU,               /* exchanging the ATT MTU */
    STEP_SERVICE,           /* finding NUS */
    STEP_CHARS,             /* finding its RX and TX among its characteristics */
    STEP_CCCD,              /* finding TX's CCCD */
    STEP_NOTIFY,            /* turning TX's notifications on */
};

static tmosTaskID station_task;
static bool found;                          /* the iron is known: connect when the scan ends */
static bool searching_logged;               /* "scanning" is logged once per search */
static uint8_t named_addr[B_ADDR_LEN];      /* the last device heard with a TS1C- name ... */
static bool named;                          /* ... valid */
static uint8_t peer_addr[B_ADDR_LEN];
static bool terminating;                    /* ble_station_disconnect() has ended this link; cleared when it is over */
static uint8_t peer_addr_type;
static int8_t peer_rssi;
static uint16_t conn_handle = GAP_CONNHANDLE_INIT;
static enum step step;
static uint16_t service_start, service_end;
static uint16_t rx_handle, tx_handle, cccd_handle;
static bool ready;                          /* TX's notifications are on: lines may go */
static struct station_link link_state;
static bool dock_pending;                   /* :DOCK waits for the next line; its values are read when the line is made */
static bool settings_pending;               /* the settings wait likewise */
static bool write_pending;                  /* a :TEMP value waits likewise */
static uint16_t write_value;                /* the value waiting */
static bool write_done;                     /* a line with :TEMP has its reply; the next telemetry stored shows its result */
static bool first_line;                     /* the next line is the link's first: *IDN? */
static bool tel_logged;                     /* the link's first telemetry is in the log */
static uint32_t pd_asked_at;                /* TMOS_GetSystemClock() when the last line with :PD? was made */

static char line_buf[LINE_SIZE];
static struct scpi_out line = { line_buf, sizeof(line_buf), 0 };
static uint16_t line_sent;                  /* bytes of the line written */
static bool awaiting;                       /* a line is out, its reply not complete */
static char reply_buf[REPLY_SIZE];
static struct scpi_line reply = { reply_buf, sizeof(reply_buf), 0, false, false, 0, 0, 0 };

/* What the line out asks and writes: its reply's parts, in order, are *IDN?'s, :MEAS?'s, :PD?'s and :SYST:ERR?'s. */
static struct {
    bool idn, pd, err;
    bool dock, settings, temp;
    bool dock_in;
    uint16_t temp_c;
} asked;

static const uint8_t nus_service_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_SERVICE);
static const uint8_t nus_rx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_RX);
static const uint8_t nus_tx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_TX);

static void scan(void)
{
    if (!searching_logged) {
        searching_logged = true;
        log_printf("ble: scanning for " TS1C_NAME_PREFIX "... with NUS\n");
    }
    found = false;
    named = false;
    GAPRole_CentralStartDiscovery(DEVDISC_MODE_ALL, TRUE, FALSE);
}

/* Advertising or scan response data: does it carry a TS1C- name, does it list the NUS UUID? */
static void adv_parse(const gapDeviceInfoEvent_t *info, bool *name, bool *nus)
{
    const uint8_t *p = info->pEvtData;
    const uint8_t *end = p + info->dataLen;
    const unsigned prefix = sizeof(TS1C_NAME_PREFIX) - 1u;

    *name = *nus = false;
    while (p + 1 < end && p[0] != 0 && p + 1 + p[0] <= end) {
        uint8_t type = p[1];
        uint8_t len = p[0] - 1u;
        const uint8_t *data = p + 2;

        if (type == GAP_ADTYPE_128BIT_MORE || type == GAP_ADTYPE_128BIT_COMPLETE) {
            for (uint8_t i = 0; i + ATT_UUID_SIZE <= len; i += ATT_UUID_SIZE) {
                if (tmos_memcmp(&data[i], nus_service_uuid, ATT_UUID_SIZE)) {
                    *nus = true;
                }
            }
        } else if ((type == GAP_ADTYPE_LOCAL_NAME_COMPLETE || type == GAP_ADTYPE_LOCAL_NAME_SHORT) && len >= prefix
                   && tmos_memcmp(data, TS1C_NAME_PREFIX, prefix)) {
            *name = true;
        }
        p += 1 + p[0];
    }
}

/* The first step of a link: NUS. */
static void discover_service(void)
{
    service_start = service_end = 0;
    step = STEP_SERVICE;
    if (GATT_DiscPrimaryServiceByUUID(conn_handle, (uint8_t *)nus_service_uuid, ATT_UUID_SIZE, station_task) != SUCCESS) {
        log_printf("ble: service discovery could not start\n");
        step = STEP_IDLE;
    }
}

/* ---- Lines out ---------------------------------------------------------------- */

/* The rest of the line, in writes without response of the ATT MTU less 3; one that finds no buffer goes SEND_RETRY later. */
static void send_line(void)
{
    while (line_sent < line.len) {
        attWriteReq_t req;
        uint16_t max = ATT_GetMTU(conn_handle) - 3u;
        uint16_t n = line.len - line_sent < max ? line.len - line_sent : max;
        bStatus_t status;

        req.handle = rx_handle;
        req.len = n;
        req.sig = FALSE;
        req.cmd = TRUE;
        req.pValue = GATT_bm_alloc(conn_handle, ATT_WRITE_CMD, n, NULL, 0);
        if (req.pValue == NULL) {
            tmos_start_task(station_task, SEND_EVT, SEND_RETRY);
            return;
        }
        tmos_memcpy(req.pValue, &line.buf[line_sent], n);
        status = GATT_WriteNoRsp(conn_handle, &req);
        if (status != SUCCESS) {
            GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_CMD);
            if (status == MSG_BUFFER_NOT_AVAIL || status == bleMemAllocError || status == blePending) {
                tmos_start_task(station_task, SEND_EVT, SEND_RETRY);
            } else {
                log_printf("ble: write error 0x%02x\n", (unsigned)status);    /* the link is going: its end cleans up */
            }
            return;
        }
        line_sent += n;
    }
}

/* The settings the iron takes (enum ts1c_set) from the station's settings. */
static void put_settings(void)
{
    /* after Idle Time in the dock the iron holds the lower of Preheat Temp and Idle Temp */
    uint16_t preheat = ui_station_dock_idle() && station_settings.idle_c < station_settings.preheat_c
                       ? station_settings.idle_c : station_settings.preheat_c;

    scpi_put(&line, ":SETT:PREHEAT ");
    scpi_put_uint(&line, preheat);
    scpi_put(&line, ";:SETT:OFF ");
    scpi_put_uint(&line, IRON_OFF_S);
    scpi_put(&line, ";:SETT:BOOST ");
    scpi_put_uint(&line, station_settings.boost_c);
    scpi_put_char(&line, ';');
}

/* Makes the next line and starts it, if the link is ready and no line is out. */
static void poll(void)
{
    if (!ready || awaiting) {
        return;
    }
    tmos_stop_task(station_task, POLL_EVT);
    tmos_memset(&asked, 0, sizeof(asked));
    line.len = 0;
    line_sent = 0;
    if (dock_pending) {
        dock_pending = false;
        asked.dock = true;
        asked.dock_in = dock_station_iron_in();
        scpi_put(&line, ":DOCK ");
        scpi_put_bool(&line, asked.dock_in);
        scpi_put_char(&line, ',');
        scpi_put_uint(&line, pd_contract_mv());
        scpi_put_char(&line, ',');
        scpi_put_uint(&line, pd_budget_ma());
        scpi_put_char(&line, ',');
        scpi_put_bool(&line, ui_station_asleep());
        scpi_put_char(&line, ';');
    }
    if (settings_pending) {
        settings_pending = false;
        asked.settings = true;
        put_settings();
    }
    if (write_pending) {
        write_pending = false;
        asked.temp = true;
        asked.temp_c = write_value;
        scpi_put(&line, ":TEMP ");
        scpi_put_uint(&line, write_value);
        scpi_put_char(&line, ';');
    }
    if (first_line) {
        first_line = false;
        asked.idn = true;
        scpi_put(&line, "*IDN?;");
    }
    scpi_put(&line, ":MEAS?");
    if (pair_station_ours(peer_addr) && (uint32_t)(TMOS_GetSystemClock() - pd_asked_at) >= PD_PERIOD) {
        pd_asked_at = TMOS_GetSystemClock();
        asked.pd = true;
        scpi_put(&line, ";:PD?");
    }
    if (asked.dock || asked.settings || asked.temp) {
        asked.err = true;
        scpi_put(&line, ";:SYST:ERR?");
    }
    scpi_end_line(&line);
    awaiting = true;
    tmos_start_task(station_task, REPLY_TIMEOUT_EVT, REPLY_TIMEOUT);
    send_line();
}

/*
 * The writes of the line out wait again: it got no reply, or one that does not answer it (a late reply of the line
 * before). Each sets a value, so sending it twice is harmless; a newer value waiting stays.
 */
static void requeue(void)
{
    first_line |= asked.idn;            /* *IDN? again: the identity is kept for the link (station_link.idn) */
    dock_pending |= asked.dock;
    settings_pending |= asked.settings;
    if (asked.temp && !write_pending) {
        write_pending = true;
        write_value = asked.temp_c;
    }
}

/* The line's reply is over or given up: the next line TEL_PERIOD later, at once if a write waits. */
static void reply_over(void)
{
    awaiting = false;
    tmos_stop_task(station_task, REPLY_TIMEOUT_EVT);
    if (dock_pending || settings_pending || write_pending) {
        tmos_set_event(station_task, POLL_EVT);
    } else {
        tmos_start_task(station_task, POLL_EVT, TEL_PERIOD);
    }
}

/* ---- Replies in ----------------------------------------------------------------- */

static bool name_is(const char *name, const char *p, const char *end)
{
    for (; p < end && *name != '\0'; p++, name++) {
        if (*p != *name) {
            return false;
        }
    }
    return p == end && *name == '\0';
}

/*
 * Fields NAME=value, ',' between them, in [p, end) into words[] by names[] (count of them, 32 at most); a name that is
 * not there is passed over. true if every one of the names came with a number.
 */
static bool take_fields(const char *p, const char *end, const char *const *names, unsigned count, int32_t *words)
{
    uint32_t seen = 0;

    for (unsigned field = 0; p < end; field++) {
        const char *stop = p, *eq = NULL;
        unsigned k;

        for (; stop < end && *stop != ','; stop++) {
            if (*stop == '=' && eq == NULL) {
                eq = stop;
            }
        }
        if (eq == NULL) {
            return false;
        }
        /* the iron sends them in the enum's order: that one first */
        k = field < count && name_is(names[field], p, eq) ? field : 0;
        while (k < count && !name_is(names[k], p, eq)) {
            k++;
        }
        if (k < count) {
            if (!scpi_parse_int(eq + 1, (unsigned)(stop - eq - 1), &words[k])) {
                return false;
            }
            seen |= 1u << k;
        }
        p = stop + 1;
    }
    return seen == (count < 32u ? (1u << count) - 1u : 0xFFFFFFFFu);
}

static void log_tel(void)
{
    const int32_t *v = link_state.tel;

    log_printf("ble: telemetry: uptime %ld x0.1 s, vin %ld dock %ld vbus %ld vbat %ld mV, ibus %ld ibat %ld mA sc_ok %ld\n",
               v[TS1C_TEL_UPTIME_DS], v[TS1C_TEL_VIN_MV], v[TS1C_TEL_DOCK_MV], v[TS1C_TEL_VBUS_MV], v[TS1C_TEL_VBAT_MV],
               v[TS1C_TEL_IBUS_MA], v[TS1C_TEL_IBAT_MA], v[TS1C_TEL_SC_OK]);
    log_printf("ble:   tip %ld handle %ld supercap %ld chip %ld x0.1 C, tip %ld uV, bc %ld, charge state %ld"
               " vinreg %ld mV ibus_lim %ld mA\n", v[TS1C_TEL_TIP_DC], v[TS1C_TEL_HANDLE_DC],
               v[TS1C_TEL_SUPERCAP_DC], v[TS1C_TEL_CHIP_DC], v[TS1C_TEL_TIP_UV], v[TS1C_TEL_BC_LVL],
               v[TS1C_TEL_CHARGE_STATE], v[TS1C_TEL_VINREG_MV], v[TS1C_TEL_IBUS_LIM_MA]);
    log_printf("ble:   heat mode %ld src %ld set %ld reg_sp %ld C, pulse %ld us duty %ld permille power %ld x0.1 W"
               " tip_res %ld mOhm switches 0x%02lx\n", v[TS1C_TEL_HEAT_MODE], v[TS1C_TEL_REG_SRC], v[TS1C_TEL_SETPOINT_C],
               v[TS1C_TEL_REG_SP_C], v[TS1C_TEL_PULSE_US], v[TS1C_TEL_DUTY_PERMILLE], v[TS1C_TEL_POWER_DW],
               v[TS1C_TEL_TIP_MOHM], v[TS1C_TEL_SWITCHES]);
}

/*
 * :MEAS?'s fields into the state the user interface reads; the first reading of a link makes it linked. A reading
 * after a :TEMP shows its result, so the write is no longer busy unless another one waits.
 */
static void take_tel(const char *p, const char *end)
{
    int32_t tel[TS1C_TEL_COUNT];

    if (terminating) {
        return;                         /* the link is being ended: nothing of it is stored */
    }
    if (!take_fields(p, end, ts1c_tel_names, TS1C_TEL_COUNT, tel)) {
        log_printf("ble: telemetry not taken: %u bytes\n", (unsigned)(end - p));
        return;
    }
    tmos_memcpy(link_state.tel, tel, sizeof(tel));
    link_state.tel_seq++;
    if (!tel_logged) {
        tel_logged = true;
        log_tel();
    }
    if (!pair_station_ours(peer_addr)) {
        return;                         /* a stranger under check (pair_station.c) is not shown */
    }
    if (write_done && !write_pending) {
        link_state.write_busy = false;
    }
    write_done = false;
    link_state.linked = true;
    link_state.seq++;
}

/* :PD?'s fields into the iron's PD snapshot of the link for the user interface. */
static void take_pd(const char *p, const char *end)
{
    int32_t pd[TS1C_PDW_COUNT];

    if (terminating || !pair_station_ours(peer_addr)) {
        return;
    }
    if (!take_fields(p, end, ts1c_pdw_names, TS1C_PDW_COUNT, pd)) {
        log_printf("ble: PD snapshot not taken: %u bytes\n", (unsigned)(end - p));
        return;
    }
    tmos_memcpy(link_state.pd, pd, sizeof(pd));
    link_state.pd_valid = true;
}

/* :SYST:ERR?'s <code>,"<text>": an error logged; without one the line's writes are. */
static void take_err(const char *p, const char *end)
{
    const char *comma = p;
    int32_t code;

    while (comma < end && *comma != ',') {
        comma++;
    }
    if (!scpi_parse_int(p, (unsigned)(comma - p), &code) || code != 0) {
        log_printf("ble: iron error ");
        log_write(p, (size_t)(end - p));
        log_write("\n", 1);
        return;
    }
    if (asked.dock) {
        log_printf("ble: dock %u written\n", (unsigned)asked.dock_in);
    }
    if (asked.settings) {
        log_printf("ble: settings written\n");
    }
    if (asked.temp) {
        log_printf("ble: temp %u written\n", (unsigned)asked.temp_c);
    }
}

/* A reply line: its parts, split at the ';' outside quotes, to the queries of the line in their order. */
static void take_reply(const char *p, unsigned len)
{
    const char *end = p + len;
    const char *part[4], *part_end[4];
    unsigned parts = 0;
    unsigned want = 1u + asked.idn + asked.pd + asked.err;
    unsigned k = 0;
    bool quoted = false;

    for (const char *q = p; ; q++) {
        if (q == end || (*q == ';' && !quoted)) {
            if (parts < 4u) {
                part[parts] = p;
                part_end[parts] = q;
            }
            parts++;
            p = q + 1;
            if (q == end) {
                break;
            }
        } else if (*q == '"') {
            quoted = !quoted;
        }
    }
    if (parts != want) {
        log_printf("ble: reply of %u parts to %u queries\n", parts, want);
        requeue();
        return;
    }
    if (asked.idn) {
        unsigned n = (unsigned)(part_end[k] - part[k]);

        n = n < BLE_IRON_IDN_SIZE ? n : BLE_IRON_IDN_SIZE;
        tmos_memcpy(link_state.idn, part[k], n);
        link_state.idn_len = (uint8_t)n;
        log_printf("ble: iron ");
        log_write(part[k], (size_t)(part_end[k] - part[k]));
        log_write("\n", 1);
        k++;
    }
    if (asked.temp) {
        write_done = true;              /* the telemetry of this reply shows it */
    }
    take_tel(part[k], part_end[k]);
    k++;
    if (asked.pd) {
        take_pd(part[k], part_end[k]);
        k++;
    }
    if (asked.err) {
        take_err(part[k], part_end[k]);
    }
}

/* A notification of TX: its bytes to the reply line. */
static void notified(const attHandleValueNoti_t *noti)
{
    if (noti->handle != tx_handle) {
        return;
    }
    for (uint16_t i = 0; i < noti->len; i++) {
        if (!scpi_line_feed(&reply, noti->pValue[i])) {
            continue;
        }
        if (!awaiting) {
            log_printf("ble: reply without a line, dropped\n");    /* one that came after its time ran out */
        } else if (reply.overrun) {
            log_printf("ble: reply over %u bytes, dropped\n", (unsigned)REPLY_SIZE);
            requeue();
            reply_over();
        } else {
            take_reply(reply.buf, reply.len);
            reply_over();
        }
    }
}

/* ---- The link ----------------------------------------------------------------- */

/* Reads the attribute of the UUID found between the handles start and end. */
static void read_by_uuid(const uint8_t *uuid, uint8_t len, uint16_t start, uint16_t end)
{
    attReadByTypeReq_t req;

    req.startHandle = start;
    req.endHandle = end;
    req.type.len = len;
    tmos_memcpy(req.type.uuid, uuid, len);
    if (GATT_ReadUsingCharUUID(conn_handle, &req, station_task) != SUCCESS) {
        log_printf("ble: read by UUID could not start\n");
        step = STEP_IDLE;
    }
}

/* TX's notifications are on: the first line goes, and to the paired iron the dock word and the settings with it. */
static void link_ready(void)
{
    step = STEP_IDLE;
    ready = true;
    first_line = true;
    tel_logged = false;
    pd_asked_at = TMOS_GetSystemClock() - PD_PERIOD;
    if (pair_station_ours(peer_addr)) {
        dock_pending = true;            /* an iron not yet paired gets them when it is (pair_station.c) */
        settings_pending = true;
    }
    poll();
}

/*
 * One step of the link's setup per response; a step that cannot go on logs why and leaves the link without lines. A
 * read by type delivers its data first and then one more ATT_READ_BY_TYPE_RSP without pairs that ends the procedure
 * (bleProcedureComplete); the next request goes out only after that.
 */
static void gatt_message(gattMsgEvent_t *msg)
{
    bool error = msg->method == ATT_ERROR_RSP;
    bool has_pairs = msg->method == ATT_READ_BY_TYPE_RSP && msg->msg.readByTypeRsp.numPairs > 0;
    bool read_by_type_done = error || (msg->method == ATT_READ_BY_TYPE_RSP
                                       && (msg->hdr.status != SUCCESS || msg->msg.readByTypeRsp.numPairs == 0));

    if (msg->connHandle != conn_handle) {
        return;
    }
    if (msg->method == ATT_HANDLE_VALUE_NOTI) {
        notified(&msg->msg.handleValueNoti);
        return;
    }
    if (error && step != STEP_IDLE) {
        log_printf("ble: ATT error 0x%02x for request 0x%02x\n", (unsigned)msg->msg.errorRsp.errCode,
                   (unsigned)msg->msg.errorRsp.reqOpcode);
    }

    switch (step) {
    case STEP_MTU:
        if (msg->method == ATT_EXCHANGE_MTU_RSP || error) {
            log_printf("ble: ATT MTU %u\n", (unsigned)ATT_GetMTU(conn_handle));
            discover_service();
        }
        break;

    case STEP_SERVICE:
        if (msg->method == ATT_FIND_BY_TYPE_VALUE_RSP && msg->msg.findByTypeValueRsp.numInfo > 0) {
            service_start = ATT_ATTR_HANDLE(msg->msg.findByTypeValueRsp.pHandlesInfo, 0);
            service_end = ATT_GRP_END_HANDLE(msg->msg.findByTypeValueRsp.pHandlesInfo, 0);
        }
        if (error || (msg->method == ATT_FIND_BY_TYPE_VALUE_RSP && msg->hdr.status == bleProcedureComplete)) {
            if (service_start == 0) {
                log_printf("ble: no NUS service\n");
                step = STEP_IDLE;
            } else {
                log_printf("ble: NUS service, handles 0x%04x-0x%04x\n", service_start, service_end);
                rx_handle = tx_handle = 0;
                step = STEP_CHARS;
                if (GATT_DiscAllChars(conn_handle, service_start, service_end, station_task) != SUCCESS) {
                    log_printf("ble: characteristic discovery could not start\n");
                    step = STEP_IDLE;
                }
            }
        }
        break;

    case STEP_CHARS:
        /* each pair: the declaration's handle, the properties, the value's handle, the UUID */
        if (has_pairs && msg->msg.readByTypeRsp.len == 5u + ATT_UUID_SIZE) {
            for (uint16_t i = 0; i < msg->msg.readByTypeRsp.numPairs; i++) {
                const uint8_t *d = msg->msg.readByTypeRsp.pDataList + i * (5u + ATT_UUID_SIZE);
                uint16_t value = BUILD_UINT16(d[3], d[4]);

                if (tmos_memcmp(d + 5, nus_rx_uuid, ATT_UUID_SIZE)) {
                    rx_handle = value;
                } else if (tmos_memcmp(d + 5, nus_tx_uuid, ATT_UUID_SIZE)) {
                    tx_handle = value;
                }
            }
        }
        if (read_by_type_done) {
            if (rx_handle == 0 || tx_handle == 0) {
                log_printf("ble: no NUS RX or TX\n");
                step = STEP_IDLE;
            } else {
                static const uint8_t cccd_uuid[ATT_BT_UUID_SIZE] = {
                    LO_UINT16(GATT_CLIENT_CHAR_CFG_UUID), HI_UINT16(GATT_CLIENT_CHAR_CFG_UUID)
                };

                cccd_handle = 0;
                step = STEP_CCCD;
                read_by_uuid(cccd_uuid, ATT_BT_UUID_SIZE, tx_handle + 1u, service_end);
            }
        }
        break;

    case STEP_CCCD:
        if (has_pairs && cccd_handle == 0) {
            cccd_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            attWriteReq_t req;

            if (cccd_handle == 0) {
                log_printf("ble: no CCCD of NUS TX\n");
                step = STEP_IDLE;
                break;
            }
            req.cmd = FALSE;
            req.sig = FALSE;
            req.handle = cccd_handle;
            req.len = 2;
            req.pValue = GATT_bm_alloc(conn_handle, ATT_WRITE_REQ, req.len, NULL, 0);
            step = STEP_IDLE;
            if (req.pValue != NULL) {
                req.pValue[0] = LO_UINT16(GATT_CLIENT_CFG_NOTIFY);
                req.pValue[1] = HI_UINT16(GATT_CLIENT_CFG_NOTIFY);
                if (GATT_WriteCharValue(conn_handle, &req, station_task) == SUCCESS) {
                    step = STEP_NOTIFY;
                    break;
                }
                GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_REQ);
            }
            log_printf("ble: CCCD write could not start\n");
        }
        break;

    case STEP_NOTIFY:
        if (msg->method == ATT_WRITE_RSP) {
            link_ready();
        } else if (error) {
            step = STEP_IDLE;
        }
        break;

    default:
        break;
    }
}

static void central_event(gapRoleEvent_t *event)
{
    switch (event->gap.opcode) {
    case GAP_DEVICE_INIT_DONE_EVENT:
        scan();
        break;

    case GAP_DEVICE_INFO_EVENT: {
        const gapDeviceInfoEvent_t *info = &event->deviceInfo;
        bool name, nus;

        /* the name comes in the advertising, the UUID in the scan response after it */
        adv_parse(info, &name, &nus);
        if (name) {
            tmos_memcpy(named_addr, info->addr, B_ADDR_LEN);
            named = true;
        }
        if (!found && nus && named && tmos_memcmp(named_addr, info->addr, B_ADDR_LEN)
            && pair_station_may_connect(info->addr)) {
            found = true;
            tmos_memcpy(peer_addr, info->addr, B_ADDR_LEN);
            peer_addr_type = info->addrType;
            peer_rssi = info->rssi;
            GAPRole_CentralCancelDiscovery();
        }
        break;
    }

    case GAP_DEVICE_DISCOVERY_EVENT:
        if (!found) {
            scan();
            break;
        }
        log_printf("ble: found %02X:%02X:%02X:%02X:%02X:%02X, RSSI %ld dBm, connecting\n",
                   peer_addr[5], peer_addr[4], peer_addr[3], peer_addr[2], peer_addr[1], peer_addr[0],
                   (int32_t)peer_rssi);
        GAPRole_CentralEstablishLink(FALSE, FALSE, peer_addr_type, peer_addr);
        tmos_start_task(station_task, LINK_TIMEOUT_EVT, LINK_TIMEOUT);
        break;

    case GAP_LINK_ESTABLISHED_EVENT:
        tmos_stop_task(station_task, LINK_TIMEOUT_EVT);
        if (event->gap.hdr.status != SUCCESS) {
            log_printf("ble: connect failed, status 0x%02x\n", (unsigned)event->gap.hdr.status);
            scan();
            break;
        }
        conn_handle = event->linkCmpl.connectionHandle;
        tmos_memcpy(link_state.addr, peer_addr, B_ADDR_LEN);
        link_state.connected = true;
        searching_logged = false;
        log_printf("ble: connected, handle %u, interval %u x1.25 ms\n", (unsigned)conn_handle,
                   (unsigned)event->linkCmpl.connInterval);
        attExchangeMTUReq_t mtu_req = { .clientRxMTU = BLE_ATT_MTU };

        step = STEP_MTU;
        if (GATT_ExchangeMTU(conn_handle, &mtu_req, station_task) != SUCCESS) {
            log_printf("ble: MTU exchange could not start\n");
            discover_service();
        }
        break;

    case GAP_LINK_TERMINATED_EVENT:
        log_printf("ble: disconnected, reason 0x%02x\n", (unsigned)event->linkTerminate.reason);
        conn_handle = GAP_CONNHANDLE_INIT;
        terminating = false;
        step = STEP_IDLE;
        ready = false;
        awaiting = false;
        tmos_stop_task(station_task, POLL_EVT);
        tmos_stop_task(station_task, SEND_EVT);
        tmos_stop_task(station_task, REPLY_TIMEOUT_EVT);
        scpi_line_reset(&reply);
        rx_handle = tx_handle = cccd_handle = 0;
        write_pending = false;
        settings_pending = false;
        dock_pending = false;
        write_done = false;
        link_state.write_busy = false;
        link_state.connected = false;
        link_state.linked = false;
        link_state.pd_valid = false;
        link_state.idn_len = 0;
        link_state.seq++;
        scan();
        break;

    default:
        break;
    }
}

static void rssi_read(uint16_t handle, int8_t rssi)
{
    (void)handle;
    (void)rssi;
}

static void data_length_changed(uint16_t handle, uint16_t max_tx, uint16_t max_rx)
{
    (void)handle;
    (void)max_tx;
    (void)max_rx;
}

static gapCentralRoleCB_t role_cbs = { rssi_read, central_event, data_length_changed };
static gapBondCBs_t bond_cbs = { NULL, NULL };

static tmosEvents station_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(station_task);

        if (msg != NULL) {
            if (((tmos_event_hdr_t *)msg)->event == GATT_MSG_EVENT) {
                gattMsgEvent_t *gatt = (gattMsgEvent_t *)msg;

                gatt_message(gatt);
                GATT_bm_free(&gatt->msg, gatt->method);
            }
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & START_DEVICE_EVT) {
        GAPRole_CentralStartDevice(station_task, &bond_cbs, &role_cbs);
        return events ^ START_DEVICE_EVT;
    }
    if (events & POLL_EVT) {
        poll();
        return events ^ POLL_EVT;
    }
    if (events & SEND_EVT) {
        send_line();
        return events ^ SEND_EVT;
    }
    if (events & REPLY_TIMEOUT_EVT) {
        log_printf("ble: no reply in %u ms\n", (unsigned)(REPLY_TIMEOUT * 5u / 8u));
        scpi_line_reset(&reply);
        requeue();
        reply_over();
        return events ^ REPLY_TIMEOUT_EVT;
    }
    if (events & LINK_TIMEOUT_EVT) {
        log_printf("ble: connect timed out\n");
        GAPRole_TerminateLink(INVALID_CONNHANDLE);  /* cancels the attempt, as the WCH example does */
        return events ^ LINK_TIMEOUT_EVT;
    }
    return 0;
}

const struct station_link *ble_station_link(void)
{
    return &link_state;
}

bool ble_station_set_temperature(uint16_t c)
{
    if (!link_state.linked || !pair_station_ours(peer_addr)) {
        return false;
    }
    write_value = c;
    write_pending = true;
    link_state.write_busy = true;
    link_state.write_c = c;
    tmos_set_event(station_task, POLL_EVT);
    return true;
}

bool ble_station_send_settings(void)
{
    if (!ready || !link_state.connected || !pair_station_ours(peer_addr)) {
        return false;
    }
    settings_pending = true;
    tmos_set_event(station_task, POLL_EVT);
    return true;
}

bool ble_station_send_dock(void)
{
    if (!ready || !link_state.connected || !pair_station_ours(peer_addr)) {
        return false;
    }
    dock_pending = true;
    tmos_set_event(station_task, POLL_EVT);
    return true;
}

void ble_station_disconnect(void)
{
    if (conn_handle == GAP_CONNHANDLE_INIT || terminating) {
        return;
    }
    terminating = true;
    log_printf("ble: disconnecting\n");
    GAPRole_TerminateLink(conn_handle);
    link_state.connected = false;
    link_state.linked = false;
    link_state.seq++;
}

void ble_role_init(void)
{
    uint8_t pairing = GAPBOND_PAIRING_MODE_NO_PAIRING;
    uint8_t bonding = FALSE;

    /* the order of the SDK's CentPeri example: the peripheral role first, the central's then shares its stack tasks */
    GAPRole_PeripheralInit();
    GAPRole_CentralInit();
    ble_peripheral_init();
    station_task = TMOS_ProcessEventRegister(station_process_event);

    GAP_SetParamValue(TGAP_DISC_SCAN, SCAN_DURATION);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MIN, CONN_INTERVAL_MIN);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MAX, CONN_INTERVAL_MAX);
    GAP_SetParamValue(TGAP_CONN_EST_SUPERV_TIMEOUT, CONN_TIMEOUT);
    GAPBondMgr_SetParameter(GAPBOND_CENT_PAIRING_MODE, sizeof(pairing), &pairing);
    GAPBondMgr_SetParameter(GAPBOND_CENT_BONDING_ENABLED, sizeof(bonding), &bonding);
    GATT_InitClient();
    GATT_RegisterForInd(station_task);

    tmos_set_event(station_task, START_DEVICE_EVT);
}

#endif
