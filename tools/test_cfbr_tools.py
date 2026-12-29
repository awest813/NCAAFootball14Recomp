#!/usr/bin/env python3
"""
Unit tests for tools/cfbr_ast.py and tools/cfbr_pack.py.
Runs standalone with zero external game files required.
"""

from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cfbr_ast as ca  # noqa: E402


def _make_synthetic_xpr2(width: int = 64, height: int = 64, fmt_id: int = 0x12) -> bytes:
    """Build a minimal valid tiled Xbox 360 XPR2 TX2D resource."""
    _, block_px, bpb = ca.XENOS_FORMATS[fmt_id]
    wb = max(1, (width + block_px - 1) // block_px)
    hb = max(1, (height + block_px - 1) // block_px)
    aligned_wb = (wb + 31) & ~31
    aligned_hb = (hb + 31) & ~31
    data_sz = max(4096, ((aligned_wb * aligned_hb * bpb) + 0xFFF) & ~0xFFF)

    hdr_sz = 0x800
    hdr = bytearray(12 + hdr_sz)
    hdr[0:4] = b"XPR2"
    struct.pack_into(">III", hdr, 4, hdr_sz, data_sz, 1)
    # Resource entry 0: TX2D at roff=0x20 (file offset 0x2C), rsz=0x34, name_off=0x18
    struct.pack_into(">4sIII", hdr, 16, b"TX2D", 0x20, 0x34, 0x18)
    hdr[12 + 0x18 : 12 + 0x1F] = b"strName"

    pitch_blocks = max(1, (width + 31) // 32)
    endian = 1 if fmt_id in (0x12, 0x13, 0x14, 0x31) else 2
    fc0 = (1 << 31) | ((pitch_blocks & 0x1FF) << 22) | 0x2
    fc1 = (fmt_id & 0x3F) | ((endian & 0x3) << 6)
    fc2 = ((width - 1) & 0x1FFF) | (((height - 1) & 0x1FFF) << 13)
    dwords = [3, 1, 0, 0, 0, 0xFFFF0000, 0xFFFF0000, fc0, fc1, fc2, 0x00000D10, 0, 0x00000A00]
    for i, v in enumerate(dwords):
        struct.pack_into(">I", hdr, 12 + 0x20 + i * 4, v)

    payload = bytes((i * 37 + 13) & 0xFF for i in range(data_sz))
    return bytes(hdr) + payload


class CfbrToolsTest(unittest.TestCase):
    def test_bgfa_build_parse_and_size_delta(self) -> None:
        raw_a = b"<xml>hello world " * 40 + b"</xml>"
        raw_b = b"UNCOMPRESSED_PAYLOAD_DATA"
        hdr = ca.AstHeader(
            reserved_count=3,
            count=2,
            table_offset=0x40,
            table_size=0,
            b0=0,
            tidx_bytes=1,
            hash_bytes=8,
            off_bytes=4,
            csz_bytes=4,
            usz_bytes=4,
            off_shift=0,
            b7=0,
            n_types=2,
            name_len=64,
            types=[0x78BAF565, 0x2E585052],
        )
        e0 = ca.AstEntry(0, 0x11, 0, 0x78BAF565, 0x1122334455667788, 0, 0, 0, "ENTRY_COMPRESSED")
        e1 = ca.AstEntry(1, 0x10, 1, 0x8877665544332211, 0, 0, 0, 0, "ENTRY_RAW")

        blob = ca.build_ast_bytes(hdr, [(e0, raw_a), (e1, raw_b)], recompress=True)
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "test.ast"
            p.write_bytes(blob)
            ph, pe = ca.parse_ast(p)
            self.assertEqual(ph.count, 2)
            self.assertEqual(pe[0].name, "ENTRY_COMPRESSED")
            self.assertEqual(pe[1].name, "ENTRY_RAW")
            self.assertEqual(pe[0].uncomp_size, len(raw_a))
            self.assertEqual(pe[0].size_delta, len(raw_a) - pe[0].stored_size)
            self.assertEqual(pe[1].size_delta, 0)
            with p.open("rb") as f:
                self.assertEqual(ca.read_entry_payload(f, pe[0]), raw_a)
                self.assertEqual(ca.read_entry_payload(f, pe[1]), raw_b)

    def test_xpr2_dds_roundtrip_and_pitch(self) -> None:
        tmpl = _make_synthetic_xpr2(width=1024, height=512, fmt_id=0x12)
        dds1 = ca.xpr2_to_dds_bytes(tmpl)
        rebuilt = ca.dds_to_xpr2_bytes(dds1, tmpl)
        info = ca.parse_xpr2(rebuilt)
        self.assertIsNotNone(info)
        self.assertEqual(info.width, 1024)
        self.assertEqual(info.height, 512)
        self.assertEqual(info.fetch_type, 2)
        # Pitch must be width / 32 = 32 (0x88000002), never width / 128
        pitch = (info.fetch[0] >> 22) & 0x1FF
        self.assertEqual(pitch, 32)
        dds2 = ca.xpr2_to_dds_bytes(rebuilt)
        self.assertEqual(dds1, dds2)


if __name__ == "__main__":
    unittest.main()
