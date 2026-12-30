#!/usr/bin/env python3
# Minimal ELF32 / UF2 readers shared by the xorbit-pi build verifiers
# SPDX-License-Identifier: BSD-3-Clause
#
# Stdlib-only. Every malformed input raises ImageError so callers fail closed.

import struct
from typing import NamedTuple

EM_ARM = 40
PT_LOAD = 1
SHT_SYMTAB = 2
SHT_NOBITS = 8
SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHN_UNDEF = 0
STT_FUNC = 2
BINDINGS = {0: "LOCAL", 1: "GLOBAL", 2: "WEAK"}

UF2_BLOCK_SIZE = 512
UF2_DATA_SIZE = 476
UF2_MAGIC = (0x0A324655, 0x9E5D5157, 0x0AB16F30)
UF2_FLAG_FAMILY_ID = 0x2000
UF2_FLAG_EXTENSION_TAGS = 0x8000
UF2_PAGE_SIZE = 256
UF2_FAMILY_RP2350_ARM_S = 0xE48BFF59
UF2_FAMILY_ABSOLUTE = 0xE48BFF57

# `picotool uf2 convert --abs-block` prepends one "absolute" block as the
# RP2350-E10 erratum workaround: 256 bytes of 0xEF aimed at the last page of
# the 16 MB XIP window (outside the Pico 2's 4 MB flash), marked with the
# RP2350_E10_IGNORE extension tag. It never carries firmware.
E10_BLOCK_ADDR = 0x10FFFF00
E10_EXTENSION_TAG = 0x9957E304

PICO2_FLASH = (0x10000000, 0x10400000)


class ImageError(Exception):
    pass


class Symbol(NamedTuple):
    name: str
    value: int
    size: int
    bind: str
    is_func: bool
    defined: bool

    @property
    def addr(self) -> int:
        return self.value & ~1 if self.is_func else self.value


class Section(NamedTuple):
    name: str
    type: int
    flags: int
    addr: int
    data: bytes
    size: int


class Segment(NamedTuple):
    paddr: int
    data: bytes


