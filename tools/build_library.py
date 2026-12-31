#!/usr/bin/env python3
"""Builds the reference library (library/) and its manifest.

    python3 tools/build_library.py              # build whatever is missing or stale
    python3 tools/build_library.py --list       # show the plan and the state of each entry
    python3 tools/build_library.py --only ks8   # only entries whose id contains this text
    python3 tools/build_library.py --force      # rebuild even entries that are still valid
    python3 tools/build_library.py --repack     # rewrite stored solves in the packed file format
    python3 tools/build_library.py --recheck --only=-4p-   # re-measure stored solves with the current `sgs check`

Every entry is produced by one fixed `sgs` command (fixed seed and thread count), so rebuilding an
entry from the same code gives the same file byte for byte.  Betting solves are trained on ONE
thread for that reason (two threads share tables without locks and do not repeat exactly); the
script runs two of them side by side instead.

An entry is kept as it is when its rules version, algorithm version, file hash and the hashes of
the files it depends on all still match; otherwise it is rebuilt.  The versions come from
src/library.h, so bumping RULES_VERSION there and re-running this script regenerates everything.

The three solves that predate the library (out/*.bin) are listed as they are: their files, their
recorded check logs, and a note that they were trained on two threads.
"""
import argparse
import concurrent.futures
import datetime
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIB = os.path.join(ROOT, "library")
SGS = os.path.join(ROOT, "sgs")
POLICY = "../data/bj_policy.bin"  # relative to library/

BJ_EV_DEALS = 20_000_000
BJ_EV_HIT_DEALS = 40_000_000  # decisions after a card are rarer than fresh hands, so more deals
SOLVE_DEALS = 20_000_000
CHECK_DEALS = 20_000_000
CHECK_SIM = 4_000_000
RANK_SAMPLES = 20_000
BJ_CHECK_DEALS = 8_000_000  # per responder training run and per simulation, in the chart's best-response check
SHOWDOWN_DEALS = 20_000_000  # per solve, for the hit/stand values at solved-strategy showdowns
SHOWDOWN_TRAIN_DEALS = 20_000_000  # per solve, to re-solve hit/stand on those showdowns
SHOWDOWN_CHECK_DEALS = 4_000_000   # per solve, per responder and for the comparison, in the check of the re-solved charts
# Built after the betting solves, in this order: each kind is measured on the files of the ones before it.
SHOWDOWN_KINDS = ("bj-ev-showdown", "bj-showdown-policy", "bj-ev-showdown-solved", "bj-ev-showdown-solved-hit")
SHOWDOWN_HIT_DEALS = 40_000_000  # per solve: decisions after a card are rarer than fresh hands
# Starting-hand rankings: (game, players).  Bomb pots are multiway, so the big tables matter most.
RANKS = [("plojack", 3), ("plojack", 6), ("plo4", 3), ("plo4", 6)]

# Flops to solve three-handed in both games, most common textures first.  Th9h2c (two-tone,
# connected) already ships in out/.
FLOPS = [
    ("Ks8d3c", "rainbow, unpaired, dry"),
    ("As7d4d", "two-tone, ace high"),
    ("9s8d6c", "rainbow, connected"),
    ("Qh7h7c", "paired"),
    ("Jh8h4h", "monotone"),
]

# Five- and six-handed solves: what a full bomb pot is.  One pot-sized bet and one raise per street (the
# default tree for five and six players), both games, most common textures first.
SIX_DEALS = 40_000_000
SIX_FLOPS = [("Th9h2c", "two-tone, connected")] + FLOPS
# Five-handed, same tree.  The tree is a quarter of the six-handed one, so half the deals.
FIVE_DEALS = 20_000_000

# A second set of textures, added 2026-12-30 once packed solve files made room for them.  Built
# six-handed first (a full bomb pot), then three-handed, then five-handed.
MORE_FLOPS = [
    ("AsKd6c", "rainbow, ace-king high"),
    ("KhQh5c", "two-tone, two broadway cards"),
    ("7s5d2c", "rainbow, low"),
    ("QsJdTc", "rainbow, three to a straight"),
    ("6h5h4c", "two-tone, low and connected"),
    ("8s8d3c", "paired, rainbow"),
]

# Four-handed, both games, the first six textures.  The default tree for four players keeps both
# bet sizes (890,100 strategy numbers in PLO4, five and a half times the three-handed tree), so
# three times the deals, as the Th9h2c solve in out/ had.  PLO4 on Th9h2c is that legacy solve.
FOUR_DEALS = 60_000_000

LEGACY = [  # id, file, game, players, command from the Makefile
    ("plo4-3p-Th9h2c", "../out/plo4_3way.bin", "plo4", 3,
     "./sgs solve --flop Th9h2c --players 3 --iters 20000000 --out out/plo4_3way.bin"),
    ("plo4-4p-Th9h2c", "../out/plo4_4way.bin", "plo4", 4,
     "./sgs solve --flop Th9h2c --players 4 --iters 60000000 --out out/plo4_4way.bin"),
    ("plojack-3p-Th9h2c", "../out/plojack_3way.bin", "plojack", 3,
     "./sgs solve --game plojack --flop Th9h2c --players 3 --iters 20000000 --out out/plojack_3way.bin"),
]
LEGACY_DATE, LEGACY_COMMIT = "2026-12-28", "04c5a2d"


