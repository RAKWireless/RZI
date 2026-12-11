# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Check physical UART DFU entry on USB-UART boards without uploading an image."""

import argparse
import base64
import binascii
import struct
import time

import cbor2
import serial


DFU_REQUEST = b"RZI-DFU"


def expect_at(port):
    port.reset_input_buffer()
    for _ in range(3):
        port.write(b"\r\nAT\r\n")
        if b"OK" in port.read_until(b"OK"):
            return
    raise RuntimeError("No AT OK at 115200")


def read_images(port, seq):
    body = cbor2.dumps({})
    smp = struct.pack(">BBHHBB", 0, 0, len(body), 1, seq, 0) + body
    framed = struct.pack(">H", len(smp) + 2) + smp + struct.pack(">H", binascii.crc_hqx(smp, 0))
    start, continuation = b"\x06\x09", b"\x04\x14"
    request = start + base64.b64encode(framed) + b"\n"
    deadline = time.monotonic() + 6
    while time.monotonic() < deadline:
        port.write(request)
        packet = b""
        while time.monotonic() < deadline:
            line = port.readline().rstrip(b"\r\n")
            if not line:
                break
            if line.startswith(start):
                packet = base64.b64decode(line[2:], validate=True)
            elif line.startswith(continuation) and packet:
                packet += base64.b64decode(line[2:], validate=True)
            if len(packet) < 2 or len(packet) < 2 + int.from_bytes(packet[:2], "big"):
                continue
            reply = packet[2:]
            if binascii.crc_hqx(reply, 0) != 0 or len(reply) < 10:
                raise ValueError("Bad SMP checksum or length")
            op, _, size, group, reply_seq, cmd = struct.unpack(">BBHHBB", reply[:8])
            if (op & 7, group, reply_seq, cmd, size) != (1, 1, seq, 0, len(reply) - 10):
                raise ValueError("Unexpected SMP response")
            images = cbor2.loads(reply[8:-2])["images"]
            if not images:
                raise ValueError("Empty image list")
            return [(image["slot"], image["version"]) for image in images]
    raise RuntimeError("MCUboot did not answer image list at 115200")


def expect_blinky(port):
    port.reset_input_buffer()
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        if port.readline().strip() in (b"LED state: ON", b"LED state: OFF"):
            return
    raise RuntimeError("No blinky heartbeat at 115200")


def send_at_baud(port, baud, payload):
    port.baudrate = baud
    time.sleep(0.020)
    port.write(payload)
    port.flush()
    # Some bridges finish shifting the bytes after the host write has drained.
    time.sleep(len(payload) * 10 / baud + 0.050)
    port.baudrate = 115200


def enter_recovery(port):
    port.reset_input_buffer()
    send_at_baud(port, 1200, DFU_REQUEST)
    time.sleep(0.5)
    print(f"MCUboot SMP images: {read_images(port, 1)}", flush=True)


def run(port_name, application, enter_only):
    expect_application = expect_blinky if application == "blinky" else expect_at
    with serial.Serial(port_name, 115200, timeout=0.5) as port:
        if enter_only:
            enter_recovery(port)
            return
        expect_application(port)
        for baud in (1200, 2400, 4800, 115200):
            send_at_baud(port, baud, b"at+njs=?\r\n")
            expect_application(port)
            if baud != 1200:
                send_at_baud(port, baud, DFU_REQUEST)
                expect_application(port)
            print(f"PASS: ordinary traffic at {baud}, {application} still running", flush=True)
        for payload in (b"", b"\x00", b"\xff", b"\x55", DFU_REQUEST[:-1], b"RZI-DFX", b"UURZI-DFU"):
            send_at_baud(port, 1200, payload)
            expect_application(port)
        print("PASS: idle, single bytes, partial, corrupt and old prefixed requests", flush=True)
        enter_recovery(port)
        # Let MCUboot return to slot0 without more SMP traffic.
        time.sleep(40)
        expect_application(port)
        print(f"PASS: {application} resumed after DFU timeout", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("port")
    parser.add_argument("--app", choices=["at", "blinky"], default="at")
    parser.add_argument(
        "--enter-only",
        action="store_true",
        help="request recovery, verify the SMP reply and release the port",
    )
    args = parser.parse_args()
    run(args.port, args.app, args.enter_only)
