#!/usr/bin/env python3
"""Independent check of the library's hit/stand tables and starting-hand rankings.

    python3 tools/verify_library.py                 # a few minutes
    python3 tools/verify_library.py --players 2 --deals 400000

This is a second implementation of the blackjack split game, written from the house rules and
sharing no code with the C++ solver: its own five-card evaluator, its own "lock the best PLO
pair, the other two cards are the blackjack hand" split, its own dealing, hit/stand play and
payouts.  The only thing it takes from the solver is the trained chart (data/bj_policy.bin),
because the question is "given everyone plays this chart, what is hitting worth?".

It measures the value of standing and of hitting for every fresh two-card hand and compares the
gap with the library row for the same situation.  It does the same for decisions made after
taking a card, against `sgs bj-ev --after-hit` (the measurement behind `sgs advise --drawn`), and for five
spots with the player's exact cards known, against `sgs advise --bj --hand --board` (`--only-cards` runs just that).  It also re-samples a spread of starting hands
(best, quartiles, worst, one at random) from the ranking tables.  Exit status 1 if anything
differs by more than 4.5 combined standard errors.
"""
import argparse
import math
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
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
    """(best PLO strength, the blackjack cards left after locking the pair that makes it)."""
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
    return best, best_left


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


class SparseChart(Chart):
    """One line of a showdown policy file: only the visited situations are stored."""

    def __init__(self, records):
        self.records = records  # key -> hit probability

    def p_hit(self, n, seat, pat, one, hits, soft, total):
        k = (((((n - 2) * 6 + seat) * 49 + pat * 7 + one) * 4 + min(hits, 3)) * 2 + (1 if soft else 0)) * 18 + (total - 4)
        if k not in self.records:
            return 1.0 if (total <= 17 if soft else total <= 14) else 0.0
        return self.records[k]


def read_line_policy(path):
    """library/bj_showdown_policy_Np.bin (SGBJL01): {"checked": chart, "bet": chart}.

    Layout: 8 bytes of magic, then for each of the two lines a 32-bit count and that many
    (32-bit key, float hit probability, float weight) records, then a 64-bit FNV-1a checksum.
    """
    raw = open(path, "rb").read()
    h = 0xcbf29ce484222325
    for b in raw[:-8]:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    if raw[:8] != b"SGBJL01\0" or struct.unpack("<Q", raw[-8:])[0] != h:
        sys.exit("%s is not a showdown hit/stand policy this script understands" % path)
    pos, charts = 8, {}
    for name in ("checked", "bet"):
        (count,) = struct.unpack_from("<I", raw, pos)
        pos += 4
        records = {}
        for _ in range(count):
            k, hit, _weight = struct.unpack_from("<Iff", raw, pos)
            records[k] = hit
            pos += 12
        charts[name] = SparseChart(records)
    if pos != len(raw) - 8:
        sys.exit("%s has bytes left over" % path)
    return charts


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
        starts = [split(deck[4 * p:4 * p + 4], triples)[1] for p in range(n)]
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


def measure_after_hit(chart, n, deals, seed):
    """The same for decisions after the first card: {(seat, pat, one, drawn, soft, total): [...]}.

    Each seat plays the chart one decision at a time; at every decision made with at least one
    card already taken, standing and taking one more are both played out.  `drawn` is capped at
    3, the chart's own grouping.
    """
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
        starts = [split(deck[4 * p:4 * p + 4], triples)[1] for p in range(n)]
        stub = deck[4 * n + 5:]
        cursor = pat = one = 0
        finals = []
        for hero in range(n):
            cards, hits = list(starts[hero]), 0
            while True:
                total, soft = bj_total(cards)
                if total >= 21 or hits >= MAX_HITS or cursor >= len(stub):
                    break
                if hits >= 1:
                    v_stand = finish(hero, finals + [total], cursor, pat, one + (hits == 1), starts, stub)
                    f, c2, p2, o2 = play_seat(chart, rng, n, hero, cards + [stub[cursor]], hits + 1, stub, cursor + 1, pat, one)
                    v_hit = finish(hero, finals + [f], c2, p2, o2, starts, stub)
                    cell = cells.setdefault((hero, pat, one, min(hits, 3), soft, total), [0, 0.0, 0.0, 0.0])
                    cell[0] += 1
                    cell[1] += v_stand
                    cell[2] += v_hit
                    cell[3] += (v_hit - v_stand) ** 2
                if rng.random() >= chart.p_hit(n, hero, pat, one, hits, soft, total):
                    break
                cards.append(stub[cursor])
                cursor += 1
                hits += 1
            total, _ = bj_total(cards)
            finals.append(-1 if total > 21 else total)
            pat += hits == 0
            one += hits == 1
    return cells


