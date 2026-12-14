#!/usr/bin/env python3
"""Parse LOAD_FACTOR-mode benchmark logs (from load_factor_sweep.sh) and
report each baseline's average load factor.

Each epoch in benchmark.cpp's LOAD_FACTOR path (1M keys/epoch) prints one
line, either
    <load_factor> <memory_usage_mb>
or, if the memory_usage() print is commented out,
    <load_factor>
(interleaved with "EPOCH[i]" marker lines, which this ignores).

Usage:
    python3 scripts/analyze_load_factor.py <logfile> [<logfile> ...] [--skip N]
"""
import argparse
import re
import sys

NUM = r"\d+(?:\.\d+)?"
TWO_COL_RE = re.compile(rf"^\s*({NUM})\s+({NUM})\s*$")
ONE_COL_RE = re.compile(rf"^\s*({NUM})\s*$")


def parse_log(path):
    load_factors = []
    memory_usages = []
    with open(path) as f:
        for line in f:
            m = TWO_COL_RE.match(line)
            if m:
                load_factors.append(float(m.group(1)))
                memory_usages.append(float(m.group(2)))
                continue
            m = ONE_COL_RE.match(line)
            if m:
                load_factors.append(float(m.group(1)))
    return load_factors, memory_usages


def summarize(values):
    if not values:
        return None
    return {
        "n": len(values),
        "min": min(values),
        "max": max(values),
        "avg": sum(values) / len(values),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logfiles", nargs="+", help="LOAD_FACTOR-mode benchmark .out log file(s)")
    ap.add_argument("--skip", type=int, default=0,
                     help="skip the first N epochs (each epoch = 1M keys; e.g. --skip 50 "
                          "to discard a 50M-key warmup) before averaging")
    args = ap.parse_args()

    for path in args.logfiles:
        load_factors, memory_usages = parse_log(path)
        if args.skip:
            load_factors = load_factors[args.skip:]
            memory_usages = memory_usages[args.skip:]

        stats = summarize(load_factors)
        if stats is None:
            print(f"{path}: no data")
            continue

        line = (f"{path}: n={stats['n']} avg_load_factor={stats['avg']:.6f} "
                f"(min={stats['min']:.6f} max={stats['max']:.6f})")
        mem_stats = summarize(memory_usages)
        if mem_stats:
            line += f"  avg_memory_usage_mb={mem_stats['avg']:.6f}"
        print(line)


if __name__ == "__main__":
    sys.exit(main())
