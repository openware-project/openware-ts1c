/* The text commands both boards have, in the application and in the loader, see cmd_sys.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"
#include "cmd_sys.h"
#include "flash.h"
#include "ts1c.h"

#if defined(BOARD_IRON)
#define IDN_MODEL           "TS1C-IRON"
#else
#define IDN_MODEL           "TS1C-STATION"
#endif

#if defined(TS1C_LOADER)
#define IDN_IMAGE           "-LOADER"
#define INFO_MODE           "LOADER"
#define VERSION_TEXT        VERSION_STR         /* the Makefile's VERSION, built into the loader's cmd_sys.o */
#define FLAS_START          APP_BASE            /* :FLAS writes the application */
#define FLAS_END            FLASH_WRITE_END
#else
#include "../app/version.h"
#define IDN_IMAGE           ""
#define INFO_MODE           "APP"
#define VERSION_TEXT        version_string()    /* the application's string, its address in vector slot 8 */
#define FLAS_START          LOADER_BASE         /* :FLAS writes the loader, not the station's settings page */
#define FLAS_END            APP_BASE
#endif

#if !defined(TS1C_LOADER)
const char *cmd_sys_watchdog_step;
#endif
static struct scpi *reset_by;           /* the session whose :SYST:RES waits for its replies to be sent */
static bool reset_loader;

void cmd_sys_idn(struct scpi *s)
{
    const volatile uint8_t *mac = (const volatile uint8_t *)ROM_MAC_ADDR;
    struct scpi_out *o = scpi_reply(s);

    scpi_put(o, "OpenWare," IDN_MODEL IDN_IMAGE ",");
    for (unsigned i = 6; i-- != 0; ) {
        scpi_put_hex(o, mac[i], 2);
    }
    scpi_put_char(o, ',');
    scpi_put(o, VERSION_TEXT);
}

void cmd_sys_info(struct scpi *s)
{
    struct scpi_out *o = scpi_reply(s);
    uint8_t flag = reset_flag();

    scpi_put(o, "MODE=" INFO_MODE ",IMAGE_ID=");
    scpi_put_uint(o, *(const volatile uint32_t *)APP_IMAGE_ID_ADDR);
    scpi_put(o, ",RESET=");
    switch (flag) {
    case RST_FLAG_SW:
        scpi_put(o, "software");
        break;
    case RST_FLAG_RPOR:
        scpi_put(o, "power");
        break;
    case RST_FLAG_WTR:
        scpi_put(o, "watchdog");
#if !defined(TS1C_LOADER)
        if (cmd_sys_watchdog_step != NULL) {
            scpi_put(o, ",STEP=");
            scpi_put(o, cmd_sys_watchdog_step);
        }
#endif
        break;
    case RST_FLAG_MR:
        scpi_put(o, "pin");
        break;
    case RST_FLAG_GPWSM:
        scpi_put(o, "wake");
        break;
    default:
        scpi_put_uint(o, flag);         /* a value the datasheet does not name */
        break;
    }
}

void cmd_sys_reset(struct scpi *s)
{
    static const char *const words[] = { "LOAD" };
    unsigned i;
    bool loader = false;

    if (scpi_arg_present(s)) {
        if (!scpi_arg_choice(s, words, 1, &i)) {
            return;
        }
        loader = true;
    }
    reset_by = s;
    reset_loader = loader;
}

void cmd_sys_mem_read(struct scpi *s)
{
    uint32_t addr, len;
    const volatile uint8_t *src;
    char *p;

    if (!scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr) || !scpi_arg_uint(s, 0, CMD_READ_MAX, &len)) {
        return;
    }
    p = scpi_put_block(scpi_reply(s), len);
    if (p == NULL) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);     /* the replies before it in the line leave no room */
        return;
    }
    src = (const volatile uint8_t *)(uintptr_t)addr;    /* byte by byte: flash at 0, peripheral registers */
    for (uint32_t i = 0; i < len; i++) {
        p[i] = (char)src[i];
    }
}

void cmd_sys_mem_write(struct scpi *s)
{
    uint32_t addr;
    const uint8_t *data;
    unsigned len;

    if (scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr) && scpi_arg_block(s, &data, &len)
        && !board_poke(addr, data, (uint16_t)len)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
    }
}

void cmd_sys_crash(struct scpi *s)
{
    (void)s;
    __asm__ volatile("udf #0");
}

void cmd_sys_hang(struct scpi *s)
{
    (void)s;
    __asm__ volatile("cpsid i" ::: "memory");
    for (;;) {
    }
}

