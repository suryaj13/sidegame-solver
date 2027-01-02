#!/usr/bin/env python3
"""Turns results/nit_preflop.csv and results/nit_flops.csv into results/RESULTS.md.

    python3 tools/summarize.py

Only arithmetic on the CSV columns: averages over seats or flops, nothing estimated.
"""
import csv, os, collections

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(ROOT, "results")
SEATS6 = ["UTG", "HJ", "CO", "BTN", "SB", "BB"]


def pct(x):
    return "%.0f%%" % (100 * float(x))


def load(name):
    p = os.path.join(RES, name)
    return list(csv.DictReader(open(p))) if os.path.exists(p) else []


def table(head, rows):
    out = ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)]
    out += ["| " + " | ".join(str(c) for c in r) + " |" for r in rows]
    return "\n".join(out) + "\n"


def preflop(rows, o):
    runs = collections.OrderedDict()
    for r in rows:
        runs.setdefault(r["tag"], []).append(r)
    if not runs:
        return
    gains = [float(v[0]["largest_gain_bb"]) for v in runs.values()]
    o.append("## No-limit hold'em before the flop\n")
    o.append("%d solves. 100 big blinds each, open to 2.5, limping allowed, payouts in big blinds. **Hands that see a flop are dealt "
             "to showdown with no more betting**, so these are a model's frequencies: compare rows, do not use them as charts. "
             "\"Plays\" is the share of hands a seat puts chips in with by choice. In the check that follows every solve, the most any "
             "seat gained by re-learning its play was %.3f big blinds per hand (median over solves %.3f).\n" % (len(runs), max(gains), sorted(gains)[len(gains) // 2]))

    def fresh(n, side="nit"):
        res = []
        for tag, v in runs.items():
            if tag.startswith("fresh-%dp-" % n) and (v[0]["side"] in (side, "none")) and ("squid" in tag) == (side == "squid"):
                res.append((float(v[0]["payout_bb"]), v))
        return sorted(res, key=lambda x: x[0])

    six = fresh(6)
    if six:
        o.append("### Six-handed, fresh round: hands played by seat as the nit payout grows\n")
        o.append(table(["Nit payout"] + ["%s plays" % s for s in SEATS6] + ["Table average", "Hands ending before the flop", "Average pot"],
                       [["%g" % pay] + [pct(r["vpip"]) for r in v] + [pct(sum(float(r["vpip"]) for r in v) / len(v)), pct(v[0]["ends_preflop"]),
                                                                    "%.1f" % float(v[0]["avg_pot_bb"])] for pay, v in six]))
        o.append("### Six-handed, fresh round: first in (everyone before folded), limp and raise\n")
        o.append(table(["Nit payout"] + ["%s limp / raise" % s for s in SEATS6[:5]],
                       [["%g" % pay] + ["%s / %s" % (pct(r["first_in_limp"]), pct(r["first_in_raise"])) for r in v[:5]] for pay, v in six]))
    o.append("### Every table size, fresh round: average share of hands played\n")
    pays = sorted({float(v[0]["payout_bb"]) for t, v in runs.items() if t.startswith("fresh-") and "squid" not in t})
    body = []
    for n in (2, 3, 4, 5, 6):
        f = dict(fresh(n))
        if f:
            body.append(["%d players" % n] + [pct(sum(float(r["vpip"]) for r in f[p]) / len(f[p])) if p in f else "" for p in pays])
    o.append(table(["Table"] + ["payout %g" % p for p in pays], body))
    states = [(t, v) for t, v in runs.items() if t.startswith("state-6p-")]
    if states:
        o.append("### Six-handed, by who still holds a chip\n")
        o.append("Seats marked * have already cleared their chip. Cells are the share of hands played.\n")
        body = []
        for tag, v in states:
            body.append([tag.split("-", 3)[3].replace("-", " "), v[0]["payout_bb"]] + [pct(r["vpip"]) + ("*" if r["seat_won"] != "0" else "") for r in v] +
                        [pct(sum(float(r["vpip"]) for r in v if r["seat_won"] == "0") / max(1, sum(r["seat_won"] == "0" for r in v))),
                         pct(sum(float(r["vpip"]) for r in v if r["seat_won"] != "0") / max(1, sum(r["seat_won"] != "0" for r in v)))])
        o.append(table(["State", "Payout"] + SEATS6 + ["Chip-holders, average", "Safe seats, average"], body))
    sq = [(t, v) for t, v in runs.items() if "squid" in t]
    if sq:
        o.append("### Six-handed squid game, fresh round\n")
        o.append(table(["Payout per squid"] + ["%s plays" % s for s in SEATS6], [[v[0]["payout_bb"]] + [pct(r["vpip"]) for r in v] for t, v in sq]))


def flops(rows, o):
    if not rows:
        return
    gains = [float(r["largest_gain"]) for r in rows if float(r["largest_gain"]) >= 0]
    o.append("## Heads-up hold'em pots from the flop\n")
    o.append("%d solves. A 2.5 open called by the big blind at a six-handed table: 5.5 big blinds in the pot, 97.5 behind, bets of half pot "
             "or pot and one pot-sized raise per street. The big blind acts first with the top 55%% of hands, the opener has the top 40%%; "
             "**the ranges are the same in every row**, so only the side game changes. In the quick check after each solve the most a "
             "seat gained by deviating was %.3f big blinds (median %.3f); those checks are short (1.5M deals a seat).\n" % (len(rows), max(gains), sorted(gains)[len(gains) // 2]))
    fresh = [r for r in rows if r["tag"].endswith("-fresh")]
    by = collections.OrderedDict()
    for r in fresh:
        by.setdefault(r["flop"], {})[float(r["payout"])] = r
    pays = sorted({float(r["payout"]) for r in fresh})

    def grid(title, fn):
        o.append("### %s\n" % title)
        body = [[f] + [fn(by[f][p]) if p in by[f] else "" for p in pays] for f in by]
        avg = ["average"]
        for p in pays:
            vals = [by[f][p] for f in by if p in by[f]]
            avg.append(fn(None, vals) if vals else "")
        o.append(table(["Flop"] + ["payout %g" % p for p in pays], body + [avg]))

    def mk(cols):
        def fn(r, many=None):
            rs = many if many is not None else [r]
            return pct(sum(sum(float(x[c]) for c in cols) for x in rs) / len(rs))
        return fn

    grid("Fresh round: how often the opener bets when checked to", mk(["last_bet_small", "last_bet_pot"]))
    grid("Fresh round: how often that bet is pot-sized rather than half pot (share of all hands)", mk(["last_bet_pot"]))
    grid("Fresh round: how often the big blind leads into the opener", mk(["first_bet_small", "first_bet_pot"]))
    grid("Fresh round: how often the opener folds to a pot-sized lead", mk(["vs_pot_bet_fold"]))
    st = collections.OrderedDict()
    for r in rows:
        name = r["tag"].split("-", 2)[2]
        st.setdefault((name, float(r["payout"])), []).append(r)
    o.append("### By who still holds a chip (averages over the %d flops)\n" % len(by))
    o.append("\"Only these two hold\": the four players who folded are already safe, so whoever loses this pot pays the table.\n")
    body = []
    for (name, pay), rs in st.items():
        if pay == 0:
            continue
        a = lambda cols: pct(sum(sum(float(x[c]) for c in cols) for x in rs) / len(rs))
        body.append([name.replace("-", " "), "%g" % pay, len(rs), a(["first_bet_small", "first_bet_pot"]), a(["last_bet_small", "last_bet_pot"]), a(["last_bet_pot"]),
                     a(["vs_pot_bet_fold"])])
    o.append(table(["State", "Payout", "Flops", "Big blind leads", "Opener bets when checked to", "of which pot-sized (share of hands)", "Opener folds to a pot lead"], body))


def bombpots(rows, o):
    if not rows:
        return
    names = {"PLO4": "PLO4", "PLO/blackjack split": "PLO + blackjack", "pineapple": "Pineapple", "dramaha": "Dramaha"}
    gains = [float(r["largest_gain"]) for r in rows if float(r["largest_gain"]) >= 0]
    o.append("## Three-handed bomb pots, all four games\n")
    o.append("%d solves, 6M deals each. One ante each, 20 behind, bets of half pot or pot and one pot-sized raise per street; payouts in antes. "
             "In the quick check after each solve the most a seat gained by deviating was %.3f antes (median %.3f).\n" % (len(rows), max(gains), sorted(gains)[len(gains) // 2]))
    fresh = [r for r in rows if r["tag"].endswith("-fresh")]
    games = list(collections.OrderedDict((r["game"], 1) for r in fresh))
    sides = list(collections.OrderedDict(((r["side"], float(r["payout"])), 1) for r in fresh))
    label = lambda s: "no side game" if s[0] == "none" else "%s %g" % s

    def avg(game, side, fn):
        rs = [r for r in fresh if r["game"] == game and (r["side"], float(r["payout"])) == side]
        return sum(fn(r) for r in rs) / len(rs) if rs else None

    def grid(title, fn, fmt=pct):
        o.append("### %s (average over the flops)\n" % title)
        o.append(table(["Game"] + [label(s) for s in sides], [[names.get(g, g)] + ["" if avg(g, s, fn) is None else fmt(avg(g, s, fn)) for s in sides] for g in games]))

    grid("Fresh round: how often first to act bets", lambda r: float(r["first_bet_small"]) + float(r["first_bet_pot"]))
    grid("Fresh round: how often the button bets when checked to", lambda r: float(r["last_bet_small"]) + float(r["last_bet_pot"]))
    grid("Fresh round: the button's pot-sized bets when checked to (share of hands)", lambda r: float(r["last_bet_pot"]))
    grid("Fresh round: how often the next seat folds to a pot-sized bet from first to act", lambda r: float(r["vs_pot_bet_fold"]))
    grid("Fresh round: what the button earns per hand, antes (chips plus side-game prospects)", lambda r: float(r["result_by_seat"].split()[-1]), lambda x: "%+.2f" % x)
    grid("Fresh round: what first to act earns per hand, antes", lambda r: float(r["result_by_seat"].split()[0]), lambda x: "%+.2f" % x)
    st = [r for r in rows if not r["tag"].endswith("-fresh")]
    if st:
        o.append("### Nit game at 3 antes, by who is already safe (average of two flops)\n")
        body = []
        for g in games:
            for name in ("first-safe", "middle-safe", "button-safe"):
                rs = [r for r in st if r["game"] == g and r["tag"].endswith(name)]
                if not rs:
                    continue
                a = lambda fn: sum(fn(r) for r in rs) / len(rs)
                body.append([names.get(g, g), name.replace("-", " "), pct(a(lambda r: float(r["first_bet_small"]) + float(r["first_bet_pot"]))),
                             pct(a(lambda r: float(r["last_bet_small"]) + float(r["last_bet_pot"]))), pct(a(lambda r: float(r["vs_pot_bet_fold"]))),
                             " / ".join("%+.2f" % a(lambda r, i=i: float(r["result_by_seat"].split()[i])) for i in range(3))])
        o.append(table(["Game", "State", "First to act bets", "Button bets when checked to", "Next seat folds to a pot bet", "Result: first / middle / button"], body))
        body = []
        for g in games:
            for name, text in (("squid3-fresh", "nobody has one"), ("squid3-first-has-1", "first to act has 1"), ("squid3-button-has-1", "button has 1"), ("squid3-button-has-3", "button has 3")):
                rs = [r for r in rows if r["game"] == g and r["flop"] == "Th9h2c" and r["tag"].endswith(name)]
                if not rs:
                    continue
                r = rs[0]
                body.append([names.get(g, g), text, pct(float(r["first_bet_small"]) + float(r["first_bet_pot"])), pct(float(r["last_bet_small"]) + float(r["last_bet_pot"])),
                             pct(r["vs_pot_bet_fold"]), " / ".join("%+.2f" % float(x) for x in r["result_by_seat"].split())])
        if body:
            o.append("### Squid game at 3 antes, by who already holds squids (T♥9♥2♣ only)\n")
            o.append(table(["Game", "State", "First to act bets", "Button bets when checked to", "Next seat folds to a pot bet", "Result: first / middle / button"], body))


def main():
    o = ["# Nit game sweeps\n",
         "Made by `python3 tools/summarize.py` from the CSV files in this folder, which `python3 tools/sweep.py all` fills "
         "(2 cores, x86-64). One line per solve in the CSVs, with the setup in the columns. Nit-game values assume every later pot "
         "of the round goes to a random player (README, \"Nit game and squid game, as implemented\").\n"]
    preflop(load("nit_preflop.csv"), o)
    flops(load("nit_flops.csv"), o)
    bombpots(load("side_bombpots.csv"), o)
    open(os.path.join(RES, "RESULTS.md"), "w").write("\n".join(o))
    print("wrote results/RESULTS.md")


if __name__ == "__main__":
    main()
