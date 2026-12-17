# Development

How the firmware is built, laid out, flashed and debugged. Installing a release and going back to the stock
firmware are in the [README](../README.md).

## Station and iron loader

The station (base) and the iron run their own resident loader instead of leaving the Miniware USB-disk updater
as the only way in, so the firmware is flashed, reset and read over USB with nobody touching the
device. `make` runs `tools/ts1c.py` on this computer, or over ssh on `STATION_HOST` when the boards sit on another
host's USB (set it in `local.mk`, which is not committed).

One code base builds both boards: `make ... BOARD=station` (the default) or `make ... BOARD=iron`.
The builds differ in the identification string at 0x4300, the USB PID and the board bring-up
(`fw/common/board.c`); output goes to `build/<board>/`.

Layout (flash and RAM constants are in `fw/common/ts1c.h`):

| Range | Content |
|---|---|
| 0x0000-0x3FFF | Miniware bootloader, never touched |
| 0x4000-0x5FFF | loader (`fw/loader/`): vectors at 0x4000, the string at 0x4300 that makes the Miniware bootloader start it (`TS1C Pedestal APP` on the station, `TS1C Controler APP` on the iron), at most 8 KB; the application writes it (`ts1c.py flash-loader`, below) |
| 0x6000-0xF9FF | application (`fw/app/`, the Bluetooth demo below): image id at 0x601C; the code and data of this repository, except what of the station sits after the BLE library |
| 0xFA00-0xFBFF | left out of the image: the bench iron does not program this page (below) |
| 0xFC00-0x3E7FF | application: the WCH BLE library (`.blelib`), then `.image_hi`: on both boards the code of the USB serial port, the command tables and the Bluetooth peripheral (`ble_peripheral.c`), on the station also the fonts', logo's and QR code's read-only data and the code of the home screens, the pairing and the buzzer |
| 0x3E800-0x3EFFF | DataFlash; the loader may write [0x6000, 0x3F000), the application [0x4000, 0x6000) and [0x3E800, 0x3F000) (`fw/common/flash.c`): neither its own image nor the Miniware bootloader; the station application keeps its menu settings and its paired iron's address in the page 0x3E800 |
| RAM 0x20000100-0x20006FFF | data and bss of both images; 0x20000000-0x200000FF belongs to the Miniware bootloader's vector table |
| RAM 0x20007000-0x200077FF | NOINIT area (`struct noinit`), survives every reset except power-on; the stack is below 0x20008000 |

`fw/common/` holds what both images share: the board bring-up (station: dock power off first; iron: power hold PA9
first; then the clock), startup code and the linker sections; the polled USB serial port (`cdc.c`), the text command
parser (`scpi.c`) and the commands both images have (`cmd_sys.c`).

Both are a CDC-ACM serial port with the same USB VID:PID, 1209:0001 on the station and 1209:0002 on the iron, its
serial number the MAC, and take the text commands below; the product string is `ts1c loader` or `ts1c app`, and
`*IDN?` tells them apart. The loader starts the application at once after a reset. It
stays in the loader when the application asked for it, when there is no valid application, or when
the watchdog reset the chip and within 5 s the host opens the port or writes to it. The loader arms the watchdog
reset right before it jumps, so the application must feed it within about 1 s from its first
instruction; after a watchdog reset the loader waits 5 s for the host on its port and then starts the
application again. The window is that long for the bench, whose boards are passed through to a VM: the VM sees a board
answer on its port 2.4-3.1 s after a reset. There `ts1c.py` catches a hung board in the window 2.4-2.9 s after the
loader starts (a test build of the loader that hangs on a command: 5 times on the station, 3 on the iron).