def versions():
    src = open(os.path.join(ROOT, "src", "library.h")).read()
    def grab(name):
        m = re.search(name + r'\s*=\s*"([^"]+)"', src)
        if not m:
            sys.exit("cannot find %s in src/library.h" % name)
        return m.group(1)
    return grab("RULES_VERSION"), {"solve": grab("ALGO_SOLVE"), "bj-ev": grab("ALGO_BJ_EV"), "hand-rank": grab("ALGO_HAND_RANK"),
                                   "bj-ev-hit": grab("ALGO_BJ_EV_HIT"), "bj-ev-showdown": grab("ALGO_BJ_SHOWDOWN"),
                                   "bj-check": grab("ALGO_BJ_CHECK"), "bj-showdown-policy": grab("ALGO_BJ_SHOWDOWN_POLICY"),
                                   "bj-ev-showdown-solved": grab("ALGO_BJ_SHOWDOWN_SOLVED"),
                                   "bj-ev-showdown-solved-hit": grab("ALGO_BJ_SHOWDOWN_SOLVED_HIT")}


def file_hash(path):
    """FNV-1a 64 of the file, the same function as fileHash() in src/library.cpp."""
    h = 0xcbf29ce484222325
    with open(path, "rb") as f:
        for b in f.read():
            h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return "fnv1a64:%016x" % h


def lib_path(rel):
    return os.path.normpath(os.path.join(LIB, rel))


def run(cmd):
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit("command failed: %s\n%s%s" % (" ".join(cmd), p.stdout[-3000:], p.stderr[-3000:]))
    return p.stdout


def parse_check(text):
    """Accuracy fields from `sgs check` output."""
    m = re.search(r"largest gain from deviating: ([\d.]+) antes per hand \(([\d.]+)% of the starting pot\)", text)
    if not m:
        sys.exit("could not read the check result:\n" + text[-2000:])
    seats = re.search(r"\(antes\): ([-+\d. ]+)", text)
    return {"max_gain_antes": float(m.group(1)), "max_gain_pct_of_starting_pot": float(m.group(2)),
            "ev_by_seat_antes": seats.group(1).split() if seats else []}


