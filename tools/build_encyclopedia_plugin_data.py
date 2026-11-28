#!/usr/bin/env python3
"""Build the standalone MHGU encyclopedia Forge plugin data file (EPDB1001 v2).

Source: runtime/encyclopedia_data.h (MHGUEZ1 zlib-wrapped MHGUEB1 v2 blob).
Output: plugins/encyclopedia/plugin_data.bin

Layout is single-file, little-endian:

  header 80 bytes: magic 'EPDB1001', u32 version=2, cats, entries,
                   icon_w, icon_h, icon_count,
                   cat_off, ent_off, group_off, group_count,
                   names_off, names_len, details_off, details_len,
                   icon_z_off, icon_z_len, rect_off, rect_len
  cat    24 bytes: id, first, count, name_en_off, name_zh_off, reserved
  entry  40 bytes: cat, id, name_en_off, name_zh_off, icon, color,
                   group, detail_off, detail_len, reserved
  group  12 bytes: off (relative to details blob), len (raw DEFLATE bytes),
                   raw_len (uncompressed bytes)
  names blob: NUL-terminated UTF-8 strings; name_* offsets are relative to it
  details blob: one raw DEFLATE stream per group of up to 256 sequential entries.
                Group raw payload = concatenation of each entry's
                detail_en + NUL + detail_zh (no trailing NUL).
                entry.detail_off is the offset in the group's raw payload and
                entry.detail_len is that entry's raw payload length.
  icon_z: one raw DEFLATE stream of RGBA32 icon_w*icon_h*4 bytes
  rects: icon_count * (int16 x, y, w, h)

The source stores separate English and Chinese detail strings; the plugin splits
an entry's decompressed slice at its first NUL.

Run: python3 tools/build_encyclopedia_plugin_data.py
"""

from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "runtime" / "encyclopedia_data.h"
OUTPUT = ROOT / "plugins" / "encyclopedia" / "plugin_data.bin"

FILE_MAGIC = b"MHGUEZ1\x00"
RAW_MAGIC = b"MHGUEB1\x00"
RAW_VERSION = 2
RAW_HEADER_SIZE = 44
RAW_CAT_SIZE = 24
RAW_ENT_SIZE = 32

OUT_MAGIC = b"EPDB1001"
OUT_VERSION = 2
OUT_HEADER_SIZE = 80
OUT_CAT_SIZE = 24
OUT_ENT_SIZE = 40
OUT_GROUP_SIZE = 12
GROUP_ENTRIES = 256

EXPECTED_CATS = 10
EXPECTED_ENTRIES = 18877
EXPECTED_ICONS = 233


class BuildError(RuntimeError):
    pass


def load_source(path: Path) -> bytes:
    """Extract and decompress the embedded MHGUEZ1 blob."""
    text = path.read_text(encoding="utf-8")
    match = re.search(r"encyclopedia_blob\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not match:
        raise BuildError(f"{path}: encyclopedia_blob definition not found")
    packed = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", match.group(1)))
    if len(packed) < 16 or packed[:8] != FILE_MAGIC:
        raise BuildError("source blob has no MHGUEZ1 magic")
    raw_size, compressed = struct.unpack_from("<II", packed, 8)
    if 16 + compressed > len(packed):
        raise BuildError("source compressed length exceeds blob size")
    raw = zlib.decompress(packed[16 : 16 + compressed])
    if len(raw) != raw_size:
        raise BuildError(f"source raw size {len(raw)} != header {raw_size}")
    if raw[:8] != RAW_MAGIC:
        raise BuildError("source payload has no MHGUEB1 magic")
    return raw


def cstring(raw: bytes, offset: int, what: str) -> bytes:
    if offset >= len(raw):
        raise BuildError(f"{what}: offset {offset} outside source")
    end = raw.find(b"\x00", offset)
    if end < 0:
        raise BuildError(f"{what}: unterminated string at {offset}")
    return raw[offset:end]


def check_utf8(value: bytes, what: str) -> None:
    try:
        value.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise BuildError(f"{what}: invalid UTF-8 ({exc})") from exc


def deflate_raw(data: bytes) -> bytes:
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15)
    return compressor.compress(data) + compressor.flush()