def after_hit_rows(path):
    rows = {}
    with open(path) as f:
        header = f.readline().rstrip("\n").split("\t")
        for line in f:
            r = dict(zip(header, line.rstrip("\n").split("\t")))
            rows[(int(r["seat"]) - 1, int(r["pat"]), int(r["one"]), int(r["drawn"]), r["soft"] == "1", int(r["total"]))] = r
    return rows


def read_after_hit(n, deals):
    """After-a-card rows for one table size, keyed like measure_after_hit: the library table if it
    is there, otherwise a fresh `sgs bj-ev --after-hit` run."""
    stored = os.path.join(ROOT, "library", "bj_ev_hit_%dp.tsv" % n)
    if os.path.exists(stored):
        return after_hit_rows(stored)
    sgs = os.path.join(ROOT, "sgs")
    if not os.path.exists(sgs):
        sys.exit("build ./sgs first (make)")
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "after_hit.tsv")
        p = subprocess.run([sgs, "bj-ev", "--after-hit", "--players", str(n), "--iters", str(deals), "--seed", "1", "--tsv", path],
                           cwd=ROOT, capture_output=True, text=True)
        if p.returncode != 0 or not os.path.exists(path):
            sys.exit("sgs bj-ev --after-hit failed:\n" + p.stdout[-2000:] + p.stderr[-2000:])
        return after_hit_rows(path)


def compare(cells, rows, min_count, label):
    """Prints how the Python cells compare with solver rows.  Returns False on a mismatch or nothing to compare."""
    compared, worst, worst_key, bad = 0, 0.0, None, []
    for key, (cnt, s_stand, s_hit, s_d2) in sorted(cells.items()):
        if cnt < min_count or key not in rows:
            continue
        gap = (s_hit - s_stand) / cnt
        se = math.sqrt(max(s_d2 / cnt - gap * gap, 0.0) / cnt)
        row = rows[key]
        z = abs(gap - float(row["gap"])) / math.sqrt(se * se + float(row["gap_se"]) ** 2 + 1e-12)
        compared += 1
        if z > worst:
            worst, worst_key = z, key
        if z > 4.5:
            bad.append((key, gap, float(row["gap"]), z))
    print("%s: %d situations compared, largest difference %.2f standard errors%s"
          % (label, compared, worst, "" if worst_key is None else " at %s" % (worst_key,)))
    for key, gap, want, z in bad:
        print("  MISMATCH %s: here %+.4f, solver %+.4f (%.1f standard errors)" % (key, gap, want, z))
    return compared > 0 and not bad


def read_library(n):
    path = os.path.join(ROOT, "library", "bj_ev_%dp.tsv" % n)
    rows = {}
    with open(path) as f:
        header = f.readline().rstrip("\n").split("\t")
        for line in f:
            r = dict(zip(header, line.rstrip("\n").split("\t")))
            rows[(int(r["seat"]) - 1, int(r["pat"]), int(r["one"]), r["soft"] == "1", int(r["total"]))] = r
    return rows


