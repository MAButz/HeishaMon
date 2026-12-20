#!/usr/bin/env python3
"""A Panasonic heat pump on a serial port, for bench tests of a real HeishaMon board.

Answers the queries of HeishaMon (CN-CNT protocol, 9600 baud 8E1) with the main data block
and applies the commands it gets to that block, so a value that was set reads back changed.
No real heat pump is involved.

  python3 tests/bench/heatpump_mock.py COM8
  python3 tests/bench/heatpump_mock.py COM8 --control mock.txt --log mock.log

The board must be built with -DHEISHAMON_HEATPUMP_ON_USB (ESP8266), which keeps the heat
pump serial on the USB port instead of swapping it to GPIO13/GPIO15.

--control FILE  a text file that is read again whenever it changes. Lines "<byte>=<hex>"
                overwrite bytes of the data block (positions as in ProtocolByteDecrypt.md),
                for example "143=A9" for a main outlet temperature of 41 degrees.

The model is deliberately small: a command byte of zero means "no change", flag bytes are
merged field by field, value bytes are copied. A forced hot water charge ends by itself
after --dhw-seconds and is refused while the heat pump is off or in a mode without hot
water. Needs pyserial.
"""
import argparse
import os
import sys
import time

import serial

# The answer example of ProtocolByteDecrypt.md (203 bytes, last one is the checksum).
TEMPLATE = bytes.fromhex("""
71 c8 01 10 56 55 62 49 00 05 00 00 00 00 00 00 00 00 00 00 19 15 11 55 16 5e 55 05 09 00 00 00
00 00 00 00 00 00 80 8f 80 8a b2 71 71 97 99 00 00 00 00 00 00 00 00 00 00 00 80 85 15 8a 85 85
d0 7b 78 1f 7e 1f 1f 79 79 8d 8d 9e 96 71 8f b7 a3 7b 8f 8e 85 80 8f 8a 94 9e 8a 8a 94 9e 82 90
8b 05 65 78 c1 0b 00 00 00 00 00 00 00 00 55 56 55 21 53 15 5a 05 12 12 19 00 00 00 00 00 00 00
00 e2 ce 0d 71 81 72 ce 0c 92 81 b0 00 aa 7c ab b0 32 32 9c b6 32 32 32 80 b7 af cd 9a ac 79 80
77 80 ff 91 01 29 59 00 00 3b 0b 1c 51 59 01 36 79 01 01 c3 02 00 dd 02 00 05 00 00 01 00 00 06
01 01 01 01 01 0a 14 00 00 00 77
""")

# Bit fields of the flag bytes; every other byte below FIRST_VALUE_BYTE is split in 2-bit fields.
FIELDS = {6: (0x3F, 0xC0), 7: (0x07, 0x38, 0xC0)}
PAIRS = (0x03, 0x0C, 0x30, 0xC0)
FIRST_VALUE_BYTE = 38
MOMENTARY = (8,)  # force defrost, force sterilization, reset: nothing to keep
HOT_WATER_MODES = (33, 34, 35, 41, 42)  # operating modes with hot water (byte 6, low six bits)


def checksum(frame):
    return (256 - sum(frame)) & 0xFF


def log(out, text):
    line = time.strftime("%H:%M:%S ") + text
    print(line, flush=True)
    if out:
        out.write(line + "\n")
        out.flush()


class HeatPump:
    def __init__(self, dhw_seconds):
        self.block = bytearray(TEMPLATE[:-1])
        self.dhw_seconds = dhw_seconds
        self.dhw_until = None

    def answer(self):
        return bytes(self.block) + bytes([checksum(self.block)])

    def is_on(self):
        return self.block[4] & 0x03 == 0x02

    def force_dhw(self, on):
        self.block[4] = (self.block[4] & 0x3F) | (0x80 if on else 0x40)
        self.dhw_until = time.monotonic() + self.dhw_seconds if on else None

    def apply(self, command):
        """Returns a description of what the command changed."""
        changes = []
        for position in range(4, len(command) - 1):
            value = command[position]
            if value == 0:
                continue
            if position in MOMENTARY:
                changes.append(f"byte {position}: trigger {value:02X} (ignored)")
                continue
            old = self.block[position]
            if position >= FIRST_VALUE_BYTE:
                new = value
            else:
                new = old
                for mask in FIELDS.get(position, PAIRS):
                    if value & mask:
                        new = (new & ~mask) | (value & mask)
            self.block[position] = new & 0xFF
            changes.append(f"byte {position}: {old:02X} -> {new & 0xFF:02X}")
        if command[4] & 0xC0:
            wanted = command[4] & 0xC0 == 0x80
            possible = self.is_on() and (self.block[6] & 0x3F) in HOT_WATER_MODES
            self.force_dhw(wanted and possible)
            if wanted and not possible:
                changes.append("hot water charge refused (off, or mode without hot water)")
            elif wanted:
                changes.append(f"hot water charge started, ends in {self.dhw_seconds} s")
        if not self.is_on() and self.dhw_until:
            self.force_dhw(False)
        return changes

    def tick(self):
        if self.dhw_until and time.monotonic() >= self.dhw_until:
            self.force_dhw(False)
            return "hot water charge finished"
        return None


