// sgs - side-game solver for poker home-game variants.
#include "args.h"
#include "eval.h"
#include "equity.h"
#include "bj.h"
#include "handrank.h"
#include "library.h"
#include <cstdio>
#include <memory>
#include <chrono>
#include <fstream>
#include <cmath>

namespace sg {
int runSelfTest();
int cmdSolve(const Args& a);
int cmdQuery(const Args& a);
int cmdCheck(const Args& a);
int cmdRepack(const Args& a);
int cmdBjShowdown(const Args& a);
int cmdBjShowdownTrain(const Args& a);
int cmdBjShowdownCheck(const Args& a);
int cmdAdvise(const Args& a);
int cmdLibrary(const Args& a);
int cmdDraw(const Args& a);
int cmdDiscard(const Args& a);
int cmdSide(const Args& a);
int cmdPreflop(const Args& a);
}
using namespace sg;

static double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static const char* DEFAULT_BJ = "data/bj_policy.bin";

static int usage() {
    printf(
        "sgs - side-game solver (bomb pots: PLO4, PLO/blackjack split, pineapple, dramaha)\n\n"
        "  sgs equity   --game plo4|plo5|holdem|pineapple|plojack|dramaha --hands AsKsQdJd,random,random\n"
        "               [--board Th9h2c] [--board2 7s7d2h] [--dead ...] [--iters 500000]\n"
        "  sgs bj-train [--players 2-6] [--iters 20000000] [--out data/bj_policy.bin]\n"
        "  sgs bj-chart [--players 3] [--policy data/bj_policy.bin] [--json out.json]\n"
        "  sgs bj-check [--players 3] [--policy ...] [--iters 4000000] [--tsv file]   best-response check\n"
        "  sgs bj-ev    [--players 3] [--iters 4000000] [--tsv out.tsv]    measured gain from hitting, per situation\n"
        "  sgs bj-train --solve a.bin,b.bin --out file [--iters 20000000]   hit/stand re-solved at those solves' showdowns;\n"
        "               then --showdown-policy file with bj-ev --solve, bj-check --solve, bj-chart [--line checked|bet];\n"
        "               bj-chart --table 6 --line bet --players 3 prints the library's re-solved chart\n"
        "  sgs rank-hands [--game plo4|plojack|holdem|pineapple] [--players 3] [--samples 20000] [--out file.tsv]\n"
        "  sgs solve    --flop Th9h2c [--game plo4|plojack|pineapple|dramaha] [--players 3] [--stack 20] [--iters 20000000]\n"
        "               [--discard flop|lazy|pre]        (pineapple: when the third card goes)\n"
        "               [--out out/solve.bin]            (see README for all options)\n"
        "  sgs query    --solve out/solve.bin [--path \"\"] [--hand AsKsQdJd] [--turn 5c] [--river 2d]\n"
        "  sgs check    --solve out/solve.bin [--iters 4000000] [--from-scratch]   best-response check\n"
        "  sgs repack   --solve old.bin --out new.bin                      rewrite a solve file in the packed format\n"
        "  sgs advise   --flop Th9h2c [--hand AhKhQsJs] [--path x/b50] ...  what do I do here? (library first, live otherwise)\n"
        "  sgs advise   --bj --players 4 --seat 2 --pat 1 --total 16        hit or stand?\n"
        "               (--hand and --board for your exact cards; --shown AhKd7c7s for the Omaha cards the others turned up)\n"
        "  sgs advise   --hand AhKhTsTd [--game plojack] [--players 4]       how good is this starting hand?\n"
        "  sgs draw     --flop Th9h2c --hand AhAdKh7s2c [--players 3]        dramaha: which cards to keep\n"
        "  sgs discard  --flop Th9h2c --hand AhKh7s [--players 3]            pineapple: which card to throw\n"
        "  sgs side     --nit 3 --players 6 [--won 0,0,1,0,0,0]              nit / squid game: what a pot is worth\n"
        "               (add --nit X or --squid X and --won to solve or advise to solve with the side game on)\n"
        "  sgs preflop  --players 6 [--nit 3 --won 0,0,0,0,0,0] [--show f/f/f]   no-limit hold'em before the flop (no play after it)\n"
        "  sgs library  [--verbose]                                          list the reference library and what is stale\n"
        "  sgs selftest\n\n"
        "Every command uses all CPU cores by default; pass --threads N to change that.\n");
    return 1;
}

