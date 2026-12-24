#!/usr/bin/env python3
"""Prepare private controls from the original Total Overdose PC demo blocks.naz."""

import argparse
import hashlib
from pathlib import Path
import shutil


ARCHIVE_SHA256 = "2c569eac1d41f53cb34729b9332324d1f1467ecbed0176869c9a28570ebcd170"
CONTROLS = (
    ("shared.main", 65998210, 13867552,
     "9d99fd516751b9518b6a053e51847eeb5f8f122a5c36878cc38c7d70c556888e"),
    ("de.main", 28199, 15776492,
     "7aca19cbb33632ef1532ccefc78dfb8dab8eef8b4b5e54c02b762bc60b9af2c4"),
    ("es.main", 15836467, 15780812,
     "8a4aa32457a9c58a7a3e52c9547320db56c54ab73fc80b1fc0fabc250786af1b"),
    ("fr.main", 31649055, 15783564,
     "1986a5d847034499930a17604e1880cad9952e3f7807d80a329ffa2662213b73"),
    ("it.main", 47464395, 15771676,
     "8f3353f476bedae0ff8af232c3f63aa4c61e9494c6e58cfdc4d7278f48014cba"),
    ("uk.main", 97917946, 15786780,
     "3bdb7d2b7cf9897e4390d0637a455f08aa383a2c4e08a18a24f13504178219c3"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="blocks.naz from the 2005 PC demo")
    parser.add_argument("destination", type=Path, help="new directory outside the project")
    args = parser.parse_args()

    try:
        with args.archive.open("rb") as source:
            if hashlib.file_digest(source, "sha256").hexdigest() != ARCHIVE_SHA256:
                raise ValueError("blocks.naz does not match the supported PC demo fixture")
            args.destination.mkdir(parents=True)
            for name, offset, size, checksum in CONTROLS:
                source.seek(offset)
                digest = hashlib.sha256()
                remaining = size
                with (args.destination / name).open("xb") as output:
                    while remaining:
                        chunk = source.read(min(remaining, 128 * 1024))
                        if not chunk:
                            raise ValueError(f"{name}: incomplete control file")
                        output.write(chunk)
                        digest.update(chunk)
                        remaining -= len(chunk)
                if digest.hexdigest() != checksum:
                    raise ValueError(f"{name}: control SHA-256 mismatch")
            shutil.copyfile(args.archive, args.destination / "blocks.naz")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
