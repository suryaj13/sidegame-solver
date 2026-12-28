#!/usr/bin/env python3
"""Turns solver output into the data files the web viewer reads.

    python3 tools/build_web.py

Reads   out/bj_charts.json, out/bj_check.log, out/<solve>.json, out/<solve>.check.log
Writes  web/data/*.json  (one JSON array per file, one record per line)
"""
import json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "out")
DATA = os.path.join(ROOT, "web", "data")

SOLVES = [
    ("plo4-3way", "PLO4, 3 players", "plo4_3way"),
    ("plo4-4way", "PLO4, 4 players", "plo4_4way"),
    ("plojack-3way", "PLO + blackjack, 3 players", "plojack_3way"),
]


def write_array(path, records):
    with open(path, "w") as f:
        f.write("[\n")
        f.write(",\n".join(json.dumps(r, separators=(",", ":")) for r in records))
        f.write("\n]\n")
    print("wrote %s (%d records, %d KB)" % (os.path.relpath(path, ROOT), len(records), os.path.getsize(path) // 1024))


def parse_bj_check(path):
    """seat shares and largest deviation gain per table size, from `sgs bj-check` output"""
    shares, gains, n = {}, {}, None
    if not os.path.exists(path):
        return shares, gains
    for line in open(path):
        m = re.match(r"(\d) players - share", line)
        if m:
            n = m.group(1)
            shares[n] = []
        m = re.match(r"\s+seat \d+: solved ([\d.]+)%", line)
        if m and n:
            shares[n].append(float(m.group(1)))
        m = re.match(r"\s+largest gain from deviating: ([\d.]+)%", line)
        if m and n:
            gains[n] = float(m.group(1))
    return shares, gains


def parse_solve_check(path):
    if not os.path.exists(path):
        return None
    text = open(path).read()
    ev = re.search(r"\(antes\): ([-+.\d ]+)", text)
    gain = re.search(r"largest gain from deviating: ([\d.]+) antes per hand \(([\d.]+)% of the starting pot\)", text)
    if not ev or not gain:
        return None
    return {"ev": [float(x) for x in ev.group(1).split()], "gain": float(gain.group(1)), "gainPct": float(gain.group(2))}


def main():
    os.makedirs(DATA, exist_ok=True)
    charts = json.load(open(os.path.join(OUT, "bj_charts.json")))
    shares, gains = parse_bj_check(os.path.join(OUT, "bj_check.log"))
    records = [{"meta": 1, "shares": shares, "gains": gains}]
    for n, seats in charts["tables"].items():
        for seat in seats:
            for row in seat["rows"]:
                records.append({"n": int(n), "seat": seat["seat"], "hits": row["hits"], "soft": 1 if row["soft"] else 0,
                                "total": row["total"], "hit": row["hit"]})
    write_array(os.path.join(DATA, "bj.json"), records)

    index = []
    for sid, label, stem in SOLVES:
        src = os.path.join(OUT, stem + ".json")
        if not os.path.exists(src):
            print("skipping %s (no %s)" % (sid, os.path.relpath(src, ROOT)))
            continue
        d = json.load(open(src))
        meta = {"meta": 1, "id": sid, "label": label, "game": d["game"], "flop": d["flop"], "players": d["players"],
                "stack": d["stack"], "iterations": d["iterations"], "buckets": d["buckets"],
                "check": parse_solve_check(os.path.join(OUT, stem + ".check.log"))}
        recs = [meta]
        for path, nd in d["nodes"].items():
            nd = dict(nd)
            nd["path"] = path
            recs.append(nd)
        write_array(os.path.join(DATA, sid + ".json"), recs)
        index.append({"id": sid, "label": label, "file": "data/%s.json" % sid})
    write_array(os.path.join(DATA, "index.json"), index)


if __name__ == "__main__":
    sys.exit(main())
