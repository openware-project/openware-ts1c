/*
 * HAL of the WCH BLE examples (EVT/EXAM/BLE/HAL: MCU.c, RTC.c of SDK V2.10) ported to this
 * application, and the library start. Changes against the SDK:
 *   - the 32768 Hz crystal is started first, with a timed wait that feeds the watchdog and serves USB
 *     (RTC_InitTime there waits without a limit);
 *   - SysTick and the system clock are left as board_init() and main() set them (CH57X_BLEInit there
 *     reprograms SysTick);
 *   - no sleep, no LED and key tasks, no bonding storage (SNVAddr 0), the chip's own MAC;
 *   - errors go to the log and leave Bluetooth off instead of hanging in while (1);
 *   - cfg.WindowWidening is BLE_WINDOW_WIDENING instead of 0 (the library then takes 2), see there.
 */

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "../common/board.h"
#include "../common/log.h"
#include "../common/cdc.h"

#define LSE_TIMEOUT_MS      3000u   /* 32768 Hz crystals start in well under a second */
#define LSE_RUN_COUNTS      64u     /* RTC counts that prove the crystal runs (2 ms) */

#define BLE_HEAP_SIZE       (8u * 1024u)
#define BLE_BUF_NUMBER      7u      /* stock firmware */
#define BLE_TX_NUM_EVENT    5u      /* stock firmware */
/*
 * Added to the receive window of a peripheral (the iron) around the anchor it expects, RTC counts (the library default is
 * 2: a window of about +-6 counts, its early side growing by at most four times that over missed events). The library
 * takes the anchor from the time of a packet received: on the bench an anchor once came 29 counts (0.9 ms, one packet and
 * reply of the station) late, the iron listened too late for the station ever after, and the link ended by its
 * supervision timeout. 128 counts (3.9 ms) cover four such rounds of packets in an event.
 */
#define BLE_WINDOW_WIDENING 128u

/* The low two bits: links as peripheral; above them: links as central (the station's iron). */
#if defined(BOARD_IRON)
#define BLE_CONNECT_NUMBER  BLE_PERIPHERAL_LINKS
#else
#define BLE_CONNECT_NUMBER  (BLE_PERIPHERAL_LINKS | 0x01u << 2)
#endif

#define HAL_CALIBRATION_EVENT   0x2000u     /* HAL_REG_INIT_EVENT of the SDK */
#define CALIBRATION_PERIOD_MS   120000u     /* BLE_CALIBRATION_PERIOD of the SDK; one run takes < 10 ms */

#define CH_INTE_VTEMP       15u     /* ADC channel of the internal temperature sensor */

/* The library was built by armcc with 1-byte enums, as GCC for arm-none-eabi; its accesses fit this layout. */
_Static_assert(sizeof(bleConfig_t) == 52u, "bleConfig_t layout differs from the library's");
_Static_assert(sizeof(gapRole_States_t) == 1u, "enums must be 1 byte, as in the library");

static uint32_t ble_heap[BLE_HEAP_SIZE / 4u];
static tmosTaskID hal_task;

static inline void safe_write8(volatile uint8_t *reg, uint8_t value)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG1;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG2;
    *reg = value;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG0;
}

static inline void safe_write32(volatile uint32_t *reg, uint32_t value)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG1;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG2;
    *reg = value;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG0;
}

/*
 * HAL_TimeInit of the SDK, crystal branch: power the 32768 Hz crystal (PA10/PA11) and the internal RC,
 * clock the RTC from the crystal, as the stock firmware does (R8_CK32K_CONFIG |= 7). RTC_InitTime there
 * waits for the 32K clock pin without a limit and without feeding the watchdog; here the wait ends when
 * the RTC, clocked by the crystal, has counted LSE_RUN_COUNTS, or after LSE_TIMEOUT_MS. Then the RTC is
 * loaded with 0 (RTC_InitTime(2020, 1, 1, 0, 0, 0)). Returns the start-up time in ms, or -1.
 */
static int32_t lse_start(void)
{
    uint32_t last = SYST_CVR;
    uint32_t cycles = 0;
    uint32_t start;

    safe_write8(&R8_CK32K_CONFIG, R8_CK32K_CONFIG | RB_CLK_OSC32K_XT | RB_CLK_INT32K_PON | RB_CLK_XT32K_PON);
    start = rtc_count();
    while (rtc_count() - start < LSE_RUN_COUNTS) {
        wdog_feed();
        cdc_poll();
        cycles += systick_elapsed(&last);
        if (cycles >= LSE_TIMEOUT_MS * (F_SYS_HZ / 1000u)) {
            return -1;
        }
    }

    safe_write32(&R32_RTC_TRIG, 0);                         /* days */
    safe_write8(&R8_RTC_MODE_CTRL, R8_RTC_MODE_CTRL | RB_RTC_LOAD_HI);
    safe_write32(&R32_RTC_TRIG, 0);                         /* 2 s units and 32768 Hz counts */
    safe_write8(&R8_RTC_MODE_CTRL, R8_RTC_MODE_CTRL | RB_RTC_LOAD_LO);
    return (int32_t)(cycles / (F_SYS_HZ / 1000u));
}