/* [addr, addr + len) lies inside the window of :FLAS, [FLAS_START, FLAS_END). */
static bool flash_window(uint32_t addr, uint32_t len)
{
    return addr >= FLAS_START && addr <= FLAS_END && len <= FLAS_END - addr;
}

void cmd_sys_flash_erase(struct scpi *s)
{
    uint32_t addr;

    if (!scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr)) {
        return;
    }
    if ((addr & (FLASH_PAGE_SIZE - 1u)) != 0 || !flash_window(addr, FLASH_PAGE_SIZE)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
    } else if (!flash_erase_page(addr)) {
        scpi_error(s, SCPI_ERR_MEMORY);
    }
}

void cmd_sys_flash_write(struct scpi *s)
{
    uint32_t addr;
    const uint8_t *data;
    unsigned len;

    if (!scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr) || !scpi_arg_block(s, &data, &len)) {
        return;
    }
    if (len == 0 || ((addr | len) & 3u) != 0 || !flash_window(addr, len)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
    } else if (!flash_write(addr, data, (uint16_t)len)) {
        scpi_error(s, SCPI_ERR_MEMORY);
    }
}

void cmd_sys_log(struct scpi *s)
{
    const volatile struct log_ring *ring = &noinit.log;
    uint32_t head = ring->head;
    uint32_t oldest = head > LOG_SIZE ? head - LOG_SIZE : 0;     /* the count of the oldest byte the ring holds */
    uint32_t from = noinit.log_read;
    struct scpi_out *o = scpi_reply(s);
    uint32_t end;
    char *p;

    if (ring->magic != LOG_MAGIC) {
        scpi_put_block(o, 0);           /* no ring: the loader after a power-on, before any application ran */
        return;
    }
    if (s->cmd->arg != 0 || from < oldest || from > head) {
        from = oldest;
        if (from != 0) {
            /* the line the oldest byte is in may have begun before it: from past its LF */
            while (from < head && ring->buf[from++ & (LOG_SIZE - 1u)] != '\n') {
            }
        }
    }
    end = head - from > scpi_block_room(o) ? from + scpi_block_room(o) : head;
    while (end > from && ring->buf[(end - 1u) & (LOG_SIZE - 1u)] != '\n') {
        end--;                          /* whole lines only: a line still being written comes next time */
    }
    p = scpi_put_block(o, end - from);
    if (p == NULL) {
        return;
    }
    for (uint32_t i = from; i < end; i++) {
        *p++ = ring->buf[i & (LOG_SIZE - 1u)];
    }
    if (s->cmd->arg == 0) {
        noinit.log_read = end;          /* :LOG? only: :LOG:ALL? takes no lines from the one following with :LOG? */
    }
}

void cmd_sys_fault(struct scpi *s)
{
    static const char *const names[] = { "IPSR", "IMAGE_ID", "SP", "R0", "R1", "R2", "R3", "R12", "LR", "PC", "XPSR" };
    const volatile struct fault_record *f = &noinit.fault;
    const uint32_t w[] = { f->ipsr, f->image_id, f->sp, f->r0, f->r1, f->r2, f->r3, f->r12, f->lr, f->pc, f->xpsr };
    struct scpi_out *o = scpi_reply(s);

    if (f->magic != FAULT_MAGIC) {
        return;                         /* an empty reply */
    }
    for (unsigned i = 0; i < sizeof(w) / sizeof(w[0]); i++) {
        if (i != 0) {
            scpi_put_char(o, ',');
        }
        scpi_put(o, names[i]);
        scpi_put(o, "=0x");
        scpi_put_hex(o, w[i], 8);
    }
}

void cmd_sys_fault_clear(struct scpi *s)
{
    (void)s;
    noinit.fault.magic = 0;
}

void cmd_put_fields(struct scpi_out *o, const char *const *names, const int32_t *words, unsigned count,
                    uint32_t unsigned_words, uint32_t hex_words)
{
    for (unsigned i = 0; i < count; i++) {
        if (i != 0) {
            scpi_put_char(o, ',');
        }
        scpi_put(o, names[i]);
        scpi_put_char(o, '=');
        if (hex_words & (1u << i)) {
            scpi_put(o, "0x");
            scpi_put_hex(o, (uint32_t)words[i], 8);
        } else if (unsigned_words & (1u << i)) {
            scpi_put_uint(o, (uint32_t)words[i]);
        } else {
            scpi_put_int(o, words[i]);
        }
    }
}

void cmd_sys_poll(void)
{
    if (reset_by != NULL && reset_by->out.len == 0) {
        board_reset(reset_loader);
    }
}
