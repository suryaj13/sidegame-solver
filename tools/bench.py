#!/usr/bin/env python3
"""Reproducible speed benchmark for sgs.

Runs a fixed set of workloads (fixed spot, iterations, seed and thread count), keeps the best of
`--repeats` wall times as reported by sgs itself, and prints deals or samples per second.

    python3 tools/bench.py                      # print a table
    python3 tools/bench.py --record "label"     # also append a row to BENCHMARKS.md

Compare two builds only on the same machine and with the same --threads: the header line of each
recorded row says which CPU, core count and compiler produced it.
"""
import argparse
import datetime
import os
import platform
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SGS = os.path.join(ROOT, "sgs")

# name, unit, work items, argv (without --threads), regex that captures seconds
WORKLOADS = [
    ("equity plo4 3-way flop", "samples/s", 4_000_000,
     ["equity", "--game", "plo4", "--hands", "random,random,random", "--board", "Th9h2c", "--iters", "4000000", "--seed", "1"],
     r"\(([0-9.]+)s\)"),
    ("equity plojack 3-way flop", "samples/s", 4_000_000,
     ["equity", "--game", "plojack", "--hands", "random,random,random", "--board", "Th9h2c", "--iters", "4000000", "--seed", "1"],
     r"\(([0-9.]+)s\)"),
    ("bj-train 4 players", "deals/s", 2_000_000,
     ["bj-train", "--players", "4", "--iters", "2000000", "--seed", "1", "--out", "{tmp}/bj.bin"],
     r"deals in ([0-9.]+)s"),
    ("solve plo4 3-way Th9h2c", "deals/s", 2_000_000,
     ["solve", "--flop", "Th9h2c", "--players", "3", "--iters", "2000000", "--seed", "1", "--out", "{tmp}/a.bin"],
     r"deals in ([0-9.]+)s"),
    ("solve plojack 3-way Th9h2c", "deals/s", 2_000_000,
     ["solve", "--game", "plojack", "--flop", "Th9h2c", "--players", "3", "--iters", "2000000", "--seed", "1", "--out", "{tmp}/b.bin"],
     r"deals in ([0-9.]+)s"),
    # --bets is spelled out: six players default to one bet size since 2026-12-29, and this workload
    # must stay the two-size tree the history was recorded on.
    ("solve plo4 6-way Th9h2c", "deals/s", 500_000,
     ["solve", "--flop", "Th9h2c", "--players", "6", "--bets", "50,100", "--iters", "500000", "--seed", "1", "--out", "{tmp}/c.bin"],
     r"deals in ([0-9.]+)s"),
]


def cpu_model():
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.startswith("model name"):
                    return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or "unknown CPU"


def sh(cmd):
    try:
        return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True).stdout.strip()
    except OSError:
        return ""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--threads", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--only", default="", help="run only workloads whose name contains this text")
    ap.add_argument("--record", metavar="LABEL", help="append the results to BENCHMARKS.md under this label")
    args = ap.parse_args()
    if not os.path.exists(SGS):
        sys.exit("build ./sgs first (make)")
    if args.repeats < 1 or args.threads < 1:
        sys.exit("--repeats and --threads must be at least 1")
    picked = [w for w in WORKLOADS if args.only in w[0]]
    if not picked:
        sys.exit("no workload matches --only %r" % args.only)

    commit = sh(["git", "rev-parse", "--short", "HEAD"]) or "unknown"
    dirty = "+local changes" if sh(["git", "status", "--porcelain", "--untracked-files=no"]) else ""
    compiler = (sh(["g++", "--version"]).splitlines() or ["unknown compiler"])[0]
    setup = "%s, %d threads of %d cores, %s, commit %s%s" % (
        cpu_model(), args.threads, os.cpu_count() or 1, compiler, commit, dirty)
    print(setup)
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, unit, items, argv, pattern in picked:
            cmd = [SGS] + [a.replace("{tmp}", tmp) for a in argv] + ["--threads", str(args.threads)]
            best = None
            for _ in range(args.repeats):
                p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
                m = re.search(pattern, p.stdout)
                if p.returncode != 0 or not m:
                    sys.exit("workload %r failed:\n%s%s" % (name, p.stdout[-2000:], p.stderr[-2000:]))
                secs = float(m.group(1))
                best = secs if best is None else min(best, secs)
            rate = items / best if best > 0 else float("inf")
            rows.append((name, items, best, rate, unit))
            print("  %-28s %9d in %6.2fs  = %10.0f %s" % (name, items, best, rate, unit))

    if args.record:
        path = os.path.join(ROOT, "BENCHMARKS.md")
        new = not os.path.exists(path)
        with open(path, "a") as f:
            if new:
                f.write("# Benchmark history\n\n"
                        "Appended by `python3 tools/bench.py --record \"label\"`. Each block is one run: fixed spots, "
                        "iterations and seed 1, best of N wall times as printed by `sgs`. Only compare blocks with the "
                        "same CPU and thread count.\n")
            f.write("\n## %s - %s\n\n%s, best of %d\n\n" % (
                datetime.date.today().isoformat(), args.record, setup, args.repeats))
            f.write("| workload | work | seconds | rate |\n|---|---|---|---|\n")
            for name, items, best, rate, unit in rows:
                f.write("| %s | %d | %.2f | %.0f %s |\n" % (name, items, best, rate, unit))
        print("appended to BENCHMARKS.md")


if __name__ == "__main__":
    main()
