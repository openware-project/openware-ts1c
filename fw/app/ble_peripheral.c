/*
 * The peripheral of both boards (role of Peripheral/APP/peripheral.c and Profile/gattprofile.c of the WCH SDK, reworked):
 * the board advertises as TS1C-XXXXXXXX (the iron) or TS1CS-XXXXXXXX (the station) with the Nordic UART Service (NUS,
 * protocol.h) UUID in the scan response, the log service's while a link holds the commands, and serves two services:
 *   - NUS, the board's text commands:
 *     - RX, written with or without response: the bytes of command lines, run by fw/common/scpi.c against the board's
 *       table (cmd_iron.c, cmd_station.c) as each line's LF comes (a line over SCPI_LINE_MAX is dropped with an error);
 *     - TX, notified once the client has turned its notifications on: the reply lines, in pieces of the ATT MTU less 3.
 *       A piece that finds no buffer goes TX_RETRY later from this task, the rest after it; with the notifications off
 *       the replies are dropped.
 *   - LOG (protocol.h), one characteristic, notify only: a link that turns its notifications on gets the whole ring
 *     first, from its oldest whole line as :LOG:ALL? gives it (tools/ts1c.py log), then every byte as it is written, in
 *     pieces of the ATT MTU less 3, each link from its own position. Bytes the ring overwrote before they went become
 *     the line [lost N bytes] and the stream goes on from the oldest byte left. LOG_EVT pumps it every LOG_PERIOD while
 *     a link listens, one piece a link at a time and only while fewer than LOG_QUEUE of that link's packets wait in the
 *     link layer, so that the replies of NUS and the station's lines to its iron keep their buffers.
 * Up to BLE_PERIPHERAL_LINKS links (ble.h: two on the iron, one on the station); advertising goes on while fewer are up.
 * The commands belong to one link, the control link: the first that writes RX or turns TX's notifications on while no
 * link holds it. RX written by another link meanwhile is refused: a write request gets ATT_ERR_WRITE_NOT_PERMITTED, a write
 * command (without response) is dropped without a word to the client; the first refusal on that link is logged. When
 * the control link ends, the parser's line, its replies not sent and its error queue start over,
 * and on the iron what the loss of its central means follows (charge_dock_word_clear(), heat_ble_link_lost());
 * ble_iron_linked() is the control link: a client that only reads the log changes nothing of the iron's behaviour.
 * No pairing.
 */

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "protocol.h"
#include "version.h"
#include "../common/cmd_sys.h"
#include "../common/log.h"
#include "../common/scpi.h"
#include "../common/ts1c.h"
#if defined(BOARD_IRON)
#include "charge.h"
#include "cmd_iron.h"
#include "heat.h"
#else
#include "cmd_station.h"
#endif

#define ADV_INTERVAL        80u         /* 625 us units: 50 ms, as the WCH example */
#if defined(BOARD_IRON)
#define BOARD_NAME          "iron"
#define NAME_PREFIX         TS1C_NAME_PREFIX
#define TX_SIZE             CMD_REPLY_SIZE          /* replies not yet notified: :MEAS? and :PD? together take about 700 bytes */
#else
#define BOARD_NAME          "station"
#define NAME_PREFIX         TS1C_STATION_NAME_PREFIX
#define TX_SIZE             CMD_STATION_REPLY_SIZE  /* as the USB port's: :DISP:DATA?'s block */
#endif
/* NAME_PREFIX and %08X of the low and high 32 bits of the MAC as a 64-bit number, XORed, as IronOS's Pinecil- */
#define NAME_LEN            (sizeof(NAME_PREFIX) - 1u + 8u)
#define TX_RETRY            16u         /* 625 us units: 10 ms, the next try of a notification that found no buffer */
#define LOG_PERIOD          16u         /* 625 us units: 10 ms between two pumps of the log */
#define LOG_QUEUE           1u          /* a piece of the log goes only while fewer of the link's packets wait than this */
#define LOST_SIZE           25u         /* "[lost 4294967295 bytes]\n" and the byte scpi_put() keeps free */

#define START_DEVICE_EVT    0x0001u
#define TX_EVT              0x0002u
#define LOG_EVT             0x0004u

