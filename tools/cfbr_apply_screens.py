#!/usr/bin/env python3
"""
cfbr_apply_screens.py - Replace Start Menu & Loading Screens in Xbox 360 CFB Revamped ONLY.

Never modifies stock NCAA Football 14 files. Automatically backs up original CFBR .AST
archives into <mod_root>/backups/ before patching.
"""

from __future__ import annotations

import argparse
import dataclasses
import io
import shutil
import struct
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Tuple

from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cfbr_ast as ca  # noqa: E402


# Exact CFB Revamped v21 hashes for Start Menu (4-tile 1280x768 DXT1 DDS)
START_TILES_BOOT370 = {
    # Clean Gunner Stockton splash (entries 7..10 in qkl_boot[370] & qkl_interface[541])
    "494cb5616390000c": ("clean", (1024, 0, 1280, 512)),    # 256x512 top-right
    "494cb5616390000d": ("clean", (0, 0, 1024, 512)),       # 1024x512 top-left
    "494cb5616390000e": ("clean", (1024, 512, 1280, 768)),  # 256x256 bottom-right
    "494cb5616390000f": ("clean", (0, 512, 1024, 768)),     # 1024x256 bottom-left
}

START_TILES_BOOT402_90 = {
    # Clean variant (entries 0..3)
    "c40388e4d8d00001": ("clean", (1024, 0, 1280, 512)),
    "c40388e4d8d00002": ("clean", (0, 0, 1024, 512)),
    "c40388e4d8d00003": ("clean", (1024, 512, 1280, 768)),
    "c40388e4d8d00004": ("clean", (0, 512, 1024, 768)),
    # "PRESS START" variant (entries 7..10)
    "c40388e4d8d0000b": ("press_start", (1024, 0, 1280, 512)),
    "c40388e4d8d0000c": ("press_start", (0, 0, 1024, 512)),
    "c40388e4d8d0000d": ("press_start", (1024, 512, 1280, 768)),
    "c40388e4d8d0000e": ("press_start", (0, 512, 1024, 768)),
}

# All 16 loading screen slots (1024x512 DXT1 XPR2) inside sub-archive 1365946048b799d0
LOADING_SUBARCHIVE_HASH = "1365946048b799d0"
LOADING_SLOT_HASHES = [f"e4efda24000000{0xC8 + i:02x}" for i in range(16)]


def fit_cover(im: Image.Image, target_w: int, target_h: int) -> Image.Image:
    im = im.convert("RGB")
    src_w, src_h = im.size
    scale = max(target_w / src_w, target_h / src_h)
    nw, nh = int(round(src_w * scale)), int(round(src_h * scale))
    resized = im.resize((nw, nh), Image.Resampling.LANCZOS)
    left = (nw - target_w) // 2
    top = (nh - target_h) // 2
    cropped = resized.crop((left, top, left + target_w, top + target_h))
    return cropped.filter(ImageFilter.UnsharpMask(radius=0.8, percent=45, threshold=3))


