# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Host tests for the read-only MCUboot entry probe."""

import base64
import binascii
import struct
import time
import unittest

import cbor2

import board


def response(command, seq, payload):
    body = cbor2.dumps(payload)
    msg = board.HEADER.pack(1, 0, len(body), 1, seq, command) + body
    return struct.pack(">H", len(msg) + 2) + msg + struct.pack(">H", binascii.crc_hqx(msg, 0))


class Port:
    def __init__(self, replies):
        self.replies = iter(replies)
        self.commands = []
        self.buffer = b""

    def write(self, data):
        raw = base64.b64decode(data[2:-1], validate=True)
        assert data.startswith(board.START) and data.endswith(b"\n")
        assert binascii.crc_hqx(raw[2:], 0) == 0
        op, _, _, group, seq, cmd = board.HEADER.unpack_from(raw, 2)
        assert op == 0 and group == 1
        self.commands.append(cmd)
        packet = response(cmd, seq, next(self.replies))
        self.buffer = b"log" + board.START + base64.b64encode(packet[:12]) + b"\r\n"
        self.buffer += board.CONTINUE + base64.b64encode(packet[12:]) + b"\n"

    @property
    def in_waiting(self):
        return min(5, len(self.buffer))

    def read(self, size):
        data, self.buffer = self.buffer[:size], self.buffer[size:]
        return data


class TestProbe(unittest.TestCase):
    def test_dual_slot(self):
        port = Port([{"images": [{"slots": [{"slot": 0}, {"slot": 1}]}]}])
        self.assertEqual(board.probe(port, time.monotonic() + 1), [0, 1])
        self.assertEqual(port.commands, [6])

    def test_application_echo_before_reset(self):
        class EchoPort(Port):
            def write(self, data):
                super().write(data)
                self.buffer = data + self.buffer

        port = EchoPort([{"images": [{"slots": [{"slot": 0}, {"slot": 1}]}]}])
        self.assertEqual(board.probe(port, time.monotonic() + 1), [0, 1])

    def test_single_slot(self):
        port = Port([{"rc": 8}, {"images": [{"slot": 0}]}])
        self.assertEqual(board.probe(port, time.monotonic() + 1), [0])
        self.assertEqual(port.commands, [6, 0])

    def test_reject_bad_reply(self):
        data = response(6, 1, {"images": []})
        self.assertIsNone(board.decode(data[:-1], 6, 1))
        with self.assertRaises(ValueError):
            board.decode(data[:-1] + bytes([data[-1] ^ 1]), 6, 1)
        with self.assertRaises(ValueError):
            board.decode(data, 6, 2)
        with self.assertRaises(ValueError):
            board.probe(Port([{"images": []}]), time.monotonic() + 1)


if __name__ == "__main__":
    unittest.main()
