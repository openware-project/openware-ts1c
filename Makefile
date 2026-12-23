# TS1C firmware (station or iron): the resident loader, the application, and flashing over USB.

# Settings of this checkout, not committed (STATION_HOST, CROSS, ...).
-include local.mk

CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
AR      := $(CROSS)ar
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
SIZE    := $(CROSS)size

# The board (BOARD=station or BOARD=iron) sits on USB of this computer, where tools/ts1c.py runs; with STATION_HOST=user@host
# it sits on that host instead, and the tools are copied there and run over ssh.
STATION_HOST ?=
SSH          := /usr/bin/ssh -o BatchMode=yes
REMOTE_DIR   := ts1c_fw

# $(call on_board,FILES,SCRIPT AND ARGUMENTS[,SSH OPTIONS[,REMOTE INTERPRETER]]): runs a script of tools/ on the board's host.
on_board = $(if $(STATION_HOST),rsync -aR -e '$(SSH)' $(1) $(STATION_HOST):$(REMOTE_DIR)/ && \
    $(SSH) $(3) $(STATION_HOST) "cd $(REMOTE_DIR) && $(or $(4),.venv/bin/python) $(2)",python3 $(2))

BOARD ?= station
ifeq ($(filter $(BOARD),station iron),)
$(error BOARD must be station or iron, not '$(BOARD)')
endif

# BTLOG=1: the debug build, whose Bluetooth only broadcasts the log (ble_log.c) in place of the board's role. It has its
# own output directory: make 3.81 compares whole seconds, so a relink in the same directory could be skipped.
BTLOG ?=
BLE_ROLE_OBJ := $(if $(filter 1,$(BTLOG)),ble_log.o,ble_peripheral.o ble_station.o)

# PDTEST=1: the PD test build (pd.c): the station's wanted voltage alternates every 5 s while the iron is out of the dock,
# the iron's steps 9, 12 and 5 V with no charge while a source is on USB-C; its own output directory too, for the same reason.
PDTEST ?=

BUILD := build/$(BOARD)$(if $(filter 1,$(BTLOG)),-btlog)$(if $(filter 1,$(PDTEST)),-pdtest)
BTLOG_DEF := $(if $(filter 1,$(BTLOG)),-DBTLOG)
PDTEST_DEF := $(if $(filter 1,$(PDTEST)),-DPDTEST)

# Identifies one build of the application: the loader reports it back after a flash.
IMAGE_ID := $(shell date +%s)

# The version of the application: git describe of the nearest tag vX.Y.Z (v0.1.0, v0.1.0-3-gabc1234-dirty, a bare hash
# before the first tag; unknown outside a git checkout). The image carries it as a string, whose address is in vector slot 8 (startup.S, version.c).
VERSION ?= $(or $(shell git describe --tags --always --dirty --match 'v[0-9]*' 2>/dev/null),unknown)

# The WCH SDK files the firmware and the screens harness are built with; they are not in the repository.
WCH_FILES := vendor/wch/CH579SFR.h vendor/wch/ble/CH57xBLE.lib vendor/wch/ble/CH57xBLE_LIB.H

define WCH_MISSING
the WCH CH579 SDK is not part of the repository; download CH579EVT.ZIP (version 2.8) from https://www.wch.cn/downloads/CH579EVT_ZIP.html (direct: https://file.wch.cn/download/file?id=280) and unpack it with
mkdir -p vendor/wch/ble
unzip -j CH579EVT.ZIP EVT/EXAM/BLE/LIB/CH57xBLE.lib EVT/EXAM/BLE/LIB/CH57xBLE_LIB.H -d vendor/wch/ble
unzip -j CH579EVT.ZIP EVT/EXAM/SRC/StdPeriphDriver/inc/CH579SFR.h -d vendor/wch
missing: $(filter-out $(wildcard $(WCH_FILES)),$(WCH_FILES))
endef

ifneq ($(filter app loader flash dist screens emulator,$(MAKECMDGOALS)),)
ifneq ($(words $(wildcard $(WCH_FILES))),$(words $(WCH_FILES)))
$(error $(WCH_MISSING))
endif
endif

