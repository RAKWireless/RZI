# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Update the RAK3372-F AT sample over MCUboot serial SMP, or probe without writing."""

import argparse
import base64
import binascii
import hashlib
import struct
import sys
import time
from pathlib import Path

import cbor2
import serial

HEADER = struct.Struct(">BBHHBB")
START = b"\x06\x09"
CONTINUE = b"\x04\x14"
SLOT_SIZE = 208 * 1024
SMP_BAUD = 115200


def image_hash(data):
    """Check the sample layout and MCUboot TLVs. MCUboot authenticates the signature."""
    if not 1024 < len(data) <= SLOT_SIZE or data[:4] != bytes.fromhex("3db8f396"):
        raise ValueError("Expected zephyr.signed.bin, not a merged HEX or raw binary")
    header, protected, size = struct.unpack_from("<HHI", data, 8)
    end = header + size + protected
    if header != 1024 or end + 4 > len(data):
        raise ValueError("Invalid RAK3372-F image layout")
    if not all(tag in data[header:end] for tag in (b"rak3372_f", b"AT+HWMODEL=", b"AT+VER=")):
        raise ValueError("Expected an AT image for rak3372_f/stm32wle5xx")
    magic, length = struct.unpack_from("<HH", data, end)
    if magic != 0x6907 or end + length != len(data):
        raise ValueError("Expected an unpadded MCUboot image with regular TLVs")
    digest = hashlib.sha256(data[:end]).digest()
    offset = end + 4
    hashed = signed = False
    while offset < len(data):
        kind, size = struct.unpack_from("<HH", data, offset)
        offset += 4
        if offset + size > len(data):
            raise ValueError("Truncated TLV")
        if kind == 0x10:
            hashed = data[offset : offset + size] == digest
        if kind == 0x20 and size == 256:  # RSA-2048 PSS, the board default
            signed = True
        offset += size
    if not hashed or not signed:
        raise ValueError("Missing RSA-2048 signature or invalid SHA-256 TLV")
    return digest


def frames(message):
    raw = struct.pack(">H", len(message) + 2) + message
    raw += struct.pack(">H", binascii.crc_hqx(message, 0))
    # 90 bytes encode to 120 characters, leaving room for framing on 128-byte lines.
    for pos in range(0, len(raw), 90):
        yield (CONTINUE if pos else START) + base64.b64encode(raw[pos : pos + 90]) + b"\n"