static int cmdEquity(const Args& a) {
    EquitySpec sp;
    if (!parseGame(a.str("game", "plo4"), sp.game)) { printf("unknown game\n"); return 1; }
    for (auto& h : splitStr(a.str("hands", "random,random"), ',')) {
        std::vector<Card> c;
        if (h != "random" && h != "?" && !parseCards(h, c)) { printf("bad hand: %s\n", h.c_str()); return 1; }
        sp.hands.push_back(c);
    }
    std::vector<Card> b;
    if (!parseCards(a.str("board", ""), b)) { printf("bad board\n"); return 1; }
    sp.boards.push_back(b);
    if (a.has("board2") || a.integer("boards", 1) == 2) {
        if (!parseCards(a.str("board2", ""), b)) { printf("bad board2\n"); return 1; }
        sp.boards.push_back(b);
    }
    if (!parseCards(a.str("dead", ""), sp.dead)) { printf("bad dead cards\n"); return 1; }
    sp.iters = (uint64_t)a.num("iters", 500000);
    sp.threads = threadArg(a);
    sp.seed = (uint64_t)a.integer("seed", 1);
    BJPolicy pol;
    if (sp.game == PLOJACK) {
        if (!pol.load(a.str("policy", DEFAULT_BJ))) { printf("cannot load hit/stand policy; run `sgs bj-train` first\n"); return 1; }
        sp.bjPolicy = &pol;
        sp.bjButtonFirst = a.str("bj-first", "button") == "button";
    }
    double t0 = nowSec();
    EquityResult r = computeEquity(sp);
    printf("%s", formatEquity(sp, r).c_str());
    if (r.error.empty()) printf("  (%.2fs)\n", nowSec() - t0);
    return r.error.empty() ? 0 : 1;
}

static bool parseRange(const std::string& s, int& lo, int& hi) {
    auto p = splitStr(s, '-');
    lo = atoi(p[0].c_str());
    hi = p.size() > 1 ? atoi(p[1].c_str()) : lo;
    return lo >= 2 && hi <= BJ_MAX_PLAYERS && lo <= hi;
}

static int cmdBjTrain(const Args& a) {
    if (a.has("solve")) return cmdBjShowdownTrain(a);  // re-solve on the showdowns stored betting strategies reach
    int lo, hi;
    if (!parseRange(a.str("players", "2-6"), lo, hi)) { printf("players must be within 2-6\n"); return 1; }
    std::string out = a.str("out", DEFAULT_BJ);
    BJPolicy pol;
    if (a.has("resume")) pol.load(out);
    BJTrainOptions opt;
    opt.iters = (uint64_t)a.num("iters", 20000000);
    opt.threads = threadArg(a);
    opt.seed = (uint64_t)a.integer("seed", 1);
    for (int n = lo; n <= hi; n++) {
        opt.players = n;
        double t0 = nowSec();
        bjTrain(pol, opt);
        printf("trained %d players: %llu deals in %.2fs\n", n, (unsigned long long)opt.iters, nowSec() - t0);
        fflush(stdout);
    }
    if (!pol.save(out)) { printf("cannot write %s\n", out.c_str()); return 1; }
    printf("saved %s\n", out.c_str());
    return 0;
}