# __PACKED: the WCH header defaults it to the Keil keyword __packed; nothing here uses the packed structs.
CFLAGS  := -mcpu=cortex-m0 -mthumb -Os -Wall -Wextra -ffreestanding -MMD -MP \
           -fno-unwind-tables -fno-asynchronous-unwind-tables \
           -ffunction-sections -fdata-sections \
           -Ivendor/wch -D__PACKED= -DBOARD_$(if $(filter iron,$(BOARD)),IRON,STATION) $(BTLOG_DEF) $(PDTEST_DEF)

LOADER_OBJ := $(addprefix $(BUILD)/loader/,main.o flash.o board.o cdc.o scpi.o cmd_sys.o startup.o)
# cmd_iron.c, sense.c, charge.c, led_iron.c, ble_station.c, cmd_station.c, oled.c, fonts.c, logo.c, qr.c, home_station.c,
# ui_station.c, settings_station.c, dock_station.c, pair_station.c and buzzer_station.c compile to nothing on the other board
# (BOARD_IRON, BOARD_STATION); ble_peripheral.c, i2c.c, pd.c, pd_msg.c, cdc.c, cmd_sys.c and scpi.c are both's.
APP_OBJ    := $(addprefix $(BUILD)/app/,main.o fault.o log.o board.o cdc.o flash.o mem.o scpi.o cmd_sys.o settings_station.o \
                ble.o $(BLE_ROLE_OBJ) cmd_iron.o cmd_station.o adc.o sense.o i2c.o charge.o heat.o led_iron.o oled.o fonts.o logo.o qr.o \
                home_station.o ui_station.o dock_station.o pair_station.o buzzer_station.o pd.o pd_msg.o version.o startup.o)

APP_HEX    := $(BUILD)/app/ts1c_app.hex
INSTALL_HEX := $(BUILD)/ts1c_install.hex

# The WCH BLE library V2.10 (armcc), the same for both boards; see the rule below.
BLE_LIB_SRC := vendor/wch/ble/CH57xBLE.lib
BLE_LIB     := build/blelib/libch57xble.a

# Every allocatable section of an image must be one that objcopy copies into the hex (.image, .blelib,
# .image_hi, .data) or one that takes no flash (.bss, .noinit): a section the link scripts do not name, like
# armcc's i.* before they were listed, links without complaint and is missing from the hex.
check_sections = $(OBJDUMP) -h $(1) | awk '/^ *[0-9]+ / { name = $$2; getline; \
    if (/ALLOC/ && name !~ /^\.(image|blelib|image_hi|data|bss|noinit)$$/) { print "$(1): stray allocatable section " name; bad = 1 } } \
    END { exit bad }' || { rm -f $(1); exit 1; }

.DEFAULT_GOAL := help

.PHONY: help loader app dist fonts screens emulator pdtest web flash flash-loader info heat input scpi log log-follow log-bt btlog fault dump screen station-env clean FORCE