static tmosTaskID peri_task;
static uint8_t mac[B_ADDR_LEN];
static char name[GAP_DEVICE_NAME_LEN + 1];  /* zero-padded, as GGS_SetParameter wants GAP_DEVICE_NAME_LEN bytes */
/* The links up (GAP_CONNHANDLE_INIT in a free one) and each one's log stream; set up by ble_peripheral_init(). */
static struct link {
    uint16_t handle;
    bool refused;                           /* its RX has been refused once: logged */
    uint32_t log_pos;                       /* the ring's byte count (log_ring.head) at the next byte to notify */
    uint32_t log_lost;                      /* bytes the ring overwrote before they went: [lost N bytes] goes first */
} links[BLE_PERIPHERAL_LINKS];
static uint16_t control;                    /* the link the commands belong to, GAP_CONNHANDLE_INIT for none */
static char tx_buf[TX_SIZE];
static uint16_t tx_sent;                    /* bytes of scpi.out notified */

static void scpi_error_log(int16_t code, const char *text, const char *head, unsigned head_len)
{
    log_printf("ble: error %d \"%s\" at \"", code, text);
    log_write(head, head_len);
    log_write("\"\n", 2);
}

static struct scpi scpi;                    /* set up by ble_peripheral_init(): no initial values in flash */

#if defined(BOARD_IRON)
bool ble_iron_linked(void)
{
    return control != GAP_CONNHANDLE_INIT;
}
#endif

/* The link of the handle, NULL if none; GAP_CONNHANDLE_INIT finds a free one. */
static struct link *link_of(uint16_t handle)
{
    for (unsigned i = 0; i < BLE_PERIPHERAL_LINKS; i++) {
        if (links[i].handle == handle) {
            return &links[i];
        }
    }
    return NULL;
}

/* Advertising: flags, complete name. Scan response: the NUS UUID, or the log service's while a link holds the commands. */
static uint8_t adv_data[3 + 2 + NAME_LEN] = {
    2, GAP_ADTYPE_FLAGS, GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    1 + NAME_LEN, GAP_ADTYPE_LOCAL_NAME_COMPLETE,
};
static uint8_t scan_rsp_data[2 + ATT_UUID_SIZE] = {
    1 + ATT_UUID_SIZE, GAP_ADTYPE_128BIT_MORE,
};

static const uint8_t nus_service_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_SERVICE);
static const uint8_t nus_rx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_RX);
static const uint8_t nus_tx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_TX);

static const uint8_t log_service_uuid[ATT_UUID_SIZE] = LOG_UUID(LOG_SERVICE);
static const uint8_t log_stream_uuid[ATT_UUID_SIZE] = LOG_UUID(LOG_STREAM);

static const gattAttrType_t nus_service = { ATT_UUID_SIZE, nus_service_uuid };
static const gattAttrType_t log_service = { ATT_UUID_SIZE, log_service_uuid };

static uint8_t props_rx = GATT_PROP_WRITE | GATT_PROP_WRITE_NO_RSP;
static uint8_t props_notify = GATT_PROP_NOTIFY;
static uint8_t rx_value[1];                 /* never stored: the writes go to the parser */
static uint8_t tx_value[1];                 /* never read: the replies go out as notifications */
static uint8_t log_value[1];                /* never read: the log goes out as notifications */
/* The Client Characteristic Configurations of TX and of the log, one per link the library may hold (GATTServApp_*CharCfg()). */
static gattCharCfg_t tx_cfg[GATT_MAX_NUM_CONN];
static gattCharCfg_t log_cfg[GATT_MAX_NUM_CONN];

#define TX_VALUE_ATTR       4u              /* nus_attrs[] index of TX's value: its handle is the notifications' */
#define LOG_VALUE_ATTR      2u              /* log_attrs[] index of the stream's value */

static gattAttribute_t nus_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&nus_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_rx },
    { { ATT_UUID_SIZE, nus_rx_uuid }, GATT_PERMIT_WRITE, 0, rx_value },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_notify },
    { { ATT_UUID_SIZE, nus_tx_uuid }, 0, 0, tx_value },
    { { ATT_BT_UUID_SIZE, clientCharCfgUUID }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, (uint8_t *)tx_cfg },
};

static gattAttribute_t log_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&log_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_notify },
    { { ATT_UUID_SIZE, log_stream_uuid }, 0, 0, log_value },
    { { ATT_BT_UUID_SIZE, clientCharCfgUUID }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, (uint8_t *)log_cfg },
};

