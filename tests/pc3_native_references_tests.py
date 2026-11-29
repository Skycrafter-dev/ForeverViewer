#!/usr/bin/env python3

import ctypes
import importlib.util
import pathlib
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
TOOLS = pathlib.Path(__file__).parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
SPEC = importlib.util.spec_from_file_location("pc3_references", TOOLS / "pc3_native_references.py")
pc3 = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pc3)


def chunk(identifier, payload):
    return struct.pack("<III", identifier, 0x534b4950, len(payload)) + payload


class Pc3ConfigTests(unittest.TestCase):
    def test_highest_config_preserves_unknown_and_private_chunks(self):
        lib = ctypes.CDLL("liblzo2.so.2")
        fields = {1: 32, 0x22: 28, 8: 12, 9: 16, 0xa: 8, 0x10: 4,
                  0x11: 4, 0x19: 4, 0x1b: 4, 0x1d: 4, 0x1e: 4, 0x21: 4}
        display = b"\0" * 4 + b"".join(chunk(0xb013000 + n, bytes(size)) for n, size in fields.items())
        display += chunk(0xb013055, b"unknown display words") + struct.pack("<I", 0xfacade01)
        private = chunk(0xb00504d, b"private fixture: must not change")
        original = private + chunk(0xb005034, bytes(28)) + chunk(0xb005020, display) + struct.pack("<I", 0xfacade01)
        encoded = ctypes.create_string_buffer(4096)
        size = ctypes.c_size_t(4096)
        self.assertEqual(lib.lzo1x_1_compress(original, len(original), encoded, ctypes.byref(size),
                                            ctypes.create_string_buffer(1024 * 1024)), 0)
        envelope = bytes.fromhex("4742580600425543520050000b00000000") + struct.pack("<II", 1, 0)
        with tempfile.TemporaryDirectory() as folder:
            source, target = [pathlib.Path(folder) / name for name in ("owner.Gbx", "pinned.Gbx")]
            source.write_bytes(envelope + struct.pack("<II", len(original), size.value) + encoded.raw[:size.value])
            before = source.read_bytes()
            pc3.highest_config(source, target)
            self.assertEqual(source.read_bytes(), before)
            data = target.read_bytes()
            length, compressed = struct.unpack_from("<II", data, 25)
            decoded = ctypes.create_string_buffer(length)
            size = ctypes.c_size_t(length)
            self.assertEqual(lib.lzo1x_decompress_safe(data[33:], compressed, decoded,
                                                      ctypes.byref(size), None), 0)
            self.assertEqual(data[:25], envelope)
            self.assertIn(private, decoded.raw)
            self.assertIn(b"unknown display words", decoded.raw)
            root = {identifier: decoded.raw[start:start + count]
                    for identifier, start, count in pc3.chunks(decoded.raw)}
            payloads = {identifier: root[0xb005020][start:start + count]
                        for identifier, start, count in pc3.chunks(root[0xb005020], 4)}
            self.assertEqual(struct.unpack("<7I", payloads[0xb013022]), (1, 1, 0, 3, 4, 5, 5))
            self.assertEqual(struct.unpack("<7I", root[0xb005034]), (3, 3, 2, 0, 24, 1, 2))
            self.assertEqual(struct.unpack("<I", payloads[0xb013019]), (2,))
            self.assertEqual(struct.unpack("<I", payloads[0xb01301b]), (2,))
            self.assertEqual(struct.unpack("<I", payloads[0xb01301d]), (3,))
            self.assertEqual(struct.unpack_from("<I", payloads[0xb013001], 16), (0,))
            self.assertEqual(struct.unpack("<2I", payloads[0xb01300a]), (0, 0))
            for quality in (1, 2):
                pc3.highest_config(source, target, light_map_quality=quality)
                data = target.read_bytes()
                length, compressed = struct.unpack_from("<II", data, 25)
                decoded = ctypes.create_string_buffer(length)
                size = ctypes.c_size_t(length)
                self.assertEqual(lib.lzo1x_decompress_safe(data[33:], compressed, decoded,
                                                          ctypes.byref(size), None), 0)
                root = {identifier: decoded.raw[start:start + count]
                        for identifier, start, count in pc3.chunks(decoded.raw)}
                payloads = {identifier: root[0xb005020][start:start + count]
                            for identifier, start, count in pc3.chunks(root[0xb005020], 4)}
                self.assertEqual(struct.unpack("<I", payloads[0xb01301d]), (quality,))
                self.assertEqual(struct.unpack("<7I", payloads[0xb013022]), (1, 1, 0, 3, 4, 5, 5))
                self.assertEqual(source.read_bytes(), before)
            with self.assertRaises(ValueError):
                pc3.highest_config(source, target, light_map_quality=0)

    def test_chunks_reject_truncation_and_trailing_bytes(self):
        for malformed in (b"", struct.pack("<I", 0xfacade01) + b"x",
                          struct.pack("<III", 0xb005020, 0x534b4950, 99)):
            with self.assertRaises(ValueError):
                list(pc3.chunks(malformed))


if __name__ == "__main__":
    unittest.main()
