#!/usr/bin/env python3
"""Talk to the TS1C station or iron over USB: its resident loader and application.

  ts1c.py [--board {station,iron}] COMMAND   the board defaults to the station

  ts1c.py info                       what the board reports: loader or app, image id, last reset, version and MAC
  ts1c.py read ADDR LEN [-o FILE]    read memory (hex dump, or a file)
  ts1c.py reset [--loader]           reset; --loader stays in the loader
  ts1c.py screen OUT.png             station app: the display, as :DISP:DATA? gives it (a 1-bit BMP), into a PNG
  ts1c.py heat {off,rtip,otg,pulse}  iron app: heating off, tip resistance, SC8815 reverse 12 V, one 100 ms heater pulse (in otg only)
  ts1c.py heat reg TEMP              iron app: hold the tip at TEMP deg C (1..400) from the reverse 12 V; heat off stops it
  ts1c.py input KEY                  station app: feed the user interface a control, KEY enc+N or enc-N (N encoder steps), a or b (a short press),
                                     a-holdN or b-holdN (held down N ms);
                                     dock-out, dock-in or dock-auto forces the dock sensor out, in, or back to the real one;
                                     iron app: button-down holds the handle's button, button-up gives it back to its pin,
                                     tap or tapN is one or N short presses (TAP_S down, TAP_S up)
  ts1c.py scpi LINE                  run a line of text commands, print its reply and, on stderr, the errors it queued
  ts1c.py flash FILE.hex             flash the application, restart it, check it runs
  ts1c.py flash-loader FILE.hex      app: rewrite the loader with the hex's bytes in 0x4000-0x5FFF, the string at 0x4300
                                     last; the new loader runs from the next reset
  ts1c.py log [-f]                   print the application log; -f keeps following it
  ts1c.py fault [--clear]            print the recorded fault; --clear forgets it

The loader and the application both serve the text commands of docs/development.md on a USB serial port (CDC-ACM,
found by VID:PID, pyserial); *IDN? tells them apart. The board may run either; every command but heat, input, screen
and flash-loader works with both, and `flash` switches to the loader by itself and, when the application hangs, grabs the
loader in the window after the watchdog reset.
"""

import argparse
import codecs
import errno
import struct
import sys
import time
import zlib
from pathlib import Path

import serial
import serial.tools.list_ports

try:
    import termios
    # POSIX: pyserial's tcsetattr() raises termios.error, not SerialException, on a port that went away as it opened
    PORT_ERRORS = (serial.SerialException, termios.error)
except ImportError:                 # Windows: no termios
    PORT_ERRORS = (serial.SerialException,)

VID = 0x1209
PIDS = {"station": 0x0001, "iron": 0x0002}     # USB_PID in fw/common/ts1c.h
APP_PRODUCT = "ts1c app"                        # the application's USB product string; the loader's is "ts1c loader" (fw/common/cdc.c)
board = "station"                               # set by --board

HEAT_MODES = ("off", "rtip", "otg", "pulse", "reg")    # :HEAT:MODE, enum heat_mode in fw/app/heat.h
HEAT_REG_MAX = 400
INPUT_DOCK_KEYS = {"dock-out": "OUT", "dock-in": "IN", "dock-auto": "AUTO"}     # :SYST:DOCK
INPUT_BUTTON_KEYS = {"button-up": "UP", "button-down": "DOWN"}                 # :SYST:KEY BTN,...
TAP_S = 0.1     # a tap: down this long (the iron's :SYST:KEY BTN), and up this long before the next one (a series needs gaps under 200 ms)

RESETS = {"power": "power-on", "pin": "reset pin", "wake": "wake from shutdown"}    # :SYST:INFO?'s RESET in words

READ_MAX = 1024             # the longest :MEM:READ?, CMD_READ_MAX in fw/common/cmd_sys.h
READ_BATCH = 4              # :MEM:READ? lines written before their replies are read
SCPI_LINE_MAX = 256         # fw/common/scpi.h: a longer line is dropped whole
ERR_QUERY = ";:SYST:ERR?"   # every line ends with it, so that every line has a reply and its errors are known
SERIAL_TIMEOUT_S = 3.0      # a reply's longest wait
IDENTIFY_TIMEOUT_S = 1.0    # *IDN? of a board being waited for: no reply by then is one that reset or hangs
LOCK_WAIT_S = 5.0           # another ts1c.py holds the port (flock) at most this long, say log -f between its reads