def plan():
    entries = []
    for n in range(2, 7):
        entries.append({
            "id": "bj-ev-%dp" % n, "kind": "bj-ev", "file": "bj_ev_%dp.tsv" % n,
            "what": "Measured value of hitting vs standing for every fresh two-card blackjack hand, %d players at showdown" % n,
            "params": {"players": n, "deals": BJ_EV_DEALS, "seed": 1, "threads": 2, "policy": "data/bj_policy.bin"},
            "depends": [POLICY],
            "cmd": ["./sgs", "bj-ev", "--players", str(n), "--iters", str(BJ_EV_DEALS), "--seed", "1", "--threads", "2",
                    "--quiet", "--tsv", "library/bj_ev_%dp.tsv" % n],
        })
    for n in range(2, 7):
        entries.append({
            "id": "bj-ev-hit-%dp" % n, "kind": "bj-ev-hit", "file": "bj_ev_hit_%dp.tsv" % n,
            "what": ("Measured value of taking another card vs standing for a blackjack hand that has already taken cards, "
                     "%d players at showdown" % n),
            "params": {"players": n, "deals": BJ_EV_HIT_DEALS, "seed": 1, "threads": 2, "policy": "data/bj_policy.bin"},
            "depends": [POLICY],
            "cmd": ["./sgs", "bj-ev", "--after-hit", "--players", str(n), "--iters", str(BJ_EV_HIT_DEALS), "--seed", "1", "--threads", "2",
                    "--tsv", "library/bj_ev_hit_%dp.tsv" % n],
        })
    for eid, rel, game, players, cmd in LEGACY:
        entries.append({
            "id": eid, "kind": "solve", "file": rel, "legacy": True,
            "what": "Bomb pot betting strategy, %s, %d players, flop Th9h2c (two-tone, connected)" % (game, players),
            "params": {"game": game, "flop": "Th9h2c", "players": players, "stack": 20, "bets": "50,100", "raises": 1,
                       "deals": 60_000_000 if players == 4 else 20_000_000, "threads": 2, "reproducible": False},
            "depends": [POLICY] if game == "plojack" else [],
            "cmd": cmd.split(),
        })
    for game, n in RANKS:
        rel = "rank_%s_%dp.tsv" % (game, n)
        entries.append({
            "id": "rank-%s-%dp" % (game, n), "kind": "hand-rank", "file": rel,
            "what": "Every distinct %s starting hand ranked by its share of the pot against %d random hands" % (game, n - 1),
            "params": {"game": game, "players": n, "samples_per_hand": RANK_SAMPLES, "seed": 1},
            "depends": [POLICY] if game == "plojack" else [],
            "cmd": ["./sgs", "rank-hands", "--game", game, "--players", str(n), "--samples", str(RANK_SAMPLES), "--seed", "1",
                    "--threads", "2", "--out", "library/" + rel],
        })
    for game in ("plo4", "plojack"):
        for flop, texture in FLOPS:
            eid = "%s-3p-%s" % (game, flop)
            rel = "solves/%s.bin" % eid
            entries.append({
                "id": eid, "kind": "solve", "file": rel,
                "what": "Bomb pot betting strategy, %s, 3 players, flop %s (%s)" % (game, flop, texture),
                "params": {"game": game, "flop": flop, "players": 3, "stack": 20, "bets": "50,100", "raises": 1,
                           "deals": SOLVE_DEALS, "seed": 1, "threads": 1, "reproducible": True},
                "depends": [POLICY] if game == "plojack" else [],
                "cmd": ["./sgs", "solve", "--game", game, "--flop", flop, "--players", "3", "--iters", str(SOLVE_DEALS),
                        "--seed", "1", "--threads", "1", "--out", "library/" + rel],
            })
    for players, deals in ((6, SIX_DEALS), (5, FIVE_DEALS)):
        for flop, texture in SIX_FLOPS:
            for game in ("plo4", "plojack"):
                eid = "%s-%dp-%s" % (game, players, flop)
                rel = "solves/%s.bin" % eid
                entries.append({
                    "id": eid, "kind": "solve", "file": rel,
                    "what": "Bomb pot betting strategy, %s, %d players, flop %s (%s)" % (game, players, flop, texture),
                    "params": {"game": game, "flop": flop, "players": players, "stack": 20, "bets": "100", "raises": 1,
                               "deals": deals, "seed": 1, "threads": 1, "reproducible": True},
                    "depends": [POLICY] if game == "plojack" else [],
                    "cmd": ["./sgs", "solve", "--game", game, "--flop", flop, "--players", str(players), "--bets", "100",
                            "--iters", str(deals), "--seed", "1", "--threads", "1", "--out", "library/" + rel],
                })
    for players, deals in ((6, SIX_DEALS), (3, SOLVE_DEALS), (5, FIVE_DEALS)):
        bets = "50,100" if players < 5 else "100"  # the command-line defaults for that table size
        for flop, texture in MORE_FLOPS:
            for game in ("plo4", "plojack"):
                eid = "%s-%dp-%s" % (game, players, flop)
                rel = "solves/%s.bin" % eid
                entries.append({
                    "id": eid, "kind": "solve", "file": rel,
                    "what": "Bomb pot betting strategy, %s, %d players, flop %s (%s)" % (game, players, flop, texture),
                    "params": {"game": game, "flop": flop, "players": players, "stack": 20, "bets": bets, "raises": 1,
                               "deals": deals, "seed": 1, "threads": 1, "reproducible": True},
                    "depends": [POLICY] if game == "plojack" else [],
                    "cmd": ["./sgs", "solve", "--game", game, "--flop", flop, "--players", str(players), "--bets", bets,
                            "--iters", str(deals), "--seed", "1", "--threads", "1", "--out", "library/" + rel],
                })
    for flop, texture in SIX_FLOPS:
        for game in ("plo4", "plojack"):
            eid = "%s-4p-%s" % (game, flop)
            if any(e["id"] == eid for e in entries):
                continue  # PLO4 on Th9h2c is the legacy solve in out/
            rel = "solves/%s.bin" % eid
            entries.append({
                "id": eid, "kind": "solve", "file": rel,
                "what": "Bomb pot betting strategy, %s, 4 players, flop %s (%s)" % (game, flop, texture),
                "params": {"game": game, "flop": flop, "players": 4, "stack": 20, "bets": "50,100", "raises": 1,
                           "deals": FOUR_DEALS, "seed": 1, "threads": 1, "reproducible": True},
                "depends": [POLICY] if game == "plojack" else [],
                "cmd": ["./sgs", "solve", "--game", game, "--flop", flop, "--players", "4", "--bets", "50,100",
                        "--iters", str(FOUR_DEALS), "--seed", "1", "--threads", "1", "--out", "library/" + rel],
            })
    # How good the hit/stand chart itself is: a responder is trained against it in every seat.
    for n in range(2, 7):
        rel = "bj_check_%dp.tsv" % n
        entries.append({
            "id": "bj-check-%dp" % n, "kind": "bj-check", "file": rel,
            "what": "Best-response check of the hit/stand chart, %d players at showdown: what one seat gains by re-learning its play against the chart" % n,
            "params": {"players": n, "deals": BJ_CHECK_DEALS, "threads": 2, "policy": "data/bj_policy.bin"},
            "depends": [POLICY],
            "cmd": ["./sgs", "bj-check", "--players", str(n), "--iters", str(BJ_CHECK_DEALS), "--threads", "2", "--tsv", "library/" + rel],
        })
    # Hit/stand values at the showdowns the split-game solves reach, one table per table size, added
    # up over every solve of that size that exists.  Built after the solves; a new or rebuilt solve
    # changes the parameters or a dependency hash, so the table is rebuilt with it.
    for players in (3, 4, 5, 6):
        have = [e for e in entries if e["kind"] == "solve" and e["params"]["game"] == "plojack" and e["params"]["players"] == players
                and os.path.exists(lib_path(e["file"]))]
        if not have:
            continue
        rel = "bj_showdown_%dp.tsv" % players
        entries.append({
            "id": "bj-showdown-%dp" % players, "kind": "bj-ev-showdown", "file": rel,
            "what": ("Measured value of hitting vs standing at the showdowns the solved betting strategies reach, %d players dealt in, "
                     "by whether anyone bet and how many players are left" % players),
            "params": {"players": players, "solves": len(have), "flops": " ".join(e["params"]["flop"] for e in have),
                       "deals_per_solve": SHOWDOWN_DEALS, "seed": 1, "threads": 2, "policy": "data/bj_policy.bin"},
            "depends": [POLICY] + [e["file"] for e in have],
            "cmd": ["./sgs", "bj-ev", "--solve", ",".join(os.path.relpath(lib_path(e["file"]), ROOT) for e in have),
                    "--iters", str(SHOWDOWN_DEALS), "--seed", "1", "--threads", "2", "--tsv", "library/" + rel],
        })
        # The hit/stand phase solved again on those showdowns (one chart for pots nobody bet into, one
        # for pots with a bet), and the same value table with every player on the re-solved charts.
        solve_list = ",".join(os.path.relpath(lib_path(e["file"]), ROOT) for e in have)
        pol = "bj_showdown_policy_%dp.bin" % players
        entries.append({
            "id": "bj-showdown-policy-%dp" % players, "kind": "bj-showdown-policy", "file": pol,
            "what": ("Hit/stand charts re-solved on the showdowns the solved betting strategies reach, %d players dealt in: one chart for "
                     "pots nobody bet into and one for pots with a bet, by players left" % players),
            "params": {"players": players, "solves": len(have), "flops": " ".join(e["params"]["flop"] for e in have),
                       "deals_per_solve": SHOWDOWN_TRAIN_DEALS, "seed": 1, "threads": 1, "reproducible": True},
            "depends": [e["file"] for e in have],
            "cmd": ["./sgs", "bj-train", "--solve", solve_list, "--iters", str(SHOWDOWN_TRAIN_DEALS), "--seed", "1", "--threads", "1",
                    "--out", "library/" + pol],
            "solve_list": solve_list,
        })
        rel = "bj_showdown_solved_%dp.tsv" % players
        entries.append({
            "id": "bj-showdown-solved-%dp" % players, "kind": "bj-ev-showdown-solved", "file": rel,
            "what": ("Measured value of hitting vs standing at the showdowns the solved betting strategies reach, %d players dealt in, "
                     "with every player on the hit/stand charts re-solved for those showdowns" % players),
            "params": {"players": players, "solves": len(have), "flops": " ".join(e["params"]["flop"] for e in have),
                       "deals_per_solve": SHOWDOWN_DEALS, "seed": 1, "threads": 2, "policy": "library/" + pol},
            "depends": [pol] + [e["file"] for e in have],
            "cmd": ["./sgs", "bj-ev", "--solve", solve_list, "--showdown-policy", "library/" + pol,
                    "--iters", str(SHOWDOWN_DEALS), "--seed", "1", "--threads", "2", "--tsv", "library/" + rel],
        })
        rel = "bj_showdown_solved_hit_%dp.tsv" % players
        entries.append({
            "id": "bj-showdown-solved-hit-%dp" % players, "kind": "bj-ev-showdown-solved-hit", "file": rel,
            "what": ("Measured value of taking another card vs standing, for a hand that has already taken cards, at the showdowns the solved "
                     "betting strategies reach, %d players dealt in, with every player on the re-solved charts" % players),
            "params": {"players": players, "solves": len(have), "flops": " ".join(e["params"]["flop"] for e in have),
                       "deals_per_solve": SHOWDOWN_HIT_DEALS, "seed": 1, "threads": 2, "policy": "library/" + pol},
            "depends": [pol] + [e["file"] for e in have],
            "cmd": ["./sgs", "bj-ev", "--solve", solve_list, "--showdown-policy", "library/" + pol, "--after-hit",
                    "--iters", str(SHOWDOWN_HIT_DEALS), "--seed", "1", "--threads", "2", "--tsv", "library/" + rel],
        })
    return entries