help:
	@echo "BOARD=station (default) or BOARD=iron selects the board for every target below, e.g. make loader BOARD=iron"
	@echo "BTLOG=1 with make app or make flash builds the debug application into build/<board>-btlog/: its Bluetooth only broadcasts the log, no link (make btlog)"
	@echo "PDTEST=1 with make app or make flash builds the PD test application into build/<board>[-btlog]-pdtest/: the station's wanted voltage alternates every 5 s between the rule's and 5 V with the iron out of the dock, the iron's steps 9, 12 and 5 V with no charge while a source is on USB-C"
	@echo "make loader   build $(INSTALL_HEX): loader and app for the one-time install through the Miniware USB disk"
	@echo "make app      build $(APP_HEX)"
	@echo "make fonts    regenerate fw/app/fonts.c and fonts.h from vendor/fonts/, fw/app/dial_ring.h, fw/app/logo.c and fw/app/qr.c"
	@echo "make screens  draw the station's home screens in every test state, the menu and the start screen with the firmware's code on this computer (host cc, Pillow) into build/screens/"
	@echo "make emulator build web/emulator/index.html with emscripten (emcc) on this computer: the station's interface, the firmware's own code in WebAssembly, on a three-dimensional model of the station and the iron, one file for a browser; needs npm"
	@echo "make pdtest   build and run the host test of fw/app/pd_msg.c (the PD messages, the choice of a PDO by either rule, CRC-32) on this computer"
	@echo "make web      serve the Web Bluetooth app (web/) at http://localhost:8000 on this computer (Ctrl-C to stop)"
	@echo "make dist     build both boards and write dist/STATION.HEX, IRON.HEX (for the Miniware updater), openware-ts1c-<version>-<board>-app.hex and SHA256SUMS"
	@echo "STATION_HOST=user@host runs the USB targets below (flash, flash-loader, info, heat, input, scpi, log, log-follow, log-bt, btlog, fault, dump, screen) on that host over ssh; empty (default): on this computer. Put it in local.mk"
	@echo "make flash    build the app and flash it over USB"
	@echo "make flash-loader  build $(INSTALL_HEX) and have the running app rewrite the loader with its loader over USB; it runs from the next reset"
	@echo "make info     print what the board reports over USB (loader or app, image id, reset reason)"
	@echo "make heat     iron only: MODE=off (default), rtip, otg, pulse or reg switches the heating (tip resistance, SC8815 reverse 12 V, one 100 ms heater pulse in otg, hold TEMP=1..400 deg C in reg)"
	@echo "make input    station: KEY=enc+N or enc-N (N encoder steps), a or b (a short press), a-holdN or b-holdN (held N ms) feeds the user interface; dock-out, dock-in, dock-auto forces the dock sensor"
	@echo "              iron: KEY=button-down holds the handle's button, button-up lets it go, tap or tapN gives one or N short presses"
	@echo "make scpi     LINE='*IDN?' sends a line of text commands to the board, the application or the loader, over its USB serial port and prints the reply and the errors"
	@echo "make log      print the application log kept in the board RAM"
	@echo "make log-follow  follow the application log over USB (Ctrl-C to stop)"
	@echo "make log-bt   follow the application log over Bluetooth, connected to the board's log service with bleak, reconnecting after a drop (Ctrl-C to stop)"
	@echo "make btlog    follow the log a BTLOG=1 build broadcasts, with the Bluetooth adapter of this computer or STATION_HOST (Ctrl-C to stop)"
	@echo "make fault    print the recorded fault of the application, if any"
	@echo "make screen   station only: read the display over USB (:DISP:DATA?) into $(BUILD)/screen.png"
	@echo "make dump     read the station flash over USB (BOARD=station only) into vendor/miniware/dump/"
	@echo "make clean    remove build output and dist/"

loader: $(INSTALL_HEX)
	@$(SIZE) $(BUILD)/loader/ts1c_loader.elf $(BUILD)/app/ts1c_app.elf

app: $(APP_HEX)
	@$(SIZE) $(BUILD)/app/ts1c_app.elf

# The station screens' fonts, the tables of home screen Dial, the start screen's logo and the QR code of the phone app's
# address: generated C, committed (the fonts are read from BDF, the logo needs Pillow, the QR code segno).
fonts:
	python3 tools/mkfont.py
	python3 tools/mkdial.py
	python3 tools/mklogo.py
	python3 tools/mkqr.py

# The station's drawing built for this computer (tools/screens/harness.c includes ui_station.c and settings_station.c);
# -Wno-asm-operand-widths: board.h's Cortex-M inline assembly, in functions the host never calls.
SCREENS_HARNESS := build/screens/harness

