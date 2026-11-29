#!/usr/bin/env python3

import importlib.util
import pathlib
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock


sys.dont_write_bytecode = True
SPEC = importlib.util.spec_from_file_location(
    "renderdoc_race_extract",
    pathlib.Path(__file__).parents[1] / "tools/renderdoc_race_extract.py")
extract = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
with mock.patch.dict(sys.modules, {
    "renderdoc": types.SimpleNamespace(
        ActionFlags=types.SimpleNamespace(Indexed=1)),
}):
    SPEC.loader.exec_module(extract)


class DrawWindowTests(unittest.TestCase):
    def extract(self, indices, *, index_stride=2, base_vertex=0,
                indexed=True, vertex_offset=0, second_stream=False):
        action = types.SimpleNamespace(
            flags=1 if indexed else 0, numIndices=len(indices),
            numInstances=1, baseVertex=base_vertex, indexOffset=2,
            vertexOffset=vertex_offset, instanceOffset=0)
        index_bytes = (b"\xa5" * (4 + action.indexOffset * index_stride)
                       + struct.pack("<" + {1: "B", 2: "H", 4: "I"}[index_stride]
                                     * len(indices), *indices))
        first = min(indices) + base_vertex if indexed else vertex_offset
        last = max(indices) + base_vertex if indexed else first + len(indices) - 1
        buffers = {1: index_bytes}
        vertex_buffers = []
        for binding in range(1 + int(second_stream)):
            stride = 4 * (binding + 1)
            buffers[2 + binding] = b"\xcd" * 8 + b"".join(
                struct.pack("<I", i) * (binding + 1)
                for i in range(max(last + 1, 0)))
            vertex_buffers.append(types.SimpleNamespace(
                resourceId=2 + binding, byteOffset=8, byteStride=stride))
        state = types.SimpleNamespace(
            inputAssembly=types.SimpleNamespace(indexBuffer=types.SimpleNamespace(
                byteOffset=4, byteStride=index_stride, resourceId=1)),
            vertexInput=types.SimpleNamespace(
                attributes=[types.SimpleNamespace(binding=i)
                            for i in range(len(vertex_buffers))],
                bindings=[types.SimpleNamespace(perInstance=False, vertexBufferBinding=i)
                          for i in range(len(vertex_buffers))],
                vertexBuffers=vertex_buffers))
        controller = types.SimpleNamespace(
            GetBufferData=lambda resource, offset, size: buffers[resource][offset:offset + size])
        with tempfile.TemporaryDirectory() as directory:
            result = extract.extract_draw_inputs(
                controller, action, state, pathlib.Path(directory) / "draw")
            if indexed:
                retained = pathlib.Path(result["index_buffer"]["output"]).read_bytes()
                self.assertEqual(retained, index_bytes[4 + action.indexOffset * index_stride:])
                local_indices = [i + result["replay_draw"]["base_vertex"] for i in indices]
            else:
                self.assertIsNone(result["index_buffer"])
                local_indices = list(range(result["replay_draw"]["vertex_offset"], len(indices)))
            for binding, info in enumerate(result["vertex_buffers"]):
                self.assertEqual(info["first_vertex"], first)
                self.assertEqual(info["vertex_count"], last - first + 1)
                data = pathlib.Path(info["output"]).read_bytes()
                self.assertEqual(len(data), info["vertex_count"] * info["byte_stride"])
                self.assertGreaterEqual(min(local_indices), 0)
                self.assertLess(max(local_indices), info["vertex_count"])
                for i, local in enumerate(local_indices):
                    fetched = struct.unpack_from("<I", data, local * info["byte_stride"])[0]
                    self.assertEqual(fetched, indices[i] + base_vertex if indexed else first + i)
            self.assertEqual(result["replay_draw"]["index_offset"], 0)
            self.assertEqual(result["replay_draw"]["vertex_offset"], 0)
            self.assertEqual(result["replay_draw"]["count"], len(indices))
            return result

    def test_retained_island_draw_window(self):
        # Native depth event 5152 and face-normal event 7189 retain a 63-vertex
        # window while their unmodified 16-bit indices span 728..790.
        result = self.extract([728, 790, 729, 748, 750, 790])
        self.assertEqual(result["replay_draw"]["base_vertex"], -728)

    def test_index_formats_and_native_base_offsets(self):
        for stride in (1, 2, 4):
            for base in (-7, 0, 31):
                with self.subTest(stride=stride, base=base):
                    result = self.extract([12, 7, 9, 12, 9, 10],
                                          index_stride=stride, base_vertex=base,
                                          second_stream=True)
                    self.assertEqual(result["replay_draw"]["base_vertex"], -7)

    def test_zero_origin_is_unchanged(self):
        result = self.extract([0, 2, 1])
        self.assertEqual(result["replay_draw"]["base_vertex"], 0)

    def test_32_bit_indices_are_not_truncated(self):
        result = self.extract([70000, 70002, 70001], index_stride=4)
        self.assertEqual(result["replay_draw"]["base_vertex"], -70000)

    def test_nonindexed_draw_starts_at_extracted_origin(self):
        result = self.extract([0, 0, 0], indexed=False, vertex_offset=29)
        self.assertFalse(result["replay_draw"]["indexed"])
        self.assertEqual(result["replay_draw"]["base_vertex"], 0)

    def test_negative_native_vertex_is_rejected(self):
        with self.assertRaisesRegex(RuntimeError, "negative vertex"):
            self.extract([0, 2, 1], base_vertex=-1)


if __name__ == "__main__":
    unittest.main()