def read_control(path, pump, out):
    with open(path, encoding="utf-8") as control:
        for line in control:
            line = line.split("#")[0].strip()
            if not line:
                continue
            try:
                position, value = line.split("=")
                position, value = int(position), int(value, 16)
                if not (4 <= position < len(pump.block) and 0 <= value <= 255):
                    raise ValueError
            except ValueError:
                log(out, f"control: cannot use '{line}'")
                continue
            if pump.block[position] != value:
                log(out, f"control: byte {position}: {pump.block[position]:02X} -> {value:02X}")
                pump.block[position] = value


def frames(buffer):
    """Take the complete, valid frames out of the receive buffer (boot messages of the board
    and half frames are skipped byte by byte)."""
    while len(buffer) >= 4:
        if buffer[0] not in (0x71, 0xF1, 0x31) or buffer[2] != 0x01:
            del buffer[0]
            continue
        length = buffer[1] + 3
        if len(buffer) < length:
            return
        if sum(buffer[:length]) & 0xFF:
            del buffer[0]
            continue
        yield bytes(buffer[:length])
        del buffer[:length]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("port")
    parser.add_argument("--control", help="file with <byte>=<hex> lines, applied whenever it changes")
    parser.add_argument("--log", help="also write the log to this file")
    parser.add_argument("--dhw-seconds", type=int, default=90, help="length of a forced hot water charge")
    parser.add_argument("--seconds", type=int, default=0, help="stop after this time (0: run until Ctrl-C)")
    arguments = parser.parse_args()

    out = open(arguments.log, "a", encoding="utf-8") if arguments.log else None
    pump = HeatPump(arguments.dhw_seconds)
    port = serial.Serial()
    port.port, port.baudrate, port.parity, port.timeout = arguments.port, 9600, serial.PARITY_EVEN, 0.1
    port.dtr = port.rts = False  # do not hold a NodeMCU style board in reset or flash mode
    port.open()
    log(out, f"heat pump mock on {arguments.port}, 9600 8E1")

    buffer = bytearray()
    last_data = time.monotonic()
    control_time = None
    queries = 0
    end = time.monotonic() + arguments.seconds if arguments.seconds else None
    try:
        while end is None or time.monotonic() < end:
            received = port.read(256)
            now = time.monotonic()
            if received:
                buffer += received
                last_data = now
            elif buffer and now - last_data > 1:
                buffer.clear()  # leftovers of a frame that never completed
            if arguments.control and os.path.isfile(arguments.control):
                changed = os.path.getmtime(arguments.control)
                if changed != control_time:
                    control_time = changed
                    read_control(arguments.control, pump, out)
            event = pump.tick()
            if event:
                log(out, event)
            for frame in frames(buffer):
                if frame[0] == 0x31:
                    log(out, "initial query (no answer, like a J series heat pump)")
                elif frame[3] == 0x10 and frame[0] == 0x71:
                    queries += 1
                    if queries == 1 or queries % 20 == 0:
                        log(out, f"query {queries} answered")
                    port.write(pump.answer())
                elif frame[3] == 0x10 and frame[0] == 0xF1:
                    for change in pump.apply(frame) or ["command without content"]:
                        log(out, "command: " + change)
                    port.write(pump.answer())
                else:
                    log(out, "not answered: " + frame[:8].hex(" "))
    except KeyboardInterrupt:
        pass
    finally:
        port.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
