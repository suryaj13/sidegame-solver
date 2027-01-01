#!/usr/bin/env python3
"""Turns solver output into the data files the web viewer reads.

    python3 tools/build_web.py

Reads   out/bj_charts.json, out/bj_check.log, out/<solve>.json, out/<solve>.check.log, library/manifest.json
Writes  web/data/*.json  (one JSON array per file, one record per line)

The hit/stand charts re-solved for real showdowns (library entries bj-showdown-policy-Np) are read
through `./sgs bj-chart --showdown-policy ... --json`, so that part needs the binary; without it
the viewer keeps only the random-hands charts.

    python3 tools/build_web.py --library     # only web/data/library.json, after the library changed
    python3 tools/build_web.py --findings    # that and web/data/findings.json, after a sweep
"""
import json, os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "out")
DATA = os.path.join(ROOT, "web", "data")

SOLVES = [
    ("plo4-3way", "PLO4, 3 players", "plo4_3way"),
    ("plo4-4way", "PLO4, 4 players", "plo4_4way"),
    ("plojack-3way", "PLO + blackjack, 3 players", "plojack_3way"),
    ("pineapple-3way", "Pineapple, 3 players", "pineapple_3way"),
    ("dramaha-3way", "Dramaha, 3 players", "dramaha_3way"),
    ("plo4-3way-nit3", "PLO4 + nit game, 3 players", "plo4_3way_nit3"),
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


def accuracy_line(e):
    """One sentence on how good a library entry is, from the accuracy figures in its manifest record."""
    a, kind = e.get("accuracy") or {}, e["kind"]
    try:
        if kind == "solve":
            return "The most a seat gains by deviating is %.3f antes per hand (%s%% of the starting pot)." % (
                a["max_gain_antes"], a["max_gain_pct_of_starting_pot"])
        if kind in ("bj-ev", "bj-ev-hit"):
            return "The chart plays the better action in %d of %d decided situations; %d more are too close to call." % (
                a["chart_agrees"], a["situations_decided_at_3se"], a["too_close_to_call"])
        if kind == "bj-ev-showdown":
            return "The chart plays the worse action in %d of %d decided situations." % (
                a["chart_plays_the_worse_action_in"], a["situations_decided_at_4se_with_400_showdowns"])
        if kind == "bj-ev-showdown-solved":
            return "With every player on the re-solved charts, they play the worse action in %d of %d decided situations." % (
                a["chart_plays_the_worse_action_in"], a["situations_decided_at_4se_with_400_showdowns"])
        if kind == "bj-ev-showdown-solved-hit":
            return "After a card, the re-solved charts play the worse action in %d of %d decided situations; the stored values answer, not the chart." % (
                a["chart_plays_the_worse_action_in"], a["situations_decided_at_4se_with_200_showdowns"])
        if kind == "bj-showdown-policy":
            return ("A player re-trained against the re-solved charts gained %.4f%% of the blackjack half per showdown on average "
                    "(against the random-hands chart on the same showdowns: %.4f%%), and at most %.3f%% in one position (+/- %.3f; %s)." % (
                        a["average_gain_pct_of_half"], a["random_hands_chart_on_the_same_showdowns"]["average_gain_pct_of_half"],
                        a["largest_gain_pct_of_half"], a["its_two_sigma_noise_pct_of_half"], a["largest_gain_where"]))
        if kind == "bj-check":
            return "A seat re-trained against the chart gained no more than %.3f%% of the blackjack half (the check's noise is about %.3f%%)." % (
                a["largest_gain_pct_of_half"], a["noise_pct_of_half"])
        if kind == "hand-rank":
            return "%d distinct hands, each within %.1f%% of the pot (one standard error)." % (a["hands"], 100 * a["largest_se"])
    except (KeyError, TypeError):
        pass
    return "No accuracy figures recorded."


def library_records(manifest):
    """The viewer's records for a parsed library manifest: a summary first, then one per entry."""
    group = {"solve": "solves", "hand-rank": "hands", "bj-ev": "bj", "bj-ev-hit": "bj", "bj-ev-showdown": "bj", "bj-check": "bj",
             "bj-showdown-policy": "bj", "bj-ev-showdown-solved": "bj", "bj-ev-showdown-solved-hit": "bj"}
    recs = []
    for e in manifest["entries"]:
        p = e.get("params") or {}
        recs.append({"id": e["id"], "group": group.get(e["kind"], "other"), "what": e["what"], "game": p.get("game", ""),
                     "flop": p.get("flop", "") if e["kind"] == "solve" else "", "players": p.get("players", 0),
                     "deals": p.get("deals") or p.get("deals_per_solve") or 0, "bytes": e["bytes"], "date": e["date"],
                     "commit": e["code_commit"], "accuracy": accuracy_line(e)})
    head = {"meta": 1, "entries": len(recs), "bytes": sum(r["bytes"] for r in recs), "rules": manifest["rules_version"],
            "newest": max([r["date"] for r in recs] or [""])}
    return [head] + recs


def write_library():
    path = os.path.join(ROOT, "library", "manifest.json")
    if not os.path.exists(path):
        print("skipping the library page (no library/manifest.json)")
        return
    write_array(os.path.join(DATA, "library.json"), library_records(json.load(open(path))))


# A cell of a re-solved showdown chart is shown only if training visited it at least this often;
# rarer ones (six players left after a bet, say) are noise and are drawn as "almost never comes up".
MIN_CHART_VISITS = 2000


def showdown_charts():
    """Records and notes for the re-solved showdown charts in the library.

    Returns (records, notes): records are chart rows like the random-hands ones with two more
    fields, `table` (players dealt in) and `line` ("checked" or "bet"); notes maps the table size
    to what the manifest says about those charts.
    """
    path = os.path.join(ROOT, "library", "manifest.json")
    sgs = os.path.join(ROOT, "sgs")
    if not os.path.exists(path):
        return [], {}
    entries = [e for e in json.load(open(path))["entries"] if e["kind"] == "bj-showdown-policy"]
    if entries and not os.path.exists(sgs):
        print("skipping the re-solved showdown charts (build ./sgs first)")
        return [], {}
    records, notes = [], {}
    with tempfile.TemporaryDirectory() as tmp:
        for e in entries:
            table = e["params"]["players"]
            for line in ("checked", "bet"):
                out = os.path.join(tmp, "chart.json")
                p = subprocess.run([sgs, "bj-chart", "--showdown-policy", os.path.join("library", e["file"]), "--line", line, "--json", out,
                                    "--min-weight", str(MIN_CHART_VISITS)],
                                   cwd=ROOT, capture_output=True, text=True)
                if p.returncode != 0:
                    sys.exit("could not read %s:\n%s%s" % (e["file"], p.stdout, p.stderr))
                for n, seats in json.load(open(out))["tables"].items():
                    if int(n) > table or (line == "checked" and int(n) != table):
                        continue  # nobody folds in a pot nobody bet into
                    for seat in seats:
                        for row in seat["rows"]:
                            records.append({"table": table, "line": line, "n": int(n), "seat": seat["seat"], "hits": row["hits"],
                                            "soft": 1 if row["soft"] else 0, "total": row["total"], "hit": row["hit"]})
            a = e["accuracy"]
            notes[str(table)] = {"solves": e["params"]["solves"], "deals": e["params"]["deals_per_solve"], "date": e["date"],
                                 "gain": a["average_gain_pct_of_half"], "worst": a["largest_gain_pct_of_half"], "noise": a["its_two_sigma_noise_pct_of_half"],
                                 "where": a["largest_gain_where"],
                                 "randomGain": a["random_hands_chart_on_the_same_showdowns"]["average_gain_pct_of_half"]}
    return records, notes


def write_findings():
    """web/data/findings.json: the headline numbers on the Side games tab, straight from the sweep CSVs in
    results/.  Only averages of CSV columns; a note is left out when its rows are missing."""
    import csv
    res = os.path.join(ROOT, "results")

    def load(name):
        p = os.path.join(res, name)
        return list(csv.DictReader(open(p))) if os.path.exists(p) else []

    def mean(xs):
        xs = list(xs)
        return sum(xs) / len(xs) if xs else None

    def pc(x):
        return "%.0f%%" % (100 * x)

    notes = []
    pre, flops, bombs = load("nit_preflop.csv"), load("nit_flops.csv"), load("side_bombpots.csv")

    def vpip(tag):
        return mean(float(r["vpip"]) for r in pre if r["tag"] == tag)

    v0, v3, v10 = vpip("fresh-6p-nit0"), vpip("fresh-6p-nit3"), vpip("fresh-6p-nit10")
    if None not in (v0, v3, v10):
        notes.append(["%s \u2192 %s \u2192 %s" % (pc(v0), pc(v3), pc(v10)),
                      "Hands played before the flop, six-handed hold'em, as the nit payout goes 0, 3, 10 big blinds. "
                      "Everyone loosens up, because a pot now carries the payout with it."])
    e = {t: mean(float(r["ends_preflop"]) for r in pre if r["tag"] == t) for t in ("fresh-6p-nit0", "fresh-6p-nit10")}
    if None not in e.values():
        notes.append(["%s \u2192 %s" % (pc(e["fresh-6p-nit0"]), pc(e["fresh-6p-nit10"])),
                      "Hands that end before the flop, payout 0 against 10. Stealing the blinds stops working: "
                      "a fold gives the raiser a free scoop, so somebody calls."])

    def bomb(side, pay, col="vs_pot_bet_fold", game=None):
        return mean(float(r[col]) for r in bombs if r["tag"].endswith("-fresh") and r["side"] == side and float(r["payout"]) == pay
                    and (game is None or r["tag"].startswith(game + "-")))

    f0, f3, f10 = bomb("none", 0), bomb("nit", 3), bomb("nit", 10)
    if None not in (f0, f3, f10):
        notes.append(["%s \u2192 %s \u2192 %s" % (pc(f0), pc(f3), pc(f10)),
                      "How often the next player folds to a pot-sized bet on the flop of a three-handed bomb pot, nit payout 0, 3, 10 antes, "
                      "averaged over PLO, PLO with blackjack, pineapple and dramaha on five flops. Folding hands the bettor the whole round."])
    s3, r3 = bomb("squid", 3), bomb("squid-rising", 3)
    if None not in (f0, s3, r3):
        notes.append(["%s \u2192 %s \u2192 %s" % (pc(f0), pc(s3), pc(r3)),
                      "The same fold, with no side game, a squid game at 3 antes, and a progressive squid game at 3 antes. "
                      "Making each squid worth more than the last raises the price of giving a pot away."])

    def flop_last(pay):
        return mean(1 - float(r["last_check"]) for r in flops if r["tag"].endswith("-nit%g-fresh" % pay))

    b0, b3, b10 = flop_last(0), flop_last(3), flop_last(10)
    if None not in (b0, b3, b10):
        notes.append(["%s \u2192 %s \u2192 %s" % (pc(b0), pc(b3), pc(b10)),
                      "How often the preflop raiser bets a hold'em flop when checked to, nit payout 0, 3, 10 big blinds, over eight flops. "
                      "The bets also get bigger: the pot-sized bet takes over from the small one."])

    def button(game, side, pay):
        return mean(float(r["result_by_seat"].split()[-1]) for r in bombs if r["tag"].endswith("-fresh") and r["tag"].startswith(game + "-")
                    and r["side"] == side and float(r["payout"]) == pay)

    p0, p10, j0, j10 = button("plo4", "none", 0), button("plo4", "nit", 10), button("plojack", "none", 0), button("plojack", "nit", 10)
    if None not in (p0, p10, j0, j10):
        notes.append(["%+.2f \u2192 %+.2f" % (p0, p10),
                      "What the button wins per hand in a PLO bomb pot (antes), nit payout 0 against 10: position is worth three times as much. "
                      "With a blackjack half it goes %+.2f to %+.2f: a scoop needs both halves there, so acting last on the betting buys much less." % (j0, j10)])
    rule = []
    for name in sorted(os.listdir(os.path.join(res, "rules"))) if os.path.isdir(os.path.join(res, "rules")) else []:
        if name.startswith("discard_flop_"):
            rows = list(csv.DictReader(open(os.path.join(res, "rules", name))))
            rule.append((mean(float(r["pot_given_up"]) for r in rows), mean(1.0 if r["best_dealt_out"] == "-" else 0.0 for r in rows)))
    if rule:
        notes.append(["%.2f%% of the pot" % (100 * mean(x for x, _ in rule)),
                      "What the pineapple discard rule gives up on average against the best discard, measured by dealing out %d random hands "
                      "on each of %d flops. It picks the best discard %s of the time." % (1500, len(rule), pc(mean(y for _, y in rule)))])
    n_solves = len({r["tag"] for r in pre}) + len(flops) + len(bombs)
    out = {"notes": notes, "source": "From %d solves in the results folder of the repository. Equilibria of simplified games, checked by a best responder; "
                                     "compare the numbers with each other rather than reading them as exact frequencies." % n_solves}
    with open(os.path.join(DATA, "findings.json"), "w") as f:
        json.dump(out, f, indent=1, ensure_ascii=False)
        f.write("\n")
    print("findings.json: %d notes from %d solves" % (len(notes), n_solves))


def main():
    os.makedirs(DATA, exist_ok=True)
    write_library()
    if "--library" in sys.argv[1:]:
        return
    write_findings()
    if "--findings" in sys.argv[1:]:
        return
    charts = json.load(open(os.path.join(OUT, "bj_charts.json")))
    shares, gains = parse_bj_check(os.path.join(OUT, "bj_check.log"))
    showdown_records, showdown_notes = showdown_charts()
    records = [{"meta": 1, "shares": shares, "gains": gains, "showdown": showdown_notes}]
    for n, seats in charts["tables"].items():
        for seat in seats:
            for row in seat["rows"]:
                records.append({"n": int(n), "seat": seat["seat"], "hits": row["hits"], "soft": 1 if row["soft"] else 0,
                                "total": row["total"], "hit": row["hit"]})
    write_array(os.path.join(DATA, "bj.json"), records + showdown_records)

    index = []
    for sid, label, stem in SOLVES:
        src = os.path.join(OUT, stem + ".json")
        if not os.path.exists(src):
            print("skipping %s (no %s)" % (sid, os.path.relpath(src, ROOT)))
            continue
        d = json.load(open(src))
        meta = {"meta": 1, "id": sid, "label": label, "game": d["game"], "flop": d["flop"], "players": d["players"],
                "stack": d["stack"], "iterations": d["iterations"], "buckets": d["buckets"], "side": d.get("side", ""),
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