# The responders in `sgs bj-check --solve` start from the charts they check (checkShowdownBJ).
SHOWDOWN_CHECK_LABEL = "best-response check with responders that start from the checked charts, %d deals per solve per responder and to compare, 2 threads"
SHOWDOWN_OLD_CHECK_LABEL = "best-response check, %d deals per solve per responder and to compare, 2 threads"


def parse_showdown_check(text):
    """Accuracy fields from `sgs bj-check --solve` output, in % of the blackjack half.

    The largest gain of any position can come from a showdown that is hardly ever reached (four
    left after a bet, four-handed), so the fields also say where it was and give the gain averaged
    over every player at every showdown.
    """
    m = re.search(r"largest gain from deviating: ([\d.]+)% of the half \(\+/- ([\d.]+)\)", text)
    if not m:
        sys.exit("could not read the showdown chart check:\n" + text[-2000:])
    by, rows = {}, []
    line = None
    for row in text.splitlines():
        if row.startswith("nobody bet"):
            line = "nobody_bet"
        elif row.startswith("bets went in"):
            line = "bets_went_in"
        g = re.search(r"position (\d+) \((\d+) showdowns\).*gain ([-+][\d.]+)% of the half \(\+/- ([\d.]+)\)", row)
        if g and line:
            by.setdefault(line, []).append("%s (+/- %s)" % (g.group(3), g.group(4)))
            rows.append((float(g.group(3)), int(g.group(2)), line, int(g.group(1))))
    total = sum(r[1] for r in rows)
    top = max(rows)
    return {"largest_gain_pct_of_half": float(m.group(1)), "its_two_sigma_noise_pct_of_half": float(m.group(2)),
            "largest_gain_where": "%s, position %d: %.2f%% of all players at showdowns" % (top[2].replace("_", " "), top[3], 100.0 * top[1] / total),
            "average_gain_pct_of_half": round(sum(r[0] * r[1] for r in rows) / total, 4),
            "gain_by_position_pct_of_half": by}


