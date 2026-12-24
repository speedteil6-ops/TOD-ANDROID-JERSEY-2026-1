#!/usr/bin/env python3
"""Check the ABI and all loadable ELF segments in an APK using Python's stdlib."""

import argparse
from pathlib import Path
from struct import Struct
from zipfile import BadZipFile, ZIP_STORED, ZipFile

PAGE_SIZE = 16 * 1024
ELF64_HEADER = Struct("<16sHHIQQQIHHHHHH")
ELF64_PROGRAM_HEADER = Struct("<IIQQQQQQ")
ARM64_LIBRARY_PREFIX = "lib/arm64-v8a/"
REQUIRED_LIBRARY = ARM64_LIBRARY_PREFIX + "libtod_android.so"


def verify_elf(name, library):
    if len(library) < ELF64_HEADER.size:
        raise ValueError(f"{name}: truncated ELF header")

    (ident, kind, machine, version, _, program_offset, _, _, header_size,
     program_entry_size, program_count, _, _, _) = ELF64_HEADER.unpack_from(library)
    if ident[:7] != b"\x7fELF\x02\x01\x01" or kind != 3 or machine != 183 or version != 1:
        raise ValueError(f"{name}: expected a little-endian AArch64 ELF64 shared object")
    if (header_size != ELF64_HEADER.size or program_entry_size != ELF64_PROGRAM_HEADER.size
            or not 0 < program_count < 0xffff or program_offset < header_size
            or program_offset + program_entry_size * program_count > len(library)):
        raise ValueError(f"{name}: invalid program header table")

    loads = 0
    for index in range(program_count):
        entry = ELF64_PROGRAM_HEADER.unpack_from(
            library, program_offset + index * program_entry_size
        )
        segment_type, _, offset, address, _, file_size, memory_size, alignment = entry
        if segment_type != 1:  # PT_LOAD
            continue

        print(f"{name} PT_LOAD[{index}] align=0x{alignment:x}", flush=True)
        if alignment < PAGE_SIZE or alignment & (alignment - 1):
            raise ValueError(f"{name} PT_LOAD[{index}]: require power-of-two alignment >= 16 KB")
        if offset % alignment != address % alignment:
            raise ValueError(f"{name} PT_LOAD[{index}]: incongruent file and virtual offsets")
        if file_size > memory_size or offset + file_size > len(library):
            raise ValueError(f"{name} PT_LOAD[{index}]: invalid segment size")
        loads += 1

    if loads == 0:
        raise ValueError(f"{name}: no PT_LOAD segments")
    return loads


def verify_apk(path):
    with ZipFile(path) as apk:
        libraries = [item for item in apk.infolist()
                     if item.filename.startswith("lib/") and item.filename.endswith(".so")]
        names = {item.filename for item in libraries}
        if len(names) != len(libraries):
            raise ValueError("APK has duplicate native library entries")
        if REQUIRED_LIBRARY not in names:
            raise ValueError(f"APK is missing {REQUIRED_LIBRARY}")

        loads = 0
        for entry in libraries:
            if not entry.filename.startswith(ARM64_LIBRARY_PREFIX):
                raise ValueError(f"Unexpected ABI in {entry.filename}")
            if entry.compress_type != ZIP_STORED:
                raise ValueError(f"{entry.filename}: native library must be uncompressed")
            loads += verify_elf(entry.filename, apk.read(entry))

    print(f"Verified {loads} PT_LOAD segment(s) in {len(libraries)} ARM64 library/libraries")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    args = parser.parse_args()
    try:
        verify_apk(args.apk)
    except (OSError, BadZipFile, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
