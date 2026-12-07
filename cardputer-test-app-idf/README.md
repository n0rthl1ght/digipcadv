# Firmware (ESP-IDF)

The device side of DigiADV: screens, input, SD sprites, NVS saves, the link
transport and the debug console. All game rules live in `../reconstructed/`,
which this project links against.

```bash
idf.py set-target esp32s3   # first time only
idf.py build
idf.py -p /dev/ttyACM0 flash
idf.py -p /dev/ttyACM0 monitor
```

The first flash must be a full flash: the image uses the 1.5 MB single-app
partition layout (`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE`), so an app-only write
against the default 1 MB table is refused.

SD tree, flashing recipes (including the M5 Launcher single-file image), and the
common failure modes are in [`../README.md`](../README.md) and
[`../docs/building.md`](../docs/building.md).

Layout:

```
main/app_main.cpp          every screen, the input map, drawing, NVS, LED
main/sd_sprites.cpp/.h     sprite loading from /DigiADV/sprites with fallback
main/link_net.cpp/.h       Wi-Fi / ESP-NOW transport for the link protocol
main/digiadv_original_line.h        the seven-form built-in line art
main/digiadv_original_home_icons.h  menu icons
main/training_cjk_glyphs.h          glyphs for the two Chinese labels
```
