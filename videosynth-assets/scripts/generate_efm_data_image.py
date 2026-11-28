#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Simon Inns
"""Writes assets/efm/DATA_SECTORS.dat, the sector image of pal_efm_data.yaml.

The image is 36 sectors of 2 048 user bytes. pal_efm_data.yaml places it at
header address 291, so sectors 0-11 fall on pictures 47-50 (before the gap),
12-23 on pictures 51-54 (the frames without EFM) and 24-35 on pictures 55-58
(after the gap). The sectors under the gap are zero-filled, so they are blank
when left out; every other sector opens with a text line naming its index and
address, followed by a pattern unique to the sector.

Usage: generate_efm_data_image.py [output_path]
"""

import pathlib
import sys

SECTOR_BYTES = 2048
SECTOR_COUNT = 36
FIRST_ADDRESS = 291
GAP_SECTORS = range(12, 24)


def sector(index: int) -> bytes:
    if index in GAP_SECTORS:
        return bytes(SECTOR_BYTES)
    data = bytearray(
        ((index * 131) ^ (pos * 7) ^ (pos >> 8)) & 0xFF
        for pos in range(SECTOR_BYTES))
    label = (f"videosynth EFM data sector {index:02d} "
             f"address {FIRST_ADDRESS + index:06d}\n").encode("ascii")
    data[:len(label)] = label
    return bytes(data)


def main() -> None:
    default = (pathlib.Path(__file__).resolve().parent.parent / "assets" /
               "efm" / "DATA_SECTORS.dat")
    path = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else default
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"".join(sector(i) for i in range(SECTOR_COUNT)))


if __name__ == "__main__":
    main()
