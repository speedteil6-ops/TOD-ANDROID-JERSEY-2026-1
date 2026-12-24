import contextlib
import io
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZIP_DEFLATED, ZipFile

from verify_apk import (
    ELF64_HEADER,
    ELF64_PROGRAM_HEADER,
    REQUIRED_LIBRARY,
    verify_apk,
    verify_elf,
)


def arm64_elf(*segments):
    program_offset = ELF64_HEADER.size
    header = ELF64_HEADER.pack(
        b"\x7fELF\x02\x01\x01" + bytes(9), 3, 183, 1, 0, program_offset, 0, 0,
        ELF64_HEADER.size, ELF64_PROGRAM_HEADER.size, len(segments), 0, 0, 0,
    )
    program_headers = b"".join(
        ELF64_PROGRAM_HEADER.pack(1, 5, 0, address, 0, 1, 1, align)
        for address, align in segments
    )
    return header + program_headers


class AlignmentTests(unittest.TestCase):
    def setUp(self):
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))

    def test_checks_every_load_segment(self):
        good = arm64_elf((0, 0x4000), (0x8000, 0x8000))
        self.assertEqual(verify_elf("libtod_android.so", good), 2)

        bad = arm64_elf((0, 0x4000), (0x4000, 0x1000))
        with self.assertRaisesRegex(ValueError, r"PT_LOAD\[1\]"):
            verify_elf("libtod_android.so", bad)

    def test_rejects_incongruent_offsets(self):
        with self.assertRaisesRegex(ValueError, "incongruent"):
            verify_elf("libtod_android.so", arm64_elf((0x1000, 0x4000)))

    def test_rejects_missing_program_headers(self):
        with self.assertRaisesRegex(ValueError, "program header table"):
            verify_elf("libtod_android.so", arm64_elf())

    def test_checks_every_packaged_library(self):
        with TemporaryDirectory() as temporary:
            apk = Path(temporary) / "fixture.apk"
            with ZipFile(apk, "w") as archive:
                archive.writestr(REQUIRED_LIBRARY, arm64_elf((0, 0x4000)))
                archive.writestr("lib/arm64-v8a/libkapow.so", arm64_elf((0, 0x1000)))
            with self.assertRaisesRegex(ValueError, "libkapow.so"):
                verify_apk(apk)

    def test_rejects_compressed_library(self):
        with TemporaryDirectory() as temporary:
            apk = Path(temporary) / "fixture.apk"
            with ZipFile(apk, "w", compression=ZIP_DEFLATED) as archive:
                archive.writestr(REQUIRED_LIBRARY, arm64_elf((0, 0x4000)))
            with self.assertRaisesRegex(ValueError, "uncompressed"):
                verify_apk(apk)


if __name__ == "__main__":
    unittest.main()