def showdown_policy_accuracy(path):
    """The manifest's accuracy record for a re-solved showdown policy, from the check output stored beside it."""
    text = open(path[:-4] + ".check.txt").read()
    cut = text.index("\n$ ", 1)
    acc = parse_showdown_check(text[:cut])
    acc["random_hands_chart_on_the_same_showdowns"] = parse_showdown_check(text[cut:])
    acc["check"] = (SHOWDOWN_CHECK_LABEL if "Responders started from the chart" in text[:cut] else SHOWDOWN_OLD_CHECK_LABEL) % SHOWDOWN_CHECK_DEALS
    acc["report"] = os.path.basename(path)[:-4] + ".check.txt"
    acc["meaning"] = ("what a responder trained against the charts gains in one hit/stand position, per showdown with a player there: "
                      "a lower bound on what a perfect opponent could gain. average_gain is over every player at every showdown; the "
                      "largest gain can sit in a showdown that is rarely reached, where the charts saw few deals. The betting strategies "
                      "are the stored ones, solved with the random-hands chart at showdown; showdown hands are the ones those strategies "
                      "bring there")
    return acc


def valid(old, spec, rules, algos):
    """Why an existing manifest entry cannot be kept, or '' if it can."""
    if not old:
        return "not built yet"
    if old.get("rules_version") != rules:
        return "rules version changed"
    if old.get("algo_version") != algos[spec["kind"]]:
        return "algorithm version changed"
    path = lib_path(spec["file"])
    if not os.path.exists(path):
        return "file missing"
    if file_hash(path) != old.get("hash"):
        return "file changed"
    for dep, h in (old.get("depends") or {}).items():
        if not os.path.exists(lib_path(dep)) or file_hash(lib_path(dep)) != h:
            return "%s changed" % dep
    if old.get("params") != spec["params"]:
        return "parameters changed"
    return ""


# Since 2026-12-31 the responder in `sgs check` starts from the solved strategy (Engine::check); entries
# measured before that carry the older label without "starting from the solved strategy".
CHECK_LABEL = "best-response check starting from the solved strategy, %d deals per seat, %d simulated deals, 2 threads"

SOLVE_NOTES = {
    "meaning": ("max_gain_antes is what a single seat gained by re-learning its strategy against the others, inside "
                "the solver's bucketed game; it is a lower bound on true exploitability"),
    "abstraction": "24 hand groups on flop and turn; 15 on the river (x4 blackjack classes in plojack)",
}
SIX_NOTE = "one bet size (pot) and one raise per street: a coarser betting tree than the three-handed solves"


def generate(spec):
    """Runs the entry's command.  Returns its output."""
    os.makedirs(os.path.dirname(lib_path(spec["file"])), exist_ok=True)
    return run(spec["cmd"])


