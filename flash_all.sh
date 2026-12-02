#!/bin/bash
# Flash Kaiku over USB. Run from the build directory (or pass the dir as $2).
#
#   ./flash_all.sh /dev/ttyACM0 [build]
#
# otadata is included on purpose: after an OTA the box boots from the other
# slot, and without resetting otadata a write to 0x30000 would land in the
# inactive one.

set -e

PORT=${1:-/dev/ttyACM0}
DIR=${2:-.}

python -m esptool --chip esp32s3 -p "$PORT" -b 460800 \
  --before default_reset --after hard_reset --no-stub \
  write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m \
  0x0 "$DIR/bootloader/bootloader.bin" \
  0x8000 "$DIR/partition_table/partition-table.bin" \
  0x1e000 "$DIR/ota_data_initial.bin" \
  0x30000 "$DIR/Kaiku.bin" \
  0x430000 "$DIR/webapp.bin"
