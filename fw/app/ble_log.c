/*
 * Bluetooth of the debug build (make BTLOG=1), the same on both boards: the log ring (fw/common/log.c) goes out in
 * non-connectable advertising for a computer that listens (tools/btlog.py), where no USB data lines reach the board.
 * Broadcaster role only, no link: this file replaces ble_peripheral.c and ble_station.c in that build and stands in for
 * what the rest of the application asks them: the iron is never linked (charge.c takes the dock from its contacts),
 * the station never finds the iron.
 *
 * Every packet is one manufacturer-specific AD structure, no flags:
 *   8 + n | 0xFF | company 0xFFFF, LE | tag | pos, 3 bytes LE | new | n = 0..22 bytes of the ring
 * The tag is 'I' (iron) or 'S' (station) in bits 0-6; bit 7 is set when the ring had overwritten bytes not sent yet
 * and the packet skips ahead to the oldest one left. pos is the low 24 bits of the ring's byte counter (head) at the
 * packet's first byte. new is 1 when this start emptied the ring (log_new: a power-up, the log begins anew at 0) and
 * 0 when the ring was kept from before a reset, so that a receiver tells a new log from the old one sent again. A
 * packet stays on the air for PACKET_EVENTS advertising events, then the next one carries the bytes after it; with
 * nothing new it repeats its position with no bytes (n = 0).
 */

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "ble_station.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define ADV_INTERVAL        32u         /* 625 us units: 20 ms, the library's floor */
/* Advertising events per packet: the bench dongle misses about one event in seven; with 1 it lost 17 % of the bytes,
 * with 2 1.3 %, with 3 none in a minute of 10 lines a second. */
#define PACKET_EVENTS       3u
#define POLL_PERIOD         8u          /* 625 us units: 5 ms, inside the 20 ms between two events */
#define COMPANY_ID          0xFFFFu     /* the Bluetooth SIG's company id for tests */
#define HEADER_LEN          9u          /* AD length and type, company, tag, pos, new */
#define DATA_MAX            (B_MAX_ADV_LEN - HEADER_LEN)
#define TAG_SKIPPED         0x80u

#if defined(BOARD_IRON)
#define TAG                 'I'
#else
#define TAG                 'S'
#endif

#define START_DEVICE_EVT    0x0001u
#define POLL_EVT            0x0002u

static tmosTaskID log_task;
static volatile uint32_t adv_events;    /* advertising events ended, counted by the link layer's callback */
static uint32_t sent_at;                /* adv_events when the packet on the air was handed to the library */
static uint32_t tx_pos;                 /* the ring's byte counter at the first byte of the packet on the air */
static uint32_t tx_n;                   /* ring bytes in it */
static uint8_t packet[B_MAX_ADV_LEN];

#if defined(BOARD_IRON)

bool ble_iron_linked(void)
{
    return false;
}

#else

static const struct station_link no_link;

const struct station_link *ble_station_link(void)
{
    return &no_link;
}

bool ble_station_set_temperature(uint16_t c)
{
    (void)c;
    return false;
}

bool ble_station_send_settings(void)
{
    return false;
}

bool ble_station_send_dock(void)
{
    return false;
}

void ble_station_disconnect(void)
{
}

#endif

/* The packet of the ring's bytes from tx_pos up to head, at most DATA_MAX; returns its length. */
static uint8_t packet_fill(uint32_t head, bool skipped)
{
    const volatile struct log_ring *ring = &noinit.log;
    uint32_t n = head - tx_pos < DATA_MAX ? head - tx_pos : DATA_MAX;

    packet[0] = (uint8_t)(HEADER_LEN - 1u + n);
    packet[1] = GAP_ADTYPE_MANUFACTURER_SPECIFIC;
    packet[2] = (uint8_t)COMPANY_ID;
    packet[3] = (uint8_t)(COMPANY_ID >> 8);
    packet[4] = (uint8_t)(TAG | (skipped ? TAG_SKIPPED : 0u));
    packet[5] = (uint8_t)tx_pos;
    packet[6] = (uint8_t)(tx_pos >> 8);
    packet[7] = (uint8_t)(tx_pos >> 16);
    packet[8] = log_new ? 1u : 0u;
    for (uint32_t i = 0; i < n; i++) {
        packet[HEADER_LEN + i] = (uint8_t)ring->buf[(tx_pos + i) & (LOG_SIZE - 1u)];
    }
    tx_n = n;
    return (uint8_t)(HEADER_LEN + n);
}

/*
 * The packet on the air has been out PACKET_EVENTS times: the next one. GAP_UpdateAdvertisingData copies it into the
 * link layer at once; GAPRole_SetParameter(GAPROLE_ADVERT_DATA) while advertising would put the role into
 * GAPROLE_ERROR instead (broadcaster.o restarts advertising and GAP_MakeDiscoverable fails).
 */
static void packet_next(void)
{
    uint32_t head = ((const volatile struct log_ring *)&noinit.log)->head;
    bool skipped = false;
    uint8_t len;

    tx_pos += tx_n;
    if (head - tx_pos > LOG_SIZE) {
        tx_pos = head - LOG_SIZE;
        skipped = true;
    }
    len = packet_fill(head, skipped);
    if (GAP_UpdateAdvertisingData(log_task, TRUE, len, packet) != SUCCESS) {
        tx_n = 0;                       /* the old packet stays on the air; the next try starts from tx_pos again */
    }
    sent_at = adv_events;
}

/* The link layer calls this after every advertising event. */
static void adv_event_ended(uint32_t time_us)
{
    (void)time_us;
    adv_events++;
}

static void state_changed(gapRole_States_t state)
{
    if (state == GAPROLE_ADVERTISING) {
        log_printf("ble: log advertising as '%c'\n", TAG);
    } else if (state == GAPROLE_ERROR) {
        log_printf("ble: GAP role error\n");
    }
}

static gapRolesBroadcasterCBs_t role_cbs = { state_changed, NULL };

static tmosEvents log_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(log_task);

        if (msg != NULL) {
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & START_DEVICE_EVT) {
        GAPRole_BroadcasterStartDevice(&role_cbs);
        tmos_start_task(log_task, POLL_EVT, POLL_PERIOD);
        return events ^ START_DEVICE_EVT;
    }
    if (events & POLL_EVT) {
        if (adv_events - sent_at >= PACKET_EVENTS) {
            packet_next();
        }
        tmos_start_task(log_task, POLL_EVT, POLL_PERIOD);
        return events ^ POLL_EVT;
    }
    return 0;
}

void ble_role_init(void)
{
    uint32_t head = ((const volatile struct log_ring *)&noinit.log)->head;
    uint8_t enable = TRUE;
    uint8_t type = GAP_ADTYPE_ADV_NONCONN_IND;
    uint8_t len;

    GAPRole_BroadcasterInit();
    log_task = TMOS_ProcessEventRegister(log_process_event);

    tx_pos = head > LOG_SIZE ? head - LOG_SIZE : 0;     /* the whole ring first, as ts1c.py log */
    len = packet_fill(head, false);
    GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, sizeof(type), &type);
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, len, packet);
    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(enable), &enable);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, ADV_INTERVAL);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, ADV_INTERVAL);
    LL_AdvertiseEventRegister(adv_event_ended);

    tmos_set_event(log_task, START_DEVICE_EVT);
}
