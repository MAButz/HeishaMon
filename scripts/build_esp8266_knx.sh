#!/usr/bin/env bash
# ESP8266 (small PCB) firmware with KNX support (thelsing/knx stack, KNXnet/IP routing).
# Needs the thelsing/knx library, see KNX.md ("Building").
KNX_FLAGS="-DUSE_KNX -DMASK_VERSION=0x57B0 -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE -DKNX_NO_PRINT -DSMALL_GROUPOBJECT"
cd HeishaMon
arduino-cli compile --output-dir . \
  --fqbn=esp8266:esp8266:d1_mini:xtal=160,vt=flash,ssl=basic,mmu=3216,non32xfer=fast,eesz=4M2M,ip=lm2f,dbg=Disabled,lvl=None____,wipe=none,baud=921600 \
  --build-property "compiler.cpp.extra_flags=$KNX_FLAGS" \
  --build-property "compiler.c.extra_flags=$KNX_FLAGS" \
  --warnings=none --verbose HeishaMon.ino