On the iron the loader and the application hold the power (PA9). The loader releases it after USB
has been suspended for 7 s (no host on the bus, or the host suspended the port); the application
after 7 s with the USB-C input on PA5 and the dock contacts on PA12 below 3.5 V and no Bluetooth control link (the
stock's criteria; a client that only reads the log does not count), so that a charger with no USB host keeps the iron on
while it charges, and an iron off USB keeps running (and heating) from its supercap while the station
or a phone is connected; heating started over USB, a debugging aid, does not hold the power. With the
link it still goes off 7 s after
the supercap reads below 2.6 V, the level where `reg` stops too (the supercap's minimum is 2.5 V), or
after the SC8815 has not answered for 7 s. Only the next reset sets the
hold again. That
PA9 alone keeps the iron on is the stock firmware's reading,
not checked on the board. Back to the Miniware updater: unplug the iron, let it switch off, then
hold BOOST and plug it in.

### One-time install

Needs `arm-none-eabi-gcc` on PATH (or `CROSS=` in `local.mk`), Python 3 and the WCH SDK files (README, «Build»). A
release has these images ready in its zips: `STATION1.HEX`/`STATION2.HEX` and `IRON1.HEX`/`IRON2.HEX` are copies of
`ts1c_install.hex`.

1. Build: `make loader` produces `build/station/ts1c_install.hex` (loader and application together);
   `make loader BOARD=iron` produces `build/iron/ts1c_install.hex`.
2. Flash through the Miniware updater: hold button B on the station, plug the station into a
   Linux computer, and copy the `.hex` onto the `TS1C_DFU` disk (USB 3344:3533) mounted as
   `msdos`: `mount -t msdos /dev/sdX /mnt && cp ts1c_install.hex /mnt/LOADER1.HEX && sync && umount /mnt`.
   The station reconnects and the extension changes to `.rdy` if the updater accepted the image
   and to `.err` if it rejected it. The first file written after plugging in always ends as
   `.err`; copy the same image again, under the same name too, without deleting the `.err` one, and
   the second copy ends as `.rdy` (on the station `STATION.HEX` twice: `station.err`, then `station.rdy`). Deleting the `.err` file before the second
   copy makes that copy fail too. On macOS the station shows up as ten copies of the disk and a
   second copy did not reach it.
3. Unplug the station for a couple of seconds and plug it back without holding the button. It
   enumerates as USB 1209:0001 "ts1c app". Back to the stock firmware: flash
   `TS1C_APP_Ctrl_User_H180_V160.hex` from Miniware's `TS1CAPPV160.zip` (README) the same way, again twice.

   The iron: hold BOOST and plug the iron's USB-C into the Linux computer; the updater shows a USB
   disk `TS1C_xxxx` (`TS1C_F650` on this iron). Copy `build/iron/ts1c_install.hex` onto it the same
   way, twice: the first copy ends as `.err` and the second as `.rdy`, as on the station; the iron
   does not reconnect after a copy. Unplug the iron, plug it back without BOOST, and it enumerates
   as USB 1209:0002 "ts1c app". On macOS `cp` of the image onto the iron's updater disk (ten copies of it
   mounted, or one) did not take in three tries: the iron stayed on the stock firmware; dragged in the Finder, the third copy
   ended as `.rdy`, and the station took its image the same way.

### Every day

- Every target below takes `BOARD=iron`; the default is the station.
- `make flash` builds the application and flashes it with `tools/ts1c.py` (needs pyserial); with `STATION_HOST` it
  copies `tools/ts1c.py` and the hex to `~/ts1c_fw/` there, creates `~/ts1c_fw/.venv` with pyserial if it is missing,
  and flashes from there. Flashing is: reset into the loader (`:SYST:RES LOAD` to the application), erase every page
  (`:FLAS:ERAS`), write all but the first 64 bytes of the application (`:FLAS:WRIT`, 192 bytes a line, 32 lines
  written before their replies are read), verify by reading back, write the first 64 bytes (initial SP and reset
  vector) last, reset, wait for the application's port and compare its image id. On the bench the erase, write and
  verify of the station's application (271 pages) take 3.1 s, the iron's (227) 2.6 s; writing is bound by the flash
  (about 7 ms a page), so 512-byte blocks would save only 0.2 s. A board whose loader is of v0.4.0 or earlier (vendor
  USB requests, no serial port) needs the install above once: `ts1c.py` speaks only the text commands.
- `make flash-loader` builds `build/<board>/ts1c_install.hex` and has the running application rewrite the loader with
  `tools/ts1c.py flash-loader FILE.hex`. The tool takes only the bytes of the hex in [0x4000, 0x6000), so a release's
  `STATION.HEX` or `IRON.HEX` does as well, and needs an application of v0.7.0 or later (`:FLAS` in the
  application). The bytes at 0x4300 must be the identification string of the board that answers `*IDN?`. It erases the
  page holding 0x4300 first, on its own, then the other 15 pages of the window, writes every word but the string's (0x4300 up to
  the word with its NUL, 0x4313), reads the whole window back (the string's words read 0xFF), writes the string's words
  last and reads their page back. A `:FLAS` error or a mismatch on reading back starts again from the erase, 3
  attempts in all; -113 (an application without `:FLAS`) ends it at once, nothing erased; a failed port or reply ends it
  with the warning not to reset the board. It does not reset the board: the
  new loader runs from the next reset. Until the string is written a reset starts the Miniware updater instead, whose
  disk takes the release (README, "Install"); while the application runs, `flash-loader` can simply run again. On the
  bench a run takes 0.25-0.27 s on either board; a run killed (`kill -9`) in the middle of its writes left both boards'
  applications answering, without the string, and the next run went through.
- `make info` prints what the board reports: loader or app, image id, why it last reset, and the version of the image
  that runs (the loader's in the loader).
- `make dump` (station only: the iron's bootloader is not dumped) reads the whole flash (the Miniware bootloader included) into
  `vendor/miniware/dump/`, and decodes the configuration word at 0x40010.
- `make screen` (station only) reads the display over USB (`:DISP:DATA?`, an application of v0.6.0 or later) into
  `build/station/screen.png`, 128×64, lit pixels white.
- `make fonts` regenerates the station's fonts (`fw/app/fonts.c`, `fonts.h`), the dial table (`fw/app/dial_ring.h`), the start screen's logo and the screen of a station without an iron (`fw/app/logo.c`)
  and the QR code of the phone app's address (`fw/app/qr.c`, `qr.h`) with `tools/mkfont.py` (from `vendor/fonts/`),
  `tools/mkdial.py`, `tools/mklogo.py` and `tools/mkqr.py`.
- `make screens` draws the station's screens on this computer, no board needed: `tools/screens/harness.c` builds the
  firmware's drawing code with the host `cc`, and `tools/screens.py` writes every home screen in every test state (the
  iron's telemetry built from a bench run, `tools/screens/bench.log`; Charge in a few more of its own: cooling, the
  supercapacitor nearly empty and full, °F), the menu, the start screen (`logo.png`), the screen of a station without an iron (`noiron.png`) and the home screens
  with the iron released (`*_released.png`) into
  `build/screens/`, in the panel's colours and 4 times the size, with the home screens and the menu on `sheet.png`.
- `make pdtest` builds and runs the host test of `fw/app/pd_msg.c` (the PD messages, both rules for choosing a PDO, the
  CRC-32), no board needed.

`make screens` and `make fonts` (its logo) need Python with Pillow, `make fonts` (its QR code) segno too; the other
targets need neither.

On the host `tools/ts1c.py` also does `read ADDR LEN [-o FILE]`, `reset [--loader]`,
`screen OUT.png` (the station's display, `:DISP:DATA?`), `scpi LINE` (`make scpi LINE='...'`: one line of text commands, its reply printed as it comes,
the errors it queued on stderr), on the station `input enc+N|enc-N|a|b|a-holdN|b-holdN|dock-out|dock-in|dock-auto` (`make input KEY=...`: the encoder's steps, a
short press of A or B, or A or B held down N ms, as if on the board) and, on the iron,
`heat off|rtip|otg|pulse`, `heat reg TEMP` (heating steps 1 to 3 below) and `input button-down|button-up|tap|tapN` (the
handle's button held down, given back to its pin, or one or N short presses, timed by the host). With the application
running every verb talks to it in text commands over its port (the inputs are `:SYST:KEY`, `:SYST:ENC`, `:SYST:DOCK`,
the heat `:HEAT:MODE`); every verb but `heat`, `input`, `screen` and `flash-loader` works with the loader as well, in its text commands. The
port is opened exclusively: two runs of `ts1c.py` take turns.

### Text commands

The application and the loader of both boards take text commands on their USB serial port, in the syntax of the
Bluetooth demo below (`fw/common/scpi.c`: the lines, the replies, the error queue), each from its one table: the
iron's `fw/app/cmd_iron.c` and the station's `fw/app/cmd_station.c` serve Bluetooth and USB, the loader's is in
`fw/loader/main.c`. Opening the port (DTR rising) starts a new session, as a new Bluetooth
link does; a line's reply goes out whole before the next line runs. Errors on the application's port go to the log as
`usb: error ...`, and the iron logs a write of a setting with the transport (`usb: temp ...`, `ble: setting ...`).
Both boards, the application and the loader, `fw/common/cmd_sys.c`:

- `*IDN?`: `OpenWare,TS1C-STATION` or `TS1C-IRON` (the loader: `TS1C-STATION-LOADER`, `TS1C-IRON-LOADER`), `,<the MAC,
  12 hex digits>,<the version string of the image>`; `:SYST:ERR?`.
- `:SYST:INFO?`: `MODE=APP` or `LOADER`, `,IMAGE_ID=<n>` (the id word of the application in flash, at 0x601C),
  `,RESET=software|power|watchdog|pin|wake` (the flag of the last reset); the application adds `,STEP=<step>` after
  `watchdog`: the main loop step the watchdog stopped.
- `:SYST:RES`, `:SYST:RES LOAD`: a reset into the application or the loader, once the line's replies are out.
- `:MEM:READ? <addr>,<len>`: a block of len bytes (at most 1024, -222 above) from any address, byte by byte.
- `:LOG?`: a block of the log ring's whole lines since the last `:LOG?` (the position is kept in NOINIT and survives
  resets; lines the ring overwrote since are lost); `:LOG:ALL?`: all its whole lines, the position left where it is,
  so that a reader of the whole ring takes no lines from one following with `:LOG?`. An empty block while no
  application has set the ring up since power-on (in the loader).
- `:SYST:FAUL?`: empty with no fault recorded, else `IPSR=0x…,IMAGE_ID=0x…,SP=…,R0=…,R1=…,R2=…,R3=…,R12=…,LR=…,PC=…,XPSR=…`
  (8 hex digits each); `:SYST:FAUL:CLE` forgets it.

The application only: `:MEM:WRIT <addr>,<block>`, RAM or the peripheral registers, not the flash controller (-222
there and elsewhere); `:SYST:CRAS` and `:SYST:HANG` (the names of the MHP50 plate's) take the paths of a broken
application on purpose and reply nothing, the port goes with the chip: `:SYST:CRAS` runs an undefined instruction, the
fault handler records it and resets into the loader (`ts1c.py fault` shows a HardFault at the command's address; the
`BTLOG=1` build starts the application again, the record stays);
`:SYST:HANG` turns the interrupts off and stops feeding the watchdog, which resets the chip; a host that opens the port
or writes within the loader's 5 s keeps it in the loader (last reset: watchdog, no fault recorded), else the application
starts again; on the iron a heater pulse under way stays on until the watchdog reset, up to about 1 s (its end is
TMR1's interrupt). Both checked on both boards.

The application and the loader, each on the flash of the other image (`fw/common/cmd_sys.c`; never the Miniware
bootloader or the image itself, -222 outside the window): in the loader [0x6000, 0x3F000), the application and the station's settings
page above it; in the application [0x4000, 0x6000), the loader, not the settings page:

- `:FLAS:ERAS <addr>`: the 512-byte page at addr (a multiple of 512).
- `:FLAS:WRIT <addr>,<block>`: the block's bytes, whole words at a word address, into erased flash, read back and
  compared (-222 for an empty block or one not of whole words); a line holds at most 256 bytes, so `ts1c.py` writes
  192 bytes a line.

Either flash command gives -311 `Memory error` when the flash did not take the erase or a word, or read back otherwise.
NOINIT (`struct noinit`, `fw/common/ts1c.h`) is read by the loader installed once and written by every application
flashed after it, so its layout stays fixed.

The station, as if on the board: `:SYST:KEY A|B[,<ms>]` a short press, or the button held down ms (1-65535) through
the polling of the buttons (only these count toward three presses of B: `:SYST:KEY B,100` three times, 200 ms apart); `:SYST:ENC <n>` steps of the encoder (-32768..32767, + clockwise); `:SYST:DOCK OUT|IN|AUTO`
the dock sensor forced out, in, or given back. The iron: `:SYST:KEY BTN[,<ms>|DOWN|UP]` the handle's button, one press
of 100 ms without a parameter, held ms (40-65535, -222 below: the button is sampled every 20 ms and a press needs two
equal samples), held until `UP`, or given back to its pin; held over Bluetooth, the link's loss gives it back.
`:HEAT:MODE OFF|RTIP|OTG|PULSE|REG,<°C>`: the heating steps below (-221 for `PULSE` outside `otg`); a mode set over
Bluetooth stops at its link's loss, as after `:TEMP` (below), one set over USB does not.

The station also takes as commands what its controls set (`fw/app/cmd_station.c`), each write logged with the
transport (`usb: heat on`, `usb: setting WORK 290`, `usb: settings reset`):

- `:HEAT ON|OFF`, `:HEAT?`: the heat on with Work Temp or off, as a short press of A at home; `ON` without a linked
  iron, or refused by No-PD Heat as A is (the home screen shows `NO PD`), gives -221.
- `:SETT?`: every setting of the menu, `WORK=300,BOOST=400,PREHEAT=250,IDLETIME=600,IDLETEMP=150,SLEEPTIME=1800,UNIT=C,
  STEP=1,LIGHT=5,SCREEN=2,NOPD=OFF,BEEPSTART=ON,BEEPREADY=ON,BEEPLOW=ON` by default; `:SETT:<name> <v>` and
  `:SETT:<name>?` one of them. The temperatures are in °C whatever Temp Unit is, the times in s, `UNIT` `C|F`,
  `SCREEN` 0-7 in the menu's order, `NOPD` and the beeps `ON|OFF`; a value the menu could not set gives -222: outside
  its range, a time not a multiple of 30 s, Preheat Temp above Work Temp (Work Temp below Preheat Temp pulls it down,
  as the menu does). A write acts as a turn in the menu: saved 3 s after, the iron sent the new settings or target, the
  screen redrawn; but it is no input at the station: it does not wake it, and the count goes on (in the dock, or out
  of it while the iron does not heat), so an Idle Time below the time already in the dock, or a Sleep Time below the
  time counted, takes effect at once. `:SETT:RES`: the Reset item (the defaults, the paired iron forgotten).
- `:DISP:DATA?`: the frame last drawn as a block of a 1-bit BMP, 128×64, 1086 bytes, lit pixels white (also while the
  station sleeps with the panel off) (-222 when the line's
  reply has no room left for it).
- `:PD?`: the station's own USB PD, the fields of the iron's `:PD?` (Bluetooth below) and `BUDGET_MA` (the dock's
  budget), `HV_BLOCK` (only 5 V allowed), `TRANSITION` (a change of voltage under way), 0 or 1.
- `:IRON?`: `ADDR=<the paired iron's address, 12 hex digits, 000000000000 without one>,LINKED=ON|OFF,LINK=ON|OFF`,
  `LINK=OFF` while the iron is released (below, the station's buttons); `:IRON:LINK OFF|ON` releases it or takes it
  back, as three presses of B (OFF gives -221 without a paired iron). `:IRON:MEAS?`, `:IRON:PD?`, `:IRON:IDN?`: the last
  `:MEAS?` and `:PD?` the station read from its linked iron and the iron's `*IDN?` reply at the link's start, in the
  iron's form; -221 while not linked or before the first reading.

### Debugging

The application writes text to a log ring in the NOINIT area (`fw/common/log.c`, 1 KB, `log_printf`
with `%s %c %d %u %x %X`, width and `0`) and, on HardFault, NMI or any exception it does not handle,
saves the registers (`fw/app/fault.c`), logs a `fault:` line and resets into the loader. Before each step of its main
loop it keeps the step's name in NOINIT (`noinit.loop_step`), and its start after a watchdog reset logs
`app: the watchdog reset the chip, main loop in <step>` (a hang in an interrupt handler shows as the step it interrupted).
The iron's start logs about 1.4 KB, which overwrites that line in the ring within seconds, so `:SYST:INFO?` reports the
same step as `STEP` until the next reset; over Bluetooth too.

- `make log` prints the last 1 KB of the log and exits (`tools/ts1c.py log`, `:LOG:ALL?`, which leaves the read
  position: a `log -f` running meanwhile loses no line).
- `make log-follow` prints what came since the last `:LOG?` (the whole ring if that was long ago) and keeps following
  (`ts1c.py log -f`; Ctrl-C stops it): `:LOG?` every 0.2 s, the port opened for each, so other runs of `ts1c.py` get
  it in between. One `log -f` per board: the read position is the board's, and a second one takes lines from the first. When the
  board resets it waits for it to come back and goes on. It opens the application's port at once and any other
  (the loader's, by the product string) only after 5.5 s on the bus, so that opening it in the loader's window after a
  watchdog reset does not keep the board in the loader. The bench host sees a board again 2.5 s after a reset; the iron logs 1.4 KB
  in that time, so the first lines after a reset of either board are not in the ring by the first read.
- `make fault` prints the recorded fault: exception, the image id of the build that faulted and
  whether it is the one in flash now, SP, R0-R3, R12, LR, PC, xPSR. `ts1c.py fault --clear` forgets
  it. Both work while the loader runs, which is where a fault leaves the board: the loader serves the ring and the
  record the application left.

Everything survives a software, watchdog, pin and loader reset; a power cycle loses it. The log is
emptied only when its magic is wrong, so the lines before a reset are still there after it.

Where no USB data lines reach the board (on a USB PD charger, say), the log can come over Bluetooth instead: the
application streams it to a client that connects to its log service (Bluetooth demo below), and a debug build
broadcasts it with no link at all:

- `make log-bt` (with `BOARD=` of the board) follows it from the application: `tools/btlog.py --connect` (bleak, on the
  host's adapter) finds `TS1C-` (the iron) or `TS1CS-` (the station) by its name (`--address` picks one), connects,
  turns the log stream on and prints the whole ring, then the log as it comes. When the link drops it prints
  `[disconnected at HH:MM:SS]` and connects again; the ring then comes from its start again. It sends no commands; on
  the iron it is the second link beside the station's. Ctrl-C stops it.
- `make BTLOG=1 flash` (and `make BTLOG=1 app`, either board) builds the debug application into `build/<board>-btlog/`.
  Its Bluetooth is `fw/app/ble_log.c` in place of the iron's and the station's roles: no link, the log ring only, in
  non-connectable advertising every 20 ms. Each packet is one manufacturer-specific field, company id 0xFFFF: a tag
  (`I` or `S`, bit 7 set where the ring had overwritten bytes not sent yet), the low 24 bits of the ring's byte counter
  at its first byte, a byte that is 1 when this start emptied the ring (a power-up) and 0 when it kept it (a reset),
  and up to 22 bytes of the ring; each packet is sent in 3 advertising events. After a start the
  whole ring goes out first. The iron of this build is never linked and takes the dock from its contacts, so it switches
  itself off 7 s after external power goes; the station never finds the iron. A fault restarts the application instead
  of staying in the loader, so the ring with the `fault:` line goes out again.
- `make btlog` (with `BOARD=` of the board) prints the log as it comes, on the host's Bluetooth adapter (`hci0`):
  `tools/btlog.py` scans passively through a raw HCI socket with the duplicate filter off, puts the bytes back in order
  and marks `[lost N bytes]` (`: ring overflow` where the board skipped) and `[power-up]`, after which the new log is
  printed from its start, unless more of it was missed than the whole previous log: then only `[lost N bytes]` shows;
  after a reset the ring sent again is not printed twice. Ctrl-C stops it. It needs
  root and no Python packages.

## Bluetooth demo

The application runs the WCH BLE library; both boards serve text commands in the form of SCPI over the Nordic UART
Service and stream their log, and the station polls the iron with those commands.

- Both boards are peripherals (`fw/app/ble_peripheral.c`). The iron advertises as `TS1C-XXXXXXXX`, the station as
  `TS1CS-XXXXXXXX` (the low and high 32 bits of the MAC as a 64-bit number, XORed; the station's name must not begin
  with `TS1C-`, which the station's scan and the phone app take for an iron), with the Nordic UART Service (NUS) UUID
  `6e400001-b5a3-f393-e0a9-e50e24dcca9e` in the scan response while no link holds the commands and the log service's
  UUID while one does, and serve two services:
  - NUS, the board's commands: RX `6e400002-b5a3-f393-e0a9-e50e24dcca9e` (write, write without response) takes the
    bytes of command lines, TX `6e400003-b5a3-f393-e0a9-e50e24dcca9e` (notify, with its CCCD) gives the reply lines once
    the client has turned its notifications on, in notifications of the ATT MTU less 3 (143 bytes at the station's MTU
    of 146); a notification that finds no buffer goes 10 ms later, the rest of the reply after it;
  - the log, service `e9d80001-e737-4626-b0b6-5270d3335568` with one characteristic `e9d80002-e737-4626-b0b6-5270d3335568`
    (notify, with its CCCD): a client that turns its notifications on gets the whole ring first, from its oldest whole
    line as `make log` prints it, then every byte as it is written, in notifications of the ATT MTU less 3, each link
    from its own position; where the ring overwrote bytes before they went, a line `[lost N bytes]` comes in their
    place and the stream goes on from the oldest byte left. Every 10 ms one notification goes to each link that listens,
    and only while none of that link's packets waits in the link layer, so the log does not take the buffers the
    replies and the station's lines to its iron need.

  The iron takes two links (the station or a phone, and a log client), the station one (a computer or a phone; its link
  to the iron is its one link as central, as the SDK's CentPeri example does both); advertising goes on while fewer are
  up, so the iron stays on air while the station is linked. The commands belong to one link, the control link: the
  first that writes RX or turns TX's notifications on while no link holds them. RX written by another link meanwhile is
  refused: a write request gets the ATT error 0x03 (write not permitted), a write without response is dropped with no
  word to the client; the first refusal on that link is logged (`ble: commands of handle N refused, handle M holds
  them`). While a link holds the commands the scan response lists the log service instead of NUS, so the station's scan
  and the phone app, which look for NUS, pass over an iron someone controls, as they did when the iron held one link;
  `make log-bt` finds it by its name. What the end of a link means to the iron (the dock word forgotten, the heat commanded over Bluetooth
  stopped) and the power hold of a link belong to the control link alone: a log client changes nothing of the iron's
  behaviour. No pairing, no bonds in flash. Every control link starts with an empty line, no replies waiting and an
  empty error queue.

  Known issue: while the station is linked to its iron, a connection to the station fails in some tries (on the bench 2
  to 6 of 8 from a Mac, whose link runs at 30 ms): the station loses a request of the client's service discovery or its
  write of a CCCD, and the client gives the link up (a Mac after 30 s); now and then the station's link to its iron ends
  by its supervision timeout too and comes back within seconds. The library meanwhile reports missed events of its link
  as central (its status callback, code 6); a larger heap, more buffers, other intervals, the default receive window and
  one packet an event changed nothing. A client tries again (`make log-bt` does); with no client on the station none of
  this happens.
- The commands: `fw/common/scpi.c` splits and runs the lines, `fw/app/cmd_iron.c` holds the iron's table (its USB
  port takes the same, and the commands of "Text commands" above are in it as well), `fw/app/cmd_station.c` the
  station's (the same as its USB port's, with a reply as long, so `:DISP:DATA?` comes whole), and `fw/app/protocol.h`
  names the fields (the enums without their prefix). The lines, the replies and the errors below are the same on both
  boards; the commands from `*IDN?` on are the iron's (the station's are in "Text commands").
  - A line ends at LF (CR is dropped) and holds commands separated by `;`, each absolute (the leading `:` may be left
    out); the headers are case-insensitive and exactly the forms below, no long forms. A parameter is an integer (decimal, or `0x` and hex
    digits), a boolean (`ON`, `OFF`, `1`, `0`), a word of the command's own list (`OFF`, `RTIP`, ...) or an IEEE 488.2
    definite block `#<n><len><bytes>`, whose bytes may be anything, LF and `;` too (`:MEM:WRIT`). A line longer than 256
    bytes is dropped.
  - The replies of a line's queries come back as one line, joined by `;` and ended by LF; a line without queries gets no
    reply. A reply of several fields is `NAME=value`, `,` between them; integers are decimal (the PDOs of `:PD?` hex), booleans `ON` or `OFF`;
    bytes come as a definite block.
  - Errors go to the board's log (`ble: error -113 "Undefined header" at "FOO?"`) and to a queue of 8 that `:SYST:ERR?`
    reads oldest first, one an answer: `0,"No error"`, `-109,"Missing parameter"`, `-113,"Undefined header"`,
    `-221,"Settings conflict"` (a command the iron cannot do in its state now), `-222,"Data out of range"` (also a parameter that is not a number, a boolean or a word of the list where one is wanted), `-311,"Memory error"` (`:FLAS`), `-363,"Input
    buffer overrun"`.
  - `*IDN?`: `OpenWare,TS1C-IRON,<the MAC, 12 hex digits>,<the version string>`.
  - `:MEAS?`: the telemetry, one snapshot (`enum ts1c_tel`): `UPTIME_DS` (0.1 s), `VIN_MV` (USB-C), `DOCK_MV` (the dock
    contacts), `VBUS_MV` and `VBAT_MV` (the SC8815 node and the supercap), `IBUS_MA`, `IBAT_MA`, `SC_OK` (1 if the SC8815
    answered, so the four before are current), `TIP_DC`, `TIP_UV` (the thermocouple amplifier's output), `HANDLE_DC`,
    `SUPERCAP_DC`, `CHIP_DC` (temperatures in 0.1 °C), `BC_LVL`, `CHARGE_STATE` (0 off, 1 on, 2 eoc, 3 hot, 4 fail, 5
    otg), `VINREG_MV`, `IBUS_LIM_MA`, `HEAT_MODE`, `REG_SRC` (0 cap, 1 to-usb, 2 usb, 3 to-cap), `SETPOINT_C` (the
    user's) and `REG_SP_C` (the one in force), `PULSE_US`, `DUTY_PERMILLE`, `POWER_DW` (0.1 W), `TIP_MOHM` (the last
    `heat rtip`), `IMAGE_ID`, `SWITCHES` (the power switches as bits read from the pins and timers: USB-C input, dock
    switch, SC8815 enabled, reverse mode, a heater pulse on, `TS1C_SW_*`), `PD_HV` (1 if the iron's USB-C source can give
    more than 5 V) and `VERSION` (X << 16 | Y << 8 | Z of vX.Y.Z, bit 31 for a build that is not exactly a tag);
    `IMAGE_ID` and `VERSION` are unsigned, the others signed.
  - `:PD?`: the iron's USB PD sink (`enum ts1c_pdw`): `STATE` (0 no chip, 1 no source, 2 no PD, 3 waiting for caps, 4
    negotiating, 5 ready), `CC` (1 or 2, 0 none yet) and its `BC_LVL`, `REV` (the PD revision of the caps), `PDO_COUNT`
    and `PDO1`..`PDO7` (raw, `0x` and 8 hex digits), `REQ_MV`, `REQ_MA`, `CONTRACT_MV`, `CONTRACT_MA`, `LONGEST_US`
    (the longest service of the PD interrupt).
  - `:TEMP <0..400>`: heat at that setpoint in °C (`reg`, started or changed in place), 0 off; `:TEMP?` the setpoint
    held now, 0 unless `reg` runs. When the link is lost the heat stops if its last command came over Bluetooth; one
    over the USB port takes the heat from the link, and a start by `:TEMP` there is work, never the rest.
  - `:HEAT ON|OFF`: `ON` does what one short press of the handle's button does with the heat off (`reg` at the last
    setpoint, in work; -221 without one since the reset, nothing if the heat is on), `OFF` turns any heat off; `:HEAT?`
    is `ON` while a mode is on or pending. `:HEAT:REST ON|OFF`: the rest or work, as the short press toggles them (only
    with `reg` running out of the dock and no USB-C source above 5 V, -221 otherwise). `:HEAT:BOOST ON|OFF`: as if the button were held,
    the boost setpoint while `ON`; the link's loss lets go of one held over Bluetooth. Each of the three restarts the shutdown time, as a press does.
  - `:SETT:PREHEAT <10..400>`, `:SETT:OFF <0..65535>`, `:SETT:BOOST <10..400>`: the setpoint in the dock (°C), the
    shutdown time (s, 0 never) and the boost setpoint (°C), in the iron's RAM; `:SETT?`: `PREHEAT=…,OFF=…,BOOST=…`.
  - `:DOCK <in>,<mV>,<mA>,<sleep>`: the station's dock word (`enum ts1c_dockw`): its dock sensor sees the iron in
    (boolean), its PD contract in mV and the dock's budget in mA (0 and 0 without PD), the station sleeps (boolean);
    forgotten at the disconnect. `:DOCK?`: `IN=…,MV=…,BUDGET_MA=…,SLEEP=…`, `IN` being the iron's own answer to "in
    the dock" (the word in this link, else the contacts at 4 V or more).
- The station is also a central (`fw/app/ble_station.c`). It scans for a `TS1C-` name with NUS in the scan response,
  connects, asks for the ATT MTU of 146, finds NUS, RX, TX and TX's CCCD, and turns the notifications on. Then it polls
  the iron: each poll is one line written to RX without response, the writes waiting first (`:DOCK …`,
  `:SETT:PREHEAT …;:SETT:OFF 2400;:SETT:BOOST …`, `:TEMP …`), then `:MEAS?`, then `:PD?` if a second has passed since
  the last line that asked it, then `:SYST:ERR?` if the line writes; the first line of a link also asks `*IDN?`. It takes
  the reply apart by the names of the fields and logs an error the iron reports. The next line goes 0.25 s after a reply
  ends, at once if a write waits; a reply that has not come in 2 s, or one that does not answer the line (a late reply
  of the line before), is given up and its writes go again. On the bench a reading comes about every 0.45 s; the graphs
  take one a second. It connects only to its paired iron
  (`fw/app/pair_station.c`, the address kept with the menu settings), and sends the dock word, the settings and the
  setpoint only to it. While an iron sits in
  its dock and has not been checked, it takes any iron it has not turned down there: the iron passes when its
  telemetry shows the dock contacts unpowered while the dock is off (before the power comes on after the iron is put
  in, or during a cut of 2 to 5 s the station makes when the link came with the power already on, held until the iron
  reads the contacts unpowered) and powered after, and is then remembered. An iron that shows no power while the dock is
  on, or does not pass in 15 s from the connection, is turned down; after 45 s the station gives up until the iron is
  lifted. Until an iron passes, the screens show no link. Its paired iron that shows dock power for 2 s while
  the station's dock is empty sits in another dock: the station forgets it and disconnects. Without a paired iron it
  connects to none outside such a check. The paired iron can be released (three presses of B, `:IRON:LINK OFF`): the
  station drops the link and connects to no iron, so that a phone can take it, until it is taken back by three presses
  of B again or `:IRON:LINK ON`, an iron is put in the dock (the check starts as above) or the station resets
  (`pair: ... released (three presses of B)`, `pair: ... taken back (...)`).
- The station's display (SSD1306 128×64 on SPI0, rows 0-15 yellow and 16-63 cyan; `fw/app/oled.c`, the pixel, line and
  rectangle routines ported from GyverOLED, MIT) shows one of eight home screens (`fw/app/home_station.c`), picked by the
  Screen item of the menu, Power flow by default: Classic, the tip temperature large with the setpoint and the power;
  Budget, Classic with a power budget bar, what the active input can give against what the tip and the supercap take;
  Power flow, the iron's power path: the USB-C and dock inputs through their switches to the node, from the node to the
  tip only through the heater switch, the SC8815 and the supercap a branch off the node, the energy moving as chevrons;
  Dial, a dial 0-450 °C; Graph, a graph of the tip temperature, the setpoint and the power over the last 64 readings;
  Sources, Graph with the budget and the power split by source; Trend, the temperature large and a strip of the last 128
  readings; Charge, the supercapacitor's level as one big battery lit in fifths, the tip temperature large inside it. The graphs take one reading a second (each new telemetry read) and start over at a disconnect. Every screen tells no link,
  the iron released (`RELEASED` in place of no link, with `3x B: link`),
  off, in the dock, the rest on USB out of the dock (IDLE), heating, cooling and ready apart; the
  yellow band glows solid with dark letters while the tip is at the setpoint (ready). While the iron's SC8815 does not answer, the
  supercap voltage shows as `---` and nothing is derived from the converter's stale readings. In °F only the tip and
  setpoint numbers change; the graphs and the dial stay in °C. The fonts are
  Terminus Bold (OFL; the two largest sizes are its 12×24 and 10×18 doubled pixel for pixel) and X11 misc-fixed 5×7
  (public domain), kept with their licences in `vendor/fonts/`; `make fonts` regenerates `fw/app/fonts.c` from them, with only the glyphs the screens
  use, and the dial's tables `fw/app/dial_ring.h`; both are committed.
- The station's encoder and buttons (`fw/app/ui_station.c`): a turn changes the target temperature (Work Temp) by Temp
  Step (1 °C or 1 °F by default; 100-400 °C, 300 at start); at every step, if the iron heats, the station
  sends the target to the iron over Bluetooth (`:TEMP`, the iron's `reg`; the next line carries the newest one). With the heat off the home screens
  show the new target for 2 s where they show `OFF`. The encoder is decoded in a 1 kHz timer interrupt (TMR2), so a
  fast turn loses no steps while a frame is drawn.
  A short press of A (released before 525 ms) turns the heat off (`:TEMP 0`) or on (`:TEMP` with the target); taking the iron out of the dock turns the heat on with the target if it is off.
  A or B held past 525 ms steps as the encoder, A down and B up, at once and every 500 ms after, for the first stations,
  whose encoders lose steps; the steps of a held B do not go round the home screens, and a press of B in which the
  encoder turns the home screen makes none (those before the turn are undone).
  Neither turns the heat on while neither the station's USB-C source nor the iron's (its telemetry, while linked) can
  give more than 5 V by PD and the No-PD Heat item is Off: the home screen shows `NO PD` for 2 s where it shows `OFF`.
  The iron turns its heat off when the link is lost (a watchdog reset of the iron, a supervision timeout): when the
  link was lost while the iron heated out of the dock (`ui: link lost while heating`) and is back within 10 s with the
  iron still out of the dock and not heating, the station writes the target again with the same PD check
  (`ui: link back, the heat on again`); an input at the station or the docking in between cancels it.
  The station counts from the docking, the lift and every input at it, and out of the dock also from the moment the iron
  stops heating (the link lost or the heat off): out of the dock the count does not run while the iron heats. In the
  dock, after Idle Time it sends the iron Idle Temp in place of Preheat Temp when it is lower
  (`ui: Ns in the dock, Idle Temp N C`); after Sleep Time, in the dock or out of it, it sleeps: the heat off, the
  display off and the iron's tail LED off while it is linked (`ui: Ns in the dock, asleep`,
  `ui: Ns out of the dock without heat, asleep`).
  Asleep, a press or a turn only wakes it (`ui: awake`); putting the iron in the dock wakes it, taking it out wakes it
  and turns the heat on, and an iron heating out of the dock (back into the link heating) wakes it too.
  At home, while B is held, the encoder goes round the home screens (saved as the Screen item is) and leaves the
  target alone; that B's release opens no menu.
  Three short presses of B in a row (each shorter than 525 ms and acting as a press: a hold that steps the target, a
  press that turns the home screen view or wakes the station does not count; each begun within 200 ms of the release
  before it, the gap of the iron's three presses that turn its heat off) release the paired iron or take it back (above, the pairing); the presses act as
  they always do, and the home screen shows after them.
  B opens the menu with the stock station's items (V1.60) without Language and the long press of B that disconnects
  (three presses of B above do it), with Boost Temp,
  Screen, No-PD Heat, Beep Start, Beep Ready, Beep Low, PD, Mobile app and Reset items: Work Temp, Boost Temp, Preheat Temp, Idle Time (the time in the dock to Idle Temp, 30-2400 s), Idle Temp (held in the dock after Idle Time when lower than Preheat Temp), Sleep Time (the time in the dock, or out of it without heat, to the sleep, 30-2400 s), Temp Unit, Temp Step (1-25), Back Light
  (1-10), Screen (Classic, Budget, Power flow, Dial, Graph, Sources, Trend, Charge), No-PD Heat (Off, On; Off by default), Beep Start, Beep Ready, Beep Low (Off, On; On by default: the buzzer beeps once at start, once when a heat-up reaches the setpoint, three times when the supercapacitor falls below 2.98 V while the iron heats from it), PD (the state of the USB-C power source: its PD state, the CC and its Type-C current, the contract and the dock's budget, the source's PDOs, the 5 V-only block, the longest service of the PD interrupt; redrawn every 250 ms while open), Versions (the Miniware loader's version and the station's,
  `S: 1.80 vX.Y.Z`, and the iron's, `P: vX.Y.Z`, while linked; `+` after a build that is not exactly a tag), Mobile app (a QR code of
  the phone app's address, https://openware-project.github.io/openware-ts1c/, over the whole screen; the menu's 10 s
  timeout does not apply to it), Reset (No, Yes: left on Yes, every setting goes back to its default and the paired iron is
  forgotten; the menu's timeout leaves it on No). It is a list of four rows with their values: a caret on the
  selected item, a scroll bar, the value of the item being edited between turn marks, the times as m:ss; `saved` once a change is saved, and
  `max = Work Temp` in place of the next row when Preheat Temp stops at Work Temp.
  In the list the encoder moves the selection, A edits the selected item and B goes home; while editing the encoder
  changes the value at once and A or B go back to the list; on Versions, PD and Mobile app A shows their page; 10 s without input go home, except on the Mobile app page. Preheat is at most Work. The settings are kept in the DataFlash
  (`fw/app/settings_station.c`, saved 3 s after the last change) and written to the iron over Bluetooth at every link
  and at every change in the menu.
- The station powers the dock contacts while the iron sits in it (`fw/app/dock_station.c`, as the stock does): the iron is in
  the dock when PA2 reads 0 or AIN0 is outside 1.5-2.2 V; the current-limit reference (PWM9 on PB3, 104/128, the stock's value for a 3 A PDO) goes
  on at once, PB9 powers the contacts after 2.5 s, and both go off the moment the iron leaves. A rise on PA9 (over-current)
  cuts the power, which returns 2 s later. On a USB PD source the contacts come on only at 5 V (or without PD) and the station asks
  for more 2 s later with the power left on, as the stock's ladder does: 12 V switched onto them at once tripped the
  over-current. The sensor can be forced for a lift emulator: `make input KEY=dock-out`,
  `dock-in` or `dock-auto` (the real one; `:SYST:DOCK OUT|IN|AUTO`); the dock power, the word sent to the iron and the
  heat-on at a lift follow it.
- The phone app (`web/`, README "Phone app") stands in for the station: static ES modules, no build, no dependencies.
  `web/src/shell/` is the same for every Miniware device (the Web Bluetooth transport `webble.js`, the pages, the swipe,
  the screen wake lock, the storage); `web/devices/index.js` lists the device modules, each with its UART service and
  name prefix for the browser's chooser and its mount/unmount; the transport is lines of text over the Nordic UART
  Service, the commands above. TS1C is the only module, `web/devices/ts1c/`: `protocol.js` builds the commands and
  parses the `NAME=value` replies by the name tables of `protocol.h`; `link.js` polls the iron as the station does (a
  line of the writes waiting, `:MEAS?`, `:PD?` once a second and `:SYST:ERR?` after a write, the first line also
  `*IDN?` and `:SETT?`; the next line 0.25 s after a reply, at once if a write waits but never while the one before is
  still being written; a reply missing for 2 s or not answering its line puts its writes back; a reconnect after a
  disconnect), `station.js` is the logic of `home_station.c` and `ui_station.c` without the drawing, `settings.js` the
  settings in localStorage, `ui/` the screens as SVG, `fake.js` the fake iron of `?demo=`. `make web` serves it at
  http://localhost:8000; `.github/workflows/pages.yml` publishes `web/` on GitHub Pages on a push to main. While the
  station holds the iron's control link, the iron's scan response lists the log service, not NUS, and the phone does
  not find it.
- `make log` and `make log BOARD=iron` show both ends: `ble: found ...`, `ble: iron OpenWare,TS1C-IRON,...`,
  `ble: telemetry ...`, `ble: dock 1 written`, `ble: settings written` on the station; `ble: advertising as ...`,
  `ble: connected to ..., handle N`, `ble: notifications on, handle N`, `ble: log stream on, handle N` and every write
  (`ble: dock ...`, `ble: setting PREHEAT 250`, `ble: temp ...`) on the iron.
- The iron measures without heating (`fw/app/sense.c`, software I2C in `fw/app/i2c.c`): every 100 ms the USB-C input
  on PA5, the dock on PA12 and the BC_LVL of the CC line the PD sink took (below); every 200 ms the SC8815 ADC (VBUS,
  VBAT, IBUS, IBAT; the charger is enabled by PB15 = 0 with PSTOP = PB14 held at 1, and only AD_START is written);
  once a second the rest of the CH579 ADC (cold-junction NTC PA4, thermocouple PA15, supercap NTC PA8, the chip's
  temperature sensor). The charge decides on every 100 ms tick. The stock firmware polls an
  accelerometer on the sensor bus, but the iron seems to have none (nothing answers on the bench iron): this one does not. A `sense:` log line once a minute
  carries every value with its raw reading; it replaces `alive` on the iron. The measurements never
  drive the heater, PWM or dock pins (PA3, PB1, PA6, PB0, PA2, PB8).
- Both boards are USB PD sinks on their own USB-C (`fw/app/pd.c`, messages in `fw/app/pd_msg.c`, host test `make pdtest`):
  the chip (FUSB302B registers) on a software I2C bus, served by a 1 kHz timer interrupt at the lowest priority (the
  station's TMR3, the iron's TMR2). The station asks for the highest fixed PDO up to 12 V with 3 A or more, else for 5 V,
  and powers the dock with it; the iron asks by power (the fixed PDO up to 12 V with the most V x min(I, 3 A), above
  5 V only from 1.2 A), but for 5 V only while its node, which follows USB-C, may reach where 9-12 V must not go: the
  dock switch may conduct (a charge from the dock, and 300 ms after the switch is let go: the station's contacts), or the
  reverse mode runs or its 12 V has not come down (the source); it searches for the CC for as long
  as there is no source, and starts over when USB-C VBUS reads below 3.5 V twice in a row or, without PD, the taken CC's BC_LVL reads 0. Neither sends Hard Reset. `PDTEST=1` builds the variant
  whose wanted voltage changes every 5 s: on the station the rule's and 5 V, on the iron 9, 12 and 5 V with no charge at all
  while a source is on USB-C (neither PB4 nor the dock switch).
- The iron charges the supercap from the USB-C input (`fw/app/charge.c`): with PSTOP = 1 it writes
  the SC8815 charging setup of the stock (VCELL 4.1 V, IBAT_LIM 3.05 A, charging mode) and an
  IBUS_LIM of the PD contract's current less 200 mA, without a contract from the source's BC_LVL (2, 1.5 or 3 A: default
  USB is taken as 2 A, since a USB-A to USB-C cable announces it whatever the port gives; while PD waits for the
  source's caps or negotiates, about 1.3 s with a compliant source, the USB-C charge does not start; without PD the BC_LVL
  is read again once a second) and a VINREG 0.3 V above the supercap (3.72 to
  4.48 V, moved as it charges), reads every register back, then PB4 = 1
  and PSTOP = 0. It stops (PSTOP = 1, then PB4 = 0) when the source goes, its BC_LVL or its PD contract changes
  (started again with the new limit), the supercap NTC passes 50 °C (again below 40 °C) or reads
  0 °C (open: no charge), or the SC8815 stops answering. USB-C comes before the dock: the dock (contacts at 4 V or
  more, and the station's dock word, while valid, not saying out of the dock: on that word a dock charge stops at
  once) is the input only while USB-C has no source on CC; then the charge runs from it at IBUS_LIM 1 A with PB4 = 0,
  through the dock switch, which needs both pins: TMR3 on PA2 at 500 Hz, 1 %, and PB8 pulled low for 10 ms while that
  runs (PB8 is a latch that holds the switch off while high; on the bench the PWM alone left it off). Otherwise the
  switch is off, TMR3 cleared and PB8 an output at 1 as the stock holds it out of the dock: through an open switch
  the node, fed from USB-C, kept the contacts at 4.20-4.46 V with the station's power off, so a lifted iron would not
  be seen. A source appearing on CC while charging from the dock, or going while charging from USB-C in the dock,
  moves the charge to the other input in the same tick; `charge: start ... from the dock` or `from USB-C` says
  which. Unlike the stock the end of charge is
  judged by IBUS (CTRL1 0x45, not 0xC5): a 5 V source gives the supercap less than 1/10 of
  IBAT_LIM, and by IBAT the SC8815 reports the end at once. VINREG is lowered from the stock 4.5 V:
  the converter steps up as well as down, and at 4.5 V the bench port was held at IBUS 0.2-0.28 A,
  while the ~0.6 Ohm of the lab supply path would cut the current at about 0.7 A. With a fixed 3.72 V
  the SC8815 stopped charging at ~3.6 V on the supercap; following it, a 5.0 V supply limited to 1.9 A
  charges 2.6 to 4.09 V in about 8 minutes.
- Heating (steps 1 to 4) runs only when commanded over USB (`:HEAT:MODE`), by the commands `:TEMP` and `:HEAT ON` or by
  the handle's button (`fw/app/heat.c`):
  `make heat BOARD=iron MODE=off|rtip|otg|pulse`, `make heat BOARD=iron MODE=reg TEMP=1..400`
  (`ts1c.py --board iron heat ...`, `:HEAT:MODE OFF|RTIP|OTG|PULSE|REG,<TEMP>`; MODE defaults to off). `rtip` measures the tip resistance once a second as the stock does: PA15 with the PB0 current
  source on and off, R = ΔV·1000/91/0.45·0.818 Ω, logged as `heat: rtip ...`. `otg` stops the charge,
  checks that the PB4 pin reads 0 and the TMR3 output on PA2 is off, and runs the SC8815 in reverse mode as the stock: 12 V on its VBUS
  node, 4.99 A output limit and 9.96 A out of the supercap, logging
  `heat: otg ...` once a second. `pulse`, accepted only in `otg` and fired only when the node reads at
  least 10.8 V right before it, drives the heater once for 100 ms: TMR0 on PA3 at 100 kHz, 50 %, as the
  stock; `heat: pulse ...` logs the tip and the SC8815 before it, the SC8815 during it (min/avg/max)
  and the tip 50 ms and 0.1-1.0 s after it; the main loop waits ~150 ms for it. `reg TEMP` runs the
  reverse mode as `otg` and, 200 ms after it starts (a reading of the SC8815 in it), holds the tip at TEMP °C (at most 400, the
  stock's ceiling) with the controller (tuned
  on the bench, docs/iron.md 4.8): a pulse of 0-200 ms on PA3 as in `pulse`, ended by
  the TMR1 interrupt, then the tip measured 45 ms after it; no pulse while the tip
  reads 410 °C or more. A new TEMP while `reg` runs on the supercap changes the setpoint in place,
  without restarting the reverse mode. It stops on its own, with a `heat: reg stop` line, when the SC8815 does not answer, the supercap
  reads below 2.6 V, the node below 10.8 V, or 2 s of full pulses warm the tip by less than
  5 °C. The thermocouple's zero is set a second after a reset (or, if the tip was not cold then, by reg's
  first cycle with nothing heated before): if the tip reads at most 2 °C above and 12 °C below the handle, every tip reading is
  shifted to the handle's temperature until the next reset. `heat: reg ...` logs the source, setpoint, tip, pulse, duty and the SC8815 once a second.
  `reg` has two power sources and starts on the first: the supercap through the reverse mode (`src cap`,
  the setpoint TEMP) and the USB input while it charges (`src usb`, pulses of ~4.8 W out of the USB node,
  the setpoint at most 150 °C). One place decides which: USB is wanted while the iron is docked or in the rest; otherwise
  the supercap. Whether the iron is used cannot be told from the tip (a big joint held at 300 °C took pulses of 47 ms
  against 16 ms with the tip within 1 °C), so the rest is the user's alone: out of the dock on a 5 V source a start from
  a phone puts it in the rest, a start from the station (A, the lift from the dock), over USB or by the handle's button
  in work, and with no station linked a single short press of the button toggles them (`heat: button, rest` /
  `heat: button, work`); lifting
  the iron out of the dock clears the rest, and so does an input that cannot start, does not come within 5 s or goes
  off (a source on CC or the dock, the supercap NTC in range, not hot or failed). "Docked" is the station's word over Bluetooth
  while the link lasts, else the contacts at 4 V or more; the station pausing the dock power (2.5 s after docking, 2 s
  after an over-current) does not change the word, so the iron stays docked through it. A switch to the supercap takes about 0.5 s with
  no pulse (one running when the switch to the supercap begins is cut); if the charge has not started 5 s after the reverse mode stopped, it goes back to the
  supercap, and if the reverse mode has no reading 5 s after it was asked for, `reg` stops. The
  supercap and node stops apply on the supercap only, the no-rise one also on the wire (below), where a full pulse
  counts in the 2 s at its share of the supercap's power, k x (V / 12 V)^2. In the dock there is no reverse mode (`charge.c` holds
  the ban: a request for it waits while the iron is docked, the contacts read 4 V or more, the charge runs from the dock,
  and for 300 ms after the dock switch was let go, and a running reverse mode is stopped when the first two become true):
  `reg` starts on the input that charges (USB-C or the dock) 300 ms after it is asked for, and goes there at
  once from the supercap (`why dock present`), holding at most 150 °C; on the bench it held 148.8-150.3 °C from the
  dock (before the dock word). A new TEMP changes in place there; the input going
  off, or the dock coming back while switching to the supercap, takes it back to the input; it stops
  (`heat: reg stop ...: dock present, its input did not start`) when the input has not started 5 s after the switch.
  Lifted out of the dock, `reg` goes to the supercap at TEMP (`why out of the dock`), also while USB-C still charges.
  Under a USB-C contract above 5 V there is no reverse mode either (12 V out of the node would go into the source), so
  with a source that can give 9-12 V USB is the only source, as in the dock (`why USB-C above 5 V`); a source plugged
  in while `reg` runs on the supercap is taken at 5 V until the reverse mode has stopped and the node come down. With a 9 or 12 V contract of 1 A or more after the 200 mA, `reg` heats
  from the wire at TEMP, with the supercap's rush and no-rise stop and no 150 °C ceiling: each pulse stops the converter (PSTOP = 1
  from before PB1 and PA3 to the pulse's end), PB1 holds the heater within the whole budget, and the supercap charges
  between the pulses.
  `otg` is stopped by `charge.c` when the iron comes into the dock (its request waits for the iron to leave).
  `off` stops TMR0, TMR1, the reverse mode (PSTOP = 1) and the current source (PB0 = 0) in the command's
  handler itself.
  `:TEMP 1..400` starts `reg` at that setpoint or changes it in place, 0 is `off`, a larger value is
  refused (-222); when the Bluetooth link is lost the heat stops if its last command (a start or a setpoint, `:TEMP`,
  `:HEAT ON` or `:HEAT:MODE`) came over Bluetooth, not after one over the USB port. `:TEMP?` gives the setpoint
  held now, 0 unless `reg` runs.
  Shutdown, no sleep of its own: the shutdown time (2400 s at the factory, and from the station) counts from the start of
  `reg`, the lift out of the dock or the last press of the handle's button, nothing else, and does not count the time in
  the dock with the station linked, where the station's sleep turns the heat off; then the heat is off (`heat: off at
  ...: ... since the start, the lift or the button`) until a
  press of the button with no station linked (it starts `reg` at the last setpoint, in work), `:TEMP`, `:HEAT ON` or
  the station's lift. While the station is linked a single press and the three-press series do nothing (`heat: button, the
  station is linked: nothing` for the single one): the station controls the heat; the hold for the boost and the
  restart of the shutdown time stay. The tail LED (PB12, `led_iron.c`) shows the supercap's level: every 500 ms it is
  lit for a share that shrinks with the energy between 2.6 and 4.1 V, the whole period on an empty one, 25 ms on a full
  one, all the time while the SC8815 does not answer, never while the station sleeps (its dock word). In the dock
  the setpoint is at most the preheat setting (250 °C at the factory, and at most 150 °C on USB). The settings are in the
  iron's RAM and are factory values after a reset: the station writes them at every link (`:SETT:…`); values out of
  range are refused (-222).
  Charging is not stopped by `off`; after the reverse mode it starts again once the node reads below
  5 V, so that PB4 never puts 12 V onto the USB input.
  The first `rtip`, `otg` or `reg` makes PA3, PA6, PB1 and PB0 outputs at 0, the stock's idle heater state;
  until then they are left as the reset leaves them.

USB, the log and the fault handler run in the application as well; everything is polled from the main loop but the
BLE link layer interrupt (IRQ 5, `LLE_IRQHandler`) and, in `heat reg` on the iron, TMR1 (IRQ 8); on the station GPIO (IRQ 1) for the dock's over-current signal PA9. The library needs the 32 768 Hz crystal: the
application starts it first and, if the RTC does not count within 3 s, logs it and leaves Bluetooth off.
The stack (2 KB below 0x20008000) is painted at start; `ts1c.py read 0x20007800 0x800` shows how deep
it went.

Build plumbing:

- `vendor/wch/ble/CH57xBLE.lib` is the library V2.10 from the WCH SDK `CH579EVT.ZIP` 2.8 as shipped (built by armcc); the
  SDK is not in the repository, `make` stops with where to get it. binutils
  2.46 rejects its members, so `make` rewrites each with `objcopy` and packs them into
  `build/blelib/libch57xble.a`; the code and relocations stay as they were.
- armcc names its sections `i.<function>` and `.constdata`; `fw/app/link.ld` puts them into `.blelib`
  from 0xFC00. After every link `make` fails if the image has an allocatable section other than
  `.image`, `.blelib`, `.image_hi`, `.data`, `.bss` or `.noinit`, since objcopy would leave it out of the hex
  without a word.
- Every IRQ vector in `fw/common/startup.S` has a name; an image that does not define a handler gets
  `Default_Handler` there through `PROVIDE` in `fw/common/image.ld` (the loader builds unchanged).

The flash row 0xFA00-0xFAFF of the bench iron does not program: written word by word, 2 to 4 of its
64 words take, at other places on every try, while the row 0xFB00-0xFBFF takes all 64 and erasing
works. So the application leaves the page 0xFA00-0xFBFF out on both boards (`fw/app/link.ld`): its
own code and data go below 0xFA00 (about 39 KB, the link fails when they outgrow it), the library
from 0xFC00. `.image_hi` after the library holds the code and read-only data of `cdc.o`, the `cmd_*.o` and
`ble_peripheral.o` (the USB serial port, the command tables and the Bluetooth peripheral), on the station also the read-only data of `fonts.o`, `logo.o` and `qr.o` and the code
of `home_station.o`, `pair_station.o` and `buzzer_station.o`, to leave room below (about 6.3 KB free there; the iron has about 5.9 KB).

## Versions and releases

A release is a tag `vX.Y.Z`. `VERSION` is `git describe --tags --always --dirty` over those tags (`unknown` outside a
git checkout); the application carries it as a string whose address is in vector slot 8 (0x6020), `tools/ts1c.py info`
prints it, the iron's `*IDN?` gives it whole and the telemetry word `TS1C_TEL_VERSION` gives the station the
iron's numbers. `make dist` builds both boards into `dist/`.

`.github/workflows/build.yml` runs on every push and pull request on GitHub (the repository is mirrored there from
Gitea): it downloads the WCH SDK and checks its sha256, runs `make pdtest` and `make dist`, and keeps `dist/` as an
artifact. On a `v*` tag it also creates the GitHub release with `STATION.HEX`, `IRON.HEX`, the app hex files,
`SHA256SUMS` and the text of
`.github/release-notes.md`. To release: `git tag vX.Y.Z && git push origin vX.Y.Z`.