/*
 * The scan response lists uuid. GAP_UpdateAdvertisingData copies it into GAP and the controller at once, advertising
 * or not, and it stays: GAP_MakeDiscoverable, which every start of advertising goes through, writes the parameters and
 * the enable, no data (gap_peripheral.o), and the role writes its own copy (GAPROLE_SCAN_RSP_DATA) only at
 * GAP_DEVICE_INIT_DONE. Setting that copy instead would have the role start advertising on the update's end in some
 * states (peripheral.o), as GAPROLE_ADVERT_DATA put the broadcaster of ble_log.c into GAPROLE_ERROR.
 */
static void scan_rsp_list(const uint8_t *uuid)
{
    bStatus_t status;

    tmos_memcpy(&scan_rsp_data[2], uuid, ATT_UUID_SIZE);
    status = GAP_UpdateAdvertisingData(peri_task, FALSE, sizeof(scan_rsp_data), scan_rsp_data);
    if (status != SUCCESS) {
        log_printf("ble: scan response not updated, status 0x%02x\n", (unsigned)status);
    }
}

/*
 * The link takes the commands if no link holds them; true if they are its. While a link holds them the scan response
 * lists the log service instead of NUS: the station's scan and the phone app look for NUS, so they pass over an iron
 * someone controls as they did when it held one link, and a log client finds it by its name.
 */
static bool take_control(uint16_t handle)
{
    if (control == GAP_CONNHANDLE_INIT) {
        control = handle;
        scan_rsp_list(log_service_uuid);
    }
    return control == handle;
}

/* Nothing of the service is read through here: the server application reads the CCCD itself. */
static uint8_t read_attr(uint16_t conn, gattAttribute_t *attr, uint8_t *value, uint16_t *len, uint16_t offset,
                         uint16_t max_len, uint8_t method)
{
    (void)conn;
    (void)attr;
    (void)value;
    (void)offset;
    (void)max_len;
    (void)method;
    *len = 0;
    return ATT_ERR_ATTR_NOT_FOUND;
}

/* The whole ring next, from its oldest whole line, as :LOG:ALL? gives it. */
static void log_start(struct link *l)
{
    const volatile struct log_ring *ring = &noinit.log;
    uint32_t head = ring->head;
    uint32_t pos = head > LOG_SIZE ? head - LOG_SIZE : 0;

    if (pos != 0) {
        /* the line the oldest byte is in may have begun before it: from past its LF */
        while (pos < head && ring->buf[pos++ & (LOG_SIZE - 1u)] != '\n') {
        }
    }
    l->log_pos = pos;
    l->log_lost = 0;
}

/* Write request and write command alike: RX's bytes to the parser, the CCCDs to the server application. */
static uint8_t write_attr(uint16_t conn, gattAttribute_t *attr, uint8_t *value, uint16_t len, uint16_t offset,
                          uint8_t method)
{
    struct link *l = link_of(conn);

    (void)method;
    if (attr->pValue == (uint8_t *)tx_cfg || attr->pValue == (uint8_t *)log_cfg) {
        gattCharCfg_t *cfg = (gattCharCfg_t *)attr->pValue;
        uint8_t status = GATTServApp_ProcessCCCWriteReq(conn, attr, value, len, offset, GATT_CLIENT_CFG_NOTIFY);
        bool on = (GATTServApp_ReadCharCfg(conn, cfg) & GATT_CLIENT_CFG_NOTIFY) != 0;

        if (status != SUCCESS) {
            return status;
        }
        log_printf("ble: %s %s, handle %u\n", cfg == tx_cfg ? "notifications" : "log stream", on ? "on" : "off",
                   (unsigned)conn);
        if (cfg == tx_cfg && on) {
            take_control(conn);
        } else if (cfg == log_cfg && on && l != NULL) {
            log_start(l);
            tmos_set_event(peri_task, LOG_EVT);
        }
        return SUCCESS;
    }
    if (attr->pValue != rx_value) {
        return ATT_ERR_ATTR_NOT_FOUND;
    }
    if (offset != 0) {
        return ATT_ERR_ATTR_NOT_LONG;
    }
    if (!take_control(conn)) {
        if (l != NULL && !l->refused) {
            l->refused = true;
            log_printf("ble: commands of handle %u refused, handle %u holds them\n", (unsigned)conn, (unsigned)control);
        }
        return ATT_ERR_WRITE_NOT_PERMITTED;
    }
    scpi_input(&scpi, value, len);
    if (scpi.out.len != tx_sent) {
        tmos_set_event(peri_task, TX_EVT);
    }
    return SUCCESS;
}