FLASH_BLOCK = 192           # bytes of one :FLAS:WRIT: with its header and ;:SYST:ERR? the line stays within SCPI_LINE_MAX
FLASH_BATCH = 32            # :FLAS lines written before their replies are read; their replies, 14 bytes each, fit any tty buffer
COMMIT = 64                 # the first bytes of the image, its initial SP and reset vector, written last

LOADER_BASE = 0x4000
IDENT_ADDR = 0x4300         # the string that makes the Miniware bootloader start the loader (IMAGE_IDENT in fw/common/ts1c.h)
IMAGE_IDENTS = {"TS1C-STATION": b"TS1C Pedestal APP", "TS1C-IRON": b"TS1C Controler APP"}  # by the model of *IDN?
LOADER_ATTEMPTS = 3         # flash-loader starts again from the erase after a failure, this many times in all
APP_BASE = 0x6000
IMAGE_ID_ADDR = APP_BASE + 0x1C
WRITE_END = 0x3F000
PAGE = 0x200

WAIT_S = 10.0
# A loader installed from v0.4.0 or earlier serves only binary USB requests, no serial port.
OLD_LOADER_HINT = ("if the board has a loader from v0.4.0 or earlier, it now waits in it, which serves no serial port: "
                   "unplug it to get the application back (the iron switches off 7 s later), and install the release "
                   "through the Miniware updater once (README \"Install\")")

FAULT_REGISTERS = ("sp", "r0", "r1", "r2", "r3", "r12", "lr", "pc", "xpsr")     # of :SYST:FAUL?, as printed
EXCEPTION_NAMES = {2: "NMI", 3: "HardFault"}
LOG_POLL_S = 0.2
# After a watchdog reset the loader stays if the host opens its port or writes to it within 5 s of its start: a loader is
# read by log -f only after this long on the bus.
WDT_WINDOW_S = 5.5


# ---- Text commands on the board's serial port ----------------------------------------

class CommandError(Exception):
    """The board queued errors for a line (their :SYST:ERR? answers), or its reply is not what was asked for."""


class FlashError(Exception):
    """A :FLAS command failed (error: its SCPI error), or the flash read back otherwise than written (error None)."""

    def __init__(self, message, error=None):
        super().__init__(message)
        self.error = error


def line_end(data):
    """The index after the LF that ends the first line of data, its blocks taken whole; None until it is all there."""
    i = 0
    while i < len(data):
        c = data[i]
        i += 1
        if c == 0x0A:
            return i
        if c == 0x23 and i < len(data) and 0x31 <= data[i] <= 0x39:     # '#' and the count of the length's digits
            digits = data[i] - 0x30
            length = bytes(data[i + 1:i + 1 + digits])
            if len(length) < digits:
                return None
            if length.isdigit():
                i += 1 + digits + int(length)
    return None


def block(data):
    """The definite block #<n><len><bytes> of data."""
    return f"#{len(str(len(data)))}{len(data)}".encode() + data


def block_data(reply):
    """The bytes of the definite block #<n><len><bytes> that is all of a reply."""
    digits = reply[1] - 0x30 if reply[:1] == b"#" and len(reply) > 1 else 0
    if not 1 <= digits <= 9 or not reply[2:2 + digits].isdigit() or len(reply) != 2 + digits + int(reply[2:2 + digits]):
        raise CommandError([f"not a block: {reply[:24]!r}"])
    return reply[2 + digits:]


def fields(reply):
    """A reply of NAME=value fields, ',' between them: {NAME: value}."""
    return dict(part.split("=", 1) for part in reply.decode().split(",") if part)


def describe(info):
    """:SYST:INFO? in words: app or loader, the image id of the application in flash, the last reset and, after a
    watchdog reset of the application, the main loop step it stopped."""
    reset = RESETS.get(info["RESET"], info["RESET"])
    if "STEP" in info:
        reset += f", main loop in {info['STEP']}"
    if info["MODE"] == "LOADER":
        return f"loader, image id {info['IMAGE_ID']} in flash, last reset: {reset}"
    return f"app, image id {info['IMAGE_ID']}, last reset: {reset}"


