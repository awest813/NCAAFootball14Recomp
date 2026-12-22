#!/usr/bin/env python3
"""Recursively extract an XGD1/2/3 Xbox 360 ISO (XDVDFS) to a directory.

Directory tables are AVL-ish binary trees of variable-length entries. Each
entry stores left/right subtree offsets in 4-byte units. A subtree offset of
0 OR 0xFFFF means "no child" - it does NOT terminate the walk. Unused table
space is padded with 0xFF bytes; those entries are skipped.
"""
import struct, sys
from pathlib import Path

if len(sys.argv) != 3:
    sys.exit(f"usage: {sys.argv[0]} <iso> <out_dir>")

ISO, OUT = sys.argv[1], Path(sys.argv[2]).resolve()
MAGIC = b"MICROSOFT*XBOX*MEDIA"
SECTOR = 2048

def entries(buf):
    """Yield (name, sector, size, attr) for every entry in a directory table."""
    out = []
    seen = set()
    def walk(word_off):
        byte_off = word_off * 4
        if byte_off < 0 or byte_off + 14 > len(buf) or byte_off in seen:
            return
        seen.add(byte_off)
        l, r, sec, size, attr, nlen = struct.unpack_from("<HHIIBB", buf, byte_off)
        # 0xFF padding at the tail of a table
        if buf[byte_off:byte_off+14] == b"\xff" * 14:
            return
        if l not in (0, 0xFFFF):
            walk(l)
        name_end = byte_off + 14 + nlen
        if name_end <= len(buf) and nlen:
            out.append((buf[byte_off+14:name_end].decode("latin-1"), sec, size, attr))
        if r not in (0, 0xFFFF):
            walk(r)
    walk(0)
    return out

with open(ISO, "rb") as f:
    part = None
    for off in (0x0, 0xFD90000, 0x2080000, 0x4100000, 0x18300000):
        f.seek(off + 32*SECTOR)
        if f.read(20) == MAGIC:
            part = off; break
    if part is None:
        sys.exit("no XDVDFS volume descriptor found")
    f.seek(part + 32*SECTOR + 20)
    root_sec, root_size = struct.unpack("<II", f.read(8))
    print(f"XDVDFS partition 0x{part:X}, root sector {root_sec}, size {root_size}")

    def read_table(sec, size):
        f.seek(part + sec*SECTOR)
        return f.read(size)

    nfiles = ndirs = nbytes = 0
    def extract(sec, size, prefix="", depth=0):
        global nfiles, ndirs, nbytes
        if depth > 32:
            sys.exit(f"directory nesting too deep at {prefix}")
        for name, s, sz, attr in entries(read_table(sec, size)):
            if not name or name in (".", "..") or "/" in name or "\\" in name or "\x00" in name:
                sys.exit(f"refusing unsafe path entry: {name!r}")
            rel = prefix + name
            dest = (OUT / rel).resolve()
            if OUT != dest and OUT not in dest.parents:
                sys.exit(f"refusing path outside output directory: {rel!r}")
            if attr & 0x10:                      # directory
                dest.mkdir(parents=True, exist_ok=True)
                ndirs += 1
                if sz:
                    extract(s, sz, rel + "/", depth + 1)
            else:
                dest.parent.mkdir(parents=True, exist_ok=True)
                f.seek(part + s*SECTOR)
                rem = sz
                with open(dest, "wb") as o:
                    while rem > 0:
                        chunk = f.read(min(1 << 22, rem))
                        if not chunk:
                            sys.exit(f"unexpected EOF while extracting {rel} ({rem} bytes left)")
                        o.write(chunk); rem -= len(chunk)
                nfiles += 1; nbytes += sz
                if nfiles % 2000 == 0:
                    print(f"  {nfiles} files, {nbytes/2**30:.2f} GiB", flush=True)

    OUT.mkdir(parents=True, exist_ok=True)
    extract(root_sec, root_size)
print(f"DONE: {nfiles} files, {ndirs} dirs, {nbytes:,} bytes ({nbytes/2**30:.2f} GiB)")