def check_showdown(chart, dealt, deals, seed, min_count, solved=False, after_hit=False):
    """The showdown hit/stand table for `dealt`-handed pots against this implementation.

    With `solved` it is the table measured with every player on the charts re-solved for those
    showdowns (bj-showdown-solved-Np): the chart is then read from the entry's policy file, one
    chart for pots nobody bet into and one for pots with a bet.  With `after_hit` as well it is the
    companion table for hands that have already taken a card (bj-showdown-solved-hit-Np).

    The solver plays its stored betting strategies and writes out the showdowns it reaches (who is
    still in, their four cards, the board, the cards hits come from).  Everything after that is
    done again here: the hit/stand order (button first, then the others in betting order), the
    card split, the play on the chart and the payouts.
    """
    import json
    manifest = json.load(open(os.path.join(ROOT, "library", "manifest.json")))
    entry_id = ("bj-showdown-solved-hit-%dp" if after_hit else "bj-showdown-solved-%dp" if solved else "bj-showdown-%dp") % dealt
    entry = next((e for e in manifest["entries"] if e["id"] == entry_id), None)
    if entry is None:
        print("%d dealt in: no %s in the library" % (dealt, entry_id))
        return False
    line_charts = read_line_policy(os.path.join(ROOT, entry["params"]["policy"])) if solved else None
    rows = {}
    with open(os.path.join(ROOT, "library", entry["file"])) as f:
        header = f.readline().rstrip("\n").split("\t")
        for line in f:
            r = dict(zip(header, line.rstrip("\n").split("\t")))
            key = (r["line"], int(r["players"]), int(r["seat"]) - 1, int(r["pat"]), int(r["one"]))
            rows[key + ((int(r["drawn"]),) if after_hit else ()) + (r["soft"] == "1", int(r["total"]))] = r
    cmd = entry["generated_by"].split()
    solves = cmd[cmd.index("--solve") + 1]
    rng = random.Random(seed)
    cells = {}
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "showdowns.txt")
        out = subprocess.run([os.path.join(ROOT, "sgs"), "bj-ev", "--solve", solves, "--iters", str(deals), "--seed", str(seed),
                              "--dump-showdowns", path], cwd=ROOT, capture_output=True, text=True)
        if out.returncode != 0:
            print(out.stdout + out.stderr)
            return False
        count = 0
        for text in open(path):
            parts = text.split()
            which, board, seats, stub = parts[0], parse_hand(parts[1]), parts[2:2 + dealt], parse_hand(parts[2 + dealt])
            if line_charts:
                chart = line_charts[which]
            live = [p for p in range(dealt) if seats[p] != "-"]
            order = ([dealt - 1] if dealt - 1 in live else []) + [p for p in live if p != dealt - 1]  # the button first
            n = len(order)
            triples = [tuple(t) for t in combinations(board, 3)]
            starts = [split(parse_hand(seats[p]), triples)[1] for p in order]
            count += 1

            def finish(hero, finals, cursor, pat, one):
                finals = list(finals)
                for s in range(hero + 1, n):
                    f, cursor, pat, one = play_seat(chart, rng, n, s, starts[s], 0, stub, cursor, pat, one)
                    finals.append(f)
                return share(finals, hero)

            cursor = pat = one = 0
            finals = []
            for hero in range(n if after_hit else 0):
                # The hero follows the chart one decision at a time; each decision made with a card
                # already taken is played both ways (as in measure_after_hit).
                cards, hits = list(starts[hero]), 0
                while True:
                    total, soft = bj_total(cards)
                    if total >= 21 or hits >= MAX_HITS or cursor >= len(stub):
                        break
                    if hits >= 1:
                        v_stand = finish(hero, finals + [total], cursor, pat, one + (hits == 1))
                        f, c2, p2, o2 = play_seat(chart, rng, n, hero, tuple(cards) + (stub[cursor],), hits + 1, stub, cursor + 1, pat, one)
                        v_hit = finish(hero, finals + [f], c2, p2, o2)
                        cell = cells.setdefault((which, n, hero, pat, one, min(hits, 3), soft, total), [0, 0.0, 0.0, 0.0])
                        cell[0] += 1
                        cell[1] += v_stand
                        cell[2] += v_hit
                        cell[3] += (v_hit - v_stand) ** 2
                    if rng.random() >= chart.p_hit(n, hero, pat, one, hits, soft, total):
                        break
                    cards.append(stub[cursor])
                    cursor += 1
                    hits += 1
                total, _ = bj_total(cards)
                finals.append(-1 if total > 21 else total)
                pat += hits == 0
                one += hits == 1
            for hero in range(0 if after_hit else n):
                total, soft = bj_total(starts[hero])
                if total < 21:
                    v_stand = finish(hero, finals + [total], cursor, pat + 1, one)
                    f, c2, p2, o2 = play_seat(chart, rng, n, hero, starts[hero] + (stub[cursor],), 1, stub, cursor + 1, pat, one)
                    v_hit = finish(hero, finals + [f], c2, p2, o2)
                    cell = cells.setdefault((which, n, hero, pat, one, soft, total), [0, 0.0, 0.0, 0.0])
                    cell[0] += 1
                    cell[1] += v_stand
                    cell[2] += v_hit
                    cell[3] += (v_hit - v_stand) ** 2
                f, cursor, pat, one = play_seat(chart, rng, n, hero, starts[hero], 0, stub, cursor, pat, one)
                finals.append(f)
    return compare(cells, rows, min_count, "%s: %d dealt in, %d showdowns replayed here (keys: line, players left, seat-1, pat, one, %ssoft, total)"
                   % (entry_id, dealt, count, "drawn, " if after_hit else ""))


