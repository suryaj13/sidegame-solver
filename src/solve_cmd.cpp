// `sgs solve`, `sgs query`, `sgs check`.
#include "args.h"
#include "solver.h"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <fstream>

namespace sg {

static double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static bool parseSizes(const std::string& s, std::vector<double>& out) {
    out.clear();
    for (auto& tok : splitStr(s, ',')) {
        double v = atof(tok.c_str());
        if (v <= 0) return false;
        out.push_back(v > 3 ? v / 100.0 : v);  // accepts 50 or 0.5
    }
    return !out.empty() && out.size() <= 3;
}

// Reads the spot (game, flop, players, stacks, bet sizes) from the command line.
bool solveSpecFromArgs(const Args& a, SolveSpec& spec, std::string* err) {
    if (!parseGame(a.str("game", "plo4"), spec.game)) { *err = "unknown game (use plo4 or plojack)"; return false; }
    std::vector<Card> flop;
    if (!parseCards(a.str("flop", ""), flop) || flop.size() != 3) { *err = "give a flop of three different cards, e.g. --flop Th9h2c"; return false; }
    for (int i = 0; i < 3; i++) spec.flop[i] = flop[i];
    spec.tree.players = (int)a.integer("players", 3);
    spec.tree.stack = a.num("stack", 20);
    if (spec.tree.stack <= 0) { *err = "--stack must be positive (antes behind)"; return false; }
    spec.bjButtonFirst = a.str("bj-first", "button") == "button";
    // Five and six players default to one pot-sized bet per street.  With two sizes the tree has
    // 4.0 million (five players) or 13.3 million (six) strategy numbers, far too many to solve in
    // the few seconds `sgs advise` has; with one it has 0.25 and 1.0 million.
    if (spec.tree.players >= BIG_TABLE_PLAYERS) for (int s = 0; s < 3; s++) spec.tree.betSizes[s] = {1.0};
    if (a.has("bets")) {
        std::vector<double> sz;
        if (!parseSizes(a.str("bets"), sz)) { *err = "bad --bets (e.g. 50,100)"; return false; }
        for (int s = 0; s < 3; s++) spec.tree.betSizes[s] = sz;
    }
    static const char* names[3] = {"flop-bets", "turn-bets", "river-bets"};
    for (int s = 0; s < 3; s++)
        if (a.has(names[s]) && !parseSizes(a.str(names[s]), spec.tree.betSizes[s])) { *err = std::string("bad --") + names[s]; return false; }
    if (a.has("raises")) for (int s = 0; s < 3; s++) spec.tree.maxAggression[s] = 1 + (int)a.integer("raises", 1);
    return true;
}

int cmdSolve(const Args& a) {
    SolveSpec spec;
    std::string specErr;
    if (!solveSpecFromArgs(a, spec, &specErr)) { printf("%s\n", specErr.c_str()); return 1; }
    const uint64_t iters = (uint64_t)a.num("iters", 20000000);
    const int threads = threadArg(a);
    const std::string out = a.str("out", "out/solve.bin");

    Engine e;
    std::string err;
    if (!e.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threads, &err)) { printf("error: %s\n", err.c_str()); return 1; }
    printf("%s bomb pot on %s: %s\n", gameName(spec.game), cardsStr(spec.flop, 3).c_str(), spec.tree.describe().c_str());
    printf("tree: %zu nodes, %d/%d/%d decision points (flop/turn/river), %llu strategy numbers\n", e.tree.nodes.size(),
           e.tree.numDecision[0], e.tree.numDecision[1], e.tree.numDecision[2], (unsigned long long)e.entries);
    fflush(stdout);
    Tables t;
    e.allocate(t);
    double t0 = nowSec(), last = t0;
    e.train(t, nullptr, -1, iters, threads, (uint64_t)a.integer("seed", 1), 0.1, [&](double frac) {
        double now = nowSec();
        if (now - last > 10) { last = now; printf("  %3.0f%%  (%.0fs)\n", 100 * frac, now - t0); fflush(stdout); }
    });
    printf("solved %llu deals in %.2fs\n", (unsigned long long)iters, nowSec() - t0);
    Strategy st = e.finish(t, iters);
    // --float keeps the old 32-bit file; the default 8-bit file is about a third of the size.
    if (!e.save(st, out, !a.has("float"))) { printf("cannot write %s\n", out.c_str()); return 1; }
    printf("saved %s\n\n", out.c_str());
    printf("%s", e.describeNode(st, 0, {}, -1, -1).c_str());
    if (a.has("json")) {
        std::ofstream f(a.str("json"));
        f << e.exportJson(st, a.num("min-reach", 0.002));
        printf("wrote %s\n", a.str("json").c_str());
    }
    return 0;
}