static gattServiceCBs_t service_cbs = { read_attr, write_attr, NULL };

/* The replies not yet notified to the control link, as many pieces as find a buffer; the rest TX_RETRY later. */
static void tx_send(void)
{
    struct scpi_out *o = &scpi.out;

    while (tx_sent < o->len) {
        attHandleValueNoti_t noti;
        uint16_t max = ATT_GetMTU(control) - 3u;
        uint16_t n = o->len - tx_sent < max ? o->len - tx_sent : max;
        bStatus_t status;

        if (control == GAP_CONNHANDLE_INIT || !(GATTServApp_ReadCharCfg(control, tx_cfg) & GATT_CLIENT_CFG_NOTIFY)) {
            break;                          /* nobody listens: dropped */
        }
        noti.handle = nus_attrs[TX_VALUE_ATTR].handle;
        noti.len = n;
        noti.pValue = GATT_bm_alloc(control, ATT_HANDLE_VALUE_NOTI, n, NULL, 0);
        if (noti.pValue == NULL) {
            tmos_start_task(peri_task, TX_EVT, TX_RETRY);
            return;
        }
        tmos_memcpy(noti.pValue, &o->buf[tx_sent], n);
        status = GATT_Notification(control, &noti, FALSE);
        if (status != SUCCESS) {
            GATT_bm_free((gattMsg_t *)&noti, ATT_HANDLE_VALUE_NOTI);
            /* blePending: the link's queue is full (seen with :DISP:DATA? and the log stream on one link) */
            if (status == MSG_BUFFER_NOT_AVAIL || status == bleMemAllocError || status == blePending) {
                tmos_start_task(peri_task, TX_EVT, TX_RETRY);
                return;
            }
            log_printf("ble: notification error 0x%02x, %u bytes of replies dropped\n", (unsigned)status,
                       (unsigned)(o->len - tx_sent));
            break;
        }
        tx_sent += n;
    }
    tx_sent = 0;
    o->len = 0;
}


/*
 * One piece of the log to every link that listens and has fewer than LOG_QUEUE packets waiting: [lost N bytes] where the
 * ring overwrote bytes not sent yet, else the bytes from its position on. A piece that finds no buffer goes at the next
 * pump, which comes LOG_PERIOD later while a link listens.
 */
static void log_pump(void)
{
    const volatile struct log_ring *ring = &noinit.log;
    uint32_t head = ring->head;
    bool listening = false;

    for (unsigned i = 0; i < BLE_PERIPHERAL_LINKS; i++) {
        struct link *l = &links[i];
        char lost[LOST_SIZE];
        struct scpi_out text = { lost, sizeof(lost), 0 };
        attHandleValueNoti_t noti;
        uint16_t max, n;

        if (l->handle == GAP_CONNHANDLE_INIT || !(GATTServApp_ReadCharCfg(l->handle, log_cfg) & GATT_CLIENT_CFG_NOTIFY)) {
            continue;
        }
        listening = true;
        if (head - l->log_pos > LOG_SIZE) {
            l->log_lost += head - LOG_SIZE - l->log_pos;
            l->log_pos = head - LOG_SIZE;
        }
        if ((l->log_lost == 0 && l->log_pos == head) || LL_GetNumberOfUnAckPacket(l->handle) >= LOG_QUEUE) {
            continue;
        }
        max = ATT_GetMTU(l->handle) - 3u;
        if (l->log_lost != 0) {
            scpi_put(&text, "[lost ");
            scpi_put_uint(&text, l->log_lost);
            scpi_put(&text, " bytes]\n");
            n = text.len < max ? text.len : max;    /* cut only at the ATT MTU of 23 with a million bytes lost */
        } else {
            n = head - l->log_pos < max ? (uint16_t)(head - l->log_pos) : max;
        }
        noti.handle = log_attrs[LOG_VALUE_ATTR].handle;
        noti.len = n;
        noti.pValue = GATT_bm_alloc(l->handle, ATT_HANDLE_VALUE_NOTI, n, NULL, 0);
        if (noti.pValue == NULL) {
            break;
        }
        for (uint16_t k = 0; k < n; k++) {
            noti.pValue[k] = l->log_lost != 0 ? (uint8_t)lost[k] : (uint8_t)ring->buf[(l->log_pos + k) & (LOG_SIZE - 1u)];
        }
        if (GATT_Notification(l->handle, &noti, FALSE) != SUCCESS) {
            GATT_bm_free((gattMsg_t *)&noti, ATT_HANDLE_VALUE_NOTI);
            continue;                       /* no buffer, or the link is going: the next pump tries again */
        }
        if (l->log_lost != 0) {
            l->log_lost = 0;
        } else {
            l->log_pos += n;
        }
    }
    if (listening) {
        tmos_start_task(peri_task, LOG_EVT, LOG_PERIOD);
    }
}

