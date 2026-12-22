#!/usr/bin/env python3
"""Dump XEX2 optional headers, execution info and delta patch descriptor.
Header key names taken from Xenia's xex2_info.h."""
import struct, sys, hashlib
from pathlib import Path

KEYS = {
    0x000002FF:"RESOURCE_INFO", 0x000003FF:"FILE_FORMAT_INFO",
    0x000005FF:"DELTA_PATCH_DESCRIPTOR", 0x000080FF:"BOUNDING_PATH",
    0x00008105:"DEVICE_ID", 0x00010001:"ORIGINAL_BASE_ADDRESS",
    0x00010100:"ENTRY_POINT", 0x00010201:"IMAGE_BASE_ADDRESS",
    0x000103FF:"IMPORT_LIBRARIES", 0x00018002:"CHECKSUM_TIMESTAMP",
    0x00018102:"ENABLED_FOR_CALLCAP", 0x00018200:"ENABLED_FOR_FASTCAP",
    0x000183FF:"ORIGINAL_PE_NAME", 0x000200FF:"STATIC_LIBRARIES",
    0x00020104:"TLS_INFO", 0x00020200:"DEFAULT_STACK_SIZE",
    0x00020301:"DEFAULT_FS_CACHE_SIZE", 0x00020401:"DEFAULT_HEAP_SIZE",
    0x00028002:"PAGE_HEAP_SIZE_AND_FLAGS", 0x00030000:"SYSTEM_FLAGS",
    0x00040006:"EXECUTION_INFO", 0x00040201:"TITLE_WORKSPACE_SIZE",
    0x00040310:"GAME_RATINGS", 0x00040404:"LAN_KEY",
    0x000405FF:"XBOX360_LOGO", 0x000406FF:"MULTIDISC_MEDIA_IDS",
    0x000407FF:"ALTERNATE_TITLE_IDS", 0x00040801:"ADDITIONAL_TITLE_MEMORY",
}
def ver(v): return f"{(v>>28)&0xF}.{(v>>24)&0xF}.{(v>>8)&0xFFFF}.{v&0xFF}"

def report(path,label):
    d=Path(path).read_bytes()
    if len(d) < 0x18 or d[:4] != b"XEX2":
        sys.exit(f"{path}: not an XEX2 file")
    print(f"\n{'='*70}\n{label}  {Path(path).name}\n{'='*70}")
    print(f"  {len(d):,} bytes   sha1 {hashlib.sha1(d).hexdigest()}")
    mf,pe,rs,si,n = struct.unpack_from(">IIIII",d,4)
    print(f"  module flags 0x{mf:08X}   PE data 0x{pe:X}   headers: {n}")
    oh={}
    print("  headers:")
    for i in range(n):
        k,v=struct.unpack_from(">II",d,0x18+i*8); oh[k]=v
        print(f"    0x{k:08X} -> 0x{v:08X}  {KEYS.get(k,'?')}")
    if 0x00040006 in oh:
        o=oh[0x00040006]; mid,vv,bv,tid=struct.unpack_from(">IIII",d,o)
        print(f"\n  EXECUTION INFO: media {mid:08X}  title {tid:08X}  version {ver(vv)}  base {ver(bv)}")
    if 0x000005FF in oh:
        o=oh[0x000005FF]
        size,tgt,src=struct.unpack_from(">III",d,o)
        dig=d[o+12:o+32]; key=d[o+32:o+48]
        soth,dhso,dhss,dhto,diso,diss,dito=struct.unpack_from(">7I",d,o+48)
        print(f"\n  *** DELTA PATCH DESCRIPTOR @0x{o:X} (size {size}) ***")
        print(f"      source version : {ver(src)}   <- what it patches FROM")
        print(f"      target version : {ver(tgt)}   <- what it produces")
        print(f"      digest_source  : {dig.hex()}")
        print(f"      image_key_src  : {key.hex()}")
        print(f"      target hdr size: {soth:,}")
        print(f"      delta headers  : src 0x{dhso:X} sz {dhss:,} -> tgt 0x{dhto:X}")
        print(f"      delta image    : src 0x{diso:X} sz {diss:,} -> tgt 0x{dito:X}")
    else:
        print("\n  (no DELTA_PATCH_DESCRIPTOR)")

if len(sys.argv) < 2:
    sys.exit(f"usage: {sys.argv[0]} <base.xex> [patch.xexp ...]")

labels = ["BASE ", "PATCH"]
for i, path in enumerate(sys.argv[1:]):
    label = labels[i] if i < len(labels) else f"FILE{i+1}"
    report(path, label)