def measure(spec, output):
    """How accurate the freshly generated (or legacy) file is."""
    path = lib_path(spec["file"])
    if spec.get("legacy"):
        if not os.path.exists(path):
            sys.exit("%s is missing; run `make solves` first" % os.path.relpath(path, ROOT))
        log = path[:-4] + ".check.log"
        acc = parse_check(open(log).read())
        acc.update({"check": "best-response check, 40000000 deals per seat, 6000000 simulated deals, 2 threads",
                    "source": os.path.relpath(log, ROOT)})
        return dict(acc, **SOLVE_NOTES)
    if spec["kind"] in ("bj-ev", "bj-ev-hit"):
        deals_col, se_col = (6, 10) if spec["kind"] == "bj-ev" else (7, 11)
        m = re.search(r"(\d+) situations decided at 3 standard errors, chart agrees in (\d+), disagrees in (\d+); (\d+) too close", output)
        if not m:
            sys.exit("could not read the bj-ev audit:\n" + output[-2000:])
        rows = [r.split("\t") for r in open(path).read().splitlines()[1:]]
        return {"situations_decided_at_3se": int(m.group(1)), "chart_agrees": int(m.group(2)),
                "chart_disagrees": int(m.group(3)), "too_close_to_call": int(m.group(4)),
                "largest_gap_se_in_situations_with_10000_deals": max(float(r[se_col]) for r in rows if float(r[deals_col]) >= 10000),
                "unit": "share of the blackjack half"}
    if spec["kind"] == "bj-check":
        rows = [r.split("\t") for r in open(path).read().splitlines()[1:]]
        if len(rows) != spec["params"]["players"]:
            sys.exit("%s: expected one row per seat" % path)
        gains = [float(r[5]) for r in rows]
        return {"largest_gain_pct_of_half": round(100 * max(0.0, max(gains)), 3), "noise_pct_of_half": round(100 * float(rows[0][6]), 3),
                "gain_by_seat_pct_of_half": ["%+.3f" % (100 * g) for g in gains],
                "meaning": ("what a responder trained against the chart gained in its best seat, so a lower bound on what a perfect "
                            "opponent could gain; the responder sees what the chart sees (its total and how many cards each earlier "
                            "player took), not the cards. noise is the check's own rough two-sigma sampling noise")}
    if spec["kind"] == "bj-showdown-policy":
        # Two best-response checks on the same showdowns: the re-solved charts, and the random-hands
        # chart they replace (played on both lines), so the entry says what re-solving bought.
        base = ["./sgs", "bj-check", "--solve", spec["solve_list"], "--iters", str(SHOWDOWN_CHECK_DEALS), "--seed", "1", "--threads", "2"]
        out_new = run(base + ["--showdown-policy", "library/" + spec["file"]])
        out_old = run(base)
        with open(path[:-4] + ".check.txt", "w") as f:
            f.write("$ " + " ".join(base + ["--showdown-policy", "library/" + spec["file"]]) + "\n\n" + re.sub(r" \(\d+\.\ds\)", "", out_new)
                    + "\n$ " + " ".join(base) + "\n\n" + re.sub(r" \(\d+\.\ds\)", "", out_old))
        return showdown_policy_accuracy(path)
    if spec["kind"] == "bj-ev-showdown-solved-hit":
        m = re.search(r"All showdowns together, after a card: (\d+) situations decided, the chart plays the worse action in (\d+) of them", output)
        if not m:
            sys.exit("could not read the after-a-card showdown audit:\n" + output[-2000:])
        rows = [r.split("\t") for r in open(path).read().splitlines()[1:]]
        return {"situations_decided_at_4se_with_200_showdowns": int(m.group(1)), "chart_plays_the_worse_action_in": int(m.group(2)),
                "largest_gap_se_in_situations_with_10000_showdowns": max(float(r[12]) for r in rows if float(r[8]) >= 10000),
                "unit": "share of the blackjack half",
                "meaning": ("every player is on the charts re-solved for these showdowns; the values, not the chart, answer `sgs advise`, so a "
                            "situation where the chart mixes the wrong way still gets the better play")}
    if spec["kind"] in ("bj-ev-showdown", "bj-ev-showdown-solved"):
        m = re.search(r"All showdowns together: (\d+) situations decided, the chart plays the worse action in (\d+) of them; a player following "
                      r"the chart\s+gives up ([\d.]+)% of the blackjack half", output)
        if not m:
            sys.exit("could not read the showdown audit:\n" + output[-2000:])
        acc = {"situations_decided_at_4se_with_400_showdowns": int(m.group(1)), "chart_plays_the_worse_action_in": int(m.group(2)),
               "chart_gives_up_pct_of_half_per_showdown": float(m.group(3))}
        for label, key in (("every hand dealt", "dealt"), ("at showdown, nobody bet", "showdown_nobody_bet"),
                           ("at showdown, bets went in", "showdown_bets_went_in")):
            c = re.search(re.escape(label) + r"\s+([\d.]+)%", output)
            if c:
                acc["pct_holding_20_or_21_" + key] = float(c.group(1))
        rows = [r.split("\t") for r in open(path).read().splitlines()[1:]]
        acc["largest_gap_se_in_situations_with_10000_showdowns"] = max(float(r[11]) for r in rows if float(r[7]) >= 10000)
        acc["unit"] = "share of the blackjack half"
        acc["meaning"] = ("the other players stay on the hit/stand chart; showdown hands are the ones the solver's own betting "
                          "strategy brings there, which is not how every table plays")
        if spec["kind"] == "bj-ev-showdown-solved":
            acc["meaning"] = ("every player is on the charts re-solved for these showdowns, so 'the chart' in the field names is those "
                              "charts; showdown hands are the ones the solver's own betting strategy brings there, which is not how "
                              "every table plays")
        return acc
    if spec["kind"] == "hand-rank":
        rows = [r.split("\t") for r in open(path).read().splitlines()[1:]]
        return {"hands": len(rows), "largest_se": max(float(r[3]) for r in rows), "unit": "share of the pot",
                "note": "se is the binomial bound sqrt(p(1-p)/samples), slightly pessimistic for split pots"}
    chk = run(["./sgs", "check", "--solve", "library/" + spec["file"], "--iters", str(CHECK_DEALS), "--sim", str(CHECK_SIM),
               "--threads", "2"])
    acc = parse_check(chk)
    acc["check"] = CHECK_LABEL % (CHECK_DEALS, CHECK_SIM)
    if spec["params"]["players"] >= 5:
        acc["betting_tree"] = SIX_NOTE
    return dict(acc, **SOLVE_NOTES)


