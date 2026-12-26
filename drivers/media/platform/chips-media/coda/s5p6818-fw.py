#!/usr/bin/env python3
"""Extract the KING6818 CODA960 firmware without linking it into Linux."""
import argparse
import hashlib
import re
import struct
from pathlib import Path

HEADER_SHA256 = "ddc431b23201e7811d5cf09d330c3c34ed2fe3eb28260832332718bfaf73dd7a"
IMAGE_SHA256 = "aa621eb577872dffbee7073f4a4820648c70cac6d14597611f34ba4cda5e66bd"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="path to s5p6818-coda960.bin")
    args = parser.parse_args()
    header = Path(__file__).with_name("blackbird_v2.3.10.h")
    data = header.read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(data).hexdigest() != HEADER_SHA256:
        parser.error("unexpected CODA960 firmware header")
    words = [int(w, 16) for w in re.findall(rb"0x[0-9a-fA-F]{4}", data)]
    if len(words) != 126976 or words[0] != 0xe40e:
        parser.error("invalid BIT code table")
    # Each group of four 16-bit words is read most significant word first.
    image = b"".join(struct.pack("<4H", *reversed(words[i:i+4]))
                     for i in range(0, len(words), 4))
    if hashlib.sha256(image).hexdigest() != IMAGE_SHA256:
        parser.error("unexpected CODA960 firmware output")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(image)


if __name__ == "__main__":
    main()