class Elf:
    def __init__(self, raw: bytes):
        if raw[:7] != b"\x7fELF\x01\x01\x01":
            raise ImageError("not a little-endian ELF32 file")
        try:
            self._parse(raw)
        except (struct.error, IndexError, UnicodeDecodeError) as exc:
            raise ImageError(f"malformed ELF: {exc}") from exc

    def _parse(self, raw: bytes) -> None:
        (_, machine, _, _, phoff, shoff, _, _, phentsize, phnum,
         shentsize, shnum, shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", raw, 16)
        if machine != EM_ARM:
            raise ImageError(f"ELF machine is {machine}, expected Arm ({EM_ARM})")

        self.segments = []
        for i in range(phnum):
            p_type, off, _, paddr, filesz = struct.unpack_from("<IIIII", raw, phoff + i * phentsize)
            if p_type == PT_LOAD and filesz > 0:
                data = raw[off:off + filesz]
                if len(data) != filesz:
                    raise ImageError("truncated ELF load segment")
                self.segments.append(Segment(paddr, data))

        headers = [struct.unpack_from("<IIIIIIIIII", raw, shoff + i * shentsize) for i in range(shnum)]
        names = raw[headers[shstrndx][4]:headers[shstrndx][4] + headers[shstrndx][5]]
        self.sections = []
        self.symbols = []
        for name, stype, flags, addr, off, size, link, _, _, entsize in headers:
            data = b"" if stype == SHT_NOBITS else raw[off:off + size]
            self.sections.append(Section(_cstr(names, name), stype, flags, addr, data, size))
            if stype == SHT_SYMTAB:
                strtab = raw[headers[link][4]:headers[link][4] + headers[link][5]]
                for pos in range(entsize, size, entsize):
                    st_name, value, st_size, info, _, shndx = struct.unpack_from("<IIIBBH", data, pos)
                    self.symbols.append(Symbol(
                        _cstr(strtab, st_name), value, st_size,
                        BINDINGS.get(info >> 4, str(info >> 4)),
                        (info & 0xF) == STT_FUNC, shndx != SHN_UNDEF))
        if not self.symbols:
            raise ImageError("ELF has no symbol table")

    def find(self, name: str) -> list:
        return [s for s in self.symbols if s.name == name]

    def read_const(self, addr: int, size: int):
        """Bytes at addr if they are link-time constants (read-only), else None."""
        for sec in self.sections:
            if (sec.flags & SHF_ALLOC and not sec.flags & SHF_WRITE and sec.data
                    and sec.addr <= addr and addr + size <= sec.addr + sec.size):
                return sec.data[addr - sec.addr:addr - sec.addr + size]
        return None

    def load_image(self) -> dict:
        """Byte-addressed flash image built from the ELF load segments."""
        image = {}
        for seg in self.segments:
            for i, byte in enumerate(seg.data):
                if image.setdefault(seg.paddr + i, byte) != byte:
                    raise ImageError(f"ELF load segments conflict at 0x{seg.paddr + i:08x}")
        if not image:
            raise ImageError("ELF has no loadable flash contents")
        return image


def _cstr(table: bytes, off: int) -> str:
    return table[off:table.index(b"\0", off)].decode("ascii")


def _e10_data() -> bytes:
    payload = b"\xEF" * UF2_PAGE_SIZE + struct.pack("<I", E10_EXTENSION_TAG)
    return payload.ljust(UF2_DATA_SIZE, b"\0")


def check_uf2(uf2: bytes, elf: Elf, flash=PICO2_FLASH) -> dict:
    """Prove the UF2 flashes exactly the ELF load image and nothing else."""
    if not uf2 or len(uf2) % UF2_BLOCK_SIZE:
        raise ImageError(f"UF2 size {len(uf2)} is not a positive multiple of {UF2_BLOCK_SIZE}")
    image = elf.load_image()
    if min(image) < flash[0] or max(image) >= flash[1]:
        raise ImageError(
            f"ELF load image 0x{min(image):08x}..0x{max(image):08x} is outside flash "
            f"0x{flash[0]:08x}..0x{flash[1]:08x}")

    pages = {}
    e10_blocks = 0
    program_blocks = len(uf2) // UF2_BLOCK_SIZE
    for index in range(len(uf2) // UF2_BLOCK_SIZE):
        block = uf2[index * UF2_BLOCK_SIZE:(index + 1) * UF2_BLOCK_SIZE]
        m0, m1, flags, addr, size, number, total, family = struct.unpack_from("<8I", block)
        data = block[32:32 + UF2_DATA_SIZE]
        if (m0, m1, struct.unpack_from("<I", block, 508)[0]) != UF2_MAGIC:
            raise ImageError(f"UF2 block {index}: bad magic")

        if family == UF2_FAMILY_ABSOLUTE:
            if (index, flags, addr, size, number, total, data) != (
                    0, UF2_FLAG_FAMILY_ID | UF2_FLAG_EXTENSION_TAGS,
                    E10_BLOCK_ADDR, UF2_PAGE_SIZE, 0, 2, _e10_data()):
                raise ImageError(
                    f"UF2 block {index}: absolute-family block at 0x{addr:08x} is not the "
                    "documented RP2350-E10 workaround block")
            e10_blocks = 1
            program_blocks -= 1
            continue

        if family != UF2_FAMILY_RP2350_ARM_S or flags != UF2_FLAG_FAMILY_ID:
            raise ImageError(
                f"UF2 block {index}: unexpected family 0x{family:08x} / flags 0x{flags:08x}")
        if size != UF2_PAGE_SIZE or addr % UF2_PAGE_SIZE:
            raise ImageError(f"UF2 block {index}: bad payload size {size} or address 0x{addr:08x}")
        if number != index - e10_blocks or total != program_blocks:
            raise ImageError(
                f"UF2 block {index}: numbered {number}/{total}, expected "
                f"{index - e10_blocks}/{program_blocks} (missing or reordered block)")
        if any(data[UF2_PAGE_SIZE:]):
            raise ImageError(f"UF2 block {index}: non-zero bytes after the payload")
        if addr in pages:
            raise ImageError(f"UF2 block {index}: conflicting second payload for 0x{addr:08x}")
        pages[addr] = data[:UF2_PAGE_SIZE]

    padding = 0
    for addr, payload in pages.items():
        covered = 0
        for i, byte in enumerate(payload):
            want = image.get(addr + i)
            if want is None:
                if byte != 0:
                    raise ImageError(f"UF2 has non-zero padding 0x{byte:02x} at 0x{addr + i:08x}")
                padding += 1
            else:
                covered += 1
                if byte != want:
                    raise ImageError(
                        f"UF2 payload mismatch at 0x{addr + i:08x}: "
                        f"0x{byte:02x}, verified ELF has 0x{want:02x}")
        if not covered:
            raise ImageError(f"UF2 has a payload at 0x{addr:08x} that is not in the verified ELF")
    for addr in image:
        if addr - addr % UF2_PAGE_SIZE not in pages:
            raise ImageError(f"UF2 is missing the payload for 0x{addr:08x}")

    return {
        "payload_bytes": len(image),
        "padding_bytes": padding,
        "program_blocks": program_blocks,
        "e10_blocks": e10_blocks,
        "start": min(image),
        "end": max(image) + 1,
    }
