# stick-dlplay

**Nintendo DS Download Play host on an ESP32-S3.** Stick a $20 M5Stack StickS3 next to
your DS, tap the demo in the Download Play menu, and the whole multiboot image streams
over 802.11b straight from the stick — no cable, no PC, no flashcart. Tested on a stock
DS Lite with a DS Download Station Vol 1 dump (Mario Kart DS demo boots).

> **This repo contains no Nintendo content.** You must supply your own dumps
> (`extract_station.py` + `pack_demos.py` turn *your* cartridge dump into the
> `demos.bin` the stick serves). Please don't redistribute ROMs.

---

## What it does

* broadcasts the Nintendo vendor beacon (snippets 0..9, cycled, 10 Hz) so the demo shows
  up in the DS **Download Play** menu with its real icon and title
* answers the DS's auth + association requests, speaks the full WMB protocol:
  `SENDSTART` → 5 × `FILEREQ` pieces → `FILEINFO` (with the demo's real RSA signature) →
  `DATA` blocks (504 B each) → `STOPREQ` → `BOOTREQ` → the demo boots
* up to 4 demos fit in flash; **BtnA** cycles which one is on offer (screen shows the name
  and progress)

## Hardware

* M5Stack **StickS3** (ESP32-S3-PICO-1, 8 MB flash, 8 MB octal PSRAM, 135×240 LCD, BtnA/B)
  — other ESP32-S3 boards with ≥8 MB flash should work with tweaks, but are untested.
* a Nintendo DS / DS Lite (or DSi) — stock consoles accept only **Nintendo-signed**
  multiboots; an unsigned homebrew `.nds` (no signature) will boot only on a **FlashMe'd**
  / signature-patched DS.

**Tested:** DS Lite + StickS3, Mario Kart DS demo from *DS Download Station Volume 1 (USA)*
(boots); the web flasher's extractor also works with other Download Station volumes
(Vol 2+, different dump) — any cart that stores its demos as `LZOn` lzo1x multiboots.

## Install (web flasher)

Open `webflasher/` from `https://` or `localhost` (web serial needs a secure context),
in Chrome/Edge:

1. put the stick in **download mode**: hold the side button, plug USB in, wait for the
   green LED blink, let go
2. click **Install firmware**, pick the port
3. **unplug and replug** — the browser's reset does nothing on this board
4. demos partition is empty ("no demos") — write your own (next section)

## Bring your own demos

```bash
# 1. turn your own Download Station cartridge dump into .nds files
python3 tools/extract_station.py "your_station_dump.nds" demos/
#    (needs liblzo2: `brew install lzo` / `apt install liblzo2-2`)

# 2. pack up to ~6.6 MB of them into demos.bin
python3 tools/pack_demos.py "MK DS=demos/1_MARIO_KART_DS_Nintendo.nds" \
                            "TETRIS DS=demos/6_TETRIS_DS_Demo_Version_Nintendo.nds"

# 3. write it to the demos partition (0x1a0000, 0x660000 bytes)
esptool --port /dev/cu.usbmodem* write-flash 0x1a0000 demos.bin
```

The firmware builds the advertisement snippets (icon, palette, title) at runtime from each
`.nds`' own banner, so any signed multiboot you pack just works. Full flash (bootloader +
partitions + app + demos) in one go, whatever port is in download mode:

```bash
esptool --baud 921600 write-flash \
  0x0      webflasher/bootloader.bin \
  0x8000   webflasher/partitions.bin \
  0x20000  webflasher/app.bin \
  0x1a0000 demos.bin
```


### …or entirely in the browser

The web flasher at `webflasher/` does the whole pipeline in the page
(`station.js` + the MIT `lzo1x` decoder from a CDN + `esptool-js` for the write):

1. **load your demo section**: drop your station cart dump on it
2. it unpacks the `LZOn` demos (lzo1x in your tab — the dump never leaves the machine),
   lists them with banner titles + sizes, and ticks a pack that fits the 6.38 MB partition
3. untick / tick / rename labels (max 23 chars), then **Write demos to the stick**
   (stick in download mode, same button dance) → esptool-js erases and writes the
   `demos` partition at `0x1a0000`
4. unplug/replug, press **BtnA** on the stick to pick the demo

The CLI (`extract_station.py` + `pack_demos.py` + `esptool`) does the same thing for
scripting / CI.

## Build from source

Requires `arduino-cli` + the esp32 core 3.3.x (esp32s3) + M5Unified/M5GFX.

```bash
./tools/patch_core.sh     # REQUIRED once per machine — see below
arduino-cli compile -b "esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=custom,CDCOnBoot=cdc,USBMode=default" \
  --output-dir build firmware/ds_host
esptool --port PORT --baud 921600 write-flash 0x20000 build/ds_host.ino.bin
```

Gotchas that cost an evening each (all documented in the protocol notes):

* **`patch_core.sh` is mandatory.** `esp_wifi_80211_tx()` refuses auth/assoc frames
  (`ESP_ERR_INVALID_ARG`, 258) because of `ieee80211_raw_frame_sanity_check()` in
  `libnet80211.a`; the script weakens that symbol so the sketch's `return 0` override wins.
* **arduino-cli uploads the app to `0x10000`** regardless of your `partitions.csv`; the app
  slot here is `0x20000`, so write it yourself with `esptool write-flash 0x20000 ...`.
* `esp_wifi_config_80211_tx_rate()` only takes effect if called **before** `esp_wifi_start()`.
* DS reply frames arrive with FC `0x1118` (power-management bit set) — compare masked.

## Protocol notes

Reverse engineered from public docs: **GBATEK** (Nintendo beacons, auth/assoc,
CMD/reply frames, download play), **DSWifi DL** (`dlplay_protocol.c` etc. — the
DS-side host implementation, MIT) and **FIX94/wii-ds-rom-sender**. Every frame layout,
constant and state transition used by `firmware/ds_host/ds_host.ino` is summarised in the
comments and in `tools/gen_snippets.py`.

## Limitations / TODO

* one client at a time (the payload stream follows one DS)
* the `0x0040xxxx` game id is a placeholder — the client only checks the magic, so it works,
  but matching a real station's id would be neater
* no OTA slot (single app partition) — reflash over USB
* stick is silent about a blank `demos` partition (no beaconing when `g_ndemos == 0` is on the list)
* DSi not tested

## Credits & license

Code: **MIT** (see `LICENSE`). Built by an AI agent — see **`AI_DISCLOSURE.md`**.
Protocol documentation: Martin Korth (GBATEK / nocash); DSWifi DL by Antonio Niño Díaz
(MIT); FIX94's wii-ds-rom-sender. Web flasher: esp-web-tools / esptool-js (Apache-2.0),
lzo1x (MIT). Big thanks to the DS homebrew scene for keeping this
hardware alive.
