#!/usr/bin/env python3
"""Compare two NW_PROFILE summary logs.

Read-only and dependency-free. Inputs come from nw::perf_dump() with
NW_PROFILE=1, one line per key:

  perf key=NAME samples=N total_us=T avg_us=A min_us=MIN max_us=MAX

Exit status: 0 = no threshold or no regression above it, 1 = metric regression
above --fail-over-pct, 2 = unreadable/invalid input.
"""

import argparse
import math
import sys
from pathlib import Path

FIELDS = ("samples", "total_us", "avg_us", "min_us", "max_us")
REQUIRED = ("key",) + FIELDS


def parse_log(path):
    """Return {key: {field: value}} for one perf_dump() log."""
    entries = {}
    text = Path(path).read_bytes().decode("utf-8", "replace")

    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue

        tokens = line.split()
        if tokens[0] != "perf":
            raise ValueError("{}:{}: expected a line beginning with 'perf'".format(
                path, lineno))

        record = {}
        for token in tokens[1:]:
            if "=" not in token:
                raise ValueError("{}:{}: expected key=value, got {!r}".format(
                    path, lineno, token))
            name, value = token.split("=", 1)
            if name not in REQUIRED:
                raise ValueError("{}:{}: unknown field {!r}".format(
                    path, lineno, name))
            if name in record:
                raise ValueError("{}:{}: duplicate field {!r}".format(
                    path, lineno, name))

            if name == "key":
                if not value:
                    raise ValueError("{}:{}: empty key".format(path, lineno))
                record[name] = value
            else:
                try:
                    number = int(value)
                except ValueError:
                    raise ValueError("{}:{}: field {!r} is not an integer".format(
                        path, lineno, name)) from None
                if number < 0:
                    raise ValueError("{}:{}: field {!r} cannot be negative".format(
                        path, lineno, name))
                record[name] = number

        missing = [name for name in REQUIRED if name not in record]
        if missing:
            raise ValueError("{}:{}: missing {}".format(
                path, lineno, ", ".join(missing)))

        key = record["key"]
        if key in entries:
            raise ValueError("{}:{}: duplicate key {!r}".format(
                path, lineno, key))
        entries[key] = record

    return entries


def pct_change(baseline, candidate):
    if baseline == 0:
        return 0.0 if candidate == 0 else math.inf
    return (candidate - baseline) * 100.0 / baseline


def format_pct(value):
    if value is None:
        return "n/a"
    if math.isinf(value):
        return "{:+.2f}%".format(value)
    return "{:+.2f}%".format(value)


def format_value(value, metric):
    if metric == "samples":
        return str(value)
    return "{:.2f}".format(float(value))


def format_delta(delta, metric):
    if metric == "samples":
        return "{:+d}".format(delta)
    return "{:+.2f}".format(float(delta))


def compare(baseline, candidate, metric, threshold):
    base_keys = set(baseline)
    cand_keys = set(candidate)
    common = sorted(base_keys & cand_keys)
    base_only = sorted(base_keys - cand_keys)
    cand_only = sorted(cand_keys - base_keys)
    all_keys = common + base_only + cand_only
    width = max([len("key")] + [len(key) for key in all_keys])

    regressions = []

    print("metric: {}".format(metric))
    print("{key:<{w}}  {base:>12}  {cand:>12}  {delta:>12}  "
          "{pct:>11}  {samples:>13}".format(
              key="key", w=width, base="baseline", cand="candidate",
              delta="delta", pct="delta %", samples="samples b/c"))
    print("-" * (width + 69))

    for key in common:
        before = baseline[key][metric]
        after = candidate[key][metric]
        delta = after - before
        pct = pct_change(before, after)
        if threshold is not None and pct > threshold:
            regressions.append(key)
        samples = "{}/{}".format(baseline[key]["samples"],
                                 candidate[key]["samples"])
        print("{key:<{w}}  {base:>12}  {cand:>12}  {delta:>12}  "
              "{pct:>11}  {samples:>13}".format(
                  key=key, w=width, base=format_value(before, metric),
                  cand=format_value(after, metric),
                  delta=format_delta(delta, metric),
                  pct=format_pct(pct), samples=samples))

    for key in base_only:
        if threshold is not None:
            regressions.append(key)
        samples = "{}/-".format(baseline[key]["samples"])
        print("{key:<{w}}  {base:>12}  {cand:>12}  {delta:>12}  "
              "{pct:>11}  {samples:>13}".format(
                  key=key, w=width, base=format_value(baseline[key][metric],
                                                      metric),
                  cand="-", delta="-", pct="missing", samples=samples))

    for key in cand_only:
        samples = "-/{}".format(candidate[key]["samples"])
        print("{key:<{w}}  {base:>12}  {cand:>12}  {delta:>12}  "
              "{pct:>11}  {samples:>13}".format(
                  key=key, w=width, base="-",
                  cand=format_value(candidate[key][metric], metric),
                  delta="new", pct="n/a", samples=samples))

    print("keys: {} common, {} baseline-only, {} candidate-only".format(
        len(common), len(base_only), len(cand_only)))

    if threshold is None:
        print("no --fail-over-pct set; summary only")
        return 0
    if regressions:
        print("regressions over {:.2f}%: {}".format(
            threshold, ", ".join(regressions)))
        print("FAIL")
        return 1

    print("regressions over {:.2f}%: 0".format(threshold))
    print("PASS")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", help="baseline NW_PROFILE log")
    parser.add_argument("candidate", help="candidate NW_PROFILE log")
    parser.add_argument("--metric", choices=FIELDS, default="avg_us",
                        help="field to compare (default: avg_us)")
    parser.add_argument("--fail-over-pct", type=float, default=None,
                        metavar="PCT",
                        help="fail when a metric rises by more than PCT percent")
    args = parser.parse_args(argv)

    if args.fail_over_pct is not None and (
            args.fail_over_pct < 0 or not math.isfinite(args.fail_over_pct)):
        parser.error("--fail-over-pct must be a finite value >= 0")

    try:
        baseline = parse_log(args.baseline)
        candidate = parse_log(args.candidate)
    except (OSError, ValueError) as exc:
        print("ERROR: {}".format(exc), file=sys.stderr)
        return 2

    return compare(baseline, candidate, args.metric, args.fail_over_pct)


if __name__ == "__main__":
    sys.exit(main())
