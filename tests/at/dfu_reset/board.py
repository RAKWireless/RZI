# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Probe MCUboot on reset. Read-only SMP, no upload or reset command."""

import argparse
import base64
import binascii
import struct
import time

import cbor2
import serial

START = b"\x06\x09"
CONTINUE = b"\x04\x14"
HEADER = struct.Struct(">BBHHBB")
SLOT_INFO = 6
IMAGE_LIST = 0
NOT_SUPPORTED = 8


def request(command, seq):
    body = cbor2.dumps({})
    msg = HEADER.pack(0, 0, len(body), 1, seq, command) + body
    raw = struct.pack(">H", len(msg) + 2) + msg + struct.pack(">H", binascii.crc_hqx(msg, 0))
    return START + base64.b64encode(raw) + b"\n"


def decode(packet, command, seq):
    size = int.from_bytes(packet[:2], "big")
    if len(packet) < size + 2:
        return None
    msg = packet[2:]
    if len(msg) != size or size < HEADER.size + 2 or binascii.crc_hqx(msg, 0):
        raise ValueError("Bad SMP length or CRC")
    op, _, n, group, actual_seq, cmd = HEADER.unpack_from(msg)
    if (op & 7, n, group, actual_seq, cmd) != (1, size - HEADER.size - 2, 1, seq, command):
        raise ValueError("Unexpected SMP response")
    return cbor2.loads(msg[HEADER.size : -2])


def probe(port, deadline):
    # Slot Info is fast even when a full image hash takes several seconds.
    command, seq = SLOT_INFO, 1
    next_send = 0
    packet = line = b""
    while time.monotonic() < deadline:
        if time.monotonic() >= next_send:
            port.write(request(command, seq))
            next_send = time.monotonic() + 0.25 if command == SLOT_INFO else deadline
        line += port.read(port.in_waiting or 1)
        while b"\n" in line:
            data, line = line.split(b"\n", 1)
            data = data.rstrip(b"\r")
            # A live AT port may echo the probe before the user presses RESET.
            if data.endswith(request(command, seq).rstrip(b"\n")):
                continue
            if START in data:
                packet = base64.b64decode(data.rsplit(START, 1)[1], validate=True)
            elif packet and data.startswith(CONTINUE):
                packet += base64.b64decode(data[2:], validate=True)
            else:
                continue
            reply = decode(packet, command, seq)
            if reply is None:
                continue
            if command == SLOT_INFO and reply.get("rc") == NOT_SUPPORTED:
                # The single-slot build omits Slot Info to save boot flash.
                command, seq = IMAGE_LIST, 2
                packet = b""
                next_send = 0
                continue
            images = reply.get("images")
            if not images:
                raise ValueError(f"No images in SMP reply: {reply}")
            slots = images[0].get("slots") if command == SLOT_INFO else images
            if not slots or not any(s.get("slot") == 0 and not s.get("rc") for s in slots):
                raise ValueError("No readable primary slot")
            return [item["slot"] for item in slots if not item.get("rc")]


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("port", help="MCUboot serial port, e.g. COM8 or /dev/ttyACM0")
    args = parser.parse_args()
    print("Press RESET within 15 s. Waiting for MCUboot SMP...", flush=True)
    deadline = time.monotonic() + 15
    last_error = None
    while time.monotonic() < deadline:
        try:
            with serial.Serial(args.port, 115200, timeout=0.02, write_timeout=0.3) as port:
                port.reset_input_buffer()
                slots = probe(port, deadline)
            if slots:
                print(f"MCUboot responded, slots {slots}. Port released for the SMP client.")
                return
        except serial.SerialException as exc:
            # Native CDC disappears and re-enumerates on reset.
            last_error = exc
            time.sleep(0.025)
    raise SystemExit(
        f"No MCUboot reply on {args.port}. Check the port and reset timing."
        + (f" Last port error: {last_error}" if last_error else "")
    )


if __name__ == "__main__":
    main()
