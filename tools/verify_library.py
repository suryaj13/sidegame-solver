#!/usr/bin/env python3
"""Independent check of the library's hit/stand tables.

    python3 tools/verify_library.py                 # 2 and 3 players, about two minutes
    python3 tools/verify_library.py --players 2 --deals 400000

This is a second implementation of the blackjack split game, written from the house rules and
sharing no code with the C++ solver: its own five-card evaluator, its own "lock the best PLO
pair, the other two cards are the blackjack hand" split, its own dealing, hit/stand play and
payouts.  The only thing it takes from the solver is the trained chart (data/bj_policy.bin),
because the question is "given everyone plays this chart, what is hitting worth?".

It measures the value of standing and of hitting for every fresh two-card hand and compares the
gap with the library row for the same situation.  Exit status 1 if any situation differs by more
than 4.5 combined standard errors.
"""
import argparse
import math
import os
import random
import struct
import sys
from itertools import combinations

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAX_HITS = 5

# ---- cards: 0..51, rank = c // 4 (0 = deuce .. 12 = ace), suit = c % 4 ----
_memo = {}


def rank5(cards):
    """Comparable strength of five cards: (category, tiebreakers)."""
    ranks = tuple(sorted((c >> 2 for c in cards), reverse=True))
    flush = len({c & 3 for c in cards}) == 1
    key = (ranks, flush)
    v = _memo.get(key)
    if v is not None:
        return v
    counts = {}
    for r in ranks:
        counts[r] = counts.get(r, 0) + 1
    groups = sorted(counts.items(), key=lambda kv: (kv[1], kv[0]), reverse=True)
    shape = tuple(g[1] for g in groups)
    order = tuple(g[0] for g in groups)
    straight_high = None
    if len(counts) == 5:
        if ranks[0] - ranks[4] == 4:
            straight_high = ranks[0]
        elif ranks == (12, 3, 2, 1, 0):
            straight_high = 3  # the wheel: five high
    if straight_high is not None and flush:
        v = (8, (straight_high,))
    elif shape == (4, 1):
        v = (7, order)
    elif shape == (3, 2):
        v = (6, order)
    elif flush:
        v = (5, ranks)
    elif straight_high is not None:
        v = (4, (straight_high,))
    elif shape == (3, 1, 1):
        v = (3, order)
    elif shape == (2, 2, 1):
        v = (2, order)
    elif shape == (2, 1, 1, 1):
        v = (1, order)
    else:
        v = (0, ranks)
    _memo[key] = v
    return v


def bj_total(cards):
    """(total, soft) counting aces as 11 while that does not bust."""
    total, aces = 0, 0
    for c in cards:
        r = c >> 2
        if r == 12:
            total += 11
            aces += 1
        else:
            total += 10 if r >= 8 else r + 2
    while total > 21 and aces:
        total -= 10
        aces -= 1
    return total, aces > 0


def start_pref(two):
    """README assumption 3: between tied PLO pairs, keep the better blackjack leftover."""
    t, soft = bj_total(two)
    if t >= 18:
        return 60 + t
    if soft:
        return 70
    if t == 17:
        return 68
    if t == 11:
        return 72
    if t == 10:
        return 71
    if t <= 9:
        return 66
    return 60 - (t - 12)


PAIRS = [((0, 1), (2, 3)), ((0, 2), (1, 3)), ((0, 3), (1, 2)), ((1, 2), (0, 3)), ((1, 3), (0, 2)), ((2, 3), (0, 1))]


def split(hand, triples):
    """The blackjack cards left after locking the pair that makes the best PLO hand."""
    best, best_left, best_pref = None, None, -1
    for (i, j), (k, m) in PAIRS:
        a, b = hand[i], hand[j]
        r = max(rank5((a, b) + t) for t in triples)
        left = (hand[k], hand[m])
        if best is None or r > best:
            best, best_left, best_pref = r, left, start_pref(left)
        elif r == best:
            p = start_pref(left)
            if p > best_pref:
                best_left, best_pref = left, p
    return best_left


class Chart:
    """data/bj_policy.bin: hit probability per situation, with the solver's fallback for unseen ones."""

    KEYS = 5 * 6 * 49 * 4 * 2 * 18

    def __init__(self, path):
        raw = open(path, "rb").read()
        if raw[:7] != b"SGBJ002" or len(raw) != 8 + 8 * self.KEYS:
            sys.exit("%s is not a hit/stand policy this script understands" % path)
        self.hit = struct.unpack("<%df" % self.KEYS, raw[8:8 + 4 * self.KEYS])
        self.weight = struct.unpack("<%df" % self.KEYS, raw[8 + 4 * self.KEYS:])

    def p_hit(self, n, seat, pat, one, hits, soft, total):
        k = (((((n - 2) * 6 + seat) * 49 + pat * 7 + one) * 4 + min(hits, 3)) * 2 + (1 if soft else 0)) * 18 + (total - 4)
        if self.hit[k] < 0 or self.weight[k] <= 0:
            return 1.0 if (total <= 17 if soft else total <= 14) else 0.0
        return self.hit[k]


