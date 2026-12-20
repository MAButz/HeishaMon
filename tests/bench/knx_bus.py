#!/usr/bin/env python3
"""A minimal KNXnet/IP routing device for bench tests: watch the bus, write and read group addresses.

  python3 tests/bench/knx_bus.py monitor 60                watch for 60 seconds
  python3 tests/bench/knx_bus.py write 1/1/1 1.001 1       send a GroupValueWrite
  python3 tests/bench/knx_bus.py read 1/0/3 9.001          send a GroupValueRead, print the answer

Options: --group <multicast group> (default 224.0.23.12), --interface <local ip> (default: the address used to reach --device or the default
route), --source <individual address> (default 1.1.240), --wait <seconds> after write/read.
The telegrams are built from the KNX specification, not with the stack of the firmware.
"""
import argparse
import socket
import struct
import sys
import time

GROUP, PORT = "224.0.23.12", 3671  # --group selects another multicast group


def ga_to_int(text):
    main, middle, sub = (int(part) for part in text.split("/"))
    return main << 11 | middle << 8 | sub


def ga_to_text(value):
    return f"{value >> 11}/{value >> 8 & 7}/{value & 255}"


def pa_to_int(text):
    area, line, device = (int(part) for part in text.split("."))
    return area << 12 | line << 8 | device


def pa_to_text(value):
    return f"{value >> 12}.{value >> 8 & 15}.{value & 255}"


def encode(dpt, text):
    """Returns (payload bytes, fits in the six bits of the APCI byte)."""
    main = int(dpt.split(".")[0])
    value = float(text)
    if main in (1, 2, 3):
        return bytes([int(value) & 0x3F]), True
    if dpt == "5.001":
        return bytes([round(value * 255 / 100)]), False
    if main == 5:
        return bytes([int(value)]), False
    if main == 6:
        return struct.pack(">b", int(value)), False
    if main == 7:
        return struct.pack(">H", int(value)), False
    if main == 8:
        return struct.pack(">h", int(value)), False
    if main == 9:
        mantissa, exponent = round(value * 100), 0
        while not -2048 <= mantissa <= 2047:
            mantissa, exponent = round(mantissa / 2), exponent + 1
        return struct.pack(">H", (0x8000 if mantissa < 0 else 0) | exponent << 11 | (mantissa & 0x7FF)), False
    if main == 12:
        return struct.pack(">I", int(value)), False
    if main == 13:
        return struct.pack(">i", int(value)), False
    if main == 14:
        return struct.pack(">f", value), False
    raise SystemExit(f"datapoint type {dpt} is not supported here")


def decode(dpt, data):
    main = int(dpt.split(".")[0])
    try:
        if main in (1, 2, 3):
            return str(data[0] & 0x3F)
        if dpt == "5.001":
            return f"{data[0] * 100 / 255:.1f}"
        if main == 5:
            return str(data[0])
        if main == 6:
            return str(struct.unpack(">b", data)[0])
        if main == 7:
            return str(struct.unpack(">H", data)[0])
        if main == 8:
            return str(struct.unpack(">h", data)[0])
        if main == 9:
            raw = struct.unpack(">H", data)[0]
            mantissa = (raw & 0x7FF) - (2048 if raw & 0x8000 else 0)
            return f"{mantissa * (1 << (raw >> 11 & 15)) / 100:.2f}"
        if main == 12:
            return str(struct.unpack(">I", data)[0])
        if main == 13:
            return str(struct.unpack(">i", data)[0])
        if main == 14:
            return f"{struct.unpack('>f', data)[0]:.6g}"
    except (struct.error, IndexError):
        pass
    return "?"


def telegram(source, group, service, payload=b"", small=False):
    """service: 0x00 read, 0x40 response, 0x80 write."""
    if small or not payload:
        apdu = bytes([0x00, service | (payload[0] if payload else 0)])
    else:
        apdu = bytes([0x00, service]) + payload
    cemi = bytes([0x29, 0x00, 0xBC, 0xE0]) + struct.pack(">HHB", source, group, len(apdu) - 1) + apdu
    return bytes([0x06, 0x10, 0x05, 0x30]) + struct.pack(">H", 6 + len(cemi)) + cemi


def parse(packet):
    """Returns (source, group address, service name, data bytes) of a routing indication, or None."""
    if len(packet) < 17 or packet[:4] != bytes([0x06, 0x10, 0x05, 0x30]) or packet[6] != 0x29:
        return None
    cemi = packet[6 + 2 + packet[7]:]
    if len(cemi) < 9 or not cemi[1] & 0x80:  # group addressed telegrams only
        return None
    source, group, length = struct.unpack(">HHB", cemi[2:7])
    apdu = cemi[7:8 + length]
    if len(apdu) < 2:
        return None
    service = {0x00: "read", 0x40: "response", 0x80: "write"}.get(apdu[1] & 0xC0 if not apdu[0] & 0x03 else -1)
    if service is None:
        return None
    data = bytes([apdu[1] & 0x3F]) if length == 1 else apdu[2:]
    return source, group, service, data


def open_socket(interface, group):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("", PORT))
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(group) + socket.inet_aton(interface))
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(interface))
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)
    return sock


def local_address(towards):
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.connect((towards, 9))
    address = probe.getsockname()[0]
    probe.close()
    return address


def listen(sock, seconds, types, only=None):
    """Print telegrams for some time; returns the data of the first response to 'only'."""
    end = time.monotonic() + seconds
    answer = None
    while True:
        remaining = end - time.monotonic()
        if remaining <= 0:
            return answer
        sock.settimeout(remaining)
        try:
            packet, sender = sock.recvfrom(1024)
        except socket.timeout:
            return answer
        parsed = parse(packet)
        if not parsed:
            continue
        source, group, service, data = parsed
        name = ga_to_text(group)
        value = f" = {decode(types[name], data)}" if name in types else ""
        print(f"{time.strftime('%H:%M:%S')} {sender[0]:<15} {pa_to_text(source):<9} {service:<8} {name:<8} {data.hex(' ')}{value}", flush=True)
        if only is not None and group == only and service == "response" and answer is None:
            answer = data
            end = min(end, time.monotonic() + 0.3)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("action", choices=["monitor", "write", "read"])
    parser.add_argument("arguments", nargs="*")
    parser.add_argument("--interface")
    parser.add_argument("--device", default="192.168.0.1", help="an address in the network of the KNX device")
    parser.add_argument("--group", default=GROUP, help="multicast group (bench test firmware: 239.23.12.1)")
    parser.add_argument("--source", default="1.1.240")
    parser.add_argument("--wait", type=float, default=3)
    parser.add_argument("--types", default="", help="for the monitor: ga=dpt,ga=dpt to show values")
    options = parser.parse_args()

    sock = open_socket(options.interface or local_address(options.device), options.group)
    source = pa_to_int(options.source)
    types = dict(item.split("=") for item in options.types.split(",") if item)
    if options.action == "monitor":
        listen(sock, float(options.arguments[0]) if options.arguments else 3600, types)
    elif options.action == "write":
        group, dpt, value = options.arguments
        payload, small = encode(dpt, value)
        sock.sendto(telegram(source, ga_to_int(group), 0x80, payload, small), (options.group, PORT))
        listen(sock, options.wait, types)
    else:
        group, dpt = options.arguments
        sock.sendto(telegram(source, ga_to_int(group), 0x00), (options.group, PORT))
        answer = listen(sock, options.wait, {**types, group: dpt}, ga_to_int(group))
        if answer is None:
            print("no answer")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
