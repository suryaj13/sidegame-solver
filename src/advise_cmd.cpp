// `sgs advise` (what do I do here?) and `sgs library` (what is precomputed, and is it still valid?).
//
// advise looks the spot up in the reference library first and only computes live when the library
// has nothing usable.  Either way it says where the answer came from and how approximate it is.
#include "args.h"
#include <thread>
#include "library.h"
#include "handrank.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>

namespace sg {

bool solveSpecFromArgs(const Args& a, SolveSpec& spec, std::string* err);  // solve_cmd.cpp

static double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int cmdLibrary(const Args& a) {
    Library lib;
    std::string err;
    if (!lib.open(a.str("library", "library"), &err)) { printf("%s\n", err.c_str()); return 1; }
    printf("reference library in %s/: %zu entries, this build plays rules %s\n\n", lib.dir.c_str(), lib.entries.size(), RULES_VERSION);
    int stale = 0;
    for (const LibEntry& e : lib.entries) {
        std::string why = lib.problem(e);
        if (!why.empty()) stale++;
        printf("%-5s %-28s %-7s %s  %s\n", why.empty() ? "ok" : "STALE", e.id.c_str(), e.kind.c_str(), e.date.c_str(), e.file.c_str());
        if (!why.empty()) printf("      %s\n", why.c_str());
        if (e.kind == "bj-check" && why.empty() && !a.has("verbose"))
            printf("      the hit/stand chart, %s players: a seat re-trained against it gained no more than %s%% of the blackjack half (noise about +/- %s%%)\n",
                   e.params.text("players").c_str(), e.accuracy.text("largest_gain_pct_of_half").c_str(), e.accuracy.text("noise_pct_of_half").c_str());
        if (e.kind == "bj-showdown-policy" && why.empty() && !a.has("verbose")) {
            const JVal* base = e.accuracy.get("random_hands_chart_on_the_same_showdowns");
            printf("      hit/stand re-solved for the showdowns %s-handed solves reach: a player re-trained against it gained %s%% of the blackjack half\n"
                   "      per showdown on average%s%s%s, and at most %s%% in one position (+/- %s; %s)\n", e.params.text("players").c_str(),
                   e.accuracy.text("average_gain_pct_of_half", "?").c_str(), base ? " (against the random-hands chart at the same showdowns: " : "",
                   base ? base->text("average_gain_pct_of_half", "?").c_str() : "", base ? "%)" : "", e.accuracy.text("largest_gain_pct_of_half").c_str(),
                   e.accuracy.text("its_two_sigma_noise_pct_of_half").c_str(), e.accuracy.text("largest_gain_where").c_str());
        }
        if (a.has("verbose")) {
            printf("      built by: %s\n      commit %s, rules %s, algorithm %s\n", e.generatedBy.c_str(), e.commit.c_str(), e.rules.c_str(),
                   e.algo.c_str());
            for (auto& kv : e.accuracy.obj) printf("      accuracy: %s = %s\n", kv.first.c_str(), e.accuracy.text(kv.first).c_str());
        }
    }
    if (stale) printf("\n%d stale: rebuild with `python3 tools/build_library.py`.  Stale entries are never used.\n", stale);
    return stale ? 2 : 0;
}

// ---- hit or stand ----
// The answer for the player's exact cards: the table answers know only the total, this one takes the
// nine cards the player can see out of the deck (see bjValuesForCards).  `tableDecided` and
// `tableHit` are the verdict of the table answer printed just before, for the comparison line.
static BJVerdict adviseBjCards(const Args& a, int n, int seat, int pat, int one, const std::vector<Card>& hand, const std::vector<Card>& board,
                          const std::vector<Card>& took, const std::vector<Card>& shown, bool tableDecided, bool tableHit) {
    const int known = 9 + (int)took.size() + (int)shown.size();
    if (shown.empty()) printf("\nWith the %s cards you can see taken out of the deck:\n", known == 9 ? "nine" : known == 10 ? "ten" : known == 11 ? "eleven" : known == 12 ? "twelve" : "thirteen");
    else printf("\nWith the %d cards you can see taken out of the deck (yours, the board, and the Omaha cards the others turned up: %s):\n", known, cardsStr(shown.data(), (int)shown.size()).c_str());
    BJPolicy pol;
    if (!pol.load(a.str("policy", "data/bj_policy.bin"))) {
        printf("  not measured: cannot load the hit/stand policy (data/bj_policy.bin, or --policy); the answer above stands.\n");
        return BJVerdict();
    }
    const uint64_t wanted = (uint64_t)a.num("cards-deals", 400000);
    if (wanted < 1000) { printf("  not measured: --cards-deals must be at least 1000\n"); return BJVerdict(); }
    BJCardsValues cv;
    const double t0 = nowSec();
    bjValuesForCards(pol, n, seat - 1, pat, one, hand.data(), board.data(), wanted, 10 * wanted, (uint64_t)a.integer("seed", 1), threadArg(a), cv,
                     took.data(), (int)took.size(), shown.empty() ? nullptr : shown.data());
    const BJActionCell& c = cv.cell;
    // What the two blackjack cards alone say about the first hit, for comparison.
    int bustOwn = 0;
    const int own = 2 + (int)took.size();
    const SplitInfo sp = describeSplit(hand.data(), board.data());
    for (int r = 0; r < 13; r++) {
        BJState nx = cv.start;
        nx.add(r * 4);
        int left = 4;
        for (int k = 0; k < 2; k++) left -= rankOf(sp.bjCards[k]) == r;
        for (Card t : took) left -= rankOf(t) == r;
        if (nx.total() > 21) bustOwn += left;
    }
    if (c.n < 2000) {
        printf("  not measured: only %.0f of %llu deals matched what the players before you did, too few.  Check --pat and --one,\n"
               "  or raise --cards-deals.  The answer above stands.\n", c.n, (unsigned long long)cv.tried);
        return BJVerdict();
    }
    const double gap = c.gap(), se = c.gapSE();
    const bool decided = std::fabs(gap) >= 2 * se;
    printf("  %s.  %s wins %.1f%% of the half, standing %.1f%%: %+.1f%% for hitting (+/- %.1f).\n",
           !decided ? "TOO CLOSE TO CALL" : gap > 0 ? "HIT" : "STAND", took.empty() ? "Hitting" : "Taking another card", 100 * c.evHit(), 100 * c.evStand(),
           100 * gap, 100 * 2 * se);
    printf("  %d of the %d cards you cannot see bust you (%.1f%%); going by your %s blackjack cards alone it would be %d of %d (%.1f%%).\n",
           cv.bustCards, cv.unseen, 100.0 * cv.bustCards / cv.unseen, own == 2 ? "two" : own == 3 ? "three" : own == 4 ? "four" : "five", bustOwn, 52 - own,
           100.0 * bustOwn / (52 - own));
    if (decided && tableDecided && (gap > 0) != tableHit)
        printf("  This is the opposite of the answer above.  Follow this one: it is the same measurement, but it knows which cards are gone.\n");
    else if (decided && tableDecided)
        printf("  Same play as the answer above.\n");
    else if (decided)
        printf("  The answer above could not decide; with your cards known the play is clear.\n");
    else if (tableDecided)
        printf("  The answer above is for every hand with this total; with your cards the two plays are worth about the same.\n");
    printf("  source: measured live just now in %.1fs: %.0f deals that matched what you saw, of %llu dealt\n", nowSec() - t0, c.n,
           (unsigned long long)cv.tried);
    printf("  Assumes everyone else plays the solved chart and holds random hands from the cards you cannot see.\n");
    if (a.has("raw"))  // for tools/verify_library.py
        printf("  raw: stand %.6f hit %.6f gap %.6f se %.6f matched %.0f tried %llu\n", c.evStand(), c.evHit(), gap, se, c.n, (unsigned long long)cv.tried);
    BJVerdict v;
    v.measured = true;
    v.gap = gap;
    v.se = se;
    return v;
}

static int adviseBj(const Args& a, const Library* lib) {
    const int n = (int)a.integer("players", 3), seat = (int)a.integer("seat", 1), pat = (int)a.integer("pat", 0);
    const int one = a.has("one") ? (int)a.integer("one", 0) : -1;
    int drawn = (int)a.integer("drawn", 0);  // cards you have already taken
    std::vector<Card> took;                  // which cards, when the hand is given card by card
    if (a.has("took")) {
        if (!a.has("hand")) { printf("--took lists the cards you have taken and goes with --hand and --board; with --total use --drawn N\n"); return 1; }
        if (!parseCards(a.str("took"), took) || took.empty()) { printf("--took needs the cards you have taken, e.g. --took 4c or --took 4c2d\n"); return 1; }
        if (a.has("drawn") && drawn != (int)took.size()) { printf("--drawn %d does not match the %d card%s in --took\n", drawn, (int)took.size(), took.size() == 1 ? "" : "s"); return 1; }
        drawn = (int)took.size();
    }
    if (drawn < 0 || drawn >= BJ_MAX_HITS) { printf("%s: 0 to %d\n", took.empty() ? "--drawn is how many cards you have already taken" : "--took holds the cards you have already taken", BJ_MAX_HITS - 1); return 1; }
    if (drawn > 0 && took.empty() && (a.has("hand") || a.has("board"))) {
        printf("with --hand, say which cards you took (--took 4c); or give your current --total with --drawn (and --soft if an ace still counts as 11)\n");
        return 1;
    }
    int total = (int)a.integer("total", 0);
    bool soft = a.has("soft");
    // With your four cards and the board the split is worked out for you.
    std::string splitLines;
    std::vector<Card> hand, board, shown;
    if (a.has("shown") && !a.has("hand")) { printf("--shown goes with --hand and --board\n"); return 1; }
    if (a.has("hand") || a.has("board")) {
        const std::string boardText = a.has("board") ? a.str("board") : a.str("flop", "") + a.str("turn", "") + a.str("river", "");
        if (a.has("total")) { printf("give either --total, or --hand with --board, not both\n"); return 1; }
        if (!parseCards(a.str("hand", ""), hand) || hand.size() != 4) { printf("--hand needs your four different cards, e.g. --hand 5s6d9hKc\n"); return 1; }
        if (!parseCards(boardText, board) || board.size() != 5) { printf("--board needs all five board cards, e.g. --board 6h7c8s9dQs\n"); return 1; }
        for (Card h : hand)
            for (Card b : board)
                if (h == b) { printf("%s is both in your hand and on the board\n", cardStr(h).c_str()); return 1; }
        if (a.has("shown")) {
            if (!parseCards(a.str("shown"), shown) || (int)shown.size() != 2 * (n - 1)) { printf("--shown needs the two Omaha cards each other player turned up, in hit/stand order: %d cards for %d players, e.g. --shown AhKd7c7s\n", 2 * (n - 1), n); return 1; }
            for (Card s : shown) {
                for (int i = 0; i < 9; i++)
                    if (s == (i < 4 ? hand[(size_t)i] : board[(size_t)i - 4])) { printf("%s cannot be a shown card: it is in your hand or on the board\n", cardStr(s).c_str()); return 1; }
                for (Card t : took) if (s == t) { printf("%s is both a shown card and a card you took\n", cardStr(s).c_str()); return 1; }
            }
        }
        for (Card t : took)
            for (int i = 0; i < 9; i++)
                if (t == (i < 4 ? hand[(size_t)i] : board[(size_t)i - 4])) { printf("%s cannot be a card you took: it is in your hand or on the board\n", cardStr(t).c_str()); return 1; }
        initEval();
        const SplitInfo sp = describeSplit(hand.data(), board.data());
        total = sp.bj.total();
        soft = sp.bj.soft();
        char line[256];
        snprintf(line, sizeof line, "Your cards %s on %s:\n  PLO hand: %s%s (%s).  Blackjack hand: %s%s = %s%d.\n", cardsStr(hand.data(), 4).c_str(),
                 cardsStr(board.data(), 5).c_str(), cardStr(sp.plo[0]).c_str(), cardStr(sp.plo[1]).c_str(), rankCategory(sp.rank),
                 cardStr(sp.bjCards[0]).c_str(), cardStr(sp.bjCards[1]).c_str(), soft && total < 21 ? "soft " : total < 21 ? "hard " : "", total);
        splitLines = line;
        if (sp.tied)
            splitLines += "  Another two of your cards make the same PLO hand and would leave a different blackjack hand; this assumes\n"
                          "  you keep the better one (an open house-rule question, see the README).\n";
        BJState now = sp.bj;
        for (Card t : took) {
            if (now.total() >= 21) { printf("%s  You had 21 before taking %s; check --took.\n", splitLines.c_str(), cardStr(t).c_str()); return 1; }
            now.add(t);
        }
        if (!took.empty()) {
            total = now.total();
            soft = now.soft();
            snprintf(line, sizeof line, "  You took %s: now %s%d.\n", cardsStr(took.data(), (int)took.size()).c_str(),
                     total > 21 ? "bust on " : soft && total < 21 ? "soft " : total < 21 ? "hard " : "", total);
            splitLines += line;
        }
        if (total > 21) {
            printf("%s  You are bust.  Say \"stand\": nobody can tell, and if everyone else busts too the blackjack half is split.\n", splitLines.c_str());
            return 0;
        }
        if (total == 21) {
            printf("%s  STAND: you have 21, the best possible total.\n", splitLines.c_str());
            return 0;
        }
    }
    if (n < 2 || n > BJ_MAX_PLAYERS) { printf("--players must be 2 to 6 (players still in at showdown)\n"); return 1; }
    // --table and --pot ask for a second answer from showdowns that solved betting strategies reach.
    const bool wantShowdown = a.has("table") || a.has("pot");
    const int table = (int)a.integer("table", 0);
    const std::string pot = a.str("pot", "");
    if (wantShowdown) {
        if (!a.has("table") || !a.has("pot")) {
            printf("--table (how many players were dealt in) and --pot (checked or bet) go together, e.g. --table 6 --pot bet\n");
            return 1;
        }
        if (pot != "checked" && pot != "bet") { printf("--pot is `checked` (nobody bet on any street) or `bet`\n"); return 1; }
        if (table < n || table > BJ_MAX_PLAYERS) { printf("--table is how many players were dealt in: %d (the players at showdown) to %d\n", n, BJ_MAX_PLAYERS); return 1; }
        if (pot == "checked" && table != n) {
            printf("in a pot nobody bet into nobody has folded, so --players must equal --table (%d)\n", table);
            return 1;
        }
    }
    if (seat < 1 || seat > n) { printf("--seat is your place in the hit/stand order, 1 (the button, first) to %d\n", n); return 1; }
    if (pat < 0 || pat > seat - 1 || (one >= 0 && pat + one > seat - 1)) {
        printf("--pat / --one count the %d player%s who acted before you: they cannot add up to more than that\n", seat - 1, seat == 2 ? "" : "s");
        return 1;
    }
    if (total < (soft ? 12 : 4) || total > 20) {
        printf("--total is your blackjack total: 4 to 20, or 12 to 20 with --soft.  (On 21 you just stand; over 21 you are bust and say \"stand\".)\n");
        return 1;
    }
    std::string skipped, source;
    BJActionValues v;
    BJAfterHitValues w;
    const LibEntry* e = lib ? lib->find(drawn ? "bj-ev-hit" : "bj-ev", {{"players", std::to_string(n)}}, &skipped) : nullptr;
    if (e && drawn) {
        std::vector<BJAfterHitValues> all;
        std::string err;
        if (readBjAfterHitTsv(lib->path(*e), all, &err) && !all[(size_t)n].cell.empty()) {
            w = all[(size_t)n];
            source = "library entry " + e->id + " (" + e->params.text("deals") + " deals, built " + e->date + " at " + e->commit + ")";
        } else {
            skipped += "  skipped library entry " + e->id + ": " + err + "\n";
            e = nullptr;
        }
    } else if (e) {
        std::vector<BJActionValues> all;
        std::string err;
        if (readBjEvTsv(lib->path(*e), all, &err) && !all[(size_t)n].cell.empty()) {
            v = all[(size_t)n];
            source = "library entry " + e->id + " (" + e->params.text("deals") + " deals, built " + e->date + " at " + e->commit + ")";
        } else {
            skipped += "  skipped library entry " + e->id + ": " + err + "\n";
            e = nullptr;
        }
    }
    if (!e) {
        BJPolicy pol;
        if (!pol.load(a.str("policy", "data/bj_policy.bin"))) { printf("cannot load hit/stand policy; run `sgs bj-train` first\n"); return 1; }
        const uint64_t iters = (uint64_t)a.num("live-iters", drawn ? 8000000 : 2000000);
        if (iters < 1000) { printf("--live-iters must be at least 1000\n"); return 1; }
        if (drawn) {
            bjAfterHitValues(pol, n, iters, 1, threadArg(a), w);
            source = "measured live just now (" + std::to_string(w.deals) + " deals); not in the library";
        } else {
            bjActionValues(pol, n, iters, 1, threadArg(a), v);
            source = "measured live just now (" + std::to_string(v.deals) + " deals); not in the library";
        }
    }
    printf("%s%s", skipped.c_str(), splitLines.c_str());
    // One lookup for both tables: fresh hands (drawn == 0) and hands that already took cards.
    auto cellAt = [&](int o) { return drawn ? w.at(seat - 1, pat, o, drawn, soft, total) : v.at(seat - 1, pat, o, soft, total); };
    BJActionCell c = one >= 0 ? cellAt(one) : drawn ? w.byPat(seat - 1, pat, drawn, soft, total) : v.byPat(seat - 1, pat, soft, total);
    printf("Blackjack half, %d players at showdown.  You act %d%s, %d of the %d before you stood pat", n, seat,
           seat == 1 ? "st" : seat == 2 ? "nd" : seat == 3 ? "rd" : "th", pat, seat - 1);
    if (one >= 0) printf(", %d took exactly one card", one);
    if (drawn) printf(".  You have taken %d card%s and hold %s %d.\n", drawn, drawn == 1 ? "" : "s", soft ? "soft" : "hard", total);
    else printf(".  You hold %s %d.\n", soft ? "soft" : "hard", total);
    if (c.n < 50) {
        if (drawn) printf("  This situation came up only %.0f times in the data, too few to measure.  Check the inputs: can you hold that total after %d card%s?\n",
                          c.n, drawn, drawn == 1 ? "" : "s");
        else printf("  This situation came up only %.0f times in the data, too few to measure.  Use `sgs bj-chart --players %d`.\n", c.n, n);
        printf("  source: %s\n", source.c_str());
        return 0;
    }
    // The right play can turn on how many cards the players who drew took; find out before giving a verdict.
    std::string lines;
    bool anyHit = false, anyStand = false;
    for (int o = 0; one < 0 && pat + o <= seat - 1; o++) {
        const BJActionCell q = cellAt(o);
        if (q.n < 50) continue;
        const bool close = std::fabs(q.gap()) < 2 * q.gapSE();
        if (!close) (q.gap() > 0 ? anyHit : anyStand) = true;
        char line[160];
        snprintf(line, sizeof line, "    %d of the %d who drew took exactly one card: %s (%+.1f%%, seen %.1f%% of the time)\n", o,
                 seat - 1 - pat, close ? "too close to call" : q.gap() > 0 ? "HIT" : "STAND", 100 * q.gap(), 100 * q.n / c.n);
        lines += line;
    }
    const double gap = c.gap(), se = c.gapSE();
    const char* verdict = anyHit && anyStand ? "IT DEPENDS (see below)" : std::fabs(gap) < 2 * se ? "TOO CLOSE TO CALL" : gap > 0 ? "HIT" : "STAND";
    printf("  %s.  %s wins %.1f%% of the half, standing %.1f%%: %+.1f%% for hitting (+/- %.1f).\n", verdict,
           drawn ? "Taking another card" : "Hitting", 100 * c.evHit(),
           100 * c.evStand(), 100 * gap, 100 * 2 * se);
    printf("  The solved chart hits %.0f%% of the time here.\n", 100 * c.polHit / c.n);
    if (anyHit && anyStand) printf("  It turns on how many cards the players who drew took (add --one N):\n%s", lines.c_str());
    printf("  source: %s\n", source.c_str());
    printf("  Assumes everyone else plays the solved chart and reached showdown with random hands.\n");
    printf("%s", chartCheckLine(lib, n).c_str());
    BJVerdict cardsV, showV;
    if (hand.size() == 4 && !a.has("no-cards"))
        cardsV = adviseBjCards(a, n, seat, pat, one, hand, board, took, shown, std::fabs(gap) >= 2 * se && !(anyHit && anyStand), gap > 0);
    // Closing line, once every answer asked for is on the page (only when the cards were measured).
    auto bottom = [&]() { const std::string b = bjBottomLine(cardsV, showV, gap); if (!b.empty()) printf("\n%s", b.c_str()); };
    if (!wantShowdown) { bottom(); return 0; }

    // The same question at the showdowns solved betting strategies reach, where hands are not random.
    printf("\nAt showdowns the solver's own betting reaches (%d dealt in, %s, %d still in):\n", table, pot == "bet" ? "bets went in" : "nobody bet", n);
    // Two tables can answer.  The newer one has every player on the hit/stand charts re-solved for
    // these showdowns; the older one keeps the others on the random-hands chart.  The re-solved one
    // answers when it holds the situation; the other is then quoted only if it says the opposite.
    struct ShowdownAnswer {
        const LibEntry* entry = nullptr;
        BJActionCell cell;
        std::string err;
        bool usable() const { return entry && err.empty() && cell.n >= 400; }
        bool decided() const { return std::fabs(cell.gap()) >= 2 * cell.gapSE(); }
    };
    auto lookup = [&](const char* kind) {
        ShowdownAnswer r;
        std::string skipped;
        r.entry = lib ? lib->find(kind, {{"players", std::to_string(table)}}, &skipped) : nullptr;
        printf("%s", skipped.c_str());
        if (!r.entry) return r;
        if (drawn) {
            std::unique_ptr<BJShowdownHitTable> sd(new BJShowdownHitTable());
            if (!readBjShowdownHitTsv(lib->path(*r.entry), *sd, &r.err)) { if (r.err.empty()) r.err = "unreadable"; return r; }
            const BJAfterHitValues& sv = sd->v[pot == "bet" ? 1 : 0][n];
            if (!sv.cell.empty()) r.cell = one >= 0 ? sv.at(seat - 1, pat, one, drawn, soft, total) : sv.byPat(seat - 1, pat, drawn, soft, total);
            return r;
        }
        BJShowdownTable sd;
        if (!readBjShowdownTsv(lib->path(*r.entry), sd, &r.err)) { if (r.err.empty()) r.err = "unreadable"; return r; }
        const BJActionValues& sv = sd.v[pot == "bet" ? 1 : 0][n];
        if (!sv.cell.empty()) r.cell = one >= 0 ? sv.at(seat - 1, pat, one, soft, total) : sv.byPat(seat - 1, pat, soft, total);
        return r;
    };
    // After a card only the re-solved charts have a table.
    const ShowdownAnswer solved = lookup(drawn ? "bj-ev-showdown-solved-hit" : "bj-ev-showdown-solved"), plain = drawn ? ShowdownAnswer() : lookup("bj-ev-showdown");
    const bool useSolved = solved.usable();
    const ShowdownAnswer& ans = useSolved ? solved : plain;
    if (!ans.entry || !ans.err.empty()) {
        printf("  no usable library table for %d-handed pots%s%s%s.  Measure one solve with\n  `sgs bj-ev --solve <a plojack solve>`, or build the library with `python3 tools/build_library.py`.\n",
               table, drawn ? " after taking a card" : "", ans.err.empty() ? "" : ": ", ans.err.c_str());
        bottom();
        return 0;
    }
    const BJActionCell& sc = ans.cell;
    const std::string src2 = "library entry " + ans.entry->id + " (" + ans.entry->params.text("solves") + " solved flops, " + ans.entry->params.text("deals_per_solve") +
                             " deals each, built " + ans.entry->date + " at " + ans.entry->commit + ")";
    if (sc.n < 400) {
        printf("  This situation came up only %.0f times in the data, too few to measure; use the answer above.\n  source: %s\n", sc.n, src2.c_str());
        bottom();
        return 0;
    }
    const double g2 = sc.gap(), s2 = sc.gapSE();
    showV.measured = true;
    showV.gap = g2;
    showV.se = s2;
    const char* v2 = std::fabs(g2) < 2 * s2 ? "TOO CLOSE TO CALL" : g2 > 0 ? "HIT" : "STAND";
    printf("  %s.  %s wins %.1f%% of the half, standing %.1f%%: %+.1f%% for hitting (+/- %.1f).\n", v2, drawn ? "Taking another card" : "Hitting",
           100 * sc.evHit(), 100 * sc.evStand(), 100 * g2, 100 * 2 * s2);
    const bool decided1 = std::fabs(gap) >= 2 * se && !(anyHit && anyStand), decided2 = std::fabs(g2) >= 2 * s2;
    if (decided1 && decided2 && (gap > 0) != (g2 > 0))
        printf("  This is the opposite of the random-hands answer above.  Players who reach this kind of showdown hold %s blackjack\n"
               "  hands than random ones, so follow this answer when your table bets and checks roughly the way the solver does.\n",
               pot == "bet" ? "stronger" : "weaker");
    else if (decided1 && decided2)
        printf("  Same play as the random-hands answer above.\n");
    else if (decided2)
        printf("  The random-hands answer above could not decide; at these showdowns the play is clear.\n");
    else
        printf("  At these showdowns the two plays are worth about the same.\n");
    printf("  source: %s\n", src2.c_str());
    if (useSolved) {
        // How good the re-solved charts are, from the check stored with them.
        const LibEntry* pe = lib->find("bj-showdown-policy", {{"players", std::to_string(table)}});
        const double worst = pe ? pe->accuracy.number("largest_gain_pct_of_half", -1) : -1;
        printf("  Assumes everyone plays the hit/stand charts re-solved for these showdowns.");
        if (worst >= 0 && pe->accuracy.get("average_gain_pct_of_half"))
            printf("  A player re-trained against them gained\n  %.3f%% of the half per showdown on average, and at most %.3f%% in one position (+/- %.3f).\n"
                   "  That position: %s (library entry %s).", pe->accuracy.number("average_gain_pct_of_half", 0), worst,
                   pe->accuracy.number("its_two_sigma_noise_pct_of_half", 0), pe->accuracy.text("largest_gain_where").c_str(), pe->id.c_str());
        else if (worst >= 0)
            printf("  A player re-trained against them gained at most\n  %.3f%% of the half in any position (+/- %.3f; library entry %s).", worst,
                   pe->accuracy.number("its_two_sigma_noise_pct_of_half", 0), pe->id.c_str());
        printf("\n  The solver checks the river with weak blackjack hands and bets strong ones more reliably than people do, so real\n"
               "  tables sit somewhere between this answer and the one above.\n");
        if (plain.usable() && plain.decided() && decided2 && (plain.cell.gap() > 0) != (g2 > 0))
            printf("  If the others stay on the random-hands chart at these showdowns instead, the better play is to %s (%+.1f%% for hitting,\n"
                   "  +/- %.1f; library entry %s).\n", plain.cell.gap() > 0 ? "HIT" : "STAND", 100 * plain.cell.gap(), 100 * 2 * plain.cell.gapSE(), plain.entry->id.c_str());
    } else {
        printf("  Assumes the others play the solved chart.  The solver checks the river with weak blackjack hands and bets strong ones\n"
               "  more reliably than people do, so real tables sit somewhere between this answer and the one above.\n");
    }
    bottom();
    return 0;
}

// ---- starting hand ----
static int adviseHand(const Args& a, const Library* lib) {
    Game game;
    if (!parseGame(a.str("game", "plo4"), game) || holeCards(game) > 4) { printf("starting-hand advice covers holdem, pineapple, plo4 and plojack\n"); return 1; }
    const int players = (int)a.integer("players", 3), hc = holeCards(game);
    if (players < 2 || players > (game == PLOJACK ? BJ_MAX_PLAYERS : 9)) { printf("--players must be 2 to %d for this game\n", game == PLOJACK ? BJ_MAX_PLAYERS : 9); return 1; }
    std::vector<Card> hand;
    if (!parseCards(a.str("hand", ""), hand) || (int)hand.size() != hc) { printf("--hand needs %d different cards for %s\n", hc, gameName(game)); return 1; }
    const std::string gname = a.str("game", "plo4");
    std::string skipped, source;
    HandRankTable t;
    HandRankRow row;
    bool ranked = false;
    const LibEntry* e = nullptr;
    if (lib)
        for (const LibEntry& c : lib->entries) {  // the manifest stores the game under whatever alias built it
            Game g;
            if (c.kind != "hand-rank" || !parseGame(c.params.text("game"), g) || g != game || c.params.text("players") != std::to_string(players)) continue;
            const std::string why = lib->problem(c);
            if (why.empty()) { e = &c; break; }
            skipped += "  skipped library entry " + c.id + ": " + why + "\n";
        }
    printf("%s", skipped.c_str());
    if (e) {
        std::string err;
        const HandRankRow* r = readHandRankTsv(lib->path(*e), t, &err) ? t.find(hand.data(), hc) : nullptr;
        if (r) {
            row = *r;
            ranked = true;
            source = "library entry " + e->id + " (" + e->params.text("samples_per_hand") + " samples per hand, built " + e->date + " at " + e->commit + ")";
        } else printf("  skipped library entry %s: %s\n", e->id.c_str(), err.empty() ? "hand not found" : err.c_str());
    }
    if (!ranked) {
        BJPolicy pol;
        if (game == PLOJACK && !pol.load(a.str("policy", "data/bj_policy.bin"))) { printf("cannot load hit/stand policy; run `sgs bj-train` first\n"); return 1; }
        EquitySpec sp;
        sp.game = game;
        sp.hands.assign((size_t)players, {});
        sp.hands[0] = hand;
        sp.boards.push_back({});
        sp.iters = (uint64_t)a.num("live-iters", 400000);
        sp.threads = threadArg(a);
        sp.forceSampling = true;
        sp.bjPolicy = game == PLOJACK ? &pol : nullptr;
        const EquityResult r = computeEquity(sp);
        if (!r.error.empty()) { printf("error: %s\n", r.error.c_str()); return 1; }
        row.equity = r.equity[0];
        row.se = std::sqrt(std::max(0.0, r.equity[0] * (1 - r.equity[0])) / (double)r.samples);
        if (r.part.size() == 2) { row.part[0] = r.part[0][0]; row.part[1] = r.part[1][0]; }
        source = "sampled live just now (" + std::to_string(r.samples) + " deals); no ranking table for this game and table size in the library";
    }
    printf("%s, %d players, %s before the flop, against random hands:\n", gameName(game), players, cardsStr(hand.data(), hc).c_str());
    printf("  wins %.1f%% of the pot on average (+/- %.1f); a fair share is %.1f%%.\n", 100 * row.equity, 100 * 2 * row.se, 100.0 / players);
    if (game == PLOJACK) printf("  PLO half %.1f%%, blackjack half %.1f%%.\n", 100 * row.part[0], 100 * row.part[1]);
    if (ranked) printf("  better than %.1f%% of starting hands.\n", 100 * row.beats);
    printf("  source: %s\n", source.c_str());
    printf("  Everyone is assumed to see all five cards (no folding)%s.\n", game == PLOJACK ? " and to hit or stand by the solved chart" : "");
    return 0;
}

bool handSizeFits(const SolveSpec& spec, size_t n);  // solve_cmd.cpp
const char* handSizeHelp(const SolveSpec& spec);
std::string gameTitle(const SolveSpec& spec);

// ---- betting ----
// Plain words for how far two independent solves disagree (share of the time they act differently).
const char* stabilityWord(double d) {
    return d <= 0.10 ? "they agree" : d <= 0.25 ? "they roughly agree" : "they disagree: a close or under-sampled spot";
}

static int adviseBetting(const Args& a, const Library* lib) {
    SolveSpec want;
    std::string err;
    if (!solveSpecFromArgs(a, want, &err)) { printf("%s\n", err.c_str()); return 1; }
    std::vector<Card> hand, tc, rc;
    if (!parseCards(a.str("hand", ""), hand) || !handSizeFits(want, hand.size())) { printf("%s\n", handSizeHelp(want)); return 1; }
    if (!parseCards(a.str("turn", ""), tc) || tc.size() > 1 || !parseCards(a.str("river", ""), rc) || rc.size() > 1) {
        printf("--turn and --river take one card each\n");
        return 1;
    }
    uint64_t seen = 0;
    std::vector<Card> all(want.flop, want.flop + 3);
    all.insert(all.end(), hand.begin(), hand.end());
    all.insert(all.end(), tc.begin(), tc.end());
    all.insert(all.end(), rc.begin(), rc.end());
    for (Card c : all) {
        if (seen >> c & 1) { printf("%s appears twice between the flop, your hand, the turn and the river\n", cardStr(c).c_str()); return 1; }
        seen |= 1ULL << c;
    }
    if (!rc.empty() && tc.empty()) { printf("give --turn as well as --river\n"); return 1; }

    int perm[4] = {0, 1, 2, 3};
    std::string skipped, source;
    const LibEntry* e = lib ? lib->findSolve(want, perm, &skipped) : nullptr;
    printf("%s", skipped.c_str());
    Engine eng;
    Strategy st, second;  // `second`: the same spot solved again from other deals (live answers only)
    bool haveSecond = false;
    const LibEntry* carried = nullptr;  // a stored solve of another flop that checked out better than the live solve
    std::string carriedFlop;
    Strategy carriedSt;
    SolveSpec spec = want;
    if (e && !Engine::loadSpec(lib->path(*e), spec)) e = nullptr;
    if (!eng.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threadArg(a), &err, false)) { printf("error: %s\n", err.c_str()); return 1; }
    if (e && !eng.load(st, lib->path(*e))) {
        printf("  skipped library entry %s: the file does not match this build\n", e->id.c_str());
        e = nullptr;
        spec = want;
        if (!eng.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threadArg(a), &err, false)) { printf("error: %s\n", err.c_str()); return 1; }
    }
    char buf[512];
    if (e) {
        source = "library entry " + e->id + ": " + std::to_string(st.iterations) + " deals, built " + e->date + " at " + e->commit;
        std::string gain = e->accuracy.text("max_gain_antes");
        if (!gain.empty()) source += "\n  checked: the most any seat gains by deviating is " + gain + " antes per hand (inside the solver's simplified game)";
        else source += "\n  not checked for exploitability";
        if (cardsStr(want.flop, 3) != cardsStr(spec.flop, 3)) {
            bool same = true;
            for (int i = 0; i < 3; i++) if (mapSuit(want.flop[i], perm) != want.flop[i]) same = false;
            if (!same) {
                snprintf(buf, sizeof buf, "\n  your flop %s is the stored %s with the suits renamed; the strategy is identical", cardsStr(want.flop, 3).c_str(),
                         cardsStr(spec.flop, 3).c_str());
                source += buf;
            }
        }
    } else {
        const uint64_t iters = (uint64_t)a.num("live-iters", 2000000);
        if (iters < 1000) { printf("--live-iters must be at least 1000\n"); return 1; }
        printf("not in the library: solving %s live (%llu deals) ...\n", cardsStr(want.flop, 3).c_str(), (unsigned long long)iters);
        fflush(stdout);
        // Two independent solves side by side, from different random deals.  The first is the
        // answer; the second shows how much of it is sampling noise.
        Tables t, t2;
        eng.allocate(t);
        eng.allocate(t2);
        const double t0 = nowSec();
        const int half = std::max(1, threadArg(a) / 2);
        std::thread other([&] { eng.train(t2, nullptr, -1, iters, half, 2, 0.1, nullptr); });
        eng.train(t, nullptr, -1, iters, half, 1, 0.1, nullptr);
        other.join();
        st = eng.finish(t, iters);
        second = eng.finish(t2, iters);
        haveSecond = true;
        const double solveSecs = nowSec() - t0;
        if (a.has("no-check")) {
            snprintf(buf, sizeof buf, "solved live in %.0fs: %llu deals, NOT checked for exploitability (--no-check). Treat as a rough guide;\n"
                     "  the library solves use 10x the deals or more.",
                     solveSecs, (unsigned long long)iters);
            source = buf;
        } else {
            // A quick best-response check of the live solve, and of the nearest stored solves of
            // the same shape of flop played on this one.  Whichever a deviating seat gains least
            // against is the answer.  Each gets exactly the same check on exactly this flop.
            const uint64_t q = (uint64_t)a.num("check-iters", (double)std::max<uint64_t>(1000, iters / 2));
            const Engine::CheckResult live = eng.check(st, q, q, threadArg(a));
            std::string tried;
            // When does a stored solve answer instead of the live one?  The quick check cannot
            // rank two decent strategies: its noise (two standard errors, about 0.01 antes) is as
            // big as the gap between them.  What it can do is catch a stand-in that does not fit
            // this flop, which shows up as a gain several times larger.  And in longer checks
            // (README, "Flops that are not in the library") a stand-in that passed was level with
            // or better than a fresh 2M-deal solve every time, having been trained on ten times
            // the deals.  So: a stored solve answers unless it is measurably worse than the live
            // solve, and among several the one with the smallest gain.
            // "Measurably worse" is one combined standard error (and never less than 0.005 antes).
            // Two would be the usual yardstick, but six-handed the quick check has little power, and
            // there two standard errors let through a stand-in that a long check showed to be worse
            // than the live solve (A-K-6 for K-7-2: 0.078 against 0.042).
            auto noise = [](double se1, double se2) { return std::max(0.005, std::sqrt(se1 * se1 + se2 * se2)); };
            const double limit = live.worst + noise(live.worstSE, live.worstSE);
            double bestGain = limit;
            const FlopTexture wt = flopTexture(want.flop);
            if (lib)
                for (const LibEntry* c : lib->similarSolves(want, (int)a.integer("carry", 2))) {
                    Strategy cs;
                    SolveSpec from;
                    if (!Engine::loadSpec(lib->path(*c), from) || !eng.load(cs, lib->path(*c))) continue;
                    // Stops at the first seat that gains more than the limit: it has lost already.
                    const Engine::CheckResult cr = eng.check(cs, q, q, threadArg(a), nullptr, limit);
                    const bool fits = cr.seats == spec.tree.players && cr.worst <= live.worst + noise(live.worstSE, cr.worstSE);
                    snprintf(buf, sizeof buf, "\n  %s the stored solve of %s (%s) played on this flop: %s%.3f antes (+/- %.3f)",
                             fits ? "fits:       " : "does not fit:", cardsStr(from.flop, 3).c_str(), describeTexture(flopTexture(from.flop)).c_str(),
                             cr.seats < spec.tree.players ? "at least " : "", cr.worst, 2 * cr.worstSE);
                    tried += buf;
                    if (fits && cr.worst < bestGain) {
                        bestGain = cr.worst;
                        carried = c;
                        carriedFlop = cardsStr(from.flop, 3);
                        carriedSt = cs;
                    }
                }
            snprintf(buf, sizeof buf, "this flop (%s) is not in the library.  Solved live in %.0fs (%llu deals) and checked in %.0fs:\n",
                     describeTexture(wt).c_str(), solveSecs, (unsigned long long)iters, nowSec() - t0 - solveSecs);
            source = buf;
            if (live.worst > 0) snprintf(buf, sizeof buf, "  live solve:   the most any seat gains by deviating is %.3f antes per hand (+/- %.3f)", live.worst, 2 * live.worstSE);
            else snprintf(buf, sizeof buf, "  live solve:   no seat found anything to gain by deviating in this check");
            source += buf;
            source += tried;
            if (carried) {
                // The stored solve wins: it becomes the answer and the live solve the comparison.
                second = st;
                st = carriedSt;
                snprintf(buf, sizeof buf, "\n  => answering from library entry %s (%llu deals on %s), with hands regrouped for your flop: it is not\n"
                         "     measurably worse than the live solve here and was trained on %.0f times the deals.",
                         carried->id.c_str(), (unsigned long long)st.iterations, carriedFlop.c_str(), (double)st.iterations / (double)iters);
                source += buf;
            } else {
                source += tried.empty() ? "\n  => answering from the live solve (the library has no solve of a flop of this shape to try)."
                                        : "\n  => answering from the live solve: no stored solve fits this flop.";
            }
            snprintf(buf, sizeof buf, "\n  The check is a quick one (%llu deals per seat): it catches a strategy that does not fit, but finds less than the\n"
                     "  long checks behind library entries, so do not compare these numbers with theirs.", (unsigned long long)q);
            source += buf;
        }
    }
    for (Card& c : hand) c = mapSuit(c, perm);
    const int turn = tc.empty() ? -1 : mapSuit(tc[0], perm), river = rc.empty() ? -1 : mapSuit(rc[0], perm);

    const int node = eng.tree.walk(a.str("path", ""), &err);
    if (node < 0) { printf("%s\n", err.c_str()); return 1; }
    printf("%s bomb pot, flop %s, %s\n", gameTitle(spec).c_str(), cardsStr(want.flop, 3).c_str(), spec.tree.describe().c_str());
    printf("%s", eng.describeNode(st, node, hand, turn, river).c_str());
    const Node& nd = eng.tree.nodes[node];
    if (nd.type == DECISION && !hand.empty()) {
        const int b = eng.handBucket(nd.street, hand, turn, river);
        if (b >= 0) {
            const float* p = st.prob.data() + nd.offset + (uint64_t)b * nd.nact;
            int top = 0;
            for (int k = 1; k < nd.nact; k++) if (p[k] > p[top]) top = k;
            printf("\n=> your hand: ");
            for (int k = 0; k < nd.nact; k++) printf("%s %.0f%%%s", nd.label[k], 100 * p[k], k + 1 < nd.nact ? ", " : "");
            printf("   (most often: %s)\n", nd.label[top]);
            if (st.rowWeight[eng.rowBase[node] + b] <= 0) printf("   this hand group never reached this spot in training; the numbers above are a default, not advice\n");
            if (haveSecond) {
                const float* p2 = second.prob.data() + nd.offset + (uint64_t)b * nd.nact;
                printf("%s", carried ? "   this flop solved live:         " : "   solved again from other deals: ");
                for (int k = 0; k < nd.nact; k++) printf("%s %.0f%%%s", nd.label[k], 100 * p2[k], k + 1 < nd.nact ? ", " : "");
                const double d = eng.rowDisagreement(st, second, node, b);
                printf("   (%s)\n", stabilityWord(d));
            }
        }
    }
    if (haveSecond && nd.type == DECISION) {
        const double d = eng.disagreement(st, second, node);
        if (d >= 0 && carried)
            printf("\nthe stored solve and the live solve of this flop act differently %.0f%% of the time here, averaged over hand groups (%s).\n",
                   100 * d, stabilityWord(d));
        else if (d >= 0)
            printf("\nstability: two independent solves of this spot act differently %.0f%% of the time here, averaged over hand groups (%s).\n"
                   "  More deals (--live-iters) bring them together.\n", 100 * d, stabilityWord(d));
    }
    printf("\nsource: %s\n", source.c_str());
    if (eng.nb[0] == eng.nb[1]) printf("abstraction: %d hand groups on the flop and turn, %d on the river; hands in one group play the same.\n", eng.nb[0], eng.nb[2]);
    else printf("abstraction: %d hand groups on the flop, %d on the turn, %d on the river; hands in one group play the same.\n", eng.nb[0], eng.nb[1], eng.nb[2]);
    if (spec.game == PINEAPPLE && spec.pineMode != PINE_LAZY)
        printf("discard: not solved with the betting. Everyone throws the card a fixed rule names (`sgs discard` shows it for a hand).\n");
    if (spec.game == DRAMAHA)
        printf("draw: not solved with the betting. Everyone draws by a fixed rule (`sgs draw` shows it for a hand), and how many cards\n"
               "  the others drew is not used: the betting is the same whether they stood pat or drew three.\n");
    return 0;
}

