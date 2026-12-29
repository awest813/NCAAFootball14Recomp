#!/usr/bin/env python3
"""
cfbr_ast.py - Xbox 360 NCAA Football 14 / CFB Revamped BGFA1.05 (.AST) & XPR2 Toolkit

Supports both monolithic disc archives (qkl_boot.AST, qkl_misc.AST, qkl_interface.AST,
qkl_fe2ig.AST, qkl_cache.AST, qkl_stream.AST) and DLC uniform/asset archives (*_big.ast).

Commands:
  info        <ast>                               Inspect BGFA1.05 header and type table
  list        <ast> [--filter STR] [--limit N]    List archive entries
  diff        <base.ast> <mod.ast> [--json FILE]  Compare two .AST archives by asset hash
  validate    <ast> [--deep]                      Verify header, bounds, zlib & XPR2 sanity
  extract     <ast> <out_dir> [--decode-dds]      Extract entries + manifest.json
  repack      <manifest_dir> <out.ast>            Rebuild .AST from extracted manifest_dir
  patch       <base.ast> <patch_dir> <out.ast>    Surgically replace/add entries by hash/name
  xpr2-to-dds <in.bin> <out.dds>                  Convert Xbox 360 XPR2 TX2D to PC DDS
  dds-to-xpr2 <in.dds> <template.bin> <out.bin>   Convert PC DDS back to Xbox 360 XPR2 TX2D
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import os
import struct
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple

BGFA_MAGIC = b"BGFA1.05"
XPR2_MAGIC = b"XPR2"

# Xbox 360 Xenos texture formats commonly used in NCAA 14 / CFB Revamped
XENOS_FORMATS: Dict[int, Tuple[str, int, int]] = {
    # fmt_id: (name, block_size_px, bytes_per_block)
    0x02: ("A8", 1, 1),
    0x04: ("R5G6B5", 1, 2),
    0x06: ("A8R8G8B8", 1, 4),
    0x12: ("DXT1", 4, 8),
    0x13: ("DXT2_3", 4, 16),
    0x14: ("DXT4_5", 4, 16),
    0x31: ("DXN", 4, 16),
    0x33: ("DXT3A", 4, 8),
    0x34: ("DXT5A", 4, 8),
}

FOURCC_TO_XENOS = {
    b"DXT1": 0x12,
    b"DXT3": 0x13,
    b"DXT5": 0x14,
    b"ATI2": 0x31,
}

XENOS_TO_FOURCC = {
    0x12: b"DXT1",
    0x13: b"DXT3",
    0x14: b"DXT5",
    0x31: b"ATI2",
}


@dataclasses.dataclass
class AstHeader:
    reserved_count: int
    count: int
    table_offset: int
    table_size: int
    b0: int
    tidx_bytes: int
    hash_bytes: int
    off_bytes: int
    csz_bytes: int
    usz_bytes: int
    off_shift: int
    b7: int
    n_types: int
    name_len: int
    types: List[int]

    @property
    def stride(self) -> int:
        return (
            1
            + self.tidx_bytes
            + self.hash_bytes
            + self.off_bytes
            + self.csz_bytes
            + self.usz_bytes
            + self.name_len
        )


@dataclasses.dataclass
class AstEntry:
    index: int
    comp_flag: int
    type_index: int
    type_id: int
    asset_hash: int
    offset: int
    stored_size: int
    size_delta: int  # BGFA1.05 stores (uncompressed_size - stored_size) when compressed, else 0
    name: str

    @property
    def is_compressed(self) -> bool:
        return (self.comp_flag & 0x01) != 0

    @property
    def uncomp_size(self) -> int:
        return self.stored_size + self.size_delta if self.is_compressed else self.stored_size

    @property
    def hash_hex(self) -> str:
        return f"{self.asset_hash:016x}"


def parse_ast(path: Path) -> Tuple[AstHeader, List[AstEntry]]:
    with path.open("rb") as f:
        hdr_bytes = f.read(64)
        if len(hdr_bytes) < 64 or hdr_bytes[:8] != BGFA_MAGIC:
            raise ValueError(f"{path}: not a BGFA1.05 archive (magic={hdr_bytes[:8]!r})")

        reserved_count, count, tbl_off, tbl_off_hi, tbl_size, tbl_size_hi = (
            struct.unpack_from("<6I", hdr_bytes, 8)
        )
        table_offset = tbl_off | (tbl_off_hi << 32)
        table_size = tbl_size | (tbl_size_hi << 32)
        b0, tidx_b, hash_b, off_b, csz_b, usz_b, off_shift, b7 = hdr_bytes[32:40]
        n_types, name_len = struct.unpack_from("<2I", hdr_bytes, 40)

        stride = 1 + tidx_b + hash_b + off_b + csz_b + usz_b + name_len
        expected_tbl_size = n_types * 4 + count * stride
        if expected_tbl_size != table_size:
            raise ValueError(
                f"{path}: table_size mismatch (header=0x{table_size:x}, expected=0x{expected_tbl_size:x})"
            )

        f.seek(table_offset)
        types = list(struct.unpack(f"<{n_types}I", f.read(n_types * 4)))
        buf = f.read(count * stride)

    header = AstHeader(
        reserved_count=reserved_count,
        count=count,
        table_offset=table_offset,
        table_size=table_size,
        b0=b0,
        tidx_bytes=tidx_b,
        hash_bytes=hash_b,
        off_bytes=off_b,
        csz_bytes=csz_b,
        usz_bytes=usz_b,
        off_shift=off_shift,
        b7=b7,
        n_types=n_types,
        name_len=name_len,
        types=types,
    )

    entries: List[AstEntry] = []
    for i in range(count):
        pos = i * stride
        cflag = buf[pos]
        pos += 1
        tidx = int.from_bytes(buf[pos : pos + tidx_b], "little")
        pos += tidx_b
        h = int.from_bytes(buf[pos : pos + hash_b], "little")
        pos += hash_b
        off = int.from_bytes(buf[pos : pos + off_b], "little") << off_shift
        pos += off_b
        csz = int.from_bytes(buf[pos : pos + csz_b], "little")
        pos += csz_b
        usz = int.from_bytes(buf[pos : pos + usz_b], "little")
        pos += usz_b
        nm = ""
        if name_len:
            nm = buf[pos : pos + name_len].split(b"\x00", 1)[0].decode("ascii", "replace")
        tid = types[tidx] if tidx < len(types) else tidx
        entries.append(
            AstEntry(
                index=i,
                comp_flag=cflag,
                type_index=tidx,
                type_id=tid,
                asset_hash=h,
                offset=off,
                stored_size=csz,
                size_delta=usz,
                name=nm,
            )
        )
    return header, entries


def read_entry_payload(f, entry: AstEntry, decompress: bool = True) -> bytes:
    f.seek(entry.offset)
    raw = f.read(entry.stored_size)
    if decompress and entry.is_compressed:
        return zlib.decompress(raw)
    return raw


def guess_extension(data: bytes) -> str:
    if data.startswith(b"XPR2"):
        return ".xpr2"
    if data.startswith(b"DDS "):
        return ".dds"
    if data.startswith(b"DB\x00") or data[:2] == b"DB":
        return ".db"
    if data.startswith(b"BIKi") or data.startswith(b"KB2"):
        return ".bik"
    if data.startswith(b"<?xml") or data.startswith(b"<"):
        return ".xml"
    if data.startswith(b"SCHl") or data.startswith(b"SCHL"):
        return ".schl"
    if data.startswith(b"BGFA"):
        return ".ast"
    return ".bin"


# ---------------------------------------------------------------------------
# Xbox 360 XPR2 (TX2D) <-> PC DDS conversion
# ---------------------------------------------------------------------------

def _xg_address_2d_tiled_offset(
    x: int, y: int, width_blocks: int, bytes_per_block: int
) -> int:
    """Xbox 360 XGAddress2DTiledOffset (standard Xenos 2D macro/micro tiling)."""
    aligned_width = (width_blocks + 31) & ~31
    log_bpp = (bytes_per_block >> 2) + ((bytes_per_block >> 1) >> (bytes_per_block >> 2))
    macro = ((x >> 5) + (y >> 5) * (aligned_width >> 5)) << (log_bpp + 7)
    micro = (((x & 7) + ((y & 6) << 2)) << log_bpp)
    offset = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4)
    return (
        (((offset & ~511) << 3) + ((offset & 448) << 2) + (offset & 63))
        + ((y & 16) << 7)
        + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)
    ) >> log_bpp


def _swap_endian(data: bytes, endian: int) -> bytes:
    if endian == 0:
        return data
    arr = bytearray(data)
    if endian == 1:  # 8-in-16
        arr[0::2], arr[1::2] = arr[1::2], arr[0::2]
    elif endian == 2:  # 8-in-32
        arr[0::4], arr[1::4], arr[2::4], arr[3::4] = (
            arr[3::4],
            arr[2::4],
            arr[1::4],
            arr[0::4],
        )
    return bytes(arr)


def _untile_2d(
    src: bytes, width_px: int, height_px: int, block_px: int, bytes_per_block: int
) -> bytes:
    wb = max(1, (width_px + block_px - 1) // block_px)
    hb = max(1, (height_px + block_px - 1) // block_px)
    dst = bytearray(wb * hb * bytes_per_block)
    src_len = len(src)
    for y in range(hb):
        row_dst = y * wb * bytes_per_block
        for x in range(wb):
            tiled_idx = _xg_address_2d_tiled_offset(x, y, wb, bytes_per_block)
            s_off = tiled_idx * bytes_per_block
            d_off = row_dst + x * bytes_per_block
            if s_off + bytes_per_block <= src_len:
                dst[d_off : d_off + bytes_per_block] = src[s_off : s_off + bytes_per_block]
    return bytes(dst)


def _tile_2d(
    src: bytes,
    width_px: int,
    height_px: int,
    block_px: int,
    bytes_per_block: int,
    out_size: int,
) -> bytes:
    wb = max(1, (width_px + block_px - 1) // block_px)
    hb = max(1, (height_px + block_px - 1) // block_px)
    dst = bytearray(out_size)
    for y in range(hb):
        row_src = y * wb * bytes_per_block
        for x in range(wb):
            tiled_idx = _xg_address_2d_tiled_offset(x, y, wb, bytes_per_block)
            d_off = tiled_idx * bytes_per_block
            s_off = row_src + x * bytes_per_block
            if d_off + bytes_per_block <= out_size and s_off + bytes_per_block <= len(src):
                dst[d_off : d_off + bytes_per_block] = src[s_off : s_off + bytes_per_block]
    return bytes(dst)


@dataclasses.dataclass
class Xpr2TextureInfo:
    header_size: int
    data_size: int
    name: str
    d3d_offset: int
    fetch: Tuple[int, int, int, int, int, int]
    width: int
    height: int
    fmt_id: int
    fmt_name: str
    endian: int
    tiled: bool
    fetch_type: int


def parse_xpr2(data: bytes) -> Optional[Xpr2TextureInfo]:
    if len(data) < 0x40 or data[:4] != XPR2_MAGIC:
        return None
    hdr_sz, data_sz, count = struct.unpack_from(">III", data, 4)
    if count < 1 or 16 + count * 16 > len(data):
        return None
    for i in range(count):
        rtype, roff, rsz, name_off = struct.unpack_from(">4sIII", data, 16 + i * 16)
        if rtype != b"TX2D":
            continue
        d3d_off = 12 + roff
        if d3d_off + 52 > len(data):
            return None
        name = data[12 + name_off :].split(b"\x00", 1)[0].decode("ascii", "replace")
        dwords = struct.unpack_from(">13I", data, d3d_off)
        fc = dwords[7:13]
        fetch_type = fc[0] & 0x3
        tiled = bool((fc[0] >> 31) & 1)
        fmt_id = fc[1] & 0x3F
        endian = (fc[1] >> 6) & 0x3
        width = (fc[2] & 0x1FFF) + 1
        height = ((fc[2] >> 13) & 0x1FFF) + 1
        fmt_name = XENOS_FORMATS.get(fmt_id, (f"UNK_0x{fmt_id:02X}", 1, 4))[0]
        return Xpr2TextureInfo(
            header_size=hdr_sz,
            data_size=data_sz,
            name=name,
            d3d_offset=d3d_off,
            fetch=fc,
            width=width,
            height=height,
            fmt_id=fmt_id,
            fmt_name=fmt_name,
            endian=endian,
            tiled=tiled,
            fetch_type=fetch_type,
        )
    return None


def xpr2_to_dds_bytes(xpr_data: bytes) -> bytes:
    info = parse_xpr2(xpr_data)
    if info is None:
        raise ValueError("Input is not a valid XPR2 TX2D resource")
    if info.fmt_id not in XENOS_FORMATS:
        raise ValueError(f"Unsupported Xenos format 0x{info.fmt_id:02x}")
    _, block_px, bpb = XENOS_FORMATS[info.fmt_id]

    data_start = 12 + info.header_size
    tex_bytes = xpr_data[data_start : data_start + info.data_size]
    if info.tiled:
        tex_bytes = _untile_2d(tex_bytes, info.width, info.height, block_px, bpb)
    else:
        wb = max(1, (info.width + block_px - 1) // block_px)
        hb = max(1, (info.height + block_px - 1) // block_px)
        tex_bytes = tex_bytes[: wb * hb * bpb]
    tex_bytes = _swap_endian(tex_bytes, info.endian)

    # Build standard 128-byte DDS header (base mip level)
    dds_flags = 0x1 | 0x2 | 0x4 | 0x1000  # CAPS | HEIGHT | WIDTH | PIXELFORMAT
    if info.fmt_id in XENOS_TO_FOURCC:
        dds_flags |= 0x80000  # LINEARSIZE
        pitch_or_linear = len(tex_bytes)
        pf = struct.pack("<II4sIIIII", 32, 0x4, XENOS_TO_FOURCC[info.fmt_id], 0, 0, 0, 0, 0)
    elif info.fmt_id == 0x06:  # A8R8G8B8
        dds_flags |= 0x8  # PITCH
        pitch_or_linear = info.width * 4
        pf = struct.pack(
            "<II4sIIIII",
            32,
            0x41,  # RGB | ALPHAPIXELS
            b"\x00\x00\x00\x00",
            32,
            0x00FF0000,
            0x0000FF00,
            0x000000FF,
            0xFF000000,
        )
    else:
        raise ValueError(f"DDS export not yet implemented for {info.fmt_name}")

    header = bytearray(128)
    header[0:4] = b"DDS "
    struct.pack_into(
        "<7I",
        header,
        4,
        124,
        dds_flags,
        info.height,
        info.width,
        pitch_or_linear,
        0,
        1,
    )
    header[76:108] = pf
    struct.pack_into("<I", header, 108, 0x1000)  # DDSCAPS_TEXTURE
    return bytes(header) + tex_bytes


def dds_to_xpr2_bytes(dds_data: bytes, template_xpr2: bytes) -> bytes:
    if len(dds_data) < 128 or dds_data[:4] != b"DDS ":
        raise ValueError("Input is not a valid DDS file")
    info = parse_xpr2(template_xpr2)
    if info is None:
        raise ValueError("Template is not a valid XPR2 TX2D resource")

    height, width = struct.unpack_from("<II", dds_data, 12)
    pf_flags = struct.unpack_from("<I", dds_data, 80)[0]
    fourcc = dds_data[84:88]
    if pf_flags & 0x4:
        if fourcc not in FOURCC_TO_XENOS:
            raise ValueError(f"Unsupported DDS FourCC {fourcc!r}")
        fmt_id = FOURCC_TO_XENOS[fourcc]
        endian = 1  # k8in16 for DXT blocks
    elif pf_flags & 0x40:
        fmt_id = 0x06  # A8R8G8B8
        endian = 2  # k8in32
    else:
        raise ValueError(f"Unsupported DDS pixel format flags 0x{pf_flags:x}")

    _, block_px, bpb = XENOS_FORMATS[fmt_id]
    wb = max(1, (width + block_px - 1) // block_px)
    hb = max(1, (height + block_px - 1) // block_px)
    raw_base = dds_data[128 : 128 + wb * hb * bpb]
    if len(raw_base) < wb * hb * bpb:
        raise ValueError("DDS pixel payload is truncated")

    swapped = _swap_endian(raw_base, endian)
    aligned_wb = (wb + 31) & ~31
    aligned_hb = (hb + 31) & ~31
    tiled_size = max(aligned_wb * aligned_hb * bpb, 4096)
    tiled_size = (tiled_size + 0xFFF) & ~0xFFF

    if info.tiled:
        payload = _tile_2d(swapped, width, height, block_px, bpb, tiled_size)
    else:
        payload = swapped.ljust(tiled_size, b"\x00")

    # Clone template header and update dimensions, format, endian, and disable mips
    out = bytearray(template_xpr2[: 12 + info.header_size])
    struct.pack_into(">I", out, 8, len(payload))

    fc = list(info.fetch)
    # Force valid kTexture type (2) and preserve tiled bit + pitch (units of 32 texels)
    pitch_blocks = max(1, ((width + 31) // 32))
    fc[0] = (fc[0] & ~0x3) | 0x2
    fc[0] = (fc[0] & ~(0x1FF << 22)) | ((pitch_blocks & 0x1FF) << 22)
    fc[1] = (fc[1] & ~0xFF) | (fmt_id & 0x3F) | ((endian & 0x3) << 6)
    fc[2] = ((width - 1) & 0x1FFF) | (((height - 1) & 0x1FFF) << 13)
    # Clamp mip_max_level to 0 (base mip only) to avoid stale mip data
    fc[4] = fc[4] & ~(0xF << 6)
    fc[5] = fc[5] & ~0xFFFFF000

    for idx, val in enumerate(fc):
        struct.pack_into(">I", out, info.d3d_offset + (7 + idx) * 4, val)

    return bytes(out) + payload


# ---------------------------------------------------------------------------
# BGFA1.05 Repacking & Surgical Patching
# ---------------------------------------------------------------------------

def build_ast_bytes(
    header: AstHeader,
    entries_with_data: List[Tuple[AstEntry, bytes]],
    recompress: bool = True,
) -> bytes:
    """Serialize a valid BGFA1.05 archive using 4-byte offsets/sizes (standard CFBR layout)."""
    # Always use 4-byte offset/csz/usz with off_shift=0 so files >16 MB never overflow
    tidx_b = 1
    hash_b = header.hash_bytes
    off_b = 4
    csz_b = 4
    usz_b = 4
    off_shift = 0
    name_len = header.name_len
    n_types = len(header.types)
    count = len(entries_with_data)
    stride = 1 + tidx_b + hash_b + off_b + csz_b + usz_b + name_len
    table_offset = 0x40
    table_size = n_types * 4 + count * stride

    out_hdr = bytearray(64)
    out_hdr[0:8] = BGFA_MAGIC
    struct.pack_into(
        "<6I",
        out_hdr,
        8,
        count + 1,
        count,
        table_offset,
        0,
        table_size,
        0,
    )
    out_hdr[32:40] = bytes([header.b0, tidx_b, hash_b, off_b, csz_b, usz_b, off_shift, header.b7])
    struct.pack_into("<2I", out_hdr, 40, n_types, name_len)

    type_table = struct.pack(f"<{n_types}I", *header.types)

    # Prepare payloads and compute offsets
    cur_off = table_offset + table_size
    entry_rows = bytearray()
    payload_chunks: List[bytes] = []

    for entry, raw_or_stored in entries_with_data:
        if recompress and entry.is_compressed:
            stored = zlib.compress(raw_or_stored, level=6)
            delta = max(0, len(raw_or_stored) - len(stored))
        elif entry.is_compressed:
            stored = raw_or_stored
            delta = entry.size_delta
        else:
            stored = raw_or_stored
            delta = 0

        csz = len(stored)
        row = bytearray()
        row.append(entry.comp_flag)
        row.extend(entry.type_index.to_bytes(tidx_b, "little"))
        row.extend(entry.asset_hash.to_bytes(hash_b, "little"))
        row.extend((cur_off >> off_shift).to_bytes(off_b, "little"))
        row.extend(csz.to_bytes(csz_b, "little"))
        row.extend(delta.to_bytes(usz_b, "little"))
        if name_len:
            nb = entry.name.encode("ascii", "replace")[: name_len - 1]
            row.extend(nb.ljust(name_len, b"\x00"))
        entry_rows.extend(row)
        payload_chunks.append(stored)
        cur_off += csz

    return bytes(out_hdr) + type_table + bytes(entry_rows) + b"".join(payload_chunks)


# ---------------------------------------------------------------------------
# CLI subcommands
# ---------------------------------------------------------------------------

def cmd_info(args: argparse.Namespace) -> int:
    path = Path(args.ast)
    hdr, entries = parse_ast(path)
    comp_cnt = sum(1 for e in entries if e.is_compressed)
    total_stored = sum(e.stored_size for e in entries)
    total_uncomp = sum(e.uncomp_size if e.is_compressed else e.stored_size for e in entries)
    print(f"File:          {path}")
    print(f"Size:          {path.stat().st_size:,} bytes ({path.stat().st_size / 1048576:.2f} MB)")
    print(f"Entries:       {hdr.count:,} ({comp_cnt:,} zlib-compressed, {hdr.count - comp_cnt:,} raw)")
    print(
        f"Field bytes:   off={hdr.off_bytes} (<<{hdr.off_shift}), csz={hdr.csz_bytes}, "
        f"usz={hdr.usz_bytes}, name_len={hdr.name_len}, stride={hdr.stride}"
    )
    print(f"Payload total: {total_stored:,} stored / {total_uncomp:,} uncompressed bytes")
    print(f"Types ({hdr.n_types}):   " + ", ".join(f"0x{t:08X}" for t in hdr.types))
    return 0


def cmd_list(args: argparse.Namespace) -> int:
    path = Path(args.ast)
    _, entries = parse_ast(path)
    flt = (args.filter or "").lower()
    shown = 0
    with path.open("rb") as f:
        for e in entries:
            if flt and flt not in e.name.lower() and flt not in e.hash_hex:
                continue
            tag = ""
            if args.probe:
                try:
                    data = read_entry_payload(f, e, decompress=True)
                    ext = guess_extension(data)
                    if ext == ".xpr2":
                        xinfo = parse_xpr2(data)
                        if xinfo:
                            tag = f"XPR2 {xinfo.width}x{xinfo.height} {xinfo.fmt_name} type={xinfo.fetch_type}"
                        else:
                            tag = "XPR2(?)"
                    else:
                        tag = ext.lstrip(".").upper()
                except Exception as exc:
                    tag = f"ERR({exc})"
            print(
                f"{e.index:5d}  {e.hash_hex}  t={e.type_id:08x}  "
                f"{'Z' if e.is_compressed else 'R'}  off=0x{e.offset:08x}  "
                f"sz={e.stored_size:8d}->{e.uncomp_size:8d}  {e.name:36s} {tag}"
            )
            shown += 1
            if args.limit and shown >= args.limit:
                break
    return 0


def cmd_diff(args: argparse.Namespace) -> int:
    base_p, mod_p = Path(args.base), Path(args.mod)
    _, be = parse_ast(base_p)
    _, me = parse_ast(mod_p)
    bm = {e.asset_hash: e for e in be}
    mm = {e.asset_hash: e for e in me}

    added = sorted(set(mm) - set(bm))
    removed = sorted(set(bm) - set(mm))
    common = sorted(set(bm) & set(mm))
    changed = [
        h
        for h in common
        if (bm[h].stored_size, bm[h].uncomp_size, bm[h].comp_flag)
        != (mm[h].stored_size, mm[h].uncomp_size, mm[h].comp_flag)
    ]
    same = len(common) - len(changed)
    print(f"Base: {base_p.name} ({len(be)} entries)")
    print(f"Mod:  {mod_p.name} ({len(me)} entries)")
    print(f"Same: {same} | Changed: {len(changed)} | Added: {len(added)} | Removed: {len(removed)}")

    if args.json:
        report = {
            "base": str(base_p),
            "mod": str(mod_p),
            "same": same,
            "changed": [
                {
                    "hash": f"{h:016x}",
                    "name": mm[h].name,
                    "base_sz": bm[h].stored_size,
                    "mod_sz": mm[h].stored_size,
                }
                for h in changed
            ],
            "added": [{"hash": f"{h:016x}", "name": mm[h].name, "sz": mm[h].stored_size} for h in added],
            "removed": [{"hash": f"{h:016x}", "name": bm[h].name, "sz": bm[h].stored_size} for h in removed],
        }
        Path(args.json).write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(f"Wrote diff report to {args.json}")
    return 0


def cmd_validate(args: argparse.Namespace) -> int:
    path = Path(args.ast)
    fsize = path.stat().st_size
    hdr, entries = parse_ast(path)
    errors = 0
    invalid_fetch = 0
    xpr2_count = 0
    with path.open("rb") as f:
        for e in entries:
            if e.offset + e.stored_size > fsize:
                print(f"ERROR [{e.index}] {e.hash_hex} {e.name}: out of bounds (0x{e.offset:x}+{e.stored_size} > {fsize})")
                errors += 1
                continue
            if args.deep:
                try:
                    data = read_entry_payload(f, e, decompress=True)
                    if e.is_compressed and e.size_delta and len(data) != e.uncomp_size:
                        print(f"ERROR [{e.index}] {e.hash_hex}: uncomp_size mismatch ({len(data)} != {e.uncomp_size})")
                        errors += 1
                    if data.startswith(XPR2_MAGIC):
                        xpr2_count += 1
                        xinfo = parse_xpr2(data)
                        if xinfo and xinfo.fetch_type != 2:
                            invalid_fetch += 1
                            if invalid_fetch <= 10:
                                print(
                                    f"WARN  [{e.index}] {e.hash_hex} {e.name}: XPR2 fetch_type={xinfo.fetch_type} "
                                    f"({xinfo.width}x{xinfo.height} {xinfo.fmt_name})"
                                )
                except Exception as exc:
                    print(f"ERROR [{e.index}] {e.hash_hex} {e.name}: {exc}")
                    errors += 1
    status = "OK" if errors == 0 else f"FAILED ({errors} errors)"
    extra = f", xpr2={xpr2_count}, non-kTexture={invalid_fetch}" if args.deep else ""
    print(f"Validate {path.name}: {status} ({hdr.count} entries{extra})")
    return 0 if errors == 0 else 1


def cmd_extract(args: argparse.Namespace) -> int:
    path = Path(args.ast)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    hdr, entries = parse_ast(path)
    flt = (args.filter or "").lower()
    manifest_entries = []
    extracted = 0

    with path.open("rb") as f:
        for e in entries:
            if flt and flt not in e.name.lower() and flt not in e.hash_hex:
                continue
            data = read_entry_payload(f, e, decompress=True)
            ext = guess_extension(data)
            stem = f"{e.index:05d}_{e.hash_hex}" + (f"_{e.name}" if e.name else "")
            fname = stem + ext
            (out_dir / fname).write_bytes(data)

            if args.decode_dds and ext == ".xpr2":
                try:
                    dds = xpr2_to_dds_bytes(data)
                    (out_dir / (stem + ".dds")).write_bytes(dds)
                except Exception as exc:
                    print(f"  skip DDS for {fname}: {exc}")

            manifest_entries.append(
                {
                    "index": e.index,
                    "file": fname,
                    "comp_flag": e.comp_flag,
                    "type_index": e.type_index,
                    "type_id": e.type_id,
                    "hash": e.hash_hex,
                    "name": e.name,
                }
            )
            extracted += 1
            if args.limit and extracted >= args.limit:
                break

    manifest = {
        "source": str(path),
        "header": {
            "b0": hdr.b0,
            "hash_bytes": hdr.hash_bytes,
            "b7": hdr.b7,
            "name_len": hdr.name_len,
            "types": hdr.types,
        },
        "entries": manifest_entries,
    }
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"Extracted {extracted} entries to {out_dir}")
    return 0


def cmd_repack(args: argparse.Namespace) -> int:
    in_dir = Path(args.manifest_dir)
    out_path = Path(args.out_ast)
    manifest = json.loads((in_dir / "manifest.json").read_text(encoding="utf-8"))
    mh = manifest["header"]
    hdr = AstHeader(
        reserved_count=len(manifest["entries"]) + 1,
        count=len(manifest["entries"]),
        table_offset=0x40,
        table_size=0,
        b0=mh["b0"],
        tidx_bytes=1,
        hash_bytes=mh["hash_bytes"],
        off_bytes=4,
        csz_bytes=4,
        usz_bytes=4,
        off_shift=0,
        b7=mh["b7"],
        n_types=len(mh["types"]),
        name_len=mh["name_len"],
        types=mh["types"],
    )

    items: List[Tuple[AstEntry, bytes]] = []
    for m in manifest["entries"]:
        fpath = in_dir / m["file"]
        raw = fpath.read_bytes()
        # If a newer .dds exists beside an .xpr2, auto-convert it back into XPR2!
        dds_override = fpath.with_suffix(".dds")
        if args.apply_dds and fpath.suffix == ".xpr2" and dds_override.exists():
            if dds_override.stat().st_mtime > fpath.stat().st_mtime:
                raw = dds_to_xpr2_bytes(dds_override.read_bytes(), raw)
                print(f"  converted DDS -> XPR2 for {m['file']}")
        entry = AstEntry(
            index=m["index"],
            comp_flag=m["comp_flag"],
            type_index=m["type_index"],
            type_id=m["type_id"],
            asset_hash=int(m["hash"], 16),
            offset=0,
            stored_size=0,
            size_delta=0,
            name=m["name"],
        )
        items.append((entry, raw))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(build_ast_bytes(hdr, items, recompress=True))
    print(f"Repacked {len(items)} entries -> {out_path} ({out_path.stat().st_size:,} bytes)")
    return 0


def cmd_patch(args: argparse.Namespace) -> int:
    base_path = Path(args.base_ast)
    patch_dir = Path(args.patch_dir)
    out_path = Path(args.out_ast)
    hdr, entries = parse_ast(base_path)

    # Index patch files by lowercase stem (either 16-hex hash or exact entry name)
    patches: Dict[str, Path] = {}
    for p in patch_dir.iterdir():
        if p.is_file() and p.name != "manifest.json":
            patches[p.stem.lower()] = p

    items: List[Tuple[AstEntry, bytes]] = []
    replaced = 0
    with base_path.open("rb") as f:
        for e in entries:
            hit = patches.get(e.hash_hex.lower()) or (patches.get(e.name.lower()) if e.name else None)
            if hit is not None:
                if hit.suffix.lower() == ".dds":
                    orig = read_entry_payload(f, e, decompress=True)
                    new_raw = dds_to_xpr2_bytes(hit.read_bytes(), orig)
                else:
                    new_raw = hit.read_bytes()
                if e.is_compressed:
                    stored = zlib.compress(new_raw, level=6)
                    e_new = dataclasses.replace(
                        e,
                        stored_size=len(stored),
                        size_delta=max(0, len(new_raw) - len(stored)),
                    )
                    items.append((e_new, stored))
                else:
                    e_new = dataclasses.replace(e, stored_size=len(new_raw), size_delta=0)
                    items.append((e_new, new_raw))
                replaced += 1
                print(f"  patched [{e.index}] {e.hash_hex} {e.name} <- {hit.name}")
            else:
                f.seek(e.offset)
                items.append((e, f.read(e.stored_size)))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(build_ast_bytes(hdr, items, recompress=False))
    print(f"Patched {replaced}/{len(entries)} entries -> {out_path} ({out_path.stat().st_size:,} bytes)")
    return 0


def cmd_xpr2_to_dds(args: argparse.Namespace) -> int:
    raw = Path(args.inp).read_bytes()
    info = parse_xpr2(raw)
    dds = xpr2_to_dds_bytes(raw)
    Path(args.out).write_bytes(dds)
    print(f"Converted {args.inp} ({info.width}x{info.height} {info.fmt_name}) -> {args.out}")
    return 0


def cmd_dds_to_xpr2(args: argparse.Namespace) -> int:
    dds = Path(args.dds).read_bytes()
    tmpl = Path(args.template).read_bytes()
    out = dds_to_xpr2_bytes(dds, tmpl)
    Path(args.out).write_bytes(out)
    info = parse_xpr2(out)
    print(f"Converted {args.dds} -> {args.out} ({info.width}x{info.height} {info.fmt_name}, {len(out):,} bytes)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Xbox 360 CFB Revamped BGFA1.05 (.AST) & XPR2 Toolkit")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("info")
    p.add_argument("ast")
    p.set_defaults(func=cmd_info)

    p = sub.add_parser("list")
    p.add_argument("ast")
    p.add_argument("--filter", default="")
    p.add_argument("--limit", type=int, default=50)
    p.add_argument("--probe", action="store_true")
    p.set_defaults(func=cmd_list)

    p = sub.add_parser("diff")
    p.add_argument("base")
    p.add_argument("mod")
    p.add_argument("--json", default="")
    p.set_defaults(func=cmd_diff)

    p = sub.add_parser("validate")
    p.add_argument("ast")
    p.add_argument("--deep", action="store_true")
    p.set_defaults(func=cmd_validate)

    p = sub.add_parser("extract")
    p.add_argument("ast")
    p.add_argument("out_dir")
    p.add_argument("--filter", default="")
    p.add_argument("--limit", type=int, default=0)
    p.add_argument("--decode-dds", action="store_true")
    p.set_defaults(func=cmd_extract)

    p = sub.add_parser("repack")
    p.add_argument("manifest_dir")
    p.add_argument("out_ast")
    p.add_argument("--apply-dds", action="store_true")
    p.set_defaults(func=cmd_repack)

    p = sub.add_parser("patch")
    p.add_argument("base_ast")
    p.add_argument("patch_dir")
    p.add_argument("out_ast")
    p.set_defaults(func=cmd_patch)

    p = sub.add_parser("xpr2-to-dds")
    p.add_argument("inp")
    p.add_argument("out")
    p.set_defaults(func=cmd_xpr2_to_dds)

    p = sub.add_parser("dds-to-xpr2")
    p.add_argument("dds")
    p.add_argument("template")
    p.add_argument("out")
    p.set_defaults(func=cmd_dds_to_xpr2)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