static int cmdBjChart(const Args& a) {
    BJPolicy pol;
    if (a.has("showdown-policy") || a.has("table")) {
        // A chart re-solved for real showdowns: --line checked|bet picks the pot, --players is how many are left.
        // --table N takes the library's charts for N players dealt in instead of a file.
        std::unique_ptr<BJLinePolicy> lp(new BJLinePolicy());
        const std::string line = a.str("line", "bet");
        std::string path = a.str("showdown-policy", "");
        if (path.empty()) {
            Library lib;
            std::string err, skipped;
            const LibEntry* e = lib.open(a.str("library", "library"), &err) ? lib.find("bj-showdown-policy", {{"players", a.str("table")}}, &skipped) : nullptr;
            if (!e) { printf("%s%sno usable re-solved showdown charts for %s players dealt in in the library\n", err.c_str(), skipped.c_str(), a.str("table").c_str()); return 1; }
            path = lib.path(*e);
        }
        if (!lp->load(path)) { printf("cannot read %s (not a showdown hit/stand policy, or damaged)\n", path.c_str()); return 1; }
        if (line != "checked" && line != "bet") { printf("--line is checked or bet\n"); return 1; }
        pol = lp->line[line == "bet"];
        printf("Chart for showdowns the solver's betting reaches, %s:\n", line == "bet" ? "after a bet" : "nobody bet");
    } else if (!pol.load(a.str("policy", DEFAULT_BJ))) { printf("cannot load policy\n"); return 1; }
    if (a.has("json")) {
        std::ofstream f(a.str("json"));
        f << bjPolicyJson(pol, a.num("min-weight", 0));
        printf("wrote %s\n", a.str("json").c_str());
        return 0;
    }
    int lo, hi;
    if (!parseRange(a.str("players", "3"), lo, hi)) { printf("players must be within 2-6\n"); return 1; }
    for (int n = lo; n <= hi; n++) printf("%s", bjChart(pol, n).c_str());
    return 0;
}

// How much can one seat gain by deviating from the solved strategy?  (0 = unexploitable.)
static int cmdBjCheck(const Args& a) {
    if (a.has("solve")) return cmdBjShowdownCheck(a);  // the same check at a solved strategy's showdowns
    BJPolicy pol;
    // "--policy naive" checks the untrained rule of thumb (hit 14 or less, hit soft 17 or less) instead.
    if (a.str("policy") != "naive" && !pol.load(a.str("policy", DEFAULT_BJ))) { printf("cannot load policy\n"); return 1; }
    int lo, hi;
    if (!parseRange(a.str("players", "3"), lo, hi)) { printf("players must be within 2-6\n"); return 1; }
    uint64_t iters = (uint64_t)a.num("iters", 4000000);
    const int threads = threadArg(a);
    if (iters < 1000) { printf("--iters must be at least 1000\n"); return 1; }
    std::vector<BJCheckRow> rows;  // for --tsv
    for (int n = lo; n <= hi; n++) {
        const BJPolicy* base[BJ_MAX_PLAYERS];
        for (int i = 0; i < n; i++) base[i] = &pol;
        double share[BJ_MAX_PLAYERS];
        bjSimulate(base, nullptr, n, iters, 999, share, threads);
        printf("%d players - share of the blackjack half by seat (fair = %.2f%%):\n", n, 100.0 / n);
        double worst = 0;
        for (int seat = 0; seat < n; seat++) {
            BJPolicy dev;
            BJTrainOptions opt;
            opt.players = n;
            opt.iters = iters;
            opt.threads = threads;
            opt.seed = 77 + (uint64_t)seat;
            bjTrainResponder(dev, pol, seat, opt);
            const BJPolicy* mix[BJ_MAX_PLAYERS];
            bool pure[BJ_MAX_PLAYERS] = {false};
            for (int i = 0; i < n; i++) mix[i] = i == seat ? &dev : &pol;
            double s1[BJ_MAX_PLAYERS], s2[BJ_MAX_PLAYERS];
            bjSimulate(mix, nullptr, n, iters, 999, s1, threads);
            pure[seat] = true;
            bjSimulate(mix, pure, n, iters, 999, s2, threads);
            double best = s1[seat] > s2[seat] ? s1[seat] : s2[seat];
            double gain = best - share[seat];
            if (gain > worst) worst = gain;
            printf("  seat %d: solved %.3f%%   best responder %.3f%%   gain %+.3f%% of the half-pot\n", seat + 1,
                   100 * share[seat], 100 * best, 100 * gain);
            BJCheckRow row;
            row.players = n;
            row.seat = seat + 1;
            row.deals = (double)iters;
            row.solved = share[seat];
            row.best = best;
            rows.push_back(row);
            fflush(stdout);
        }
        double se = 100 * 0.5 / std::sqrt((double)iters);
        printf("  largest gain from deviating: %.3f%% of the half-pot (sampling noise about +/-%.3f%%)\n\n", 100 * worst, 2 * se);
        for (size_t i = rows.size() - (size_t)n; i < rows.size(); i++) rows[i].noise = 2 * se / 100;
    }
    if (a.has("tsv")) {
        FILE* f = fopen(a.str("tsv").c_str(), "wb");
        if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
        const std::string text = bjCheckTsv(rows);
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        printf("wrote %s\n", a.str("tsv").c_str());
    }
    return 0;
}