$(SCREENS_HARNESS): tools/screens/harness.c tools/screens/charger.h fw/app/ui_station.c fw/app/settings_station.c fw/app/home_station.c \
                    fw/app/oled.c fw/app/fonts.c fw/app/logo.c fw/app/qr.c fw/app/version.c $(wildcard fw/app/*.h fw/common/*.h)
	mkdir -p $(@D)
	cc -O1 -Wall -Wextra -Wno-asm-operand-widths -DBOARD_STATION -D__PACKED= -Ifw/app -Ivendor/wch -Ivendor/wch/ble \
	    tools/screens/harness.c fw/app/home_station.c fw/app/oled.c fw/app/fonts.c fw/app/logo.c fw/app/qr.c fw/app/version.c -o $@

screens: $(SCREENS_HARNESS)
	python3 tools/screens.py $< build/screens

# The station's interface in a browser: the firmware's ui_station.c, settings_station.c, home_station.c, oled.c, fonts.c,
# logo.c, qr.c and version.c built for WebAssembly over a model of the board and the iron (tools/emulator/proto.c),
# into the one file web/emulator/index.html with the page of tools/emulator/shell.html and the three-dimensional station
# of tools/emulator/scene.js, which esbuild bundles with three.js and the shapes; GitHub Pages serves it with web/.
# The WCH register header is rewritten for it: every address 0x4000xxxx becomes offset xxxx of a buffer
# (tools/emulator/overrides.h). EMCC is the emscripten compiler of this computer, not CROSS.
EMCC       ?= emcc
EMU_SFR_H  := build/emulator/CH579SFR.h
EMU_VERSION := build/emulator/version
EMU_SCENE  := build/emulator/scene.js
EMU_MODULES := tools/emulator/node_modules/.package-lock.json
EMU_SRC    := tools/emulator/proto.c fw/app/ui_station.c fw/app/settings_station.c fw/app/home_station.c fw/app/oled.c \
              fw/app/fonts.c fw/app/logo.c fw/app/qr.c fw/app/version.c

emulator: web/emulator/index.html

$(EMU_SFR_H): vendor/wch/CH579SFR.h
	mkdir -p $(@D)
	sed -E 's/\(PUINT(8|16|32)V\)(0x4000([0-9A-Fa-f]{4})|\(0x4000([0-9A-Fa-f]{4})\))/(PUINT\1V)(proto_sfr + 0x\3\4)/' $< > $@

# The version the page was last built with, rewritten only when $(VERSION) changes: a new one rebuilds the page.
$(EMU_VERSION): FORCE
	mkdir -p $(@D)
	echo '$(VERSION)' | cmp -s - $@ || echo '$(VERSION)' > $@

# npm writes its lock into node_modules last of all.
$(EMU_MODULES): tools/emulator/package.json tools/emulator/package-lock.json
	cd tools/emulator && npm ci
	touch $@

$(EMU_SCENE): tools/emulator/scene.js tools/emulator/ts1c.mesh.gz $(EMU_MODULES)
	mkdir -p $(@D)
	tools/emulator/node_modules/.bin/esbuild $< --bundle --minify --format=iife --global-name=Scene --loader:.gz=binary \
	    --log-level=warning --outfile=$@

web/emulator/index.html: $(EMU_SRC) $(EMU_SFR_H) $(EMU_VERSION) $(EMU_SCENE) tools/emulator/overrides.h \
                         tools/emulator/shell.html tools/screens/charger.h $(wildcard fw/app/*.h fw/common/*.h)
	mkdir -p $(@D)
	$(EMCC) -O1 -Wall -Wextra -DBOARD_STATION -D__PACKED= '-DVERSION_STR="$(VERSION)"' -I$(dir $(EMU_SFR_H)) -Ifw/app \
	    -Ivendor/wch/ble -include tools/emulator/overrides.h $(EMU_SRC) \
	    -sENVIRONMENT=web -sSINGLE_FILE=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,HEAPU8 \
	    --extern-pre-js $(EMU_SCENE) --shell-file tools/emulator/shell.html -o $@

# The PD messages built for this computer (tools/pdtest/pd_msg_test.c and fw/app/pd_msg.c), run at once.
PDTEST_BIN := build/pdtest/pd_msg_test

$(PDTEST_BIN): tools/pdtest/pd_msg_test.c fw/app/pd_msg.c fw/app/pd_msg.h
	mkdir -p $(@D)
	cc -O1 -Wall -Wextra -Ifw/app tools/pdtest/pd_msg_test.c fw/app/pd_msg.c -o $@

# The Web Bluetooth app: static files, no build; Web Bluetooth wants a secure context, which localhost is.
web:
	python3 -m http.server -d web 8000 --bind 127.0.0.1

pdtest: $(PDTEST_BIN)
	$<

# objcopy writes segment records; tools/mkhex.py rewrites them as linear ones, like the stock hex.
$(APP_HEX): $(BUILD)/app/objcopy.hex tools/mkhex.py
	python3 tools/mkhex.py $@ $<

$(INSTALL_HEX): $(BUILD)/loader/objcopy.hex $(BUILD)/app/objcopy.hex tools/mkhex.py
	python3 tools/mkhex.py $@ $(BUILD)/loader/objcopy.hex $(BUILD)/app/objcopy.hex

$(BUILD)/loader/ts1c_loader.elf: $(LOADER_OBJ) fw/loader/link.ld fw/common/image.ld
	$(CC) -mcpu=cortex-m0 -mthumb -nostdlib -Wl,-L,fw/common -T fw/loader/link.ld \
	    -Wl,--gc-sections -Wl,-Map=$(BUILD)/loader/ts1c_loader.map $(LOADER_OBJ) -lgcc -o $@
	@$(call check_sections,$@)

$(BUILD)/app/ts1c_app.elf: $(APP_OBJ) $(BLE_LIB) fw/app/link.ld fw/common/image.ld
	$(CC) -mcpu=cortex-m0 -mthumb -nostdlib -Wl,-L,fw/common -T fw/app/link.ld \
	    -Wl,--gc-sections -Wl,-Map=$(BUILD)/app/ts1c_app.map $(APP_OBJ) $(BLE_LIB) -lgcc -o $@
	@$(call check_sections,$@)

# binutils 2.46 rejects the members of the armcc archive ("local symbol at index ... >= sh_info");
# objcopy rewrites each member without touching its code or relocations, ar packs them again.
$(BLE_LIB): $(BLE_LIB_SRC)
	rm -rf build/blelib
	mkdir -p build/blelib/obj
	cd build/blelib/obj && $(AR) x $(CURDIR)/$(BLE_LIB_SRC)
	for m in build/blelib/obj/*.o; do $(OBJCOPY) $$m $$m || exit 1; done
	$(AR) rcs $@ build/blelib/obj/*.o

# Every image builds its own object files from its own directory and fw/common.
define image_rules
$(BUILD)/$(1)/%.o: fw/$(1)/%.c | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/%.o: fw/common/%.c | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/%.o: fw/common/%.S | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/objcopy.hex: $(BUILD)/$(1)/ts1c_$(1).elf
	$$(OBJCOPY) -O ihex -j .image -j .blelib -j .image_hi -j .data $$< $$@
$(BUILD)/$(1):
	mkdir -p $$@
endef
$(foreach image,loader app,$(eval $(call image_rules,$(image))))

# The application includes the BLE library header.
$(BUILD)/app/%.o: CFLAGS += -Ivendor/wch/ble

# The loader's build of the shared code (cdc.c, cmd_sys.c: its product string, *IDN? and :SYST:INFO?); its version
# string is compiled into cmd_sys.o: rebuild it on every make, as the application's startup.o.
$(BUILD)/loader/%.o: CFLAGS += -DTS1C_LOADER
$(BUILD)/loader/cmd_sys.o: CFLAGS += '-DVERSION_STR="$(VERSION)"'
$(BUILD)/loader/cmd_sys.o: FORCE

# The image id and the version string are assembled into the image: rebuild it on every make.
$(BUILD)/app/startup.o: CFLAGS += -DIMAGE_ID=$(IMAGE_ID) '-DVERSION_STR="$(VERSION)"'
$(BUILD)/app/startup.o: FORCE

FORCE:

-include $(wildcard $(BUILD)/*/*.d)