// Lets betting advice take the whole board in one go: --board Th9h2c, Th9h2c5d or Th9h2c5d3h becomes
// --flop / --turn / --river.  Returns false with a message if the board is unusable.
bool expandBoardArg(Args& a, std::string* err) {
    if (!a.has("board")) return true;
    if (a.has("flop") || a.has("turn") || a.has("river")) { *err = "give either --board or --flop / --turn / --river, not both"; return false; }
    std::vector<Card> b;
    if (!parseCards(a.str("board"), b) || b.size() < 3 || b.size() > 5) {
        *err = "--board takes three to five different cards, e.g. --board Th9h2c5d";
        return false;
    }
    a.kv["flop"] = cardsStr(b.data(), 3);
    if (b.size() >= 4) a.kv["turn"] = cardStr(b[3]);
    if (b.size() == 5) a.kv["river"] = cardStr(b[4]);
    a.kv.erase("board");
    return true;
}

int cmdAdvise(const Args& args) {
    Args a = args;
    if (!(a.has("bj") || a.has("total"))) {  // hit/stand advice reads --board itself (all five cards)
        std::string boardErr;
        if (!expandBoardArg(a, &boardErr)) { printf("%s\n", boardErr.c_str()); return 1; }
    }
    Library lib;
    std::string err;
    const bool haveLib = !a.has("no-library") && lib.open(a.str("library", "library"), &err);
    if (!haveLib && !a.has("no-library")) printf("  (no reference library: %s; computing live)\n", err.c_str());
    if (a.has("bj") || a.has("total")) return adviseBj(a, haveLib ? &lib : nullptr);
    if (!a.has("flop") && a.has("hand")) return adviseHand(a, haveLib ? &lib : nullptr);
    if (!a.has("flop")) {
        printf("sgs advise - what do I do here?\n\n"
               "  betting:      sgs advise --flop Th9h2c [--game plo4|plojack] [--players 3] [--hand AhKhQsJs]\n"
               "                (--board Th9h2c5d3h works in place of --flop / --turn / --river)\n"
               "                           [--path x/b50] [--turn 5d] [--river 3h] [--stack 20] [--bets 50,100]\n"
               "  hit or stand: sgs advise --bj --players 4 --seat 2 --pat 1 --total 16 [--soft] [--one 0]\n"
               "                sgs advise --bj --players 4 --seat 2 --pat 1 --hand 5s6d9hKc --board 6h7c8s9dQs   (uses the cards you can see)\n"
               "                sgs advise --bj --players 4 --seat 2 --pat 1 --hand 5s6d9hKc --board 6h7c8s9dQs --took 4c   (after taking the 4c)\n"
               "                sgs advise --bj --players 4 --seat 2 --pat 1 --drawn 1 --total 15   (after taking a card)\n"
               "  starting hand: sgs advise --hand AhKhTsTd [--game plojack] [--players 4]\n\n"
               "Looks in the reference library first (library/), computes live otherwise, and says which it did.\n");
        return 1;
    }
    return adviseBetting(a, haveLib ? &lib : nullptr);
}

}  // namespace sg