def recheck(old, only, rules):
    """Re-measures stored solves with the current `sgs check`, keeping the solve files as they are.

    For entries whose accuracy was measured by an older, weaker check (before 2026-12-31 the
    responder started from nothing).  Only the accuracy figures and a "rechecked" note change.
    """
    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip() or "unknown"
    count = 0
    for e in old.values():
        if e["kind"] != "solve" or not e["file"].startswith("solves/") or only not in e["id"]:
            continue
        if e["accuracy"].get("check") == CHECK_LABEL % (CHECK_DEALS, CHECK_SIM):
            continue
        if not os.path.exists(lib_path(e["file"])) or file_hash(lib_path(e["file"])) != e["hash"]:
            sys.exit("%s does not have its recorded hash; rebuild it instead" % e["file"])
        acc = parse_check(run(["./sgs", "check", "--solve", "library/" + e["file"], "--iters", str(CHECK_DEALS), "--sim", str(CHECK_SIM), "--threads", "2"]))
        before = e["accuracy"]
        e["rechecked"] = ("%s at %s; the check recorded at build time (%s) gave max_gain_antes %s"
                          % (datetime.date.today().isoformat(), commit, before.get("check", "?"), before.get("max_gain_antes", "?")))
        acc["check"] = CHECK_LABEL % (CHECK_DEALS, CHECK_SIM)
        e["accuracy"] = dict(before, **acc)
        write_manifest(list(old.values()), rules)  # after every entry, so an interrupted run keeps its progress
        count += 1
        print("rechecked %-24s %s -> %s antes" % (e["id"], before.get("max_gain_antes"), acc["max_gain_antes"]), flush=True)
    print("rechecked %d solves" % count)
    # The re-solved showdown charts: the same idea, when their check is not the current one.
    specs = {spec["id"]: spec for spec in plan()}
    for e in old.values():
        if e["kind"] != "bj-showdown-policy" or only not in e["id"] or e["id"] not in specs:
            continue
        if e["accuracy"].get("check") == SHOWDOWN_CHECK_LABEL % SHOWDOWN_CHECK_DEALS:
            continue
        if not os.path.exists(lib_path(e["file"])) or file_hash(lib_path(e["file"])) != e["hash"]:
            sys.exit("%s does not have its recorded hash; rebuild it instead" % e["file"])
        before = e["accuracy"]
        e["accuracy"] = measure(specs[e["id"]], "")
        e["rechecked"] = ("%s at %s; the check recorded at build time (%s) gave largest_gain_pct_of_half %s"
                          % (datetime.date.today().isoformat(), commit, before.get("check", "?"), before.get("largest_gain_pct_of_half", "?")))
        write_manifest(list(old.values()), rules)
        print("rechecked %-24s %s -> %s %% of the half" % (e["id"], before.get("largest_gain_pct_of_half"), e["accuracy"]["largest_gain_pct_of_half"]), flush=True)
    # Entries whose stored check output is current but whose summary predates a field: derived again from the stored output.
    for e in old.values():
        if e["kind"] == "bj-showdown-policy" and only in e["id"] and "average_gain_pct_of_half" not in e["accuracy"]:
            e["accuracy"] = showdown_policy_accuracy(lib_path(e["file"]))
            write_manifest(list(old.values()), rules)
            print("summarised %s again from %s" % (e["id"], e["accuracy"]["report"]))


def record(spec, accuracy, rules, algos, commit):
    """The manifest entry for a file that now exists."""
    path = lib_path(spec["file"])
    legacy = spec.get("legacy")
    return {
        "id": spec["id"], "kind": spec["kind"], "what": spec["what"], "file": spec["file"], "bytes": os.path.getsize(path),
        "hash": file_hash(path), "rules_version": rules, "algo_version": algos[spec["kind"]],
        "generated_by": " ".join(spec["cmd"]), "params": spec["params"], "accuracy": accuracy,
        "depends": {d: file_hash(lib_path(d)) for d in spec["depends"]},
        "date": LEGACY_DATE if legacy else datetime.date.today().isoformat(),
        "code_commit": LEGACY_COMMIT if legacy else commit,
    }


def write_manifest(entries, rules):
    order = {e["id"]: i for i, e in enumerate(plan())}
    entries = sorted(entries, key=lambda e: order.get(e["id"], 10 ** 6))
    with open(os.path.join(LIB, "manifest.json"), "w") as f:
        json.dump({"format": 1, "rules_version": rules,
                   "note": "Written by tools/build_library.py. Paths are relative to this folder. See README, 'Reference library'.",
                   "entries": entries}, f, indent=1)
        f.write("\n")