# ---- The board's host -----------------------------------------------------------

# Create the venv with pyserial (the serial port of the loader and the application) on STATION_HOST once; nothing to do
# on this computer.
station-env:
	$(if $(STATION_HOST),$(SSH) $(STATION_HOST) 'mkdir -p $(REMOTE_DIR) && cd $(REMOTE_DIR) && \
	    { test -x .venv/bin/python || python3 -m venv .venv; } && \
	    { .venv/bin/python -c "import serial" 2>/dev/null || .venv/bin/pip install pyserial; }')

# rsync -R keeps the repository layout under $(REMOTE_DIR)/.
flash: $(APP_HEX) station-env
	$(call on_board,tools/ts1c.py $(APP_HEX),tools/ts1c.py --board $(BOARD) flash $(APP_HEX))

# The application rewrites the loader (0x4000-0x5FFF) with the loader of the install hex, its string at 0x4300 last.
flash-loader: $(INSTALL_HEX) station-env
	$(call on_board,tools/ts1c.py $(INSTALL_HEX),tools/ts1c.py --board $(BOARD) flash-loader $(INSTALL_HEX))

info: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) info)

MODE ?= off
TEMP ?=
KEY ?=
LINE ?=

heat: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) heat $(MODE) $(TEMP))

input: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) input $(KEY))