static void advertise(void)
{
    uint8_t enable = TRUE;

    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(enable), &enable);
}

/* Links up now. */
static unsigned links_up(void)
{
    unsigned n = 0;

    for (unsigned i = 0; i < BLE_PERIPHERAL_LINKS; i++) {
        n += links[i].handle != GAP_CONNHANDLE_INIT;
    }
    return n;
}

static void link_up(const gapEstLinkReqEvent_t *e)
{
    struct link *l = link_of(GAP_CONNHANDLE_INIT);

    if (l != NULL) {                        /* the library takes no more than BLE_PERIPHERAL_LINKS */
        l->handle = e->connectionHandle;
        l->refused = false;
        l->log_pos = 0;
        l->log_lost = 0;
    }
    log_printf("ble: connected to %02X:%02X:%02X:%02X:%02X:%02X, handle %u, interval %u x1.25 ms\n",
               e->devAddr[5], e->devAddr[4], e->devAddr[3], e->devAddr[2], e->devAddr[1], e->devAddr[0],
               (unsigned)e->connectionHandle, (unsigned)e->connInterval);
}

static void link_down(const gapTerminateLinkEvent_t *e)
{
    struct link *l = link_of(e->connectionHandle);

    log_printf("ble: disconnected, handle %u, reason 0x%02x\n", (unsigned)e->connectionHandle, (unsigned)e->reason);
    if (l != NULL) {
        l->handle = GAP_CONNHANDLE_INIT;
    }
    GATTServApp_InitCharCfg(e->connectionHandle, tx_cfg);
    GATTServApp_InitCharCfg(e->connectionHandle, log_cfg);
    if (e->connectionHandle != control) {
        return;                             /* a log client: nothing else changes */
    }
    control = GAP_CONNHANDLE_INIT;
    scan_rsp_list(nus_service_uuid);        /* before advertising starts again (state_changed()) */
    tmos_stop_task(peri_task, TX_EVT);
    tx_sent = 0;
    scpi_reset(&scpi);
#if defined(BOARD_IRON)
    charge_dock_word_clear();
    heat_ble_link_lost();
#endif
}

/*
 * The library stops advertising when a link comes and says GAPROLE_CONNECTED, whatever links remain; advertising set on
 * again with fewer than BLE_PERIPHERAL_LINKS up is connectable (GAPROLE_CONNECTED_ADV while a link is up).
 */
static void state_changed(gapRole_States_t state, gapRoleEvent_t *event)
{
    switch (event->gap.opcode) {
    case GAP_LINK_ESTABLISHED_EVENT:
        if (event->gap.hdr.status == SUCCESS) {
            link_up(&event->linkCmpl);
        }
        if (links_up() < BLE_PERIPHERAL_LINKS) {
            advertise();
        }
        break;
    case GAP_LINK_TERMINATED_EVENT:
        link_down(&event->linkTerminate);
        advertise();
        break;
    case GAP_MAKE_DISCOVERABLE_DONE_EVENT:
        if (state == GAPROLE_ADVERTISING || state == GAPROLE_CONNECTED_ADV) {
            log_printf("ble: advertising as %s\n", name);
        }
        break;
    default:
        break;
    }
    if (state == GAPROLE_ERROR) {
        log_printf("ble: GAP role error, opcode 0x%02x\n", (unsigned)event->gap.opcode);
    }
}

static void rssi_read(uint16_t handle, int8_t rssi)
{
    (void)handle;
    (void)rssi;
}

static void param_updated(uint16_t handle, uint16_t interval, uint16_t latency, uint16_t timeout)
{
    log_printf("ble: link parameters: handle %u, interval %u x1.25 ms, latency %u, timeout %u x10 ms\n",
               (unsigned)handle, (unsigned)interval, (unsigned)latency, (unsigned)timeout);
}