def play_seat(chart, rng, n, seat, cards, hits, stub, cursor, pat, one):
    """Plays one seat out on the chart.  Returns (final total or -1, cursor, pat, one)."""
    cards = list(cards)
    while True:
        total, soft = bj_total(cards)
        if total >= 21 or hits >= MAX_HITS or cursor >= len(stub):
            break
        if rng.random() >= chart.p_hit(n, seat, pat, one, hits, soft, total):
            break
        cards.append(stub[cursor])
        cursor += 1
        hits += 1
    total, _ = bj_total(cards)
    return (-1 if total > 21 else total), cursor, pat + (hits == 0), one + (hits == 1)


def share(finals, who):
    best = max(finals)
    if best < 0:
        return 1.0 / len(finals)  # everybody bust: table split
    return 1.0 / finals.count(best) if finals[who] == best else 0.0


def measure(chart, n, deals, seed):
    """{(seat, pat, one, soft, total): [count, sum stand, sum hit, sum diff^2]} from `deals` random deals."""
    rng = random.Random(seed)
    deck = list(range(52))
    cells = {}

    def finish(hero, finals, cursor, pat, one, starts, stub):
        finals = list(finals)
        for s in range(hero + 1, n):
            f, cursor, pat, one = play_seat(chart, rng, n, s, starts[s], 0, stub, cursor, pat, one)
            finals.append(f)
        return share(finals, hero)

    for _ in range(deals):
        rng.shuffle(deck)
        board = deck[4 * n:4 * n + 5]
        triples = [tuple(t) for t in combinations(board, 3)]
        starts = [split(deck[4 * p:4 * p + 4], triples) for p in range(n)]
        stub = deck[4 * n + 5:]
        cursor = pat = one = 0
        finals = []
        for hero in range(n):
            total, soft = bj_total(starts[hero])
            if total < 21:
                v_stand = finish(hero, finals + [total], cursor, pat + 1, one, starts, stub)
                f, c2, p2, o2 = play_seat(chart, rng, n, hero, starts[hero] + (stub[cursor],), 1, stub, cursor + 1, pat, one)
                v_hit = finish(hero, finals + [f], c2, p2, o2, starts, stub)
                cell = cells.setdefault((hero, pat, one, soft, total), [0, 0.0, 0.0, 0.0])
                cell[0] += 1
                cell[1] += v_stand
                cell[2] += v_hit
                cell[3] += (v_hit - v_stand) ** 2
            f, cursor, pat, one = play_seat(chart, rng, n, hero, starts[hero], 0, stub, cursor, pat, one)
            finals.append(f)
    return cells


def read_library(n):
    path = os.path.join(ROOT, "library", "bj_ev_%dp.tsv" % n)
    rows = {}
    with open(path) as f:
        header = f.readline().rstrip("\n").split("\t")
        for line in f:
            r = dict(zip(header, line.rstrip("\n").split("\t")))
            rows[(int(r["seat"]) - 1, int(r["pat"]), int(r["one"]), r["soft"] == "1", int(r["total"]))] = r
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--players", default="2,3", help="comma-separated table sizes to check (2 to 6)")
    ap.add_argument("--deals", type=int, default=250000, help="Python deals per table size")
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--min-count", type=int, default=3000, help="compare situations seen at least this often here")
    args = ap.parse_args()
    chart = Chart(os.path.join(ROOT, "data", "bj_policy.bin"))
    failed = False
    for n in [int(x) for x in args.players.split(",")]:
        if not 2 <= n <= 6:
            sys.exit("--players must be 2 to 6")
        lib = read_library(n)
        cells = measure(chart, n, args.deals, args.seed + n)
        compared, worst, worst_key, bad = 0, 0.0, None, []
        for key, (cnt, s_stand, s_hit, s_d2) in sorted(cells.items()):
            if cnt < args.min_count or key not in lib:
                continue
            gap = (s_hit - s_stand) / cnt
            se = math.sqrt(max(s_d2 / cnt - gap * gap, 0.0) / cnt)
            row = lib[key]
            z = abs(gap - float(row["gap"])) / math.sqrt(se * se + float(row["gap_se"]) ** 2 + 1e-12)
            compared += 1
            if z > worst:
                worst, worst_key = z, key
            if z > 4.5:
                bad.append((key, gap, float(row["gap"]), z))
        print("%d players: %d deals here, %d situations compared with the library, largest difference %.2f standard errors%s"
              % (n, args.deals, compared, worst, "" if worst_key is None else
                 " (seat %d, %d pat, %d one-card, %s %d)" % (worst_key[0] + 1, worst_key[1], worst_key[2],
                                                               "soft" if worst_key[3] else "hard", worst_key[4])))
        for key, gap, want, z in bad:
            print("  MISMATCH seat %d pat %d one %d %s %d: here %+.4f, library %+.4f (%.1f standard errors)"
                  % (key[0] + 1, key[1], key[2], "soft" if key[3] else "hard", key[4], gap, want, z))
        if bad or compared == 0:
            failed = True
    print("FAILED" if failed else "library hit/stand tables agree with the independent implementation")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
