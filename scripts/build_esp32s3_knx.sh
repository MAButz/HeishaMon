#!/usr/bin/env bash
# ESP32-S3 (large PCB) firmware with KNX support (thelsing/knx stack, KNXnet/IP routing).
# Needs the thelsing/knx library, see KNX.md ("Building").
KNX_FLAGS="-DUSE_KNX -DMASK_VERSION=0x57B0 -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE -DKNX_NO_PRINT -DSMALL_GROUPOBJECT"
cd HeishaMon
# build.defines is the esp32 core's hook for extra defines (its compiler.*.extra_flags are in use)
arduino-cli compile --output-dir . \
  --fqbn=esp32:esp32:esp32s3:CDCOnBoot=cdc,PSRAM=enabled,PartitionScheme=min_spiffs \
  --build-property "build.defines=$KNX_FLAGS" \
  --warnings=none --verbose HeishaMon.ino