CARD_SPOTS = [  # players, seat (1 = first to act), pat, hand, board, cards already taken
    (3, 1, 0, "AsKd7s5d", "Th9h2h5c3d", ""),  # hard 17, small cards gone
    (3, 1, 0, "2s3d7s9d", "2h3h4h5c3c", ""),  # hard 16, table says hit, cards say stand
    (4, 3, 1, "KsKd7s9d", "ThJhQh5cTd", ""),  # hard 17, third to act, one of two before stood pat
    (6, 2, 1, "Ah6c9d9s", "9h4c4dKsQd", ""),  # soft 17 six-handed behind a pat button
    (2, 2, 0, "Td8cJsJh", "Jd7c2s2h5d", ""),  # heads up behind a player who drew
    (3, 1, 0, "Ts9s5c3d", "TdTc9h2s2h", "4h4d"),  # 5-3, took two fours: hard 16 after two cards
    (4, 2, 0, "Ac2c8d8h", "8s8cKdQd3h", "3s"),    # A-2 behind a player who drew, took a three: soft 16 after one card
]


def measure_cards(chart, n, seat, pat, hand, board, took, deals, rng):
    """[matched, sum stand, sum hit, sum diff^2, dealt] for one player's exact cards.

    The others are dealt from the 43 cards the player cannot see; a deal counts when exactly `pat`
    of the players before took no card.  Seat is 0-based here.
    """
    triples = [tuple(t) for t in combinations(board, 3)]
    mine = split(hand, triples)[1] + tuple(took)  # cards already taken are known and gone from the deck
    total, _ = bj_total(mine)
    deck = [c for c in range(52) if c not in hand and c not in board and c not in took]
    out = [0, 0.0, 0.0, 0.0, 0]
    while out[0] < deals and out[4] < 40 * deals:
        out[4] += 1
        rng.shuffle(deck)
        starts, k = [], 0
        for p in range(n):
            if p == seat:
                starts.append(mine)
            else:
                starts.append(split(deck[4 * k:4 * k + 4], triples)[1])
                k += 1
        stub = deck[4 * (n - 1):]
        cursor = seen_pat = one = 0
        finals = []
        for s in range(seat):
            f, cursor, seen_pat, one = play_seat(chart, rng, n, s, starts[s], 0, stub, cursor, seen_pat, one)
            finals.append(f)
        if seen_pat != pat:
            continue

        def finish(mine_final, cursor, p, o):
            fin = finals + [mine_final]
            for s in range(seat + 1, n):
                f, cursor, p, o = play_seat(chart, rng, n, s, starts[s], 0, stub, cursor, p, o)
                fin.append(f)
            return share(fin, seat)

        v_stand = finish(total, cursor, seen_pat + (len(took) == 0), one + (len(took) == 1))
        f, c2, p2, o2 = play_seat(chart, rng, n, seat, mine + (stub[cursor],), len(took) + 1, stub, cursor + 1, seen_pat, one)
        v_hit = finish(f, c2, p2, o2)
        out[0] += 1
        out[1] += v_stand
        out[2] += v_hit
        out[3] += (v_hit - v_stand) ** 2
    return out