static bool openSolve(const Args& a, Engine& e, Strategy& st) {
    const std::string path = a.str("solve", "out/solve.bin");
    SolveSpec spec;
    if (!Engine::loadSpec(path, spec)) { printf("cannot read %s\n", path.c_str()); return false; }
    std::string err;
    if (!e.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threadArg(a), &err, false)) {
        printf("error: %s\n", err.c_str());
        return false;
    }
    if (!e.load(st, path)) { printf("%s does not match this build\n", path.c_str()); return false; }
    return true;
}

int cmdQuery(const Args& a) {
    Engine e;
    Strategy st;
    if (!openSolve(a, e, st)) return 1;
    if (a.has("json")) {
        std::ofstream f(a.str("json"));
        f << e.exportJson(st, a.num("min-reach", 0.002));
        printf("wrote %s\n", a.str("json").c_str());
        return 0;
    }
    std::string err;
    int node = e.tree.walk(a.str("path", ""), &err);
    if (node < 0) { printf("%s\n", err.c_str()); return 1; }
    std::vector<Card> hand, tc, rc;
    if (!parseCards(a.str("hand", ""), hand) || (hand.size() != 0 && hand.size() != 4)) { printf("--hand needs four cards\n"); return 1; }
    if (!parseCards(a.str("turn", ""), tc) || tc.size() > 1 || !parseCards(a.str("river", ""), rc) || rc.size() > 1) { printf("bad --turn / --river\n"); return 1; }
    printf("%s bomb pot, flop %s, %s, %llu deals\n", gameName(e.spec.game), cardsStr(e.spec.flop, 3).c_str(),
           e.spec.tree.describe().c_str(), (unsigned long long)st.iterations);
    printf("%s", e.describeNode(st, node, hand, tc.empty() ? -1 : tc[0], rc.empty() ? -1 : rc[0]).c_str());
    return 0;
}

// Best-response check: freeze everyone, let one seat re-learn against them, and see what it gains.
int cmdCheck(const Args& a) {
    Engine e;
    Strategy st;
    if (!openSolve(a, e, st)) return 1;
    const int n = e.spec.tree.players;
    const uint64_t iters = (uint64_t)a.num("iters", 4000000);
    const uint64_t simIters = (uint64_t)a.num("sim", 4000000);
    const int threads = threadArg(a);
    const std::vector<float>* base[MAX_PLAYERS];
    for (int i = 0; i < n; i++) base[i] = &st.prob;
    double ev[MAX_PLAYERS];
    e.simulate(base, nullptr, simIters, 4242, ev, threads);
    printf("%s bomb pot, flop %s, %s\n", gameName(e.spec.game), cardsStr(e.spec.flop, 3).c_str(), e.spec.tree.describe().c_str());
    printf("winnings per hand by seat under the solved strategy (antes): ");
    for (int i = 0; i < n; i++) printf("%+.3f ", ev[i]);
    printf("\n");
    double worst = 0;
    for (int seat = 0; seat < n; seat++) {
        Tables dev;
        e.allocate(dev);
        e.train(dev, &st.prob, seat, iters, threads, 500 + (uint64_t)seat, 0.1, nullptr);
        Strategy ds = e.finish(dev, iters);
        const std::vector<float>* mix[MAX_PLAYERS];
        bool pure[MAX_PLAYERS] = {false};
        for (int i = 0; i < n; i++) mix[i] = i == seat ? &ds.prob : &st.prob;
        double e1[MAX_PLAYERS], e2[MAX_PLAYERS];
        e.simulate(mix, nullptr, simIters, 4242, e1, threads);
        pure[seat] = true;
        e.simulate(mix, pure, simIters, 4242, e2, threads);
        double best = std::max(e1[seat], e2[seat]);
        double gain = best - ev[seat];
        worst = std::max(worst, gain);
        printf("  %-22s solved %+.3f   best responder %+.3f   gain %+.3f antes (%.1f%% of the starting pot)\n",
               e.seatName(seat).c_str(), ev[seat], best, gain, 100 * gain / n);
        fflush(stdout);
    }
    printf("largest gain from deviating: %.3f antes per hand (%.1f%% of the starting pot)\n", worst, 100 * worst / n);
    return 0;
}

}  // namespace sg