// Measured value of hitting vs standing in every situation, and how the chart compares.
static int cmdBjEv(const Args& a) {
    if (a.has("solve")) return cmdBjShowdown(a);  // the same measurement at a solved strategy's showdowns
    BJPolicy pol;
    if (a.str("policy") != "naive" && !pol.load(a.str("policy", DEFAULT_BJ))) { printf("cannot load policy\n"); return 1; }
    int lo, hi;
    if (!parseRange(a.str("players", "3"), lo, hi)) { printf("players must be within 2-6\n"); return 1; }
    const uint64_t iters = (uint64_t)a.num("iters", 4000000);
    if (iters < 1000) { printf("--iters must be at least 1000\n"); return 1; }
    if (a.has("cards-study")) {
        // What the cards a player can see are worth over the chart; --cards-study is the number of deals.
        const uint64_t deals = (uint64_t)a.num("cards-study", 500), per = (uint64_t)a.num("per-hand", 100000);
        if (deals < 1 || per < 1000) { printf("--cards-study is a number of deals (at least 1), --per-hand at least 1000\n"); return 1; }
        for (int n = lo; n <= hi; n++) {
            BJCardsStudy st;
            double t0 = nowSec();
            bjCardsStudy(pol, n, deals, per, 3.0, (uint64_t)a.integer("seed", 1), threadArg(a), st);
            printf("%s  (%.1fs, %llu matching deals per hand and measurement, seed %lld)\n\n", bjCardsStudyReport(st).c_str(), nowSec() - t0,
                   (unsigned long long)per, (long long)a.integer("seed", 1));
        }
        return 0;
    }
    std::string tsv;
    int disagreements = 0;
    if (a.has("after-hit")) {
        // The same audit for decisions made after taking one or more cards.
        for (int n = lo; n <= hi; n++) {
            BJAfterHitValues v;
            double t0 = nowSec();
            bjAfterHitValues(pol, n, iters, (uint64_t)a.integer("seed", 1), threadArg(a), v);
            BJActionAudit au = bjAfterHitAudit(v);
            printf("%d players, after taking a card: %d situations decided at 3 standard errors, chart agrees in %d, disagrees in %d; %d too close to call  (%.1fs)\n",
                   n, au.decided, au.agree, au.disagree, au.tooClose, nowSec() - t0);
            printf("%s", au.detail.c_str());
            disagreements += au.disagree;
            std::string t = bjAfterHitTsv(v);
            tsv += tsv.empty() ? t : t.substr(t.find('\n') + 1);
        }
        if (a.has("tsv")) {
            std::ofstream f(a.str("tsv"));
            if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
            f << tsv;
            printf("wrote %s\n", a.str("tsv").c_str());
        }
        return a.has("strict") && disagreements ? 2 : 0;
    }
    for (int n = lo; n <= hi; n++) {
        BJActionValues v;
        double t0 = nowSec();
        bjActionValues(pol, n, iters, (uint64_t)a.integer("seed", 1), threadArg(a), v);
        if (!a.has("quiet")) printf("%s", bjActionReport(v).c_str());
        BJActionAudit au = bjAudit(v);
        printf("%d players: %d situations decided at 3 standard errors, chart agrees in %d, disagrees in %d; %d too close to call  (%.1fs)\n",
               n, au.decided, au.agree, au.disagree, au.tooClose, nowSec() - t0);
        printf("%s", au.detail.c_str());
        printf("  given up by the chart in decided situations, %% of the half per deal by seat:");
        for (int s = 0; s < n; s++) printf(" %.3f", 100 * au.lossPerDeal[s]);
        printf("\n\n");
        disagreements += au.disagree;
        std::string t = bjActionTsv(v);
        tsv += tsv.empty() ? t : t.substr(t.find('\n') + 1);
    }
    if (a.has("tsv")) {
        std::ofstream f(a.str("tsv"));
        if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
        f << tsv;
        printf("wrote %s\n", a.str("tsv").c_str());
    }
    return a.has("strict") && disagreements ? 2 : 0;
}