def check_cards(chart, deals, seed):
    """`sgs advise --bj --hand ... --board ...` (values for the exact cards) against the same question answered here."""
    ok, worst = True, 0.0
    for i, (n, seat, pat, hand, board, took) in enumerate(CARD_SPOTS):
        out = subprocess.run([os.path.join(ROOT, "sgs"), "advise", "--bj", "--players", str(n), "--seat", str(seat), "--pat", str(pat),
                              "--hand", hand, "--board", board, "--raw", "--cards-deals", "400000", "--seed", "1"] + (["--took", took] if took else []),
                             cwd=ROOT, capture_output=True, text=True).stdout
        m = re.search(r"raw: stand ([\d.]+) hit ([\d.]+) gap ([-\d.]+) se ([\d.]+) matched (\d+) tried (\d+)", out)
        if not m:
            print("  exact cards %s on %s: no answer from sgs advise:\n%s" % (hand, board, out[-600:]))
            ok = False
            continue
        c_stand, c_hit, c_gap, c_se = (float(m.group(j)) for j in range(1, 5))
        cnt, s_stand, s_hit, s_d2, dealt = measure_cards(chart, n, seat - 1, pat, parse_hand(hand), parse_hand(board), parse_hand(took), deals,
                                                         random.Random(seed + i))
        gap = (s_hit - s_stand) / cnt
        se = math.sqrt(max(s_d2 / cnt - gap * gap, 0.0) / cnt)
        z = abs(gap - c_gap) / math.sqrt(se * se + c_se * c_se + 1e-12)
        # The match rate is a measurement too: how often the players before do what was seen.
        rate, c_rate = cnt / dealt, int(m.group(5)) / int(m.group(6))
        z_rate = abs(rate - c_rate) / math.sqrt(rate * (1 - rate) / dealt + c_rate * (1 - c_rate) / int(m.group(6)) + 1e-12)
        worst = max(worst, z, z_rate)
        print("  exact cards, %d players, seat %d, %d pat, %s on %s%s: hitting %+.4f here (stand %.4f), %+.4f in sgs (stand %.4f): %.2f standard errors;"
              " deals matching %.3f here, %.3f in sgs" % (n, seat, pat, hand, board, " after taking " + took if took else "", gap, s_stand / cnt, c_gap, c_stand, z, rate, c_rate))
        if z > 4.5 or z_rate > 4.5:
            print("  MISMATCH")
            ok = False
    print("exact-card answers: %d spots, %d deals each here, largest difference %.2f standard errors" % (len(CARD_SPOTS), deals, worst))
    return ok


def parse_hand(text):
    return tuple("23456789TJQKA".index(text[i]) * 4 + "cdhs".index(text[i + 1]) for i in range(0, len(text), 2))


def hand_equity(chart, game, players, hand, deals, rng):
    """(mean, standard error) of the hand's share of the pot against random hands, sampled here.

    Seat 0 holds the hand.  In the split game the button (last seat) hits or stands first, then
    seats in order, which is how the solver's equity calculator seats a known hand.
    """
    rest = [c for c in range(52) if c not in hand]
    total = total2 = 0.0
    for _ in range(deals):
        rng.shuffle(rest)
        hands = [hand] + [tuple(rest[4 * p:4 * p + 4]) for p in range(players - 1)]
        at = 4 * (players - 1)
        triples = [tuple(t) for t in combinations(rest[at:at + 5], 3)]
        stub = rest[at + 5:]
        splits = [split(h, triples) for h in hands]
        best = max(s[0] for s in splits)
        x = (1.0 / sum(1 for s in splits if s[0] == best)) if splits[0][0] == best else 0.0
        if game == "plojack":
            order = [players - 1] + list(range(players - 1))
            cursor = pat = one = 0
            finals = []
            for i, seat in enumerate(order):
                f, cursor, pat, one = play_seat(chart, rng, players, i, splits[seat][1], 0, stub, cursor, pat, one)
                finals.append(f)
            x = 0.5 * x + 0.5 * share(finals, order.index(0))
        total += x
        total2 += x * x
    mean = total / deals
    return mean, math.sqrt(max(total2 / deals - mean * mean, 0.0) / deals)