# The line goes to the host's shell in single quotes inside double ones: a line with a quote or a $ of its own does not
# survive the trip, tools/ts1c.py scpi on the host takes it.
scpi: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) scpi '$(LINE)')

log: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) log)

# ssh -tt: a pty on the host even without a local terminal, so Ctrl-C or a dropped connection ends
# ts1c.py there instead of leaving it polling the board.
log-follow: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) log -f,-tt)

# tools/btlog.py --connect needs bleak in the host's venv; ssh -tt as for log-follow.
log-bt: station-env
	$(call on_board,tools/btlog.py,tools/btlog.py --board $(BOARD) --connect,-tt)

# The host's python3: tools/btlog.py needs no packages, only root for the raw HCI socket.
btlog:
	$(call on_board,tools/btlog.py,tools/btlog.py --board $(BOARD),-tt,python3)

fault: station-env
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) fault)

dump: $(if $(filter iron,$(BOARD)),,station-env)
ifeq ($(BOARD),iron)
	@echo "make dump works for the station only: the iron's bootloader is not dumped" >&2; exit 1
else
	$(call on_board,tools/ts1c.py tools/dump.py,tools/dump.py)
	$(if $(STATION_HOST),mkdir -p vendor/miniware/dump && \
	    rsync -a -e '$(SSH)' $(STATION_HOST):$(REMOTE_DIR)/vendor/miniware/dump/ vendor/miniware/dump/)
endif

SCREEN_OUT := $(if $(STATION_HOST),screen.png,$(BUILD)/screen.png)

screen: $(if $(filter iron,$(BOARD)),,station-env)
ifeq ($(BOARD),iron)
	@echo "make screen works for the station only: the iron has no display" >&2; exit 1
else
	mkdir -p $(BUILD)
	$(call on_board,tools/ts1c.py,tools/ts1c.py --board $(BOARD) screen $(SCREEN_OUT)) \
	$(if $(STATION_HOST),&& rsync -a -e '$(SSH)' $(STATION_HOST):$(REMOTE_DIR)/screen.png $(BUILD)/screen.png)
endif

# Both boards, as plain files: the install hex of the loader and the app for the Miniware updater, STATION.HEX and
# IRON.HEX (8.3 names; the updater rejects the first file copied after plugging in, so the user copies it twice), and
# the app hex for tools/ts1c.py flash.
dist:
	rm -rf dist
	mkdir -p dist
	for b in station iron; do \
	    $(MAKE) BOARD=$$b VERSION='$(VERSION)' loader app || exit 1; \
	    cp build/$$b/ts1c_install.hex dist/$$(echo $$b | tr a-z A-Z).HEX; \
	    cp build/$$b/app/ts1c_app.hex dist/openware-ts1c-$(VERSION)-$$b-app.hex; \
	done
	cd dist && shasum -a 256 *.HEX *.hex > SHA256SUMS

clean:
	rm -rf build dist
