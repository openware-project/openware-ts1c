Firmware for the Miniware TS1C station and iron. Put the same release on both.

- `STATION.HEX` and `IRON.HEX` for the Miniware updater: hold B (the station) or the handle's button (the iron) and plug
  it in, then copy the file onto the disk twice; the first copy turns `.ERR`, the second `.RDY`.
- `openware-ts1c-<version>-station-app.hex` and `-iron-app.hex` for `tools/ts1c.py flash`.
- Install, update and the way back to the stock firmware:
  [README](https://github.com/openware-project/openware-ts1c#install). Licences: [LICENSE](https://github.com/openware-project/openware-ts1c/blob/main/LICENSE),
  the fonts' in [vendor/fonts](https://github.com/openware-project/openware-ts1c/tree/main/vendor/fonts).
- Known issue: while the station is linked to its iron, a Bluetooth connection to the station itself (a computer
  reading its log or sending its commands) fails in some tries and may drop the station's link to the iron for a few
  seconds. The phone app and the iron's own Bluetooth log are not affected.
  [Details](https://github.com/openware-project/openware-ts1c/blob/main/docs/development.md#bluetooth-demo).

Прошивка для станции и паяльника Miniware TS1C. На оба ставьте один и тот же релиз.

- `STATION.HEX` и `IRON.HEX` для обновлятора Miniware: зажать B (станция) или кнопку на ручке (паяльник) и подключить,
  затем скопировать файл на диск дважды; первая копия станет `.ERR`, вторая `.RDY`.
- `openware-ts1c-<версия>-station-app.hex` и `-iron-app.hex` для `tools/ts1c.py flash`.
- Установка, обновление и возврат на родную прошивку:
  [README](https://github.com/openware-project/openware-ts1c/blob/main/README.ru.md#установка). Лицензии:
  [LICENSE](https://github.com/openware-project/openware-ts1c/blob/main/LICENSE), шрифтов — в
  [vendor/fonts](https://github.com/openware-project/openware-ts1c/tree/main/vendor/fonts).
- Известная проблема: пока станция на связи с паяльником, Bluetooth-подключение к самой станции (компьютер читает её
  лог или шлёт ей команды) в части попыток срывается и может на несколько секунд оборвать связь станции с паяльником.
  Приложение для телефона и Bluetooth-лог паяльника это не затрагивает.
  [Подробнее](https://github.com/openware-project/openware-ts1c/blob/main/docs/development.md#bluetooth-demo).
