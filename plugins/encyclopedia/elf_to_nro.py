#!/usr/bin/env python3
"""Convert an Encyclopedia Forge plugin ELF into the flat NRO Forge loads.

Generic version of third_party/MHGU-CraftWheel/elf_to_nro.py: same 3-PT_LOAD
layout and MOD0 check, but the ELF/NRO paths are arguments.
"""
import hashlib
import struct
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {Path(sys.argv[0]).name} <plugin.elf> <plugin.nro>", file=sys.stderr)
        return 2
    elf_path, nro_path = Path(sys.argv[1]), Path(sys.argv[2])
    elf = elf_path.read_bytes()

    phoff = struct.unpack_from("<I", elf, 28)[0]
    phentsize = struct.unpack_from("<H", elf, 42)[0]
    phnum = struct.unpack_from("<H", elf, 44)[0]
    loads = []
    for i in range(phnum):
        header = struct.unpack_from("<8I", elf, phoff + phentsize * i)
        if header[0] == 1:  # PT_LOAD
            loads.append(header)
    if len(loads) != 3:
        raise SystemExit(f"{elf_path}: expected 3 PT_LOAD segments, found {len(loads)}")

    align = lambda x: (x + 4095) & ~4095
    image = bytearray(sum(align(h[4]) for h in loads))
    for h in loads:
        _, off, va, _, size, memsz, _flags, _alignment = h
        if va + size > len(image):
            raise SystemExit(f"{elf_path}: segment at {va:#x} does not fit the image")
        image[va:va + size] = elf[off:off + size]

    image[16:20] = b"NRO0"
    struct.pack_into("<I", image, 24, len(image))
    for i, h in enumerate(loads):
        struct.pack_into("<II", image, 32 + 8 * i, h[2], align(h[4]))
    struct.pack_into("<I", image, 56, align(max(0, loads[2][5] - align(loads[2][4]))))
    image[64:96] = hashlib.sha256(elf).digest()

    mod0 = struct.unpack_from("<I", image, 4)[0]
    if image[mod0:mod0 + 4] != b"MOD0":
        raise SystemExit(f"{elf_path}: no MOD0 at {mod0:#x}")
    nro_path.write_bytes(image)
    print(f"{nro_path}: {len(image)} bytes (sha256 {hashlib.sha256(image).hexdigest()})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
