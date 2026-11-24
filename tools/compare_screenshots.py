#!/usr/bin/env python3
"""Compare two binary PPM screenshots with a small per-channel tolerance.

Read-only and dependency-free. Intended for golden images captured with
NEOWAVE_SCREENSHOT=path (P6 PPM, 8 bits per channel).

Exit status: 0 = match, 1 = mismatch, 2 = unreadable/invalid input.
"""

import argparse
import sys
from pathlib import Path


def read_ppm(path):
    """Return (width, height, pixel_bytes) for a binary P5/P6 PPM file."""
    data = Path(path).read_bytes()
    pos = 0
    tokens = []
    while len(tokens) < 4:
        while pos < len(data) and data[pos] in b" \t\r\n":
            pos += 1
        while pos < len(data) and data[pos] == ord("#"):
            while pos < len(data) and data[pos] not in b"\r\n":
                pos += 1
        start = pos
        while pos < len(data) and data[pos] not in b" \t\r\n":
            pos += 1
        if start == pos:
            raise ValueError("truncated PPM header")
        tokens.append(data[start:pos])

    magic, width, height, maxval = tokens
    if magic not in (b"P5", b"P6"):
        raise ValueError("expected binary PPM (P5 or P6), got " + magic.decode("latin1"))
    width, height, maxval = int(width), int(height), int(maxval)
    if width <= 0 or height <= 0 or maxval != 255:
        raise ValueError("unsupported PPM dimensions or maxval (expected 255)")

    # PPM uses exactly one whitespace character after the header's maxval.
    if pos >= len(data) or data[pos] not in b" \t\r\n":
        raise ValueError("missing whitespace after PPM header")
    if data[pos] == ord("\r") and pos + 1 < len(data) and data[pos + 1] == ord("\n"):
        pos += 2
    else:
        pos += 1

    channels = 1 if magic == b"P5" else 3
    expected = width * height * channels
    pixels = data[pos:]
    if len(pixels) != expected:
        raise ValueError("PPM pixel data size {} != {}".format(len(pixels), expected))
    return width, height, pixels


def compare(golden, current, tolerance, max_fraction):
    if golden[0] != current[0] or golden[1] != current[1]:
        print("FAIL dimensions: {}x{} vs {}x{}".format(
            golden[0], golden[1], current[0], current[1]))
        return False

    total = min(len(golden[2]), len(current[2]))
    over = 0
    max_delta = 0
    sum_delta = 0
    for a, b in zip(golden[2][:total], current[2][:total]):
        delta = abs(a - b)
        sum_delta += delta
        if delta > max_delta:
            max_delta = delta
        if delta > tolerance:
            over += 1

    fraction = over / total if total else 0.0
    mean = sum_delta / total if total else 0.0
    print("size: {}x{} ({} bytes)".format(golden[0], golden[1], total))
    print("tolerance per channel: {}".format(tolerance))
    print("bytes over tolerance: {} ({:.4f}%)".format(over, fraction * 100.0))
    print("max channel delta: {}".format(max_delta))
    print("mean absolute delta: {:.4f}".format(mean))
    passed = over == 0 or (over / total <= max_fraction if total else False)
    print("PASS" if passed else "FAIL")
    return passed


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("golden", help="reference PPM screenshot")
    parser.add_argument("current", help="candidate PPM screenshot")
    parser.add_argument("--tolerance", type=int, default=2,
                        help="allowed absolute difference per channel (default: 2)")
    parser.add_argument("--max-diff-fraction", type=float, default=0.0,
                        help="allowed fraction of bytes above tolerance (default: 0)")
    args = parser.parse_args(argv)

    if args.tolerance < 0 or not 0.0 <= args.max_diff_fraction <= 1.0:
        parser.error("tolerance must be >= 0 and fraction must be in 0..1")

    try:
        golden = read_ppm(args.golden)
        current = read_ppm(args.current)
    except (OSError, ValueError) as exc:
        print("ERROR: {}".format(exc), file=sys.stderr)
        return 2

    return 0 if compare(golden, current, args.tolerance,
                        args.max_diff_fraction) else 1


if __name__ == "__main__":
    sys.exit(main())
