# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Exercise the serial updater without a connected board."""

import base64
import binascii
import hashlib
import importlib.util
import struct
import unittest
from pathlib import Path
from unittest.mock import Mock, call, patch

SCRIPT = Path(__file__).resolve().parents[1] / "dfu" / "at-dfu.py"
spec = importlib.util.spec_from_file_location("at_dfu", SCRIPT)
dfu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dfu)


def firmware():
    payload = b"rak3372_f\0AT+HWMODEL=\0AT+VER=\0" + bytes(950)
    data = struct.pack("<IIHHI", 0x96F3B83D, 0, 1024, 0, len(payload)).ljust(1024, b"\0") + payload
    digest = hashlib.sha256(data).digest()
    tlvs = struct.pack("<HH", 0x10, 32) + digest + struct.pack("<HH", 0x20, 256) + bytes(256)
    return data + struct.pack("<HH", 0x6907, len(tlvs) + 4) + tlvs


class SerialTests(unittest.TestCase):
    def test_fragments_and_crc(self):
        body = dfu.cbor2.dumps({"pad": bytes(300)})
        msg = dfu.HEADER.pack(1, 0, len(body), 1, 1, 6) + body
        frames = list(dfu.frames(msg))
        self.assertTrue(frames[0].startswith(dfu.START))
        self.assertTrue(all(f.startswith(dfu.CONTINUE) for f in frames[1:]))
        self.assertTrue(all(len(f) <= 128 for f in frames))
        raw = b"".join(base64.b64decode(f[2:]) for f in frames)
        self.assertEqual(len(raw) - 2, int.from_bytes(raw[:2], "big"))
        self.assertEqual(binascii.crc_hqx(raw[2:], 0), 0)
        port = Mock()
        port.read_until.side_effect = frames
        self.assertEqual(dfu.Manager(port).request(1, 6), {"pad": bytes(300)})
        port.read_until.side_effect = [
            *frames[:-1],
            dfu.CONTINUE + base64.b64encode(bytes(len(raw) % 90)) + b"\n",
        ]
        with self.assertRaises(ValueError):
            dfu.Manager(port).request(1, 6)

    @patch("time.sleep")
    def test_atz_does_not_wait_for_ok(self, sleep):
        port = Mock(baudrate=9600)
        port.read_until.side_effect = [b"AT+HWMODEL=rak3372_f\r\n", b"OK\r\n"]
        manager = dfu.Manager(port)
        slots = [{"slot": 0, "size": 212992}, {"slot": 1, "size": 212992, "upload_image_id": 2}]
        manager.request = Mock(
            side_effect=[TimeoutError(), {"images": [{"slots": slots, "max_image_size": 210448}]}]
        )
        self.assertEqual(manager.enter("atz"), 210448)
        self.assertEqual(port.write.call_args_list, [call(b"AT+HWMODEL=?\r\n"), call(b"ATZ\r\n")])
        self.assertEqual(port.baudrate, 115200)

    def test_wrong_board(self):
        port = Mock()
        port.read_until.side_effect = [b"AT+HWMODEL=rak3172\r\n", b"OK\r\n"]
        with self.assertRaises(ValueError):
            dfu.Manager(port).enter("atz")
        port.write.assert_called_once_with(b"AT+HWMODEL=?\r\n")

    def test_secondary_upload_and_retry(self):
        manager = dfu.Manager(Mock())
        manager.request = Mock(side_effect=[TimeoutError(), {"off": 360}, {"off": 362}])
        manager.upload(bytes(362))
        first, retry, last = manager.request.call_args_list
        self.assertEqual(first, retry)
        self.assertEqual(first.args[2]["len"], 362)
        self.assertEqual(last.args[2], {"image": 2, "off": 360, "data": bytes(2)})
        manager.request = Mock(return_value={"off": 1})
        with self.assertRaises(ValueError):
            manager.upload(bytes(362))


class UpdateTests(unittest.TestCase):
    def setUp(self):
        self.mgr = Mock()
        self.mgr.enter.return_value = 210448
        self.image = firmware()
        self.target = dfu.image_hash(self.image)
        self.original = {"confirmed": True, "hash": bytes(32)}

    def test_damaged_image_before_reboot(self):
        bad = bytearray(self.image)
        bad[1100] ^= 1
        for image in [bad, self.image[:-1], bytes(1024)]:
            with self.assertRaises(ValueError):
                dfu.run(self.mgr, "atz", image)
        self.mgr.enter.assert_not_called()

    def test_pending_or_unconfirmed(self):
        for slots in [{0: self.original, 1: {"pending": True}}, {0: {"confirmed": False}}]:
            self.mgr.images.return_value = slots
            with self.assertRaises(ValueError):
                dfu.run(self.mgr, "atz", self.image)
        self.mgr.upload.assert_not_called()
        self.mgr.request.assert_not_called()

    def test_probe_and_same_hash_do_not_write(self):
        self.mgr.images.return_value = {0: {"hash": self.target, "confirmed": True}}
        dfu.run(self.mgr, "atz", None)
        dfu.run(self.mgr, "atz", self.image)
        self.mgr.upload.assert_not_called()
        self.mgr.request.assert_not_called()

    def test_wrong_secondary_hash(self):
        self.mgr.images.return_value = {0: self.original, 1: {"hash": bytes(32)}}
        with self.assertRaises(ValueError):
            dfu.run(self.mgr, "atz", self.image)
        self.mgr.request.assert_not_called()

    def test_verify_the_actual_primary_after_reboot(self):
        for active in [self.target, bytes(32)]:
            mgr = Mock()
            mgr.enter.return_value = 210448
            mgr.images.side_effect = [
                {0: self.original},
                {0: self.original, 1: {"hash": self.target}},
                {1: {"hash": self.target, "pending": True}},
                {0: {"hash": active, "confirmed": True}},
            ]
            if active == self.target:
                dfu.run(mgr, "reset", self.image)
                self.assertEqual(mgr.reset.call_count, 2)
            else:
                with self.assertRaises(ValueError):
                    dfu.run(mgr, "reset", self.image)
            mgr.request.assert_called_once_with(1, 0, {"hash": self.target, "confirm": False})
            self.assertEqual(mgr.enter.call_args_list, [call("reset"), call("atz")])


if __name__ == "__main__":
    unittest.main()
