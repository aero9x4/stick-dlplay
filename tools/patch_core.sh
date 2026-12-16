#!/usr/bin/env bash
# patch_core.sh — REQUIRED once per machine before `arduino-cli compile` will
# produce working firmware.
#
# esp-idf's wifi library only lets esp_wifi_80211_tx() send a few frame types
# (beacon/probe/action/data) and returns ESP_ERR_INVALID_ARG (258) for auth and
# assoc frames. The check, ieee80211_raw_frame_sanity_check(), lives in
# libnet80211.a. This script weakens that symbol with objcopy so the sketch's
# own strong definition (return 0) wins at link time.
#
# uses: the xtensa-esp32s3-elf-objcopy from the esp32 arduino core tools.
set -euo pipefail
LIBS=$(ls -d ~/Library/Arduino15/packages/esp32/tools/esp32s3-libs/*/lib 2>/dev/null | tail -1 \
       || ls -d ~/.arduino15/packages/esp32/tools/esp32s3-libs/*/lib | tail -1)
OBJ=$(ls ~/Library/Arduino15/packages/esp32/tools/esp-x32/*/bin/xtensa-esp32s3-elf-objcopy 2>/dev/null | tail -1 \
      || ls ~/.arduino15/packages/esp32/tools/esp-x32/*/bin/xtensa-esp32s3-elf-objcopy | tail -1)
A="$LIBS/libnet80211.a"
[ -f "$A.orig" ] || cp "$A" "$A.orig"
if nm "$A" 2>/dev/null | grep -q " W ieee80211_raw_frame_sanity_check"; then
  echo "already patched: $A"; exit 0
fi
"$OBJ" --weaken-symbol=ieee80211_raw_frame_sanity_check "$A" "$A.weak"
mv "$A.weak" "$A"
echo "patched $A  (backup at $A.orig)"