class Board:
    """A session of the text commands on the board's serial port, the loader's or the application's. Opening the port
    raises DTR, which starts the session anew and, in the loader's window after a watchdog reset, keeps the loader."""

    def __init__(self, device, timeout=SERIAL_TIMEOUT_S):
        deadline = time.monotonic() + LOCK_WAIT_S
        while True:
            try:
                # exclusive (flock): two ts1c.py on the port take turns instead of reading each other's replies
                self.ser = serial.Serial(device, timeout=timeout, write_timeout=SERIAL_TIMEOUT_S, exclusive=True)
                break
            except serial.SerialException as error:
                if error.errno not in (errno.EAGAIN, errno.EWOULDBLOCK) or time.monotonic() > deadline:
                    raise
                time.sleep(0.02)
        self.timeout = timeout
        self.rx = bytearray()
        self.loader = False
        self.line_max = SCPI_LINE_MAX

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        self.ser.close()

    def identify(self):
        """*IDN?: the model (TS1C-STATION, TS1C-IRON-LOADER...), the MAC and the version; whether it is the loader."""
        idn = self.query("*IDN?")
        parts = idn.decode(errors="replace").split(",", 3) if idn is not None else []
        if len(parts) != 4:
            raise CommandError([f"not an *IDN? reply: {idn!r}"])
        _, self.model, self.mac, self.version = parts
        self.loader = self.model.endswith("-LOADER")
        return self

    def reply(self):
        """The next reply line, without its LF."""
        deadline = time.monotonic() + self.timeout
        while True:
            end = line_end(self.rx)
            if end is not None:
                line = bytes(self.rx[:end - 1])
                del self.rx[:end]
                return line
            if time.monotonic() > deadline:
                raise serial.SerialException(f"no reply in {self.timeout:.0f} s")
            self.rx += self.ser.read(self.ser.in_waiting or 1)

    def send(self, lines):
        """Writes the lines (str or bytes, a block's bytes may be anything) at once, each followed by ;:SYST:ERR?."""
        data = []
        for line in lines:
            line = (line if isinstance(line, bytes) else line.encode()) + ERR_QUERY.encode()
            if line_end(line + b"\n") != len(line) + 1 or len(line) > self.line_max:
                raise CommandError([f"not one line of at most {self.line_max - len(ERR_QUERY)} bytes: {line[:40]!r}"])
            data.append(line + b"\n")
        self.ser.write(b"".join(data))

    def results(self, count):
        """The replies of count lines send() wrote: (the reply of the line's own queries or None, its first error or
        None) for each."""
        results = []
        for _ in range(count):
            # the error comes last and holds no ';': whatever is before the last ';' is the line's own reply
            head, sep, error = self.reply().rpartition(b";")
            results.append((head if sep else None, None if error.startswith(b"0,") else error.decode(errors="replace")))
        return results

    def run(self, lines):
        """Runs the lines, written at once: the reply of each one's queries (None for none) and the errors they queued."""
        self.send(lines)
        results = self.results(len(lines))
        errors = [error for _, error in results if error is not None]
        while errors:                   # the queue may hold more than each line's first error
            self.ser.write(b":SYST:ERR?\n")
            error = self.reply()
            if error.startswith(b"0,"):
                break
            errors.append(error.decode(errors="replace"))
        return [reply for reply, _ in results], errors

    def query(self, line):
        """Runs one line: the reply of its queries, None if it has none; CommandError if it queued errors."""
        replies, errors = self.run([line])
        if errors:
            raise CommandError(errors)
        return replies[0]

    def read(self, start, size, progress=None):
        """size bytes from the address start, :MEM:READ? of READ_MAX bytes, READ_BATCH lines at a time."""
        data = bytearray()
        offsets = range(0, size, READ_MAX)
        for i in range(0, len(offsets), READ_BATCH):
            lines = [f":MEM:READ? 0x{start + o:X},{min(READ_MAX, size - o)}" for o in offsets[i:i + READ_BATCH]]
            replies, errors = self.run(lines)
            if errors:
                raise CommandError(errors)
            for reply in replies:
                data += block_data(reply)
                if progress:
                    progress(len(data), size)
        return bytes(data)