def check_ranks(chart, game, players, deals, seed):
    """Re-samples a spread of hands from a starting-hand ranking table.  Returns True if all agree."""
    path = os.path.join(ROOT, "library", "rank_%s_%dp.tsv" % (game, players))
    if not os.path.exists(path):
        print("%s %d players: no ranking table in the library, skipped" % (game, players))
        return True
    with open(path) as f:
        header = f.readline().rstrip("\n").split("\t")
        rows = [dict(zip(header, line.rstrip("\n").split("\t"))) for line in f]
    rng = random.Random(seed)
    picks = sorted({0, len(rows) // 4, len(rows) // 2, 3 * len(rows) // 4, len(rows) - 1, rng.randrange(len(rows))})
    ok, worst = True, 0.0
    for i in picks:
        row = rows[i]
        mean, se = hand_equity(chart, game, players, parse_hand(row["hand"]), deals, rng)
        z = abs(mean - float(row["equity"])) / math.sqrt(se * se + float(row["se"]) ** 2 + 1e-12)
        worst = max(worst, z)
        flag = "" if z <= 4.5 else "   MISMATCH"
        ok = ok and z <= 4.5
        print("  rank %5d  %s  library %.4f  here %.4f +/- %.4f  (%.2f standard errors)%s"
              % (i + 1, row["hand"], float(row["equity"]), mean, se, z, flag))
    print("%s %d players: %d hands re-sampled with %d deals each, largest difference %.2f standard errors"
          % (game, players, len(picks), deals, worst))
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--players", default="2,3", help="comma-separated table sizes to check (2 to 6; '' for none)")
    ap.add_argument("--deals", type=int, default=250000, help="Python deals per table size")
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--min-count", type=int, default=3000, help="compare situations seen at least this often here")
    ap.add_argument("--ranks", default="plojack:3,plo4:3", help="starting-hand tables to spot-check, game:players,... ('' for none)")
    ap.add_argument("--after-hit-deals", type=int, default=8000000,
                    help="solver deals for the after-a-card comparison when the library has no table (0 to skip the comparison)")
    ap.add_argument("--rank-deals", type=int, default=20000, help="Python deals per re-sampled starting hand")
    ap.add_argument("--showdown", default="3,6", help="showdown hit/stand tables to check, by players dealt in ('' for none)")
    ap.add_argument("--showdown-solved", default="3,6", help="the same for the tables measured on the re-solved showdown charts")
    ap.add_argument("--showdown-solved-hit", default="3", help="the same for their after-a-card companions")
    ap.add_argument("--showdown-deals", type=int, default=60000, help="deals the solver plays per stored solve to collect showdowns")
    ap.add_argument("--cards-deals", type=int, default=60000, help="Python deals per exact-cards spot (0 to skip)")
    ap.add_argument("--only-cards", action="store_true", help="run only the exact-cards comparison")
    args = ap.parse_args()
    chart = Chart(os.path.join(ROOT, "data", "bj_policy.bin"))
    failed = False
    if args.cards_deals > 0 and not check_cards(chart, args.cards_deals, args.seed + 900):
        failed = True
    if args.only_cards:
        print("FAILED" if failed else "exact-card answers agree with the independent implementation")
        sys.exit(1 if failed else 0)
    for n in [int(x) for x in args.players.split(",") if x]:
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
    if args.after_hit_deals > 0:
        # Decisions after the first card: the library table when present, else a fresh solver run.
        for n in [int(x) for x in args.players.split(",") if x]:
            cells = measure_after_hit(chart, n, args.deals, args.seed + 100 + n)
            rows = read_after_hit(n, args.after_hit_deals)
            if not compare(cells, rows, args.min_count, "%d players, after taking a card (keys: seat-1, pat, one, drawn, soft, total)" % n):
                failed = True
    for item in [x for x in args.ranks.split(",") if x]:
        game, n = item.split(":")
        if not check_ranks(chart, game, int(n), args.rank_deals, args.seed):
            failed = True
    for dealt in [int(x) for x in args.showdown.split(",") if x]:
        if not check_showdown(chart, dealt, args.showdown_deals, args.seed + 500 + dealt, args.min_count):
            failed = True
    for dealt in [int(x) for x in args.showdown_solved.split(",") if x]:
        if not check_showdown(chart, dealt, args.showdown_deals, args.seed + 700 + dealt, args.min_count, solved=True):
            failed = True
    for dealt in [int(x) for x in args.showdown_solved_hit.split(",") if x]:
        if not check_showdown(chart, dealt, args.showdown_deals, args.seed + 900 + dealt, args.min_count, solved=True, after_hit=True):
            failed = True
    print("FAILED" if failed else "library tables agree with the independent implementation")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
