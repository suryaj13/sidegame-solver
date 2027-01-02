#!/usr/bin/env python3
"""Checks that web/sidegames.js (the page's side-game calculator) gives the same numbers as `sgs side`.

  python3 tools/check_sidegames_js.py        needs ./sgs and node
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SGS = os.environ.get("SGS", os.path.join(ROOT, "sgs"))
CASES = [("nit", "flat", 3, [0, 0, 0, 0, 0, 0]), ("nit", "flat", 10, [0, 1, 0, 1, 0]), ("squid", "flat", 2, [2, 0, 1, 0, 0]),
         ("squid", "flat", 3, [0, 0, 0, 0, 0, 0]), ("squid", "rising", 2, [2, 0, 1, 0, 0]), ("squid", "rising", 3, [0, 0, 0, 0]),
         ("squid", "doubling", 1, [1, 0, 0]), ("squid", "doubling", 2, [0, 2, 0, 0, 1, 0])]


def from_sgs(kind, scoring, pay, won):
    cmd = [SGS, "side", "--" + kind, str(pay), "--players", str(len(won)), "--won", ",".join(map(str, won))]
    if kind == "squid":
        cmd += ["--squid-scoring", scoring]
    out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
    rows = []
    for line in out.splitlines():
        m = re.match(r"\s+(\d)\s+\S.*?([+-]\d+\.\d+)\s{3,}(.*)$", line)
        if m:
            rows.append([float(m.group(2))] + [float(x) for x in m.group(3).split()])
    return rows


def from_js(kind, scoring, pay, won):
    js = ("require(%s); const S = globalThis.SideGames; const w = %s;"
          "const v = S.sideValues(%s, %s, %s, w);"
          "console.log(JSON.stringify(w.map((_, i) => [v[i]].concat(S.sideDelta(%s, %s, %s, w, i)))));") % (
              json.dumps(os.path.join(ROOT, "web", "sidegames.js")), json.dumps(won), json.dumps(kind), json.dumps(scoring), pay,
              json.dumps(kind), json.dumps(scoring), pay)
    return json.loads(subprocess.run(["node", "-e", js], capture_output=True, text=True, check=True).stdout)


def main():
    worst = 0.0
    for case in CASES:
        a, b = from_sgs(*case), from_js(*case)
        if len(a) != len(case[3]):
            sys.exit("could not read `sgs side` for %r" % (case,))
        for ra, rb in zip(a, b):
            for x, y in zip(ra, rb):
                worst = max(worst, abs(x - y))
    print("%d cases, largest difference %.4f (sgs prints two decimals)" % (len(CASES), worst))
    if worst > 0.0051:
        sys.exit("web/sidegames.js and src/side.h disagree")


if __name__ == "__main__":
    main()
