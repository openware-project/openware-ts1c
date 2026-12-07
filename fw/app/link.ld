/*
 * The application starts at APP_BASE = 0x6000 and ends below DataFlash (0x3E800).
 *
 * The flash row 0xFA00-0xFAFF of the bench iron does not program: word by word, 2 to 4 of its 64
 * words take, at other places on every try, while the row 0xFB00-0xFBFF takes all 64. The image
 * leaves the page 0xFA00-0xFBFF out on both boards: the code and data of this repository go below
 * it, the WCH BLE library above it, and after the library the USB serial port, the text commands and the Bluetooth
 * peripheral of both boards, and the station's font, logo and QR code data, pairing code, home screens and buzzer
 * (.image_hi).
 */

FLASH_ORIGIN = 0x00006000;
FLASH_LENGTH = 0xFA00 - 0x6000;
IDENT_OFFSET = 0;

MEMORY
{
    FLASH_LIB (rx) : ORIGIN = 0xFC00, LENGTH = 0x3E800 - 0xFC00
}

/* Before image.ld, so that these input sections land here and not in its .image. */
SECTIONS
{
    .blelib :
    {
        *(i.*)                                              /* armcc code sections of the library */
        *(.constdata)                                       /* armcc read-only data of the library */
        . = ALIGN(4);
    } > FLASH_LIB =0xFF

    /* What no longer fits below 0xFA00: on both boards the USB serial port, the text commands and the Bluetooth peripheral
     * (cdc.c, cmd_*.c, ble_peripheral.c), on the station its fonts, start screen, QR code, pairing, home screens and buzzer
     * (fonts.c, logo.c, qr.c, pair_station.c, home_station.c and buzzer_station.c compile to nothing on the iron, cmd_iron.c
     * on the station, cmd_station.c on the iron). */
    .image_hi :
    {
        *cdc.o(.text* .rodata*)
        *cmd_*.o(.text* .rodata*)
        *ble_peripheral.o(.text* .rodata*)
        *fonts.o(.rodata*)
        *logo.o(.rodata*)
        *qr.o(.rodata*)
        *pair_station.o(.text* .rodata*)
        *home_station.o(.text* .rodata*)
        *buzzer_station.o(.text* .rodata*)
        . = ALIGN(4);
    } > FLASH_LIB =0xFF
}

INCLUDE image.ld
