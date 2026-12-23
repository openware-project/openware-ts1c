<p align="center"><img src="docs/logo.svg" alt="OpenWare" width="480"></p>

# openware-ts1c

**[Try the interface in your browser, no flashing needed!](https://openware-project.github.io/openware-ts1c/emulator/)**

Русская версия — [README.ru.md](README.ru.md)

Alternative firmware for the Miniware TS1C cordless soldering station, for both the base station and the iron.
Written from scratch; how the stock firmware and the hardware work is in [docs/](docs/) (in Russian).

[OpenWare](https://openware-project.github.io/) is a project to rewrite the bad firmware of Miniware's excellent
hardware. Its other firmware: [openware-mhp50](https://github.com/openware-project/openware-mhp50) for the MHP50 mini
hot plate.

## How it differs from the stock firmware

The iron:

| | Stock (iron V1.40) | This firmware |
|---|---|---|
| 5 V charger without PD | Does not charge: the charger stays off without a PD contract of 30 W or more | Charges at the current the charger advertises on CC (2 A through a USB-A cable) or its PD contract's less 0.2 A: from 2.6 to 4.1 V in about 8 minutes at 5 V 1.9 A. Then heats from the supercapacitor at full power |
| USB PD | Takes the highest fixed PDO | Takes up to 12 V, the PDO with the most power, so 9 V 2 A and 12 V 1.5 A count too. At 9-12 V it heats straight from the cable and charges between the pulses |
| Low charge | Below 30 % the boost is off until a charge from PD or the dock | Heating from the supercapacitor below 2.98 V (the stock's 30 %), the boost is off and the iron holds the working temperature. Any charge, 5 V too, lifts it until the supercapacitor reads below 2.98 V again. Heating stops at 2.6 V |
| Phone | Talks only to its station, over Miniware's own radio protocol | The [phone app](#phone-app) takes the station's place: the same screens and settings, the heat goes off when the phone disconnects. All telemetry goes out over Bluetooth |
| Rest | Sleep temperature and sleep time, set on the station | In the dock the iron holds Preheat Temp, after Idle Time there (10 min by default) Idle Temp if it is lower (150 °C by default), after Sleep Time (30 min by default) it sleeps: the heat off, the station's display and the iron's LED dark, the dock still charges. A press or an encoder click on the station only wakes it; lifting the iron wakes it and turns the heat on. The count starts at docking and again at any input on the station. Out of the dock the station also sleeps after Sleep Time while the iron does not heat (gone from the link or its heat off), so that its display does not burn: the display dark, and the iron's LED too while it is linked; the count starts again at the lift, any input on the station and while the iron heats, and docking the iron or an iron back in the link heating wakes it too. The iron itself does not sleep out of the dock: the stock firmware polls an accelerometer, but the iron seems to have none (nothing answers at its address). On a 5 V charger out of the dock, with the station not linked, a short press of the button switches between the working temperature and a rest at 150 °C, in which it charges. Out of the dock the heat goes off 40 min after the start, the last press or the lift, with the phone too |
| Button | Held out of the dock: 400 °C. Three short presses: off | Held for longer than 0.5 s out of the dock: Boost Temp (400 °C by default). Three short presses: off. One press: on at the last temperature. While the station is linked, one press and three presses do nothing: the heat is the station's |
| LED | Lit while it works; blinks 100 ms on, 100 ms off at a low charge, 1 s on, 1 s off in the dock or on a PD charge | Shows the supercapacitor's charge every 0.5 s: lit all the time on an empty one, the fuller, the shorter the flash |
| Supercapacitor overheat | Its protection never fires: the second pair of thresholds overwrites the flag | The charge stops above 50 °C on the supercapacitor and when its sensor is open |

The station:

| | Stock (station V1.60) | This firmware |
|---|---|---|
| Without USB PD | Shows `CONFIG` and only serves its settings disk over USB | Works on any USB-C source; without PD the dock gets 5 V. With No-PD Heat off it does not turn the heat on while neither the station's nor the iron's charger can give more than 5 V |
| USB PD | Steps up to the highest fixed PDO (the manual asks for 20 V 45 W). A source with one or two PDOs makes it read past the end of the list, and PD can hang until a reboot | The highest fixed PDO up to 12 V with 3 A or more, else 5 V. The PD page of the menu shows the source's PDOs, the contract and what the dock may take |
| Dock contacts | Keep the last PD voltage, up to 20 V, for up to 300 ms after the iron is lifted | Off within 100 ms. A docked iron gets 5 V first and the higher voltage 2 s later: 12 V switched on at once tripped the dock's over-current protection |
| Finding the iron | Connects to the paired iron; its scan list takes the first 7 devices it hears, so in a busy room the iron may not get in | Connects only to its own iron: the one put in its dock. The station checks that the iron's contacts lose power while the dock is off (before the dock power comes on, or by switching it off for a few seconds) and remembers that iron; nothing to press. Another iron that passes the check in the dock replaces it. If its iron shows dock power while the station's own dock is empty, it sits in another station's dock: the station forgets it and lets it go. A station without an iron of its own connects to none until one is put in its dock |
| Buzzer | Beeps only while linked: once when the supercapacitor is low, three times when the heat stops on an empty one | One beep at start, one when a heat-up reaches the setpoint, three when the supercapacitor runs low (below 2.98 V while the iron heats from it), once a discharge; each has its menu item |
| Menu | With Language, sleep temperature and time, "Long press B to disconnect" | Without Language; instead of "Long press B to disconnect", three quick presses of B let the iron go, so that a phone can connect to it, and three more take it back (so do putting the iron in the dock and a restart of the station); Idle Temp instead of the sleep temperature; with Boost Temp, Screen, No-PD Heat, Beep Start, Beep Ready, Beep Low, PD, Mobile app and Reset (turned to Yes and left, it puts every setting back to its default, forgets the paired iron and goes home showing `Settings reset` for 2 s). B opens the list, the encoder moves, A edits, A or B go back, B again goes home. Idle Time is counted in the dock, Sleep Time in the dock and out of it while the iron does not heat. Holding A or B for longer than 0.5 s turns the encoder one step down or up and again every 0.5 s, for the first stations, whose encoders lose steps |
| Settings | `config.TXT` on a USB disk; its defaults are written as macro names instead of numbers; Back Light above 10 overflows the contrast | Kept in the flash with a checksum; Back Light 1-10 |

Both update over USB as well (`tools/ts1c.py flash`) and keep a log and a record of the last crash, readable over
USB. The station and the iron must run the same release: the station does not accept the iron's telemetry from
another one.

## Try the interface without a station

[The emulator](https://openware-project.github.io/openware-ts1c/emulator/) is the station's firmware itself, built for
WebAssembly and put into a 3D model of the station and the iron, made from scans of the real ones: turn it round with
the mouse or a finger, press and turn its own controls, take the iron out of the dock. The screen is drawn by the same C
that drives the panel, the encoder and the buttons A and B are read the way the station reads them, and the iron's heat,
its supercapacitor and the link to it are simulated, so nothing gets hot. It is one file, `web/emulator/index.html`,
which opens from a disk as well: `make emulator` builds it with emscripten and npm.

## Station screens

Eight home screens; the menu item Screen picks one, or hold B and turn the encoder.

The yellow band on top names the phase: `NO PAIRED IRON` (no iron of its own: put the iron in the dock), `NO LINK` (its iron not found), `RELEASED` (its iron let go by three presses of B), `OFF` (with `HOT` while the tip is still hot),
`DOCK 150` (in the dock, holding the preheat temperature), `IDLE 150` (the rest on a 5 V charger), `HEATING`,
`COOLING`, `READY`; while the tip is at the setpoint the whole band turns solid yellow. On the right: a lightning sign
while the supercapacitor charges, its voltage and level, and the Bluetooth sign, crossed out without a link.

| Phase | |
|---|---|
| <img src="docs/screens/noiron.png" width="256"> | No iron of its own, in place of every home screen: put the iron in the dock |
| <img src="docs/screens/noiron_wait.png" width="256"> | The iron is in the dock and being checked: the arrow turns into a waiting sign until the iron is paired and linked, then the home screen comes. If the check finds no iron following the dock power, the arrow comes back: take the iron out and put it in again |
| <img src="docs/screens/classic_nolink.png" width="256"> | No link: the station searches for its iron |
| <img src="docs/screens/classic_released.png" width="256"> | The iron let go by three quick presses of B: the station does not connect to it, a phone can; three presses of B again take it back |
| <img src="docs/screens/classic_off.png" width="256"> | Heat off; `A: on` — button A turns it on |
| <img src="docs/screens/classic_dock.png" width="256"> | In the dock: holding 150 °C, charging |
| <img src="docs/screens/classic_idle.png" width="256"> | The rest at 150 °C on a 5 V charger |
| <img src="docs/screens/classic_heat.png" width="256"> | Heating to 300 °C |
| <img src="docs/screens/classic_hold.png" width="256"> | At the setpoint |

The eight home screens:

**Classic** — the tip temperature in large digits, the setpoint after ▸, the heater's power, a power bar below.

<img src="docs/screens/classic_heat.png" width="256">

**Budget** — Classic with a budget bar in place of the power bar: what the input in use can give (`USB 9.9W`,
`DOCK 4.6W`, `CAP ONLY` when the iron runs from its supercapacitor) against what the tip and the supercapacitor take;
on the right the supercapacitor's charge (+) or draw (−) and the time left on it.

<img src="docs/screens/budget_hold.png" width="256">

**Power flow** — the iron's power path. The USB-C input on the left (what it can give is written along it) and the
dock below (what it can give, the iron in it or not; its contacts are drawn only while the iron is in it) reach the node
through their switches; from the node the heater switch leads to the tip on the right; the
SC8815 converter and the supercapacitor hang on a branch. Chevrons move along the wires that carry power. Under the
supercapacitor: its mode (`CHG`, `FULL`, `HEAT`, `OFF`, `ERR`) and power; bottom right the tip's power and the time
`LEFT` on the supercapacitor or to `FULL`.

<img src="docs/screens/flow_hold.png" width="256">

<img src="docs/screens/flow_dock.png" width="256">

**Dial** — a 0-450 °C scale lit up to the tip temperature, a triangle at the setpoint, the tip temperature inside,
the power on the left, the setpoint on the right.

<img src="docs/screens/dial_heat.png" width="256">

**Graph** — the tip temperature, the setpoint (dotted) and the heater's power (columns below) over the last 64
readings, one a second; the numbers are in the band.

<img src="docs/screens/graph_heat.png" width="256">

**Sources** — Graph with the input and the supercapacitor's power in the band, and the power columns split by source.

<img src="docs/screens/sources_idle.png" width="256">

**Trend** — the tip temperature in large digits over a strip of the last 128 readings: the temperature, the setpoint
dashed, the power below.

<img src="docs/screens/trend_heat.png" width="256">

**Charge** — for reading from across the bench: the iron's supercapacitor as one big battery lit in fifths (the level
Power flow shows), the tip temperature in the largest digits inside it, dark where the battery is lit. The band has the
phase, the lightning sign while the supercapacitor charges and the setpoint; the battery is dotted while its level is
not known.

<img src="docs/screens/charge_heat.png" width="256">

The menu: four rows with their values, a scroll bar, `N/18` in the band; the item being edited has its value between
◂ ▸. The PD page shows the PD state, the CC line and its Type-C current, the contract and the dock's budget, the
source's PDOs and the longest service of the PD interrupt; turning the encoder switches it between the station's USB-C
and the iron's.

<img src="docs/screens/menu_list.png" width="256">

<img src="docs/screens/menu_work.png" width="256">

<img src="docs/screens/menu_pd.png" width="256">

## Phone app

A web page that takes the station's place: <https://openware-project.github.io/openware-ts1c/>. It talks to the iron
over Bluetooth from the browser (Web Bluetooth): nothing to install on Android or a computer.

| | | |
|---|---|---|
| <img src="docs/screens/app_flow_hold.png" width="200"> | <img src="docs/screens/app_dial_hold.png" width="200"> | <img src="docs/screens/app_graph_hold.png" width="200"> |
| Power flow at the setpoint | Dial | Graph |
| <img src="docs/screens/app_flow_charge.png" width="200"> | <img src="docs/screens/app_settings.png" width="200"> | <img src="docs/screens/app_pd.png" width="200"> |
| Charging from a 12 V PD charger | Settings | The iron's PD page |

### Where it runs

| Device | Browser | What to do |
|---|---|---|
| Android 6 or newer | Chrome | Nothing. Android may ask to let Chrome find nearby devices (on older versions, use the location): allow it |
| iPhone, iPad | [Bluefy](https://apps.apple.com/app/bluefy-web-ble-browser/id1492822055), free | Safari and every other browser on iOS have no Web Bluetooth: install Bluefy and open the page in it |
| Windows 10 1703 or newer | Chrome, Edge | Nothing |
| macOS | Chrome, Edge | At the first Connect macOS asks whether the browser may use Bluetooth: allow it. If it was refused, turn the browser on in System Settings → Privacy & Security → Bluetooth. Safari has no Web Bluetooth |
| Linux | Chrome | Web Bluetooth is behind a flag there: open `chrome://flags/#enable-experimental-web-platform-features`, set Enabled, relaunch. Needs BlueZ 5.41 or newer |
| Any | Brave | Web Bluetooth is off by default: open `brave://flags/#brave-web-bluetooth-api`, set Enabled, relaunch |
| Any | Firefox | No Web Bluetooth |

Sources: the [implementation status](https://github.com/WebBluetoothCG/web-bluetooth/blob/main/implementation-status.md)
of Web Bluetooth, the Chromium issue on the [macOS Bluetooth permission](https://issues.chromium.org/issues/40148059),
the `brave-web-bluetooth-api` feature in brave-core (off by default on every platform).

### Connecting

The iron takes commands over one link at a time, so let it go from the station first: press B three times quickly (`RELEASED` on
the station's screen; three presses again take it back), or switch the station off. While the station holds the iron,
the phone does not see it. Without a link and without power from the dock or its USB-C the iron switches itself off
after 7 s, so let it go and connect while it stands in the powered dock or is plugged into USB-C. Open the page, press Connect and pick `TS1C-XXXXXXXX` in the browser's list. While there is no link, the
line under the screen says why: the last Bluetooth error and the step under way. After an update the browser may keep
the old version of the page for up to 10 minutes; reload it. The station's menu item Mobile app shows a QR code of this
address.

### What it does

It does what the station does: the eight home screens laid out for a phone (swipe across the screen for the next one),
− and + for the working temperature, a button to turn the heat on and off, and the settings Work Temp, Boost Temp,
Temp Unit, Temp Step and Screen, the iron's PD page and its version. The settings are kept in the browser and
written to the iron at every link. What belongs to the station's own hardware is not there: the dock with its Idle Time and Idle Temp, the station's Sleep Time, Preheat Temp,
Back Light, the station's PD. There is no No-PD Heat either: with a phone the iron heats from any 5 V. On a 5 V
charger out of the dock the heat button starts the rest at 150 °C; a press of the handle's button switches to the
working temperature and back. While the app is linked the phone's screen stays on: the iron turns off a heat started
over Bluetooth when the link is lost.

`make web` serves it at <http://localhost:8000> on a computer; `?demo=heat` (also `off`, `hold`, `boost`, `idle`,
`dock`, `charge`, `nolink`) runs it on a fake iron. The screens above are the fake iron's `hold` and `charge`.

## Install

Download `STATION.HEX` and `IRON.HEX` from the [releases](https://github.com/openware-project/openware-ts1c/releases).

The Miniware updater shows up as a USB disk. It rejects the first file copied to it after it appears, renaming it to
`.ERR`, and accepts the next one, renaming it to `.RDY`. So the same file is copied twice. Leave the `.ERR` file on
the disk: if it is deleted, the second copy fails too.

Station:

1. Unplug the station. Holding button **B**, plug its USB-C into a computer: a disk `TS1C_DFU` appears.
2. Copy `STATION.HEX` onto it. The disk comes back with `STATION.ERR`.
3. Copy `STATION.HEX` again. It becomes `STATION.RDY`.
4. Unplug the station and plug it in again.

Iron:

1. Take the iron out of the dock, unplug it and wait a few seconds for it to switch off. Holding the handle's button,
   plug its USB-C into a computer: a disk `TS1C_xxxx` appears.
2. Copy `IRON.HEX` onto it. The disk comes back with `IRON.ERR`.
3. Copy `IRON.HEX` again. It becomes `IRON.RDY`. If the disk does not come back after a copy, unplug and replug the
   iron with the button held, and if the file does not read `.RDY`, copy it once more.
4. Unplug the iron and plug it in again.

Then put the iron in the station's dock: the station takes the iron it finds in its dock as its own.

Copying:

- macOS: drag the file onto the disk in the Finder; `cp` in the Terminal does not work.
- Linux: `sudo mount -t msdos /dev/sdX /mnt && sudo cp STATION.HEX /mnt/ && sync && sudo umount /mnt`, with the
  disk's device for `sdX`; mount it again for the second copy.
- Windows: not tested.

## Update

Install the new release the same way, or flash only the application over USB while the device runs (Python 3 with
`pyserial`):

```sh
python3 tools/ts1c.py --board station flash openware-ts1c-<version>-station-app.hex
python3 tools/ts1c.py --board iron flash openware-ts1c-<version>-iron-app.hex
```

`python3 tools/ts1c.py --board iron info` prints the version that runs. On Linux this needs access to `/dev/ttyACM*`,
the serial port of the device's loader and application (root, or the `dialout` group on Debian and Ubuntu). A device
installed from v0.4.0 or earlier has a loader this tool no longer talks to: install the new release the way "Install"
describes once, after that `flash` works. The station's menu item Versions shows both: `S:` the station's version,
`P:` the iron's.

`flash` leaves the loader as it is. An application of v0.7.0 or later also rewrites the loader, with the one in
the release's file; flash the application first:

```sh
python3 tools/ts1c.py --board station flash-loader STATION.HEX
python3 tools/ts1c.py --board iron flash-loader IRON.HEX
```

It writes the string that makes the Miniware updater start the loader last, after everything else is written and read
back, and does not restart the device: the new loader runs from the next restart. Do not unplug the device while it
runs (a fraction of a second). If it fails, run it again. A device restarted before the string is written comes up in
the Miniware updater: install the release through its disk the way "Install" describes, then unplug and plug it in
again.

## Back to the stock firmware

Download Miniware's [TS1CAPPV160.zip](http://forum.minidso.com/forumdownload/TS1CAPPV160.zip) (from the
[Miniware forum](https://forum.minidso.com/forum.php?mod=viewthread&tid=5546)). Rename
`TS1C_APP_Ctrl_User_H180_V160.hex` to `STATION.HEX` and `TS1C_APP_Pen_User_H160_V140.hex` to `IRON.HEX` and install
them the way "Install" describes: updater mode, two copies, replug.

## Build

You need `arm-none-eabi-gcc`, GNU make, Python 3, `git` and `unzip`.

The WCH Bluetooth library is not in this repository. Download `CH579EVT.ZIP` (version 2.8) from
[wch.cn](https://www.wch.cn/downloads/CH579EVT_ZIP.html) and unpack three files from it:

```sh
unzip -j CH579EVT.ZIP EVT/EXAM/BLE/LIB/CH57xBLE.lib EVT/EXAM/BLE/LIB/CH57xBLE_LIB.H -d vendor/wch/ble
unzip -j CH579EVT.ZIP EVT/EXAM/SRC/StdPeriphDriver/inc/CH579SFR.h -d vendor/wch
```

Then:

```sh
make dist                  # both boards: dist/STATION.HEX, IRON.HEX, openware-ts1c-<version>-*-app.hex, SHA256SUMS
make app BOARD=iron        # one application image
make flash BOARD=station   # build and flash over USB
make help                  # the rest
```

The version comes from `git describe` over the `vX.Y.Z` tags. The flash layout, the USB protocol, the Bluetooth
services and debugging are in [docs/development.md](docs/development.md).

## Licence

This repository's code is under the [MIT licence](LICENSE). It includes pixel, line and rectangle routines ported from
[GyverOLED](https://github.com/GyverLibs/GyverOLED) (MIT, notice in `fw/app/oled.c`) and the fonts Terminus (SIL OFL
1.1) and X11 misc-fixed 5×7 (public domain), with their licences in `vendor/fonts/`; the emulator's page includes
[three.js](https://github.com/mrdoob/three.js) (MIT). The WCH SDK and Miniware's
firmware are not included; the release binaries link the WCH Bluetooth library.