// Ranks every starting hand of a game by its share of the pot against random hands.
static int cmdRankHands(const Args& a) {
    Game game;
    if (!parseGame(a.str("game", "plo4"), game)) { printf("unknown game\n"); return 1; }
    if (holeCards(game) > 4) { printf("rank-hands covers holdem, pineapple, plo4 and plojack\n"); return 1; }
    const int players = (int)a.integer("players", 3);
    if (players < 2 || players > (game == PLOJACK ? BJ_MAX_PLAYERS : 9)) { printf("--players must be 2 to %d for this game\n", game == PLOJACK ? BJ_MAX_PLAYERS : 9); return 1; }
    const uint64_t samples = (uint64_t)a.num("samples", 20000);
    if (samples < 100) { printf("--samples (per hand) must be at least 100\n"); return 1; }
    BJPolicy pol;
    if (game == PLOJACK && !pol.load(a.str("policy", DEFAULT_BJ))) { printf("cannot load hit/stand policy; run `sgs bj-train` first\n"); return 1; }
    HandRankTable t;
    double t0 = nowSec(), last = t0;
    buildHandRanks(game, players, samples, (uint64_t)a.integer("seed", 1), threadArg(a), game == PLOJACK ? &pol : nullptr, t, [&](double frac) {
        double now = nowSec();
        if (now - last > 10) { last = now; printf("  %3.0f%%  (%.0fs)\n", 100 * frac, now - t0); fflush(stdout); }
    });
    printf("%s, %d players: %zu distinct starting hands, %llu samples each, %.1fs\n", gameName(game), players, t.rows.size(),
           (unsigned long long)samples, nowSec() - t0);
    printf("  fair share %.2f%%.  Best and worst:\n", 100.0 / players);
    for (size_t i = 0; i < t.rows.size(); i++) {
        if (i == 10 && t.rows.size() > 15) { printf("  ...\n"); i = t.rows.size() - 5; }
        const HandRankRow& r = t.rows[i];
        printf("  %-10s %6.2f%%", cardsStr(r.cls.cards, r.cls.n).c_str(), 100 * r.equity);
        if (game == PLOJACK) printf("   PLO half %6.2f%%   blackjack half %6.2f%%", 100 * r.part[0], 100 * r.part[1]);
        printf("\n");
    }
    if (a.has("out")) {
        std::ofstream f(a.str("out"));
        if (!f) { printf("cannot write %s\n", a.str("out").c_str()); return 1; }
        f << handRankTsv(t);
        printf("wrote %s\n", a.str("out").c_str());
    }
    return 0;
}

static int run(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    Args a(argc, argv, 2);
    initEval();
    if (cmd == "selftest") return runSelfTest();
    if (cmd == "equity") return cmdEquity(a);
    if (cmd == "bj-train") return cmdBjTrain(a);
    if (cmd == "bj-chart") return cmdBjChart(a);
    if (cmd == "bj-check") return cmdBjCheck(a);
    if (cmd == "bj-ev") return cmdBjEv(a);
    if (cmd == "rank-hands") return cmdRankHands(a);
    if (cmd == "solve") return cmdSolve(a);
    if (cmd == "query") return cmdQuery(a);
    if (cmd == "check") return cmdCheck(a);
    if (cmd == "repack") return cmdRepack(a);
    if (cmd == "advise") return cmdAdvise(a);
    if (cmd == "library") return cmdLibrary(a);
    if (cmd == "draw") return cmdDraw(a);
    if (cmd == "discard") return cmdDiscard(a);
    if (cmd == "side") return cmdSide(a);
    if (cmd == "preflop") return cmdPreflop(a);
    return usage();
}

int main(int argc, char** argv) { return run(argc, argv); }

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// The browser build calls this once per command (web/solver-worker.js); argv is laid out like main's.
extern "C" EMSCRIPTEN_KEEPALIVE int sgs_run(int argc, char** argv) {
    int rc = run(argc, argv);
    fflush(stdout);
    return rc;
}
#endif