/* Seed of the library's random numbers (SYS_GetSysTickCnt of the SDK). */
static uint32_t random_seed(void)
{
    return SYST_CVR;
}

/*
 * HAL_GetInterTempValue of the SDK: one conversion of the internal temperature sensor, which the
 * library uses to decide when to recalibrate the radio. The ADC settings are put back.
 */
static uint16_t chip_temperature_raw(void)
{
    uint8_t sensor = R8_TEM_SENSOR;
    uint8_t channel = R8_ADC_CHANNEL;
    uint8_t config = R8_ADC_CFG;
    uint16_t value;

    R8_TEM_SENSOR |= RB_TEM_SEN_PWR_ON;                     /* ADC_InterTSSampInit of the SDK */
    R8_ADC_CHANNEL = CH_INTE_VTEMP;
    R8_ADC_CFG = RB_ADC_POWER_ON | (2u << 4);
    R8_ADC_CONVERT |= RB_ADC_START;
    while (R8_ADC_CONVERT & RB_ADC_START) {
    }
    value = R16_ADC_DATA;
    R8_TEM_SENSOR = sensor;
    R8_ADC_CHANNEL = channel;
    R8_ADC_CFG = config;
    return value;
}

/* HAL_ProcessEvent of the SDK: drop messages, recalibrate the radio every CALIBRATION_PERIOD_MS. */
static tmosEvents hal_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(hal_task);

        if (msg != NULL) {
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & HAL_CALIBRATION_EVENT) {
        BLE_RegInit();
        tmos_start_task(hal_task, HAL_CALIBRATION_EVENT, MS1_TO_SYSTEM_TIME(CALIBRATION_PERIOD_MS));
        return events ^ HAL_CALIBRATION_EVENT;
    }
    return 0;
}

/*
 * The interrupt of the BLE library (IRQ 5; the only others are heat.c's TMR1 and pd.c's TMR2, the lowest priority, on
 * the iron, dock_station.c's GPIO, ui_station.c's TMR2 of the encoder and pd.c's TMR3, the lowest priority, on the
 * station): the library
 * enables it in the NVIC when advertising or scanning first starts (LL_Init), the loader has
 * unmasked interrupts (cpsie i) before starting the application.
 */
void LLE_IRQHandler(void)
{
    BLE_IRQHandler();
}

bool ble_init(void)
{
    bleConfig_t cfg;
    int32_t lse_ms = lse_start();
    uint8_t status;

    if (lse_ms < 0) {
        log_printf("ble: 32768 Hz crystal did not start in %u ms, Bluetooth off\n", LSE_TIMEOUT_MS);
        return false;
    }
    log_printf("ble: 32768 Hz crystal runs after %ld ms\n", lse_ms);

    if (!tmos_memcmp(VER_LIB, VER_FILE, sizeof(VER_FILE) - 1u)) {
        log_printf("ble: library %s does not match its header %s, Bluetooth off\n",
                   (const char *)VER_LIB, VER_FILE);
        return false;
    }

    /* CH57X_BLEInit of the SDK. Fields left 0: SNVAddr (no bonds stored), SelRTCClock (the crystal),
     * MacAddr (the chip's MAC from 0x40608), sleepCB (no sleep), rcCB (no RC to calibrate). */
    tmos_memset(&cfg, 0, sizeof(cfg));
    cfg.MEMAddr = (uint32_t)ble_heap;
    cfg.MEMLen = sizeof(ble_heap);
    cfg.BufMaxLen = BLE_BUF_MAX_LEN;
    cfg.BufNumber = BLE_BUF_NUMBER;
    cfg.TxNumEvent = BLE_TX_NUM_EVENT;
    cfg.TxPower = LL_TX_POWEER_0_DBM;
    cfg.ConnectNumber = BLE_CONNECT_NUMBER;
    cfg.WindowWidening = BLE_WINDOW_WIDENING;
    cfg.srandCB = random_seed;
    cfg.tsCB = chip_temperature_raw;
    status = BLE_LibInit(&cfg);
    if (status != SUCCESS) {
        log_printf("ble: BLE_LibInit error %u, Bluetooth off\n", (unsigned)status);
        return false;
    }

    /* HAL_Init of the SDK. */
    hal_task = TMOS_ProcessEventRegister(hal_process_event);
    status = TMOS_TimerInit(0);                             /* 0: TMOS counts the RTC */
    if (status != SUCCESS) {
        log_printf("ble: TMOS_TimerInit error %u, Bluetooth off\n", (unsigned)status);
        return false;
    }
    tmos_start_task(hal_task, HAL_CALIBRATION_EVENT, MS1_TO_SYSTEM_TIME(CALIBRATION_PERIOD_MS));
    log_printf("ble: %s started\n", (const char *)VER_LIB);

    ble_role_init();
    return true;
}

void ble_poll(void)
{
    TMOS_SystemProcess();
}