def build(source: bytes) -> tuple[bytes, dict[str, int]]:
    if len(source) < RAW_HEADER_SIZE:
        raise BuildError("source payload is shorter than its header")
    version, cats, entries, _pool, icon_w, icon_h, icon_count, icon_off, rect_off = (
        struct.unpack_from("<9I", source, 8)
    )
    if version != RAW_VERSION:
        raise BuildError(f"source version {version} != {RAW_VERSION}")
    if cats != EXPECTED_CATS or entries != EXPECTED_ENTRIES or icon_count != EXPECTED_ICONS:
        raise BuildError(
            f"unexpected counts: cats={cats} entries={entries} icons={icon_count}"
        )

    cat_off = RAW_HEADER_SIZE
    ent_off = cat_off + cats * RAW_CAT_SIZE
    table_end = ent_off + entries * RAW_ENT_SIZE
    if table_end > len(source):
        raise BuildError("source tables extend past payload")

    notes: dict[str, int] = {}
    names_cache: dict[bytes, int] = {}
    names = bytearray()

    def intern(value: bytes) -> int:
        cached = names_cache.get(value)
        if cached is not None:
            return cached
        offset = len(names)
        names.extend(value)
        names.append(0)
        names_cache[value] = offset
        return offset

    # ---- categories -----------------------------------------------------
    categories = []
    prev_first = 0
    for i in range(cats):
        cid, first, count, name_en_off, name_zh_off, reserved = struct.unpack_from(
            "<6I", source, cat_off + i * RAW_CAT_SIZE
        )
        name_en = cstring(source, name_en_off, f"category {i} English name")
        name_zh = cstring(source, name_zh_off, f"category {i} Chinese name")
        check_utf8(name_en, f"category {i} English name")
        check_utf8(name_zh, f"category {i} Chinese name")
        if first != prev_first:
            raise BuildError(f"category {i} starts at {first}, expected {prev_first}")
        if count == 0 or first + count > entries:
            raise BuildError(f"category {i} range {first}+{count} is invalid")
        prev_first = first + count
        categories.append(
            (cid, first, count, intern(name_en), intern(name_zh), reserved)
        )
    if prev_first != entries:
        raise BuildError(f"categories cover {prev_first} of {entries} entries")

    # ---- entries --------------------------------------------------------
    records = []
    cat_ids = [c[0] for c in categories]
    expected_cat = []
    for cid, _first, count, *_ in categories:
        expected_cat.extend([cid] * count)

    missing_icon = 0
    max_detail = 0
    max_detail_entry = -1
    for i in range(entries):
        (
            cat,
            eid,
            name_en_off,
            name_zh_off,
            detail_en_off,
            detail_zh_off,
            icon,
            color,
        ) = struct.unpack_from("<8I", source, ent_off + i * RAW_ENT_SIZE)
        if cat not in cat_ids:
            raise BuildError(f"entry {i}: unknown category {cat}")
        if cat != expected_cat[i]:
            raise BuildError(f"entry {i}: category {cat} disagrees with category table")

        name_en = cstring(source, name_en_off, f"entry {i} English name")
        name_zh = cstring(source, name_zh_off, f"entry {i} Chinese name")
        detail_en = cstring(source, detail_en_off, f"entry {i} English detail")
        detail_zh = cstring(source, detail_zh_off, f"entry {i} Chinese detail")
        for label, value in (
            ("English name", name_en),
            ("Chinese name", name_zh),
            ("English detail", detail_en),
            ("Chinese detail", detail_zh),
        ):
            if not value:
                raise BuildError(f"entry {i}: empty {label}")
            check_utf8(value, f"entry {i} {label}")
        if icon != 0xFFFF and icon >= icon_count:
            raise BuildError(f"entry {i}: icon {icon} outside {icon_count} cells")
        if icon == 0xFFFF:
            missing_icon += 1

        payload = detail_en + b"\x00" + detail_zh
        if len(payload) > max_detail:
            max_detail = len(payload)
            max_detail_entry = i
        records.append(
            [cat, eid, intern(name_en), intern(name_zh), icon, color, payload]
        )

    notes["entries_without_icon"] = missing_icon
    notes["max_detail_raw"] = max_detail
    notes["max_detail_entry"] = max_detail_entry

    # ---- detail groups --------------------------------------------------
    groups = []
    details = bytearray()
    max_group_raw = 0
    max_group_index = -1
    offsets = [0] * entries
    lengths = [0] * entries
    for start in range(0, entries, GROUP_ENTRIES):
        end = min(start + GROUP_ENTRIES, entries)
        parts = []
        running = 0
        for i in range(start, end):
            payload = records[i][6]
            offsets[i] = running
            lengths[i] = len(payload)
            parts.append(payload)
            running += len(payload)
        raw = b"".join(parts)
        if len(raw) > max_group_raw:
            max_group_raw = len(raw)
            max_group_index = start // GROUP_ENTRIES
        offset = len(details)
        packed = deflate_raw(raw)
        details.extend(packed)
        groups.append((offset, len(packed), len(raw)))

    notes["max_group_raw"] = max_group_raw
    notes["max_group_index"] = max_group_index

    # ---- icon atlas -----------------------------------------------------
    pixels = icon_w * icon_h * 4
    if icon_off > len(source) or pixels > len(source) - icon_off:
        raise BuildError("source icon pixel region is out of bounds")
    if rect_off > len(source) or icon_count * 8 > len(source) - rect_off:
        raise BuildError("source icon rect region is out of bounds")
    icon_pixels = source[icon_off : icon_off + pixels]
    icon_z = deflate_raw(icon_pixels)

    rects = bytearray()
    used_cells = set()
    for i in range(icon_count):
        x, y, w, h = struct.unpack_from("<4h", source, rect_off + i * 8)
        if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > icon_w or y + h > icon_h:
            raise BuildError(f"icon {i}: rect ({x},{y},{w},{h}) outside {icon_w}x{icon_h}")
        rects.extend(struct.pack("<4h", x, y, w, h))
    for rec in records:
        if rec[4] != 0xFFFF:
            used_cells.add(rec[4])
    notes["unused_icon_cells"] = icon_count - len(used_cells)

    # ---- layout ---------------------------------------------------------
    group_count = len(groups)
    cat_off_out = OUT_HEADER_SIZE
    ent_off_out = cat_off_out + cats * OUT_CAT_SIZE
    group_off_out = ent_off_out + entries * OUT_ENT_SIZE
    names_off_out = group_off_out + group_count * OUT_GROUP_SIZE
    details_off_out = names_off_out + len(names)
    icon_z_off_out = details_off_out + len(details)
    rect_off_out = icon_z_off_out + len(icon_z)
    total = rect_off_out + len(rects)
    if total > 0xFFFFFFFF:
        raise BuildError("output exceeds 32-bit offsets")

    header = struct.pack(
        "<8s18I",
        OUT_MAGIC,
        OUT_VERSION,
        cats,
        entries,
        icon_w,
        icon_h,
        icon_count,
        cat_off_out,
        ent_off_out,
        group_off_out,
        group_count,
        names_off_out,
        len(names),
        details_off_out,
        len(details),
        icon_z_off_out,
        len(icon_z),
        rect_off_out,
        len(rects),
    )
    assert len(header) == OUT_HEADER_SIZE

    out = bytearray(header)
    for cid, first, count, name_en_off, name_zh_off, reserved in categories:
        out.extend(
            struct.pack(
                "<6I", cid, first, count, name_en_off, name_zh_off, reserved
            )
        )
    for i, rec in enumerate(records):
        cat, eid, n_en, n_zh, icon, color, _payload = rec
        out.extend(
            struct.pack(
                "<10I",
                cat,
                eid,
                n_en,
                n_zh,
                icon,
                color,
                i // GROUP_ENTRIES,
                offsets[i],
                lengths[i],
                0,
            )
        )
    for offset, length, raw_len in groups:
        out.extend(struct.pack("<3I", offset, length, raw_len))
    if len(out) != names_off_out:
        raise BuildError("output table size mismatch")
    out.extend(names)
    out.extend(details)
    out.extend(icon_z)
    out.extend(rects)
    if len(out) != total:
        raise BuildError(f"output size {len(out)} != planned {total}")

    notes["names_unique"] = len(names_cache)
    notes["icon_pixels"] = pixels
    notes["icon_z_len"] = len(icon_z)
    notes["details_len"] = len(details)
    notes["names_len"] = len(names)
    notes["groups"] = group_count
    return bytes(out), notes