def encode_dds_dxt1(im: Image.Image, with_mipmaps: bool = True) -> bytes:
    """Encode an RGB PIL image to a standard DDS DXT1 file (optionally with full mip chain)."""
    im = im.convert("RGB")
    w, h = im.size
    mips: List[bytes] = []
    cw, ch = w, h
    cur = im
    while True:
        buf = io.BytesIO()
        cur.save(buf, format="DDS", pixel_format="DXT1")
        raw = buf.getvalue()
        mips.append(raw[128:])
        if not with_mipmaps or (cw == 1 and ch == 1):
            break
        cw = max(1, cw // 2)
        ch = max(1, ch // 2)
        cur = im.resize((cw, ch), Image.Resampling.LANCZOS)

    hdr = bytearray(128)
    hdr[0:4] = b"DDS "
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000  # CAPS | HEIGHT | WIDTH | PIXELFORMAT | LINEARSIZE
    caps = 0x1000  # TEXTURE
    if with_mipmaps and len(mips) > 1:
        flags |= 0x20000  # MIPMAPCOUNT
        caps |= 0x400008  # COMPLEX | MIPMAP
    struct.pack_into("<7I", hdr, 4, 124, flags, h, w, len(mips[0]), 0, len(mips))
    struct.pack_into("<II4sIIIII", hdr, 76, 32, 0x4, b"DXT1", 0, 0, 0, 0, 0)
    struct.pack_into("<I", hdr, 108, caps)
    return bytes(hdr) + b"".join(mips)


def make_start_canvases(start_img_path: Path) -> Tuple[Image.Image, Image.Image]:
    """Return (clean_1280x768, press_start_1280x768) canvases."""
    base_720 = fit_cover(Image.open(start_img_path), 1280, 720)
    clean = Image.new("RGB", (1280, 768), (10, 10, 12))
    clean.paste(base_720, (0, 0))
    # Repeat bottom edge softly into 720..768 so texture filtering never bleeds black
    bottom_strip = base_720.crop((0, 718, 1280, 720)).resize((1280, 48), Image.Resampling.BILINEAR)
    clean.paste(bottom_strip, (0, 720))

    # Create Press Start variant with a sleek translucent bottom-center banner
    press = clean.convert("RGBA")
    overlay = Image.new("RGBA", press.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)

    # Full-width subtle crimson/charcoal ribbon near the bottom (y=638..692)
    bar_top, bar_bot = 638, 692
    draw.rectangle([(0, bar_top), (1280, bar_bot)], fill=(14, 10, 12, 185))
    draw.rectangle([(0, bar_top), (1280, bar_top + 2)], fill=(186, 12, 47, 235))
    draw.rectangle([(0, bar_bot - 2), (1280, bar_bot)], fill=(186, 12, 47, 235))

    font = None
    for fpath in [
        r"C:\Windows\Fonts\bahnschrift.ttf",
        r"C:\Windows\Fonts\segoeuib.ttf",
        r"C:\Windows\Fonts\arialbd.ttf",
    ]:
        if Path(fpath).exists():
            font = ImageFont.truetype(fpath, 30)
            break
    if font is None:
        font = ImageFont.load_default()

    label = "PRESS  START"
    bbox = draw.textbbox((0, 0), label, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    tx = (1280 - tw) // 2
    ty = bar_top + (bar_bot - bar_top - th) // 2 - bbox[1]
    # Subtle drop shadow + crisp white text
    draw.text((tx + 2, ty + 2), label, font=font, fill=(0, 0, 0, 220))
    draw.text((tx, ty), label, font=font, fill=(248, 248, 248, 255))

    press = Image.alpha_composite(press, overlay).convert("RGB")
    return clean, press


def patch_ast_bytes_in_memory(
    ast_bytes: bytes,
    replacements: Dict[str, bytes],
    tmp_dir: Path,
    tag: str,
) -> Tuple[bytes, int]:
    """Patch entries by 16-hex hash inside an in-memory BGFA1.05 buffer."""
    tmp_in = tmp_dir / f"_in_{tag}.ast"
    tmp_in.write_bytes(ast_bytes)
    hdr, entries = ca.parse_ast(tmp_in)
    items: List[Tuple[ca.AstEntry, bytes]] = []
    changed = 0
    with tmp_in.open("rb") as f:
        for e in entries:
            if e.hash_hex in replacements:
                new_raw = replacements[e.hash_hex]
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
                changed += 1
            else:
                f.seek(e.offset)
                items.append((e, f.read(e.stored_size)))
    tmp_in.unlink(missing_ok=True)
    return ca.build_ast_bytes(hdr, items, recompress=False), changed


def patch_top_level_ast(
    ast_path: Path,
    replacements: Dict[str, bytes],
    temp_dir: Path | None = None,
) -> int:
    """Stream-patch a top-level .AST using minimal RAM and optional cross-drive temp_dir."""
    hdr, entries = ca.parse_ast(ast_path)

    # Pre-compress replacements and compute final header + entry table
    prepared: Dict[int, Tuple[ca.AstEntry, bytes]] = {}
    changed = 0
    for e in entries:
        if e.hash_hex in replacements:
            new_raw = replacements[e.hash_hex]
            if e.is_compressed:
                stored = zlib.compress(new_raw, level=6)
                e_new = dataclasses.replace(
                    e,
                    stored_size=len(stored),
                    size_delta=max(0, len(new_raw) - len(stored)),
                )
                prepared[e.index] = (e_new, stored)
            else:
                e_new = dataclasses.replace(e, stored_size=len(new_raw), size_delta=0)
                prepared[e.index] = (e_new, new_raw)
            changed += 1

    tidx_b = 1
    hash_b = hdr.hash_bytes
    off_b = 4
    csz_b = 4
    usz_b = 4
    off_shift = 0
    name_len = hdr.name_len
    n_types = len(hdr.types)
    count = len(entries)
    stride = 1 + tidx_b + hash_b + off_b + csz_b + usz_b + name_len
    table_offset = 0x40
    table_size = n_types * 4 + count * stride

    out_hdr = bytearray(64)
    out_hdr[0:8] = ca.BGFA_MAGIC
    struct.pack_into("<6I", out_hdr, 8, count + 1, count, table_offset, 0, table_size, 0)
    out_hdr[32:40] = bytes([hdr.b0, tidx_b, hash_b, off_b, csz_b, usz_b, off_shift, hdr.b7])
    struct.pack_into("<2I", out_hdr, 40, n_types, name_len)
    type_table = struct.pack(f"<{n_types}I", *hdr.types)

    cur_off = table_offset + table_size
    entry_rows = bytearray()
    for e in entries:
        e_eff = prepared[e.index][0] if e.index in prepared else e
        row = bytearray()
        row.append(e_eff.comp_flag)
        row.extend(e_eff.type_index.to_bytes(tidx_b, "little"))
        row.extend(e_eff.asset_hash.to_bytes(hash_b, "little"))
        row.extend((cur_off >> off_shift).to_bytes(off_b, "little"))
        row.extend(e_eff.stored_size.to_bytes(csz_b, "little"))
        row.extend(e_eff.size_delta.to_bytes(usz_b, "little"))
        if name_len:
            nb = e_eff.name.encode("ascii", "replace")[: name_len - 1]
            row.extend(nb.ljust(name_len, b"\x00"))
        entry_rows.extend(row)
        cur_off += e_eff.stored_size

    tmp_out = (temp_dir / (ast_path.name + ".tmp")) if temp_dir else ast_path.with_suffix(".AST.tmp")
    tmp_out.parent.mkdir(parents=True, exist_ok=True)
    with ast_path.open("rb") as fin, tmp_out.open("wb") as fout:
        fout.write(out_hdr)
        fout.write(type_table)
        fout.write(entry_rows)
        for e in entries:
            if e.index in prepared:
                fout.write(prepared[e.index][1])
            else:
                fin.seek(e.offset)
                rem = e.stored_size
                while rem > 0:
                    chunk = fin.read(min(rem, 4 * 1024 * 1024))
                    if not chunk:
                        raise EOFError(f"Unexpected EOF reading entry {e.index} from {ast_path}")
                    fout.write(chunk)
                    rem -= len(chunk)

    # Validate before overwriting target
    rc = ca.cmd_validate(argparse.Namespace(ast=str(tmp_out), deep=False))
    if rc != 0:
        tmp_out.unlink(missing_ok=True)
        raise RuntimeError(f"Temp patched archive failed validation: {tmp_out}")

    if temp_dir and temp_dir.drive.lower() != ast_path.drive.lower():
        # Unlink first to break any NTFS hardlink (e.g. to Downloads) and avoid 2x space on C:
        ast_path.unlink(missing_ok=True)
        shutil.copyfile(tmp_out, ast_path)
        tmp_out.unlink(missing_ok=True)
    else:
        tmp_out.replace(ast_path)
    return changed


def backup_once(src: Path, backup_dir: Path) -> None:
    backup_dir.mkdir(parents=True, exist_ok=True)
    dst = backup_dir / src.name
    if not dst.exists():
        print(f"Backing up original CFBR {src.name} -> {dst}")
        shutil.copy2(src, dst)


def make_native_loading_screen(
    img_path: Path,
    cfbr_badge: Image.Image | None = None,
) -> Image.Image:
    """Style a 16:9 player photo into a native-feeling CFB Revamped loading screen (1024x512).

    - Composes at 1280x720 (exact display aspect) before final anamorphic 1024x512 resize.
    - Lifts the player card slightly above NCAA 14's bottom LOADING spinner safe zone (y=644..720).
    - Adds a subtle cinematic vignette, sleek obsidian broadcast footer bar with gold hairline,
      and the authentic CFB Revamped emblem from qkl_interface.AST in the top-left corner.
    """
    base = fit_cover(Image.open(img_path), 1280, 720)
    # Fit the artwork into y=0..660 so the player's bottom bio text sits cleanly ABOVE the
    # y=664 broadcast hairline and NCAA 14's bottom LOADING spinner bar (y=664..720).
    canvas = Image.new("RGB", (1280, 720), (10, 12, 16))
    lifted = base.resize((1280, 660), Image.Resampling.LANCZOS)
    canvas.paste(lifted, (0, 0))
    strip = lifted.crop((0, 656, 1280, 660)).resize((1280, 60), Image.Resampling.BILINEAR)
    canvas.paste(strip, (0, 660))

    rgba = canvas.convert("RGBA")
    overlay = Image.new("RGBA", (1280, 720), (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)

    # Top subtle dark gradient (0..96px) for clean corner badge legibility
    for y in range(96):
        alpha = int(115 * (1.0 - y / 96.0) ** 1.6)
        draw.line([(0, y), (1280, y)], fill=(8, 10, 14, alpha))

    # Gentle dark vignette just above the hairline (628..664) without obscuring bio text
    for y in range(628, 664):
        t = (y - 628) / 36.0
        alpha = int(110 * (t ** 1.6))
        draw.line([(0, y), (1280, y)], fill=(8, 10, 14, alpha))

    # Dedicated obsidian lower-third broadcast footer (y=664..720) for NCAA 14's LOADING spinner
    draw.rectangle([(0, 664), (1280, 720)], fill=(10, 12, 16, 238))
    # Crisp ESPN/CFBR broadcast gold hairline rule + subtle crimson accent ends
    draw.rectangle([(0, 664), (1280, 666)], fill=(212, 175, 55, 235))
    draw.rectangle([(0, 664), (180, 666)], fill=(186, 12, 47, 245))
    draw.rectangle([(1100, 664), (1280, 666)], fill=(186, 12, 47, 245))

    # Subtle side edge vignette
    for x in range(64):
        alpha = int(85 * (1.0 - x / 64.0) ** 1.8)
        draw.line([(x, 0), (x, 664)], fill=(6, 8, 12, alpha))
        draw.line([(1279 - x, 0), (1279 - x, 664)], fill=(6, 8, 12, alpha))

    rgba = Image.alpha_composite(rgba, overlay)

    # Composite the authentic CFB Revamped badge in the top-left corner
    if cfbr_badge is not None:
        badge = cfbr_badge.convert("RGBA").resize((84, 84), Image.Resampling.LANCZOS)
        # Soft drop shadow behind badge
        shadow = Image.new("RGBA", badge.size, (0, 0, 0, 0))
        s_alpha = badge.split()[3].point(lambda v: int(v * 0.55))
        shadow.paste((0, 0, 0, 255), (0, 0), s_alpha)
        shadow = shadow.filter(ImageFilter.GaussianBlur(radius=3))
        rgba.alpha_composite(shadow, (30, 24))
        # Slightly soften opacity to 90% so it blends naturally
        r, g, b, a = badge.split()
        a = a.point(lambda v: int(v * 0.90))
        rgba.alpha_composite(Image.merge("RGBA", (r, g, b, a)), (28, 20))

    # Anamorphic resize to 1024x512 (NCAA 14 stretches 1024x512 back to 16:9 on display)
    final = (
        rgba.convert("RGB")
        .resize((1024, 512), Image.Resampling.LANCZOS)
        .filter(ImageFilter.UnsharpMask(radius=0.7, percent=40, threshold=3))
    )
    return final


def extract_cfbr_badge(iface_ast: Path, work_dir: Path) -> Image.Image | None:
    """Extract the official College Football Revamped emblem (#119) from qkl_interface.AST[122]."""
    try:
        _, entries = ca.parse_ast(iface_ast)
        sub_e = next((e for e in entries if e.hash_hex == "094ba24caa97c28d"), None)
        if not sub_e:
            return None
        with iface_ast.open("rb") as f:
            sub_bytes = ca.read_entry_payload(f, sub_e, decompress=True)
        tmp = work_dir / "_tmp_logos122.ast"
        tmp.write_bytes(sub_bytes)
        _, se = ca.parse_ast(tmp)
        badge_e = se[119]
        with tmp.open("rb") as sf:
            xpr = ca.read_entry_payload(sf, badge_e, decompress=True)
        tmp.unlink(missing_ok=True)
        dds = ca.xpr2_to_dds_bytes(xpr)
        dp = work_dir / "_tmp_badge.dds"
        dp.write_bytes(dds)
        im = Image.open(dp).convert("RGBA")
        im.load()
        dp.unlink(missing_ok=True)
        return im
    except Exception:
        return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Apply custom Start Menu & Loading Screens to CFB Revamped")
    ap.add_argument("--mod-root", required=True, help="Path to installed CFB Revamped mod folder")
    ap.add_argument("--start-image", required=True, help="Path to Start Menu image (e.g. Gunner Stockton)")
    ap.add_argument("--loading-images", nargs="+", required=True, help="Paths to Loading Screen images")
    ap.add_argument("--work-dir", required=True, help="Scratch directory for previews & temp files")
    ap.add_argument("--temp-dir", default="", help="Optional cross-drive temp directory for large .AST rewrites")
    ap.add_argument("--backup-dir", default="", help="Optional backup directory (omit to skip duplicating multi-GB originals)")
    args = ap.parse_args()

    mod_root = Path(args.mod_root)
    game_dir = mod_root / "game"
    backup_dir = Path(args.backup_dir) if args.backup_dir else None
    temp_dir = Path(args.temp_dir) if args.temp_dir else None
    work_dir = Path(args.work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)

    # Safety guard: refuse if path looks like stock assets\game
    if "revamped" not in str(mod_root).lower() and "cfbr" not in str(mod_root).lower():
        print(f"REFUSING to patch non-CFBR path: {mod_root}")
        return 1

    boot_ast = game_dir / "qkl_boot.AST"
    iface_ast = game_dir / "qkl_interface.AST"
    fe2ig_ast = game_dir / "qkl_fe2ig.AST"
    for p in (boot_ast, iface_ast, fe2ig_ast):
        if not p.is_file():
            print(f"ERROR: missing {p}")
            return 1
        if backup_dir:
            backup_once(p, backup_dir)

    # 1. Build Start Menu canvases & 4-tile DXT1 DDS payloads
    print("Preparing Start Menu (Gunner Stockton)...")
    clean_canvas, press_canvas = make_start_canvases(Path(args.start_image))
    clean_canvas.crop((0, 0, 1280, 720)).save(work_dir / "preview_start_clean.png")
    press_canvas.crop((0, 0, 1280, 720)).save(work_dir / "preview_start_press.png")

    tile_cache: Dict[Tuple[str, Tuple[int, int, int, int]], bytes] = {}
    def get_tile(variant: str, box: Tuple[int, int, int, int]) -> bytes:
        key = (variant, box)
        if key not in tile_cache:
            src = clean_canvas if variant == "clean" else press_canvas
            tile_cache[key] = encode_dds_dxt1(src.crop(box), with_mipmaps=True)
        return tile_cache[key]

    rep_boot370 = {h: get_tile(v, b) for h, (v, b) in START_TILES_BOOT370.items()}
    rep_boot402_90 = {h: get_tile(v, b) for h, (v, b) in START_TILES_BOOT402_90.items()}

    # 2. Patch qkl_boot.AST (entries d84fc015337f8240 and 071f29a9637fe308 -> 551168aabc8ba5cf)
    print("Patching qkl_boot.AST...")
    _, boot_entries = ca.parse_ast(boot_ast)
    bmap = {e.hash_hex: e for e in boot_entries}
    with boot_ast.open("rb") as f:
        sub370 = ca.read_entry_payload(f, bmap["d84fc015337f8240"], decompress=True)
        sub402 = ca.read_entry_payload(f, bmap["071f29a9637fe308"], decompress=True)

    new_sub370, c1 = patch_ast_bytes_in_memory(sub370, rep_boot370, work_dir, "boot370")

    # Nested 2 levels: 071f29a9637fe308 -> 551168aabc8ba5cf
    tmp402 = work_dir / "_tmp_402.ast"
    tmp402.write_bytes(sub402)
    _, e402 = ca.parse_ast(tmp402)
    m402 = {e.hash_hex: e for e in e402}
    with tmp402.open("rb") as f:
        sub90 = ca.read_entry_payload(f, m402["551168aabc8ba5cf"], decompress=True)
    tmp402.unlink(missing_ok=True)
    new_sub90, c2 = patch_ast_bytes_in_memory(sub90, rep_boot402_90, work_dir, "boot402_90")
    new_sub402, _ = patch_ast_bytes_in_memory(sub402, {"551168aabc8ba5cf": new_sub90}, work_dir, "boot402")

    patch_top_level_ast(
        boot_ast,
        {
            "d84fc015337f8240": new_sub370,
            "071f29a9637fe308": new_sub402,
        },
        temp_dir=temp_dir,
    )
    print(f"  qkl_boot.AST patched ({c1} splash tiles + {c2} Press Start tiles)")

    # 3. Build 16 Loading Screen XPR2 textures (1024x512 DXT1) cycling across all provided images.
    # Styled with native CFB Revamped broadcast framing, bottom LOADING safe-zone bar, and
    # the official CFB Revamped emblem extracted from qkl_interface.AST.
    print(f"Preparing {len(args.loading_images)} Native-Styled Loading Screen(s) -> 16 XPR2 slots...")
    cfbr_badge = extract_cfbr_badge(iface_ast, work_dir)
    if cfbr_badge is not None:
        print("  Extracted official CFB Revamped emblem for corner broadcast bug")
    loading_dds: List[bytes] = []
    for idx, img_p in enumerate(args.loading_images):
        im_1024 = make_native_loading_screen(Path(img_p), cfbr_badge=cfbr_badge)
        im_1024.resize((1280, 720), Image.Resampling.LANCZOS).save(
            work_dir / f"preview_loading_{idx + 1}_16x9.png"
        )
        loading_dds.append(encode_dds_dxt1(im_1024, with_mipmaps=False))

    # Extract sub-archive 1365946048b799d0 from qkl_interface.AST and replace all 16 loading slots
    _, iface_entries = ca.parse_ast(iface_ast)
    imap = {e.hash_hex: e for e in iface_entries}
    with iface_ast.open("rb") as f:
        sub541 = ca.read_entry_payload(f, imap["a885092ba7c5454f"], decompress=True)
        sub_load = ca.read_entry_payload(f, imap[LOADING_SUBARCHIVE_HASH], decompress=True)

    new_sub541, c3 = patch_ast_bytes_in_memory(sub541, rep_boot370, work_dir, "iface541")

    tmp_load = work_dir / "_tmp_load.ast"
    tmp_load.write_bytes(sub_load)
    _, load_entries = ca.parse_ast(tmp_load)
    lmap = {e.hash_hex: e for e in load_entries}
    rep_load: Dict[str, bytes] = {}
    with tmp_load.open("rb") as f:
        for slot_i, h in enumerate(LOADING_SLOT_HASHES):
            tmpl_xpr2 = ca.read_entry_payload(f, lmap[h], decompress=True)
            dds = loading_dds[slot_i % len(loading_dds)]
            rep_load[h] = ca.dds_to_xpr2_bytes(dds, tmpl_xpr2)
    tmp_load.unlink(missing_ok=True)
    new_sub_load, c4 = patch_ast_bytes_in_memory(sub_load, rep_load, work_dir, "loading16")

    print("Patching qkl_interface.AST...")
    patch_top_level_ast(
        iface_ast,
        {
            "a885092ba7c5454f": new_sub541,
            LOADING_SUBARCHIVE_HASH: new_sub_load,
        },
        temp_dir=temp_dir,
    )
    print(f"  qkl_interface.AST patched ({c3} splash tiles + {c4} loading screens)")

    # 4. Also patch 1365946048b799d0 in qkl_fe2ig.AST so in-game/exit loading screens match too
    print("Patching qkl_fe2ig.AST (loading screens sub-archive)...")
    c5 = patch_top_level_ast(fe2ig_ast, {LOADING_SUBARCHIVE_HASH: new_sub_load}, temp_dir=temp_dir)
    print(f"  qkl_fe2ig.AST patched ({c5} sub-archive)")

    # 5. Deep-validate qkl_boot.AST and qkl_interface.AST (and header-validate qkl_fe2ig.AST)
    rc = ca.cmd_validate(argparse.Namespace(ast=str(boot_ast), deep=True))
    rc |= ca.cmd_validate(argparse.Namespace(ast=str(iface_ast), deep=True))
    rc |= ca.cmd_validate(argparse.Namespace(ast=str(fe2ig_ast), deep=False))
    if rc != 0:
        print("VALIDATION FAILED!")
        return rc

    print("ALL CFB REVAMPED SCREENS APPLIED & VALIDATED CLEANLY!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
