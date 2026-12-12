"""Verify isolated synthetic samples independently of the worker and MP4."""
import struct
import sys
from pathlib import Path

from c545d_audio_marker_oracle_ci import classify


def verify(data, injected, blocks=2):
    if not 2 <= blocks <= 8 or len(data) != blocks * 640 or not 0 <= injected < 256 - blocks:
        raise ValueError("invalid custody extent")
    for offset in range(blocks):
        center = struct.unpack_from("<160h", data, offset * 640 + 160)
        if classify(center) != injected + offset + 1:
            raise ValueError("unproven refused audio identity/order")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).read_bytes(), int(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) == 4 else 2)