class Manager:
    def __init__(self, port):
        self.port = port
        self.seq = 0
        self.at_baud = port.baudrate

    def request(self, group, cmd, payload=None, timeout=12):
        op = 0 if payload is None else 2
        self.seq = (self.seq + 1) % 256
        body = cbor2.dumps(payload or {})
        header = HEADER.pack(op, 0, len(body), group, self.seq, cmd)
        for line in frames(header + body):
            self.port.write(line)

        deadline = time.monotonic() + timeout
        packet = b""
        while time.monotonic() < deadline:
            line = self.port.read_until(b"\n", 256).rstrip(b"\r\n")
            if START in line:
                packet = base64.b64decode(line.rsplit(START, 1)[1], validate=True)
            elif packet and line.startswith(CONTINUE):
                packet += base64.b64decode(line[2:], validate=True)
            else:
                continue
            length = int.from_bytes(packet[:2], "big")
            if len(packet) < length + 2:
                continue
            msg, packet = packet[2:], b""
            if len(msg) != length or length < 10 or binascii.crc_hqx(msg, 0):
                raise ValueError("Invalid SMP length or CRC")
            rx_op, _, size, g, seq, c = HEADER.unpack_from(msg)
            if (rx_op & 7, g, seq, c) != (op + 1, group, self.seq, cmd):
                continue  # Echo or a late reply to an earlier probe.
            if size != length - 10:
                raise ValueError("Invalid SMP payload length")
            reply = cbor2.loads(msg[8:-2])
            if not isinstance(reply, dict) or reply.get("rc") or reply.get("err"):
                raise ValueError(f"MCUboot rejected SMP group {group}, command {cmd}: {reply}")
            return reply
        raise TimeoutError(f"No SMP reply for group {group}, command {cmd}")

    def at(self, command, timeout=0.65):
        self.port.write(command + b"\r\n")
        deadline = time.monotonic() + timeout
        lines = []
        while time.monotonic() < deadline:
            line = self.port.read_until(b"\n", 256).strip()
            if line == b"OK":
                return lines
            if line.startswith(b"AT_") and line.endswith(b"ERROR"):
                raise ValueError(f"{command.decode()} rejected; check AT lock and firmware")
            if line and line != command:
                lines.append(line)
        raise TimeoutError(f"No OK for {command.decode()}")

    def enter(self, entry):
        self.port.reset_input_buffer()
        if entry == "reset":
            print("Press RESET now, or leave the board in recovery.", flush=True)
        else:
            try:
                model = self.at(b"AT+HWMODEL=?")
            except TimeoutError as err:
                raise TimeoutError("Check AT baud and port, or use --entry reset") from err
            if b"AT+HWMODEL=rak3372_f" not in model:
                raise ValueError("Expected an unlocked RAK3372-F AT application")
            if entry == "boot":
                self.at(b"AT+BOOT")
            else:
                # ATZ reboots immediately without OK. Keep the bridge open for the 500 ms window.
                self.port.write(b"ATZ\r\n")
                self.port.flush()
            time.sleep(0.12)
        self.port.baudrate = SMP_BAUD
        deadline = time.monotonic() + (180 if entry == "reset" else 5)
        while time.monotonic() < deadline:
            try:
                info = self.request(1, 6, timeout=0.2)["images"][0]
            except TimeoutError:
                continue
            slots = {s["slot"]: s for s in info["slots"] if not s.get("rc")}
            if (
                set(slots) != {0, 1}
                or slots[1].get("upload_image_id") != 2
                or any(s["size"] != SLOT_SIZE for s in slots.values())
            ):
                raise ValueError("Unexpected slot layout; refusing upload")
            return info["max_image_size"]
        raise TimeoutError("MCUboot not detected; check serial DFU support and LPUART1")

    def images(self):
        slots = {i["slot"]: i for i in self.request(1, 0)["images"]}
        for index, image in slots.items():
            flags = ", ".join(k for k, v in image.items() if v is True)
            print(f"slot{index} {image.get('hash', b'').hex()} {flags}", flush=True)
        return slots

    def upload(self, data):
        for offset in range(0, len(data), 360):
            chunk = data[offset : offset + 360]
            request = {"image": 2, "off": offset, "data": chunk}
            if not offset:
                request["len"] = len(data)
            for attempt in range(3):
                try:
                    reply = self.request(1, 1, request, timeout=12 if not offset else 2)
                    break
                except TimeoutError:
                    if attempt == 2:
                        raise
            if reply.get("off") != offset + len(chunk):
                raise ValueError(f"Unexpected upload offset at {offset}")
            if offset % 36000 == 0:
                print(f"Uploading slot1: {offset}/{len(data)}", flush=True)
        print(f"Uploaded {len(data)} bytes", flush=True)

    def reset(self):
        try:
            self.request(0, 5, {}, timeout=0.5)
        except TimeoutError:
            pass  # Some reset paths disconnect before the response drains.
        self.port.baudrate = self.at_baud

    def wait_at(self):
        time.sleep(1)  # Let the normal recovery window expire before sending ASCII.
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            try:
                lines = self.at(b"AT+VER=?")
            except TimeoutError:
                continue
            for line in lines:
                if line.startswith(b"AT+VER=") and line.endswith(b"_rak3372_f"):
                    print(line.decode("ascii"), flush=True)
                    return
        raise TimeoutError("No AT version after reset; check the application and baud rate")


def confirmed(slots):
    primary = slots.get(0, {})
    if not primary.get("confirmed") or len(primary.get("hash", b"")) != 32:
        raise ValueError("No confirmed primary image")
    if any(s.get("pending") or s.get("permanent") for s in slots.values()):
        raise ValueError("An update is already scheduled; refusing to overwrite it")
    return primary["hash"]


def run(mgr, entry, data):
    target = image_hash(data) if data is not None else None
    limit = mgr.enter(entry)
    slots = mgr.images()
    if target is None:
        mgr.reset()
        return
    original = confirmed(slots)
    if len(data) > limit:
        raise ValueError("Image exceeds the reported application limit")
    if original == target:
        print("Already installed")
    else:
        if slots.get(1, {}).get("hash") != target:
            mgr.upload(data)
            slots = mgr.images()
        if confirmed(slots) != original or slots[1]["hash"] != target:
            raise ValueError("Unexpected slot hashes after upload; trial not requested")
        mgr.request(1, 0, {"hash": target, "confirm": False})
        staged = mgr.images()[1]
        if staged["hash"] != target or not staged.get("pending") or staged.get("permanent"):
            raise ValueError("Trial state not verified")
        mgr.reset()
        mgr.wait_at()
        # A version string alone cannot distinguish two builds of the same release.
        mgr.enter("atz")
        if confirmed(mgr.images()) != target:
            raise ValueError("The requested image is not confirmed in slot0")
    mgr.reset()
    mgr.wait_at()
    print("Verified the installed AT image and version")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("port", help="AT UART, e.g. COM4 or /dev/ttyUSB0")
    parser.add_argument("image", nargs="?", type=Path, help="signed AT binary (replaces slot1)")
    parser.add_argument("--entry", choices=["atz", "boot", "reset"], default="atz")
    parser.add_argument("--baud", type=int, default=SMP_BAUD, help="current AT baud rate")
    args = parser.parse_args()
    try:
        data = args.image.read_bytes() if args.image else None
        with serial.Serial(args.port, args.baud, timeout=0.05, write_timeout=1) as port:
            run(Manager(port), args.entry, data)
    except (
        OSError,
        ValueError,
        KeyError,
        IndexError,
        TypeError,
        struct.error,
        cbor2.CBORDecodeError,
    ) as err:
        sys.exit(f"DFU failed: {err}")


if __name__ == "__main__":
    main()