def validate(out: bytes, source: bytes, notes: dict[str, int]) -> None:
    """Re-parse the emitted file and round-trip every detail group and the atlas."""
    if len(out) < OUT_HEADER_SIZE:
        raise BuildError("output shorter than header")
    fields = struct.unpack_from("<8s18I", out, 0)
    (
        magic,
        version,
        cats,
        entries,
        icon_w,
        icon_h,
        icon_count,
        cat_off,
        ent_off,
        group_off,
        group_count,
        names_off,
        names_len,
        details_off,
        details_len,
        icon_z_off,
        icon_z_len,
        rect_off,
        rect_len,
    ) = fields
    if magic != OUT_MAGIC or version != OUT_VERSION:
        raise BuildError("output magic/version mismatch")
    if (cats, entries, icon_count) != (EXPECTED_CATS, EXPECTED_ENTRIES, EXPECTED_ICONS):
        raise BuildError("output counts mismatch")
    if cat_off != OUT_HEADER_SIZE:
        raise BuildError("cat_off mismatch")
    if ent_off != cat_off + cats * OUT_CAT_SIZE:
        raise BuildError("ent_off mismatch")
    if group_off != ent_off + entries * OUT_ENT_SIZE:
        raise BuildError("group_off mismatch")
    if group_count != (entries + GROUP_ENTRIES - 1) // GROUP_ENTRIES:
        raise BuildError("group_count mismatch")
    if names_off != group_off + group_count * OUT_GROUP_SIZE:
        raise BuildError("names_off mismatch")
    if details_off != names_off + names_len:
        raise BuildError("details_off mismatch")
    if icon_z_off != details_off + details_len:
        raise BuildError("icon_z_off mismatch")
    if rect_off != icon_z_off + icon_z_len:
        raise BuildError("rect_off mismatch")
    if rect_len != icon_count * 8 or rect_off + rect_len != len(out):
        raise BuildError("rect_len/layout mismatch")

    names = out[names_off : names_off + names_len]

    def name_at(offset: int, what: str) -> bytes:
        if offset >= names_len:
            raise BuildError(f"{what}: name offset {offset} outside names blob")
        end = names.find(b"\x00", offset)
        if end < 0:
            raise BuildError(f"{what}: unterminated name at {offset}")
        value = names[offset:end]
        check_utf8(value, what)
        return value

    for i in range(cats):
        cid, first, count, n_en, n_zh, reserved = struct.unpack_from(
            "<6I", out, cat_off + i * OUT_CAT_SIZE
        )
        if first + count > entries:
            raise BuildError(f"category {i}: bad range")
        name_at(n_en, f"category {i} English name")
        name_at(n_zh, f"category {i} Chinese name")

    # Inflate each group once and validate every entry against its group slice.
    details = out[details_off : details_off + details_len]
    group_raws = []
    for g in range(group_count):
        off, length, raw_len = struct.unpack_from("<3I", out, group_off + g * 12)
        if off + length > details_len:
            raise BuildError(f"group {g}: compressed stream out of range")
        try:
            raw = zlib.decompress(details[off : off + length], wbits=-15)
        except zlib.error as exc:
            raise BuildError(f"group {g}: inflate failed: {exc}") from exc
        if len(raw) != raw_len:
            raise BuildError(f"group {g}: raw size {len(raw)} != {raw_len}")
        group_raws.append(raw)

    checked_details = 0
    src_ent_off = RAW_HEADER_SIZE + cats * RAW_CAT_SIZE
    for i in range(entries):
        (
            cat,
            eid,
            n_en,
            n_zh,
            icon,
            color,
            group_index,
            detail_off,
            detail_len,
            reserved,
        ) = struct.unpack_from("<10I", out, ent_off + i * OUT_ENT_SIZE)
        if cat >= cats:
            raise BuildError(f"entry {i}: category {cat} out of range")
        got_en = name_at(n_en, f"entry {i} English name")
        got_zh = name_at(n_zh, f"entry {i} Chinese name")
        if icon != 0xFFFF and icon >= icon_count:
            raise BuildError(f"entry {i}: icon {icon} out of range")
        if group_index >= group_count:
            raise BuildError(f"entry {i}: group {group_index} out of range")
        raw = group_raws[group_index]
        if detail_off + detail_len > len(raw):
            raise BuildError(f"entry {i}: detail slice outside group")
        payload = raw[detail_off : detail_off + detail_len]

        s_cat, s_eid, s_nen, s_nzh, s_den, s_dzh, s_icon, s_color = (
            struct.unpack_from("<8I", source, src_ent_off + i * RAW_ENT_SIZE)
        )
        if (cat, eid, icon, color) != (s_cat, s_eid, s_icon, s_color):
            raise BuildError(f"entry {i}: category/id/icon/color differ from source")
        if got_en != cstring(source, s_nen, f"source entry {i} English name"):
            raise BuildError(f"entry {i}: English name differs from source")
        if got_zh != cstring(source, s_nzh, f"source entry {i} Chinese name"):
            raise BuildError(f"entry {i}: Chinese name differs from source")
        expected = cstring(source, s_den, f"source entry {i} English detail") + b"\x00"
        expected += cstring(source, s_dzh, f"source entry {i} Chinese detail")
        if payload != expected:
            raise BuildError(f"entry {i}: detail payload differs from source")
        en, _, zh = payload.partition(b"\x00")
        check_utf8(en, f"entry {i} English detail")
        check_utf8(zh, f"entry {i} Chinese detail")
        checked_details += 1

    try:
        pixels = zlib.decompress(out[icon_z_off : icon_z_off + icon_z_len], wbits=-15)
    except zlib.error as exc:
        raise BuildError(f"icon atlas inflate failed: {exc}") from exc
    if len(pixels) != icon_w * icon_h * 4:
        raise BuildError("icon atlas pixel size mismatch")
    src_icon_off = struct.unpack_from("<I", source, 36)[0]
    src_pixels = source[src_icon_off : src_icon_off + icon_w * icon_h * 4]
    if pixels != src_pixels:
        raise BuildError("icon atlas does not match source pixels")

    for i in range(icon_count):
        x, y, w, h = struct.unpack_from("<4h", out, rect_off + i * 8)
        if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > icon_w or y + h > icon_h:
            raise BuildError(f"icon {i}: rect outside atlas")
    notes["validated_details"] = checked_details


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--source", type=Path, default=SOURCE)
    parser.add_argument("--output", type=Path, default=OUTPUT)
    args = parser.parse_args(argv)

    source = load_source(args.source)
    out, notes = build(source)
    validate(out, source, notes)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)
    digest = hashlib.sha256(out).hexdigest()

    print(f"source:  {args.source}")
    print(f"output:  {args.output}")
    print(f"size:    {len(out)} bytes")
    print(f"sha256:  {digest}")
    print(
        "counts:  "
        f"{EXPECTED_CATS} categories, {EXPECTED_ENTRIES} entries, "
        f"{EXPECTED_ICONS} icons ({notes['icon_pixels']} RGBA bytes)"
    )
    print(
        "layout:  "
        f"names={notes['names_len']} B ({notes['names_unique']} unique), "
        f"details={notes['details_len']} B in {notes['groups']} groups, "
        f"icon_z={notes['icon_z_len']} B"
    )
    print(
        "details: all "
        f"{notes['validated_details']} slices verified; "
        f"max entry payload {notes['max_detail_raw']} B (entry "
        f"{notes['max_detail_entry']}); max group raw {notes['max_group_raw']} B "
        f"(group {notes['max_group_index']})"
    )
    print(
        "anomalies: "
        f"{notes['entries_without_icon']} entries use icon 0xFFFF; "
        f"{notes['unused_icon_cells']} icon cells unused"
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BuildError as exc:
        print(f"error: {exc}", file=sys.stderr)
        sys.exit(1)
