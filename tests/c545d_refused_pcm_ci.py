"""Verify isolated synthetic samples independently of the worker and MP4."""
import struct
import sys
from pathlib import Path

from c545d_audio_marker_oracle_ci import classify


def verify(data, injected):
    if len(data) != 1280 or not 0 <= injected <= 253:
        raise ValueError("invalid custody extent")
    for offset in range(2):
        center = struct.unpack_from("<160h", data, offset * 640 + 160)
        if classify(center) != injected + offset + 1:
            raise ValueError("unproven refused audio identity/order")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).read_bytes(), int(sys.argv[2]))