# ---- Finding the board and waiting for it ------------------------------------------

def find_port():
    """The board's serial port (pyserial's ListPortInfo: device, product), None while there is none."""
    for port in serial.tools.list_ports.comports():
        if port.vid == VID and port.pid == PIDS[board]:
            return port
    return None


def not_found_message():
    return f"{board} {VID:04x}:{PIDS[board]:04x} not found"


def connect():
    """A session with the board, whichever image it runs, identified."""
    port = find_port()
    if port is None:
        sys.exit(not_found_message())
    session = Board(port.device)
    try:
        return session.identify()
    except BaseException:
        session.close()
        raise


def require_app():
    session = connect()
    if session.loader:
        session.close()
        sys.exit(f"the {board} runs the loader: this command needs the application")
    return session


def answering(timeout=IDENTIFY_TIMEOUT_S):
    """A session with the board, identified, if it is on USB and answers within timeout; None while it enumerates,
    resets or hangs. Opening the port is what makes the bench host (behind a VM's USB passthrough), which misses the
    short bus drop of a reset, notice that the board it holds is gone; and it keeps a loader in its window after a
    watchdog reset."""
    port = find_port()
    if port is None:
        return None
    session = None
    try:
        session = Board(port.device, timeout)
        session.identify()
        session.timeout = SERIAL_TIMEOUT_S
        return session
    except (*PORT_ERRORS, OSError, CommandError):
        if session is not None:
            session.close()
        return None


