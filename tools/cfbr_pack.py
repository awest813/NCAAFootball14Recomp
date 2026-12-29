#!/usr/bin/env python3
"""
cfbr_pack.py - Modular Uniform, Field & UI Pack Tool for Xbox 360 CFB Revamped

Builds on cfbr_ast.py to provide a clean asset-editing workflow for:
  - Modular DLC uniform/helmet/pants/socks packs (*_big.ast + EA_PackageMeta.xml)
  - Nested BGFA1.05 sub-archives inside qkl_fe2ig.AST, qkl_interface.AST, qkl_boot.AST

Commands:
  inventory      <mod_root> [--team STR]                 List installed DLC team assets
  export-uniform <big_ast> <work_dir> [--png]            Unpack *_big.ast -> .xpr2 + .dds (+ .png)
  import-uniform <work_dir> <out_big_ast>                Rebuild *_big.ast from edited .dds files
  create-dlc     <pack_name> <src_dir> <mod_root>        Install modular override DLC pack
  extract-nested <outer.ast> <idx_or_hash> <work_dir>    Unpack nested field/UI .AST -> .dds (+ .png)
  patch-nested   <outer.ast> <idx_or_hash> <work_dir> <out.ast>
                                                         Repack edited nested .AST back into outer .AST
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import json
import shutil
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cfbr_ast as ca  # noqa: E402

TITLE_ID = "454109B6"
DLC_SUBPATH = Path("userdata") / "0000000000000000" / TITLE_ID / "00000002"


def _dds_to_png(dds_path: Path) -> Optional[Path]:
    try:
        from PIL import Image
    except ImportError:
        return None
    try:
        im = Image.open(dds_path)
        png_path = dds_path.with_suffix(".png")
        im.save(png_path)
        return png_path
    except Exception:
        return None


def cmd_inventory(args: argparse.Namespace) -> int:
    mod_root = Path(args.mod_root)
    dlc_root = mod_root / DLC_SUBPATH
    if not dlc_root.is_dir():
        print(f"ERROR: DLC directory not found at {dlc_root}")
        return 1

    flt = (args.team or "").lower()
    total_packs = 0
    total_asts = 0
    by_category: Dict[str, int] = {"HELMET": 0, "JERSEY": 0, "PANTS": 0, "SOCKS": 0, "OTHER": 0}
    matched: List[Tuple[str, str, int]] = []

    for pack_dir in sorted(p for p in dlc_root.iterdir() if p.is_dir()):
        total_packs += 1
        content_dir = pack_dir / "Content"
        if not content_dir.is_dir():
            continue
        for f in sorted(content_dir.iterdir()):
            if not f.is_file() or not f.name.lower().endswith(".ast"):
                continue
            total_asts += 1
            up = f.name.upper()
            if "HELMET" in up:
                by_category["HELMET"] += 1
            elif "JERSEY" in up:
                by_category["JERSEY"] += 1
            elif "PANTS" in up:
                by_category["PANTS"] += 1
            elif "SOCKS" in up:
                by_category["SOCKS"] += 1
            else:
                by_category["OTHER"] += 1

            if flt and flt in f.name.lower():
                matched.append((pack_dir.name, f.name, f.stat().st_size))

    print(f"DLC root:    {dlc_root}")
    print(f"Packages:    {total_packs}")
    print(
        f"AST assets:  {total_asts} "
        f"(helmets={by_category['HELMET']}, jerseys={by_category['JERSEY']}, "
        f"pants={by_category['PANTS']}, socks={by_category['SOCKS']}, other={by_category['OTHER']})"
    )
    if flt:
        print(f"\nMatches for '{args.team}' ({len(matched)}):")
        for pack, name, sz in matched:
            print(f"  [{pack:24s}] {name:48s} {sz:9,d} B")
    return 0


def cmd_export_uniform(args: argparse.Namespace) -> int:
    src = Path(args.big_ast)
    out = Path(args.work_dir)
    rc = ca.cmd_extract(
        argparse.Namespace(
            ast=str(src),
            out_dir=str(out),
            filter="",
            limit=0,
            decode_dds=True,
        )
    )
    if rc != 0:
        return rc
    if args.png:
        png_count = 0
        for dds in sorted(out.glob("*.dds")):
            if _dds_to_png(dds):
                png_count += 1
        print(f"Rendered {png_count} PNG preview(s) in {out}")
    return 0


def cmd_import_uniform(args: argparse.Namespace) -> int:
    work_dir = Path(args.work_dir)
    out_ast = Path(args.out_big_ast)
    rc = ca.cmd_repack(
        argparse.Namespace(
            manifest_dir=str(work_dir),
            out_ast=str(out_ast),
            apply_dds=True,
        )
    )
    if rc != 0:
        return rc
    return ca.cmd_validate(argparse.Namespace(ast=str(out_ast), deep=True))


def cmd_create_dlc(args: argparse.Namespace) -> int:
    mod_root = Path(args.mod_root)
    src_dir = Path(args.src_dir)
    pack_dir = mod_root / DLC_SUBPATH / args.pack_name
    content_dir = pack_dir / "Content"
    content_dir.mkdir(parents=True, exist_ok=True)

    date_str = args.date or datetime.date.today().strftime("%Y%m%d")
    pack_id = f"{zlib.crc32(args.pack_name.encode('utf-8')) & 0xFFFFFFFF:08x}"

    copied = 0
    for f in sorted(src_dir.iterdir()):
        if not f.is_file():
            continue
        ext = f.suffix.lower()
        if ext == ".ast":
            # Validate every .ast before installing into the live mod directory
            rc = ca.cmd_validate(argparse.Namespace(ast=str(f), deep=True))
            if rc != 0:
                print(f"ABORT: {f.name} failed deep validation")
                return rc
            shutil.copy2(f, content_dir / f.name)
            copied += 1
        elif ext == ".xml" and f.name.lower() != "ea_packagemeta.xml":
            shutil.copy2(f, content_dir / f.name)
            copied += 1

    meta_xml = (
        "<?xml version='1.0' standalone='no'?>\n"
        f'<downloadcontent name="{args.pack_name}" id="{pack_id}" '
        f'contenttype="1" numfiles="{copied}" date="{date_str}">\n'
        "</downloadcontent>\n"
    )
    (pack_dir / "EA_PackageMeta.xml").write_text(meta_xml, encoding="utf-8")
    print(f"Installed modular DLC pack '{args.pack_name}' ({copied} files, date={date_str}) -> {pack_dir}")
    return 0


def _find_entry(entries: List[ca.AstEntry], key: str) -> ca.AstEntry:
    if key.isdigit():
        idx = int(key)
        if 0 <= idx < len(entries):
            return entries[idx]
    k = key.lower().removeprefix("0x")
    for e in entries:
        if e.hash_hex == k:
            return e
    raise KeyError(f"Entry '{key}' not found in archive")


def cmd_extract_nested(args: argparse.Namespace) -> int:
    outer_path = Path(args.outer_ast)
    work_dir = Path(args.work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)

    _, entries = ca.parse_ast(outer_path)
    target = _find_entry(entries, args.key)
    with outer_path.open("rb") as f:
        sub_bytes = ca.read_entry_payload(f, target, decompress=True)

    sub_ast = work_dir / f"_nested_{target.hash_hex}.ast"
    sub_ast.write_bytes(sub_bytes)
    rc = ca.cmd_extract(
        argparse.Namespace(
            ast=str(sub_ast),
            out_dir=str(work_dir),
            filter="",
            limit=0,
            decode_dds=True,
        )
    )
    if rc != 0:
        return rc
    if args.png:
        png_count = 0
        for dds in sorted(work_dir.glob("*.dds")):
            if _dds_to_png(dds):
                png_count += 1
        print(f"Rendered {png_count} PNG preview(s) in {work_dir}")
    return 0


def cmd_patch_nested(args: argparse.Namespace) -> int:
    outer_path = Path(args.outer_ast)
    work_dir = Path(args.work_dir)
    out_path = Path(args.out_ast)

    hdr, entries = ca.parse_ast(outer_path)
    target = _find_entry(entries, args.key)

    rebuilt_sub = work_dir / f"_rebuilt_{target.hash_hex}.ast"
    rc = ca.cmd_repack(
        argparse.Namespace(
            manifest_dir=str(work_dir),
            out_ast=str(rebuilt_sub),
            apply_dds=True,
        )
    )
    if rc != 0:
        return rc
    rc = ca.cmd_validate(argparse.Namespace(ast=str(rebuilt_sub), deep=True))
    if rc != 0:
        return rc

    new_sub_bytes = rebuilt_sub.read_bytes()
    items: List[Tuple[ca.AstEntry, bytes]] = []
    with outer_path.open("rb") as f:
        for e in entries:
            if e.index == target.index:
                if e.is_compressed:
                    stored = zlib.compress(new_sub_bytes, level=6)
                    e_new = dataclasses.replace(
                        e,
                        stored_size=len(stored),
                        size_delta=max(0, len(new_sub_bytes) - len(stored)),
                    )
                    items.append((e_new, stored))
                else:
                    e_new = dataclasses.replace(e, stored_size=len(new_sub_bytes), size_delta=0)
                    items.append((e_new, new_sub_bytes))
            else:
                f.seek(e.offset)
                items.append((e, f.read(e.stored_size)))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(ca.build_ast_bytes(hdr, items, recompress=False))
    print(f"Patched nested [{target.index}] {target.hash_hex} -> {out_path} ({out_path.stat().st_size:,} bytes)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Modular Uniform, Field & UI Pack Tool for Xbox 360 CFBR")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("inventory")
    p.add_argument("mod_root")
    p.add_argument("--team", default="")
    p.set_defaults(func=cmd_inventory)

    p = sub.add_parser("export-uniform")
    p.add_argument("big_ast")
    p.add_argument("work_dir")
    p.add_argument("--png", action="store_true")
    p.set_defaults(func=cmd_export_uniform)

    p = sub.add_parser("import-uniform")
    p.add_argument("work_dir")
    p.add_argument("out_big_ast")
    p.set_defaults(func=cmd_import_uniform)

    p = sub.add_parser("create-dlc")
    p.add_argument("pack_name")
    p.add_argument("src_dir")
    p.add_argument("mod_root")
    p.add_argument("--date", default="")
    p.set_defaults(func=cmd_create_dlc)

    p = sub.add_parser("extract-nested")
    p.add_argument("outer_ast")
    p.add_argument("key", help="Entry index or 16-hex hash")
    p.add_argument("work_dir")
    p.add_argument("--png", action="store_true")
    p.set_defaults(func=cmd_extract_nested)

    p = sub.add_parser("patch-nested")
    p.add_argument("outer_ast")
    p.add_argument("key", help="Entry index or 16-hex hash")
    p.add_argument("work_dir")
    p.add_argument("out_ast")
    p.set_defaults(func=cmd_patch_nested)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