static gapRolesCBs_t role_cbs = { state_changed, rssi_read, param_updated };
static gapBondCBs_t bond_cbs = { NULL, NULL };

static tmosEvents peri_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(peri_task);

        if (msg != NULL) {
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & START_DEVICE_EVT) {
        GAPRole_PeripheralStartDevice(peri_task, &bond_cbs, &role_cbs);
        return events ^ START_DEVICE_EVT;
    }
    if (events & TX_EVT) {
        tx_send();
        return events ^ TX_EVT;
    }
    if (events & LOG_EVT) {
        log_pump();
        return events ^ LOG_EVT;
    }
    return 0;
}

static void put_hex32(char *out, uint32_t value)
{
    for (int i = 7; i >= 0; i--) {
        out[i] = "0123456789ABCDEF"[value & 0xFu];
        value >>= 4;
    }
}

void ble_peripheral_init(void)
{
    const volatile uint8_t *rom_mac = (const volatile uint8_t *)ROM_MAC_ADDR;
    uint32_t name_id;
    uint8_t pairing = GAPBOND_PAIRING_MODE_NO_PAIRING;
    uint8_t bonding = FALSE;

    for (unsigned i = 0; i < B_ADDR_LEN; i++) {
        mac[i] = rom_mac[i];
    }
    /* The MAC as a 64-bit number: its high 32 bits are mac[4] and mac[5]. */
    name_id = (mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24)
            ^ (mac[4] | (uint32_t)mac[5] << 8);
    tmos_memcpy(name, NAME_PREFIX, sizeof(NAME_PREFIX) - 1u);
    put_hex32(&name[sizeof(NAME_PREFIX) - 1u], name_id);
    tmos_memcpy(&adv_data[5], name, NAME_LEN);
    tmos_memcpy(&scan_rsp_data[2], nus_service_uuid, ATT_UUID_SIZE);
#if defined(BOARD_IRON)
    scpi.cmds = cmd_iron;
    scpi.ncmds = cmd_iron_count;
    scpi.name = cmd_iron_ble_name;
#else
    scpi.cmds = cmd_station;
    scpi.ncmds = cmd_station_count;
    scpi.name = "ble";
#endif
    scpi.out.buf = tx_buf;
    scpi.out.size = sizeof(tx_buf);
    scpi.on_error = scpi_error_log;
    for (unsigned i = 0; i < BLE_PERIPHERAL_LINKS; i++) {
        links[i].handle = GAP_CONNHANDLE_INIT;
    }
    control = GAP_CONNHANDLE_INIT;

    peri_task = TMOS_ProcessEventRegister(peri_process_event);

    advertise();
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, sizeof(adv_data), adv_data);
    GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, sizeof(scan_rsp_data), scan_rsp_data);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, ADV_INTERVAL);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, ADV_INTERVAL);
    GGS_SetParameter(GGS_DEVICE_NAME_ATT, GAP_DEVICE_NAME_LEN, name);
    GAPBondMgr_SetParameter(GAPBOND_PERI_PAIRING_MODE, sizeof(pairing), &pairing);
    GAPBondMgr_SetParameter(GAPBOND_PERI_BONDING_ENABLED, sizeof(bonding), &bonding);

    GGS_AddService(GATT_ALL_SERVICES);
    GATTServApp_AddService(GATT_ALL_SERVICES);
    GATTServApp_InitCharCfg(INVALID_CONNHANDLE, tx_cfg);
    GATTServApp_InitCharCfg(INVALID_CONNHANDLE, log_cfg);
    GATTServApp_RegisterService(nus_attrs, sizeof(nus_attrs) / sizeof(nus_attrs[0]), GATT_MAX_ENCRYPT_KEY_SIZE,
                                &service_cbs);
    GATTServApp_RegisterService(log_attrs, sizeof(log_attrs) / sizeof(log_attrs[0]), GATT_MAX_ENCRYPT_KEY_SIZE,
                                &service_cbs);

    log_printf("ble: " BOARD_NAME " %s, MAC %02X:%02X:%02X:%02X:%02X:%02X, %s\n", name,
               mac[5], mac[4], mac[3], mac[2], mac[1], mac[0], version_string());
    tmos_set_event(peri_task, START_DEVICE_EVT);
}

#if defined(BOARD_IRON)
void ble_role_init(void)
{
    GAPRole_PeripheralInit();
    ble_peripheral_init();
}
#endif