def wait_for(kind, timeout):
    """Once the board runs kind ("app" or "loader"): its :SYST:INFO? fields; None on timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        session = answering()
        if session is not None:
            with session:
                try:
                    if session.loader == (kind == "loader"):
                        return fields(session.query(":SYST:INFO?"))
                except (*PORT_ERRORS, OSError, CommandError):
                    pass                # reset meanwhile: try again
        time.sleep(0.1)
    return None


def acquire_loader():
    """A session with the loader, whatever the board runs now or has run before the next watchdog reset."""
    deadline = time.monotonic() + WAIT_S
    reset_sent = False
    waiting_said = False
    while time.monotonic() < deadline:
        session = answering()
        if session is not None and session.loader:
            return session
        if session is not None:
            with session:
                if not reset_sent:
                    # once: a hung application does not answer, and its watchdog reset opens the loader's window
                    print("app is running: resetting into the loader")
                    reset_sent = True
                    deadline = time.monotonic() + WAIT_S
                    try:
                        session.query(":SYST:RES LOAD")
                    except (*PORT_ERRORS, OSError, CommandError):
                        pass
        elif find_port() is None and not waiting_said:
            print("no device: waiting for it to appear")
            waiting_said = True
        time.sleep(0.1)
    sys.exit(f"the loader did not appear within {WAIT_S:.0f} s: {OLD_LOADER_HINT}")


# ---- Intel HEX --------------------------------------------------------------------

def parse_hex(path):
    """Return {address: byte} from an Intel HEX file (data, end, linear address and start records)."""
    memory = {}
    base = 0
    with open(path) as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                raw = bytes.fromhex(line[1:]) if line[0] == ":" else b""
            except ValueError:
                raw = b""
            if len(raw) < 5 or sum(raw) & 0xFF:
                sys.exit(f"{path}:{number}: bad record")
            length, address, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
            data = raw[4:4 + length]
            if rtype == 0x00:
                for i, byte in enumerate(data):
                    memory[base + address + i] = byte
            elif rtype == 0x04:
                base = int.from_bytes(data, "big") << 16
            elif rtype == 0x01:
                break
            elif rtype not in (0x03, 0x05):
                sys.exit(f"{path}:{number}: unsupported record type {rtype:02X}")
    return memory


def image_pages(memory):
    """Split the image into {page address: 512 bytes}, unused bytes 0xFF."""
    pages = {}
    for address, byte in memory.items():
        page = address & ~(PAGE - 1)
        pages.setdefault(page, bytearray(b"\xFF" * PAGE))[address - page] = byte
    return {page: bytes(data) for page, data in pages.items()}


# ---- Flashing through the loader ------------------------------------------------------

def write_lines(address, data, size=FLASH_BLOCK):
    """The :FLAS:WRIT lines of data at address, size bytes each, the ones that stay 0xFF left out: (line, address)."""
    lines = []
    for offset in range(0, len(data), size):
        chunk = data[offset:offset + size]
        if chunk != b"\xFF" * len(chunk):
            lines.append((f":FLAS:WRIT 0x{address + offset:X},".encode() + block(chunk), address + offset))
    return lines


def run_flash(session, lines, what):
    """Runs (line, address) pairs of :FLAS commands, FLASH_BATCH lines at a time; FlashError for the first error, once
    the replies of its batch are read."""
    for i in range(0, len(lines), FLASH_BATCH):
        batch = lines[i:i + FLASH_BATCH]
        session.send([line for line, _ in batch])
        for (_, address), (_, error) in zip(batch, session.results(len(batch))):
            if error is not None:
                raise FlashError(f"{what} failed at 0x{address:05X}: {error}", error)


def runs(pages):
    """The page addresses as runs of consecutive pages: (first address, bytes) each."""
    spans = []
    for page in sorted(pages):
        if spans and spans[-1][0] + spans[-1][1] == page:
            spans[-1][1] += PAGE
        else:
            spans.append([page, PAGE])
    return spans


def verify(session, pages):
    for start, size in runs(pages):
        data = session.read(start, size)
        for page in range(start, start + size, PAGE):
            if data[page - start:page - start + PAGE] != pages[page]:
                raise FlashError(f"verify failed at page 0x{page:05X}")


def flash_image(session, pages, start, end, name, size=FLASH_BLOCK):
    """Programs {page address: 512 bytes} with :FLAS commands; FlashError on a failure. The words [start, end), name,
    are what makes the image start: the application's initial SP and reset vector, which the loader checks, or the
    loader's identification string, which the Miniware bootloader checks. Their page is erased first, which invalidates
    the old image, and they are written last, after everything else is written and read back."""
    first = start & ~(PAGE - 1)
    run_flash(session, [(f":FLAS:ERAS 0x{first:X}", first)], "erase")     # alone: the others only once it is gone
    run_flash(session, [(f":FLAS:ERAS 0x{page:X}", page) for page in sorted(pages) if page != first], "erase")
    print(f"erased {len(pages)} pages")
    # every word but those of [start, end): they stay erased until the commit
    blank = dict(pages)
    blank[first] = pages[first][:start - first] + b"\xFF" * (end - start) + pages[first][end - first:]
    spans = [(page, data) for page, data in pages.items() if page != first]
    spans += [(first, pages[first][:start - first]), (end, pages[first][end - first:])]
    run_flash(session, [line for address, data in sorted(spans) for line in write_lines(address, data, size)], "write")
    print(f"written {len(pages)} pages")
    verify(session, blank)
    print(f"verified {len(pages)} pages")
    print(f"commit: {name}")
    run_flash(session, write_lines(start, pages[first][start - first:end - first], size), "commit")
    verify(session, {first: pages[first]})


# ---- Commands ---------------------------------------------------------------------

def cmd_flash(args):
    memory = parse_hex(args.file)
    if not memory:
        sys.exit("no data in the hex file")
    low, high = min(memory), max(memory) + 1
    if low < APP_BASE or high > WRITE_END:
        sys.exit(f"image 0x{low:X}-0x{high:X} is outside the writable range 0x{APP_BASE:X}-0x{WRITE_END:X}")
    if not all(IMAGE_ID_ADDR + i in memory for i in range(4)):
        sys.exit(f"the image has no id word at 0x{IMAGE_ID_ADDR:X}")
    image_id = struct.unpack("<I", bytes(memory[IMAGE_ID_ADDR + i] for i in range(4)))[0]
    pages = image_pages(memory)
    print(f"image: 0x{low:X}-0x{high:X}, {len(pages)} pages, id {image_id}")

    with acquire_loader() as loader:
        print(f"loader: {describe(fields(loader.query(':SYST:INFO?')))}, version {loader.version}")
        flash_image(loader, pages, APP_BASE, APP_BASE + COMMIT, "initial SP and reset vector")
        loader.query(":SYST:RES")       # the reset follows the reply
    print("reset, waiting for the app")
    info = wait_for("app", WAIT_S)
    if info is None:
        sys.exit("the app did not appear: the board is still in the loader or hung")
    if int(info["IMAGE_ID"]) != image_id:
        sys.exit(f"the app reports image id {info['IMAGE_ID']}, expected {image_id}")
    print(f"ok: {describe(info)}")


def cmd_flash_loader(args):
    memory = {address: byte for address, byte in parse_hex(args.file).items() if LOADER_BASE <= address < APP_BASE}
    if not memory:
        sys.exit(f"no loader in the hex file: no data in 0x{LOADER_BASE:X}-0x{APP_BASE - 1:X}")
    window = bytearray(b"\xFF" * (APP_BASE - LOADER_BASE))
    for address, byte in memory.items():
        window[address - LOADER_BASE] = byte
    pages = {page: bytes(window[page - LOADER_BASE:page - LOADER_BASE + PAGE])
             for page in range(LOADER_BASE, APP_BASE, PAGE)}          # every page of the window, the empty ones too

    with require_app() as app:
        ident = IMAGE_IDENTS.get(app.model, b"") + b"\0"
        at = IDENT_ADDR - LOADER_BASE
        if len(ident) == 1 or window[at:at + len(ident)] != ident:
            sys.exit(f"the hex has no identification string of the {app.model} at 0x{IDENT_ADDR:X}: not its loader")
        end = IDENT_ADDR + (len(ident) + 3) // 4 * 4        # the words up to the one with its NUL
        print(f"{app.model} app {app.version}: writing the loader 0x{LOADER_BASE:X}-0x{APP_BASE - 1:X}")
        not_written = (f"the loader is not written: until it is, do not reset the {board}, which with the string at "
                       f"0x{IDENT_ADDR:X} missing stays in the Miniware updater's disk (README \"Install\")")
        for attempt in range(1, LOADER_ATTEMPTS + 1):
            try:
                flash_image(app, pages, IDENT_ADDR, end, "identification string")
                break
            except FlashError as error:
                if error.error is not None and error.error.startswith("-113,"):
                    # an application before v0.7.0: it has no :FLAS, the first erase did nothing
                    sys.exit(f"the {app.model} app {app.version} has no :FLAS commands, nothing is erased: "
                             "flash an application of v0.7.0 or later first (ts1c.py flash)")
                print(f"attempt {attempt} of {LOADER_ATTEMPTS}: {error}")
            except (*PORT_ERRORS, OSError, CommandError) as error:
                # the port or a reply failed in the middle, the erase may have run: no attempt over this link
                reason = "; ".join(error.args[0]) if isinstance(error, CommandError) else f"serial port error: {error}"
                sys.exit(f"{reason}\n{not_written}; run flash-loader again")
        else:
            sys.exit(not_written)
    print("ok: the new loader runs from the next reset")


def cmd_info(_args):
    with connect() as session:
        info = fields(session.query(":SYST:INFO?"))
    print(describe(info))
    print(f"version {session.version}, {session.model} MAC {session.mac}")


def cmd_read(args):
    with connect() as session:
        data = session.read(args.addr, args.len)
    if args.output:
        Path(args.output).write_bytes(data)
        print(f"{len(data)} bytes from 0x{args.addr:X} written to {args.output}")
        return
    for offset in range(0, len(data), 16):
        row = data[offset:offset + 16]
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        print(f"{args.addr + offset:08X}  {row.hex(' '):<47}  {text}")


def bmp_png(bmp):
    """A 1-bit BMP (:DISP:DATA?: the bottom row first, colour 1 lit) as a 1-bit grayscale PNG, lit pixels white."""
    if bmp[:2] != b"BM" or len(bmp) < 62 or struct.unpack_from("<H", bmp, 28)[0] != 1:
        raise CommandError([f"not a 1-bit BMP: {bmp[:24]!r}"])
    offset, = struct.unpack_from("<I", bmp, 10)
    width, height = struct.unpack_from("<ii", bmp, 18)
    stride = (width + 31) // 32 * 4
    rows = [bmp[offset + r * stride:offset + r * stride + (width + 7) // 8] for r in range(abs(height))]
    if height > 0:
        rows.reverse()                              # bottom up in the BMP, top down in the PNG

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", width, abs(height), 1, 0, 0, 0, 0)     # 1 bit, grayscale, no interlace
    data = b"".join(b"\0" + row for row in rows)    # filter type none before each row
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(data))
            + chunk(b"IEND", b""))


def cmd_screen(args):
    with require_app() as app:
        Path(args.output).write_bytes(bmp_png(block_data(app.query(":DISP:DATA?"))))
    print(f"display written to {args.output}")


def cmd_heat(args):
    if args.mode == "reg":
        if args.temp is None or not 1 <= args.temp <= HEAT_REG_MAX:
            sys.exit(f"heat reg needs TEMP, 1..{HEAT_REG_MAX} deg C")
    elif args.temp is not None:
        sys.exit(f"heat {args.mode} takes no TEMP")
    with require_app() as app:
        app.query(f":HEAT:MODE {args.mode.upper()}" + (f",{args.temp}" if args.mode == "reg" else ""))
    print(f"heat: {args.mode}" + (f" {args.temp} C" if args.mode == "reg" else ""))


def cmd_input(args):
    key = args.key
    taps = None
    if key.startswith("enc"):
        try:
            steps = int(key[3:])
        except ValueError:
            steps = None
        if steps is None or key[3:4] not in ("+", "-") or not -32768 <= steps <= 32767:
            sys.exit("input enc needs a signed step count: enc+N or enc-N")
        line = f":SYST:ENC {steps}"
    elif key.startswith("tap"):
        taps = 1 if key == "tap" else int(key[3:]) if key[3:].isdigit() else 0
        if taps < 1:
            sys.exit("input tap needs a count of 1 or more: tap or tapN")
        line = ":SYST:KEY BTN"          # a press of TAP_S, timed by the iron
    elif key[:6] in ("a-hold", "b-hold"):
        hold_ms = int(key[6:]) if key[6:].isdigit() else 0
        if not 1 <= hold_ms <= 65535:
            sys.exit("input a-hold and b-hold need a time of 1..65535 ms: a-holdN or b-holdN")
        line = f":SYST:KEY {key[0].upper()},{hold_ms}"
    elif key in ("a", "b"):
        line = f":SYST:KEY {key.upper()}"
    elif key in INPUT_DOCK_KEYS:
        line = f":SYST:DOCK {INPUT_DOCK_KEYS[key]}"
    elif key in INPUT_BUTTON_KEYS:
        line = f":SYST:KEY BTN,{INPUT_BUTTON_KEYS[key]}"
    else:
        sys.exit("input KEY is enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in, dock-auto (station), "
                 "button-down, button-up, tap or tapN (iron)")
    with require_app() as app:
        if taps is None:
            app.query(line)
        else:
            # one process: separate runs are a second apart, and a series of presses needs gaps under 200 ms
            at = time.monotonic()
            for _ in range(taps):
                time.sleep(max(at - time.monotonic(), 0))
                at += 2 * TAP_S
                app.query(line)
    print(f"input: {key}")


def cmd_scpi(args):
    with connect() as session:
        replies, errors = session.run([args.line])
    if replies[0] is not None:
        sys.stdout.buffer.write(replies[0] + b"\n")
        sys.stdout.flush()
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        sys.exit(1)


def cmd_reset(args):
    with connect() as session:
        session.query(":SYST:RES LOAD" if args.loader else ":SYST:RES")
    kind = "loader" if args.loader else "app"
    info = wait_for(kind, WAIT_S)
    if info is None:
        sys.exit(f"the {kind} did not appear within {WAIT_S:.0f} s" + (f": {OLD_LOADER_HINT}" if args.loader else ""))
    print(describe(info))


def cmd_log(args):
    decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")

    def show(data):
        sys.stdout.write(decoder.decode(data))
        sys.stdout.flush()

    if not args.follow:
        with connect() as session:
            text = block_data(session.query(":LOG:ALL?"))
        if not text:
            sys.exit("no log in the board RAM: the application has not started since power-on")
        show(text)
        return
    # The board may be hung or resetting right now: every read, the first one too, is in the retry loop. The port is
    # opened for each read, so that other ts1c.py runs get it in between. Every read is :LOG?, the first one too: what
    # came since the last :LOG? (the whole ring if that was long ago); `log`'s :LOG:ALL? does not move the position, so
    # it takes no lines from here. Opening the port of a loader in its window after a watchdog reset would keep it
    # there: a port that is not the application's by its product string is read only once it has been on the bus for
    # WDT_WINDOW_S.
    seen, since = None, 0.0
    try:
        while True:
            try:
                port = find_port()
                key = None if port is None else (port.device, port.product)
                if key != seen:         # appeared, or enumerated anew as the other image
                    seen, since = key, time.monotonic()
                if port is not None and (port.product == APP_PRODUCT or time.monotonic() - since >= WDT_WINDOW_S):
                    with Board(port.device) as session:
                        show(block_data(session.query(":LOG?")))
            # Hung or resetting: start over when it is on the bus again.
            except (*PORT_ERRORS, OSError, CommandError):
                seen = None
            time.sleep(LOG_POLL_S)
    except KeyboardInterrupt:
        pass


def cmd_fault(args):
    with connect() as session:
        fault, info = session.query(":SYST:FAUL?;:SYST:INFO?").split(b";")
        record = {name.lower(): int(value, 16) for name, value in fields(fault).items()} if fault else None
        flashed = int(fields(info)["IMAGE_ID"])
        if record is None:
            print("no fault recorded")
            return
        name = EXCEPTION_NAMES.get(record["ipsr"], f"exception {record['ipsr']}")
        age = "the image in flash now" if record["image_id"] == flashed else f"not the image in flash now ({flashed})"
        print(f"fault: {name} in image {record['image_id']}, {age}")
        for register in FAULT_REGISTERS:
            print(f"  {register:<4} 0x{record[register]:08X}")
        if args.clear:
            session.query(":SYST:FAUL:CLE")
            print("cleared")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--board", choices=sorted(PIDS), default="station", help="which board to talk to (default station)")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("info").set_defaults(func=cmd_info)
    read = sub.add_parser("read")
    read.add_argument("addr", type=lambda s: int(s, 0))
    read.add_argument("len", type=lambda s: int(s, 0))
    read.add_argument("-o", "--output")
    read.set_defaults(func=cmd_read)
    screen = sub.add_parser("screen")
    screen.add_argument("output")
    screen.set_defaults(func=cmd_screen)
    reset = sub.add_parser("reset")
    reset.add_argument("--loader", action="store_true", help="stay in the loader")
    reset.set_defaults(func=cmd_reset)
    heat = sub.add_parser("heat")
    heat.add_argument("mode", choices=HEAT_MODES)
    heat.add_argument("temp", nargs="?", type=int, help="setpoint in deg C, for reg only")
    heat.set_defaults(func=cmd_heat)
    inp = sub.add_parser("input")
    inp.add_argument("key", help="station: enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in or dock-auto; "
                                 "iron: button-down, button-up, tap or tapN")
    inp.set_defaults(func=cmd_input)
    scpi = sub.add_parser("scpi")
    scpi.add_argument("line", help="a line of commands, without its LF, e.g. '*IDN?;:SYST:INFO?'")
    scpi.set_defaults(func=cmd_scpi)
    flash = sub.add_parser("flash")
    flash.add_argument("file")
    flash.set_defaults(func=cmd_flash)
    flash_loader = sub.add_parser("flash-loader")
    flash_loader.add_argument("file")
    flash_loader.set_defaults(func=cmd_flash_loader)
    log = sub.add_parser("log")
    log.add_argument("-f", "--follow", action="store_true", help="keep polling for new text")
    log.set_defaults(func=cmd_log)
    fault = sub.add_parser("fault")
    fault.add_argument("--clear", action="store_true", help="forget the record")
    fault.set_defaults(func=cmd_fault)
    args = parser.parse_args()
    global board
    board = args.board
    try:
        args.func(args)
    except PORT_ERRORS as error:
        sys.exit(f"serial port error: {error}")
    except CommandError as error:
        sys.exit("the board answered: " + "; ".join(error.args[0]))
    except FlashError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
