#!/usr/bin/env python3
"""Runs the nit-game sweeps and appends one line per solve to results/*.csv.

    python3 tools/sweep.py preflop          # no-limit hold'em before the flop (results/nit_preflop.csv)
    python3 tools/sweep.py flops            # heads-up hold'em pots from the flop (results/nit_flops.csv)
    python3 tools/sweep.py bombpots         # three-handed bomb pots, every game, with and without side games (results/side_bombpots.csv)
    python3 tools/sweep.py all [--list]     # everything; --list prints the commands without running them

A run whose tag is already in the CSV is skipped, so an interrupted sweep picks up where it stopped.
Every number in the CSVs comes from these commands; the setup is in the columns.
"""
import csv, os, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SGS = os.environ.get("SGS", os.path.join(ROOT, "sgs"))
RES = os.path.join(ROOT, "results")
PAYOUTS = [0, 1, 2, 3, 5, 10]  # big blinds each other player is paid by the last one holding a chip


def done_tags(path):
    if not os.path.exists(path):
        return set()
    return {r["tag"] for r in csv.DictReader(open(path))}


def preflop_runs():
    out = []
    deals = {2: 20000000, 3: 20000000, 4: 10000000, 5: 10000000, 6: 10000000}
    for n in (2, 3, 4, 5, 6):
        for pay in PAYOUTS:
            cmd = ["preflop", "--players", n, "--iters", deals[n], "--check-iters", deals[n] // 4, "--sim", 1000000]
            if pay:
                cmd += ["--nit", pay]
            out.append(("fresh-%dp-nit%g" % (n, pay), cmd))
    # Round state, six-handed.  Seats: UTG, HJ, CO, BTN, SB, BB; 1 = already cleared its chip.
    states = {"utg-safe": "1,0,0,0,0,0", "btn-safe": "0,0,0,1,0,0", "bb-safe": "0,0,0,0,0,1",
              "early-three-safe": "1,1,1,0,0,0", "late-three-safe": "0,0,0,1,1,1",
              "only-btn-bb-hold": "1,1,1,0,1,0", "only-sb-bb-hold": "1,1,1,1,0,0",
              "only-utg-bb-hold": "0,1,1,1,1,0", "only-co-btn-hold": "1,1,0,0,1,1"}
    for pay in (3, 10):
        for name, won in states.items():
            out.append(("state-6p-nit%g-%s" % (pay, name),
                        ["preflop", "--players", 6, "--iters", 10000000, "--check-iters", 2500000, "--sim", 1000000, "--nit", pay, "--won", won]))
    for pay in (1, 3):
        out.append(("fresh-6p-squid%g" % pay, ["preflop", "--players", 6, "--iters", 10000000, "--check-iters", 2500000, "--sim", 1000000, "--squid", pay]))
    return [(t, c + ["--csv", os.path.join(RES, "nit_preflop.csv"), "--tag", t]) for t, c in out]


FLOPS = [("Ks7d2c", "king-high dry"), ("As8d3c", "ace-high dry"), ("7s3d2c", "low dry"), ("Th9h8c", "connected two-tone"),
         ("6s5d4c", "low connected"), ("QsQd5c", "paired"), ("Jh8h4h", "monotone"), ("AhKhQc", "broadway two-tone")]


def flop_runs():
    """A 2.5 open called by the big blind at a six-handed table: 5.5 in the pot, 97.5 behind.
    Seat 1 is the big blind (first to act, top 55% of hands), seat 2 the opener (top 40%).
    The ranges are the same in every run so that only the side game changes."""
    out = []
    base = ["solve", "--game", "holdem", "--players", 2, "--ante", 2.75, "--stack", 97.5, "--range", "55,40", "--iters", 6000000,
            "--csv-check", 1500000, "--out", "/tmp/sweep_solve.bin"]
    # Who still holds a chip: the two in the hand | the four who folded.
    states = {"fresh": ("0,0", "0,0,0,0"), "only-these-two-hold": ("0,0", "1,1,1,1"), "caller-safe": ("1,0", "0,0,0,0"), "opener-safe": ("0,1", "0,0,0,0")}
    for flop, _ in FLOPS:
        for pay in PAYOUTS:
            cmd = base + ["--flop", flop]
            if pay:
                cmd += ["--nit", pay, "--table", 6, "--won", "0,0", "--out-won", "0,0,0,0"]
            out.append(("%s-nit%g-fresh" % (flop, pay), cmd))
        for name, (won, others) in states.items():
            if name == "fresh":
                continue
            for pay in (3, 10):
                out.append(("%s-nit%g-%s" % (flop, pay, name), base + ["--flop", flop, "--nit", pay, "--table", 6, "--won", won, "--out-won", others]))
    return [(t, c + ["--csv", os.path.join(RES, "nit_flops.csv"), "--tag", t]) for t, c in out]


BOMB_FLOPS = [("Th9h2c", "two-tone, connected"), ("Ks8d3c", "king-high dry"), ("9s8d6c", "connected rainbow"), ("Qh7h7c", "paired"), ("Jh8h4h", "monotone")]
BOMB_GAMES = ["plo4", "plojack", "pineapple", "dramaha"]


def bomb_runs():
    """Three-handed bomb pots, every game: 1 ante each, 20 behind, bets of half pot or pot.
    Payouts are in antes.  Seats: first to act, middle, button."""
    out = []
    base = ["solve", "--players", 3, "--iters", 6000000, "--csv-check", 1500000, "--out", "/tmp/sweep_solve.bin"]
    for game in BOMB_GAMES:
        for flop, _ in BOMB_FLOPS:
            for side, pay in (("none", 0), ("nit", 1), ("nit", 3), ("nit", 10), ("squid", 3)):
                cmd = base + ["--game", game, "--flop", flop] + ([] if side == "none" else ["--" + side, pay])
                out.append(("%s-%s-%s%g-fresh" % (game, flop, side, pay), cmd))
        # Progressive squid: each squid in a stack is worth one more than the last.
        for flop, _ in BOMB_FLOPS:
            out.append(("%s-%s-squidrising3-fresh" % (game, flop), base + ["--game", game, "--flop", flop, "--squid", 3, "--squid-scoring", "rising"]))
        # Squid game with someone already holding squids, on one flop.
        for name, won in (("first-has-1", "1,0,0"), ("button-has-1", "0,0,1"), ("button-has-3", "0,0,3")):
            out.append(("%s-Th9h2c-squid3-%s" % (game, name), base + ["--game", game, "--flop", "Th9h2c", "--squid", 3, "--won", won]))
        # Who is already safe, on two flops, nit game at 3 antes.
        for flop in ("Th9h2c", "Ks8d3c"):
            for name, won in (("first-safe", "1,0,0"), ("button-safe", "0,0,1"), ("middle-safe", "0,1,0")):
                out.append(("%s-%s-nit3-%s" % (game, flop, name), base + ["--game", game, "--flop", flop, "--nit", 3, "--won", won]))
    return [(t, c + ["--csv", os.path.join(RES, "side_bombpots.csv"), "--tag", t]) for t, c in out]


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "all"
    runs = ((preflop_runs() if what in ("preflop", "all") else []) + (flop_runs() if what in ("flops", "all") else []) +
            (bomb_runs() if what in ("bombpots", "all") else []))
    if "--list" in sys.argv:
        for t, c in runs:
            print("./sgs " + " ".join(str(x) for x in c))
        return
    os.makedirs(RES, exist_ok=True)
    have = done_tags(os.path.join(RES, "nit_preflop.csv")) | done_tags(os.path.join(RES, "nit_flops.csv")) | done_tags(os.path.join(RES, "side_bombpots.csv"))
    todo = [(t, c) for t, c in runs if t not in have]
    print("%d runs, %d already done" % (len(runs), len(runs) - len(todo)), flush=True)
    for i, (tag, cmd) in enumerate(todo):
        t0 = time.time()
        p = subprocess.run([SGS] + [str(x) for x in cmd], cwd=ROOT, capture_output=True, text=True)
        print("[%d/%d] %s  %s  %.0fs" % (i + 1, len(todo), tag, "ok" if p.returncode == 0 else "FAILED", time.time() - t0), flush=True)
        if p.returncode != 0:
            print(p.stdout[-600:], p.stderr[-300:], flush=True)
    print("SWEEP DONE", flush=True)


if __name__ == "__main__":
    main()
