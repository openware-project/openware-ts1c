/*
 * The text commands both boards have, in the application and in the loader (docs/development.md, "Text commands"), for
 * the tables of fw/app/cmd_iron.c, fw/app/cmd_station.c and fw/loader/main.c: the identity, the state of the image and
 * its reset, memory, the log ring, the fault record and the flash of the other image. The loader's build (TS1C_LOADER)
 * says so in *IDN? and :SYST:INFO?.
 */

#ifndef CMD_SYS_H
#define CMD_SYS_H

#include "scpi.h"

#define CMD_READ_MAX        1024u                   /* the longest :MEM:READ?, the log ring's size too */
#define CMD_REPLY_SIZE      (CMD_READ_MAX + 64u)    /* a transport's reply text: that block, its header, ;:SYST:ERR? and the LF */

/* The table entries, in the order the table wants them; the loader has all but CMD_SYS_MEM_WRIT and CMD_SYS_TEST. */
#define CMD_SYS_FLAS        { "FLAS:WRIT", cmd_sys_flash_write, 0 }, \
                            { "FLAS:ERAS", cmd_sys_flash_erase, 0 }
#define CMD_SYS_IDN         { "*IDN?", cmd_sys_idn, 0 }
#define CMD_SYS_ERR         { "SYST:ERR?", scpi_cmd_syst_err, 0 }
#define CMD_SYS_OTHER       { "SYST:INFO?", cmd_sys_info, 0 }, \
                            { "SYST:RES", cmd_sys_reset, 0 }, \
                            { "MEM:READ?", cmd_sys_mem_read, 0 }, \
                            { "LOG?", cmd_sys_log, 0 }, \
                            { "LOG:ALL?", cmd_sys_log, 1 }, \
                            { "SYST:FAUL?", cmd_sys_fault, 0 }, \
                            { "SYST:FAUL:CLE", cmd_sys_fault_clear, 0 }
#define CMD_SYS_MEM_WRIT    { "MEM:WRIT", cmd_sys_mem_write, 0 }
#define CMD_SYS_TEST        { "SYST:CRAS", cmd_sys_crash, 0 }, \
                            { "SYST:HANG", cmd_sys_hang, 0 }

/*
 * *IDN?: OpenWare,TS1C-IRON or TS1C-STATION (the loader: TS1C-IRON-LOADER, TS1C-STATION-LOADER),<the MAC, 12 hex
 * digits>,<the version string of the image>.
 */
void cmd_sys_idn(struct scpi *s);

/*
 * :SYST:INFO?: MODE=APP or LOADER,IMAGE_ID=<the id word of the application in flash, APP_IMAGE_ID_ADDR>,
 * RESET=software|power|watchdog|pin|wake (the last reset's flag); the application adds STEP=<the main loop step> after
 * watchdog (cmd_sys_watchdog_step).
 */
void cmd_sys_info(struct scpi *s);

/* The application's main loop step that a watchdog reset stopped, set by main.c at the start; NULL after other resets. */
extern const char *cmd_sys_watchdog_step;

/* :SYST:RES [LOAD]: a reset once the line's replies are out (cmd_sys_poll()); LOAD stays in the loader. */
void cmd_sys_reset(struct scpi *s);

/* :MEM:READ? <addr>,<len>: len (at most CMD_READ_MAX) bytes from any address, a block. */
void cmd_sys_mem_read(struct scpi *s);

/* :MEM:WRIT <addr>,<block>: RAM or peripheral registers but the flash controller (board_poke()), -222 elsewhere. */
void cmd_sys_mem_write(struct scpi *s);

/*
 * The paths a broken application takes, on purpose, to test them; no reply, the port goes with the chip (the names are
 * the MHP50 plate's).
 * :SYST:CRAS: an undefined instruction: the fault handler (fw/app/fault.c) records the fault and resets into the loader
 * (the BTLOG=1 build: the application starts again, the record stays).
 * :SYST:HANG: interrupts off and no wdog_feed(): the watchdog resets the chip in about 1 s, and the loader waits 5 s
 * for the host before it starts the application again. On the iron a heater pulse under way stays on until then: its
 * end is TMR1's interrupt.
 */
void cmd_sys_crash(struct scpi *s);
void cmd_sys_hang(struct scpi *s);

/*
 * The flash of the other image, in the window of the build: the loader's [APP_BASE, FLASH_WRITE_END), the application,
 * the application's [LOADER_BASE, APP_BASE), the loader.
 * :FLAS:ERAS <addr>: the 512-byte page at addr; -222 for an address that is not a page of the window, -311 if the flash
 * did not take it.
 * :FLAS:WRIT <addr>,<block>: the block's bytes, whole words at a word address, into erased flash of the window, then
 * read back and compared; -222 for an empty block, one of a length or at an address it does not take, -311 if the
 * flash did not take a word or read back otherwise.
 */
void cmd_sys_flash_erase(struct scpi *s);
void cmd_sys_flash_write(struct scpi *s);

/*
 * :LOG? (arg 0): the log ring's whole lines since the last :LOG? (noinit.log_read, which survives resets), as a block;
 * the lines overwritten since are lost, and what of a line is left at the start is not given. It moves noinit.log_read
 * to the end of what it gives.
 * :LOG:ALL? (arg 1): the ring's whole lines; noinit.log_read stays.
 * Both give an empty block while the ring is not set up (no application has run since power-on, in the loader).
 */
void cmd_sys_log(struct scpi *s);

/* :SYST:FAUL?: empty with no fault recorded, else IPSR,IMAGE_ID,SP,R0..R3,R12,LR,PC,XPSR as NAME=0x<8 hex digits>. */
void cmd_sys_fault(struct scpi *s);

/* :SYST:FAUL:CLE: the fault record forgotten. */
void cmd_sys_fault_clear(struct scpi *s);

/*
 * Fields NAME=value, ',' between them, of words[0, count) named by names: decimal, unsigned for the words of the mask
 * unsigned_words, 0x and 8 hex digits for those of hex_words; for the replies of the applications' queries.
 */
void cmd_put_fields(struct scpi_out *o, const char *const *names, const int32_t *words, unsigned count,
                    uint32_t unsigned_words, uint32_t hex_words);

/* Call from the main loop: the reset :SYST:RES asked for, once the reply text of its session is sent. */
void cmd_sys_poll(void);

#endif