def repack(old, rules):
    """Rewrites every library solve that is not yet in the packed format (SGSOLV5), in place.

    `sgs repack` reads the old file, writes the new one, reads it back and refuses unless every
    row seen in training is identical, so the strategy, its accuracy figures and the command
    that built it all stay as recorded; only the file's size and hash change.
    """
    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip() or "unknown"
    before = after = count = 0
    for e in old.values():
        path = lib_path(e["file"])
        if e["kind"] != "solve" or not e["file"].startswith("solves/") or not os.path.exists(path):
            continue
        if open(path, "rb").read(8) == b"SGSOLV5\0":
            continue
        if file_hash(path) != e["hash"]:
            sys.exit("%s does not have its recorded hash; rebuild it instead of repacking" % e["file"])
        tmp = path + ".repack"
        out = run(["./sgs", "repack", "--solve", path, "--out", tmp])
        if "identical strategy" not in out:
            os.remove(tmp)
            sys.exit("repack of %s did not confirm an identical strategy:\n%s" % (e["file"], out))
        before += os.path.getsize(path)
        os.replace(tmp, path)
        after += os.path.getsize(path)
        count += 1
        e["container"] = ("packed (SGSOLV5); rewritten %s at %s from the 8-bit file of %d bytes (hash %s) with `sgs repack`, "
                          "which confirmed an identical strategy" % (datetime.date.today().isoformat(), commit, e["bytes"], e["hash"]))
        e["bytes"], e["hash"] = os.path.getsize(path), file_hash(path)
        write_manifest(list(old.values()), rules)
    print("repacked %d solves: %d -> %d bytes" % (count, before, after))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--only", default="")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--repack", action="store_true", help="rewrite stored solves in the packed format, keeping their records")
    ap.add_argument("--recheck", action="store_true", help="re-measure stored solves (filtered by --only) with the current `sgs check`")
    ap.add_argument("--jobs", type=int, default=2, help="betting solves to run side by side (each uses one thread)")
    args = ap.parse_args()
    rules, algos = versions()
    os.makedirs(LIB, exist_ok=True)
    mpath = os.path.join(LIB, "manifest.json")
    old = {e["id"]: e for e in json.load(open(mpath))["entries"]} if os.path.exists(mpath) else {}
    if args.repack:
        if not os.path.exists(SGS):
            sys.exit("build ./sgs first (make)")
        return repack(old, rules)
    if args.recheck:
        if not os.path.exists(SGS):
            sys.exit("build ./sgs first (make)")
        return recheck(old, args.only, rules)
    todo, keep = [], []
    for spec in plan():
        why = valid(old.get(spec["id"]), spec, rules, algos)
        selected = args.only in spec["id"]
        if selected and (why or args.force):
            todo.append((spec, why or "forced"))
        elif not why:
            keep.append(old[spec["id"]])
        if args.list:
            print("%-8s %-24s %s" % ("ok" if not why else "BUILD", spec["id"], why))
    if args.list:
        return
    if todo and not os.path.exists(SGS):
        sys.exit("build ./sgs first (make)")
    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip() or "unknown"
    if subprocess.run(["git", "status", "--porcelain", "--untracked-files=no", "src"], cwd=ROOT, capture_output=True, text=True).stdout.strip():
        commit += "+local changes"
    done = list(keep)

    def finish(spec, why, output=""):
        if spec["kind"] in ("bj-ev-showdown", "bj-ev-showdown-solved", "bj-ev-showdown-solved-hit"):
            # The printed report is worth keeping next to the table: it lists every situation in
            # which the chart plays the worse action.  It is for reading; nothing depends on it.
            with open(lib_path(spec["file"])[:-4] + ".report.txt", "w") as f:
                f.write("$ " + " ".join(spec["cmd"]) + "\n\n" + re.sub(r" \(\d+\.\ds\)", "", output))
        entry = record(spec, measure(spec, output), rules, algos, commit)
        done.append(entry)
        write_manifest(done, rules)  # after every entry, so an interrupted build keeps its progress
        print("built %-24s (%s)  %d KB  %s" % (spec["id"], why, entry["bytes"] // 1024, json.dumps(entry["accuracy"])[:100]), flush=True)

    solves = [t for t in todo if t[0]["kind"] == "solve" and not t[0].get("legacy")]
    for spec, why in todo:
        if (spec, why) not in solves and spec["kind"] not in SHOWDOWN_KINDS:
            finish(spec, why, "" if spec.get("legacy") else generate(spec))
    # Train single-threaded solves side by side, then check them one at a time (the check uses every
    # core).  One batch at a time, so an interrupted build keeps every entry it finished.
    jobs = max(1, args.jobs)
    for i in range(0, len(solves), jobs):
        batch = solves[i:i + jobs]
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            list(pool.map(lambda t: generate(t[0]), batch))
        for spec, why in batch:
            finish(spec, why)
    # Showdown tables last: they are measured on the solves, including the ones just built, so the
    # plan is drawn up again now that those files exist.
    for kind in SHOWDOWN_KINDS:
        now = {e["id"]: e for e in done}
        for spec in plan():
            if spec["kind"] != kind or args.only not in spec["id"]:
                continue
            why = valid(now.get(spec["id"]), spec, rules, algos)
            if why or args.force:
                done[:] = [e for e in done if e["id"] != spec["id"]]
                finish(spec, why or "forced", generate(spec))
    print("library: %d entries in manifest" % len(done))


if __name__ == "__main__":
    main()
