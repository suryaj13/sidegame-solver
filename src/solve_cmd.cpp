// `sgs solve`, `sgs query`, `sgs check`.
#include "args.h"
#include "solver.h"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <memory>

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

// How many cards --hand may have for a game (none is always fine).
bool sideFromArgs(const Args& a, int players, SideGame& g, std::string* err);

bool handSizeFits(const SolveSpec& spec, size_t n) {
    if (n == 0) return true;
    if (spec.game == DRAMAHA) return n == 5;
    if (spec.game == HOLDEM) return n == 2;
    if (spec.game == PINEAPPLE) return n == 3 || (n == 2 && spec.pineMode != PINE_LAZY);
    return n == 4;
}
const char* handSizeHelp(const SolveSpec& spec) {
    if (spec.game == DRAMAHA) return "--hand needs five different cards in dramaha (on the turn and river: the hand you hold after the draw), e.g. AhAdKh7s2c";
    if (spec.game == HOLDEM) return "--hand needs two different cards in hold'em, e.g. AhKh";
    if (spec.game == PINEAPPLE) return "--hand needs three different cards in pineapple, e.g. AhKh7s (two on the turn or river once the third is gone)";
    return "--hand needs four different cards, e.g. AhKhQsJs";
}
std::string gameTitle(const SolveSpec& spec) {
    std::string s = gameName(spec.game);
    if (spec.game == PINEAPPLE) s += std::string(" (") + pineModeText(spec.pineMode) + ")";
    if (spec.game == HOLDEM) {
        bool any = false;
        std::string r;
        for (int p = 0; p < spec.tree.players; p++) {
            char b[32];
            snprintf(b, sizeof b, "%s%.4g%%", p ? ", " : "", spec.rangePct[p]);
            r += b;
            any = any || !spec.range[p].empty();
        }
        if (any) s += " (ranges by seat: top " + r + " of starting hands)";
    }
    if (spec.side.on()) s += " with the " + sideDescribe(spec.side, spec.tree.players);
    return s;
}

std::string sideDescribe(const SideGame& g, int n) {
    if (!g.on()) return "no side game";
    char b[160];
    std::string won;
    bool any = false;
    const int nt = g.table > n ? g.table : n;
    for (int i = 0; i < nt; i++) { won += (i == n ? " | " : i ? "," : "") + std::to_string(g.won[i]); any = any || g.won[i]; }
    if (nt > n) won += " (players in the hand | others at the table)";
    if (g.kind == SIDE_NIT) snprintf(b, sizeof b, "nit game (last chip pays %.4g antes to each player; pots won so far by seat: %s)", g.val, any ? won.c_str() : "none");
    else snprintf(b, sizeof b, "squid game (the player with none pays %.4g antes per squid%s; squids by seat: %s)", g.val,
                  g.scoring == SQUID_RISING ? ", each squid in a stack worth one more than the last" : g.scoring == SQUID_DOUBLING ? ", each squid in a stack worth double the last" : "",
                  any ? won.c_str() : "none");
    return b;
}

// --nit X or --squid X (antes), and --won a,b,c: pots each seat has scooped this round, in betting order.
bool sideFromArgs(const Args& a, int players, SideGame& g, std::string* err) {
    g = SideGame();
    if (a.has("nit") && a.has("squid")) { *err = "give --nit or --squid, not both"; return false; }
    if (!a.has("nit") && !a.has("squid")) {
        if (a.has("won")) { *err = "--won needs --nit or --squid"; return false; }
        return true;
    }
    g.kind = a.has("nit") ? SIDE_NIT : SIDE_SQUID;
    const double v = a.num(a.has("nit") ? "nit" : "squid", 0);
    g.val = std::round(v * 4) / 4;  // kept in quarter antes
    if (!(g.val > 0) || g.val > 1000) { *err = "the side-game payout must be between 0.25 and 1000 antes, e.g. --nit 3"; return false; }
    if (players > SIDE_MAX_PLAYERS) { *err = "side games cover up to 6 players"; return false; }
    const std::string sc = a.str("squid-scoring", "flat");
    if (sc == "rising" || sc == "progressive") g.scoring = SQUID_RISING;
    else if (sc == "doubling" || sc == "double") g.scoring = SQUID_DOUBLING;
    else if (sc != "flat") { *err = "--squid-scoring is flat (every squid worth one), rising (each worth one more than the last) or doubling"; return false; }
    if (g.kind != SIDE_SQUID) g.scoring = SQUID_FLAT;
    const int table = (int)a.integer("table", players);
    if (table < players || table > SIDE_MAX_PLAYERS) { *err = "--table is the number of players in the side game: at least the players in the hand, at most 6"; return false; }
    g.table = table > players ? table : 0;
    if (a.has("out-won") || table > players) {
        const std::vector<std::string> w = a.has("out-won") ? splitStr(a.str("out-won"), ',') : std::vector<std::string>((size_t)(table - players), "0");
        if ((int)w.size() != table - players) { *err = "--out-won needs one number for each player at the table who is not in the hand"; return false; }
        for (int i = 0; i < table - players; i++) {
            const int k = atoi(w[(size_t)i].c_str());
            if (k < 0 || k > SIDE_MAX_WON) { *err = "--out-won takes numbers from 0 to 7"; return false; }
            g.won[players + i] = g.kind == SIDE_NIT ? (k > 0 ? 1 : 0) : k;
        }
    }
    if (a.has("won") || table > players) {
        if (!a.has("won")) { *err = "with --table give --won for the players in the hand as well"; return false; }
        const std::vector<std::string> w = splitStr(a.str("won"), ',');
        if ((int)w.size() != players) { *err = "--won needs one number per seat in betting order (first to act first, button last), e.g. --won 0,1,0"; return false; }
        int none = 0;
        for (int i = 0; i < players; i++) {
            const int k = atoi(w[(size_t)i].c_str());
            if (k < 0 || k > SIDE_MAX_WON || w[(size_t)i].empty()) { *err = "--won takes numbers from 0 to 7"; return false; }
            g.won[i] = g.kind == SIDE_NIT ? (k > 0 ? 1 : 0) : k;
            if (!k) none++;
        }
        for (int i = players; i < table; i++) if (!g.won[i]) none++;
        if (none < 2) { *err = "with fewer than two players still without a win the round is over: there is nothing left to play for"; return false; }
    }
    return true;
}

// Reads the spot (game, flop, players, stacks, bet sizes) from the command line.
bool solveSpecFromArgs(const Args& a, SolveSpec& spec, std::string* err) {
    if (!parseGame(a.str("game", "plo4"), spec.game)) { *err = "unknown game (use plo4, plojack, pineapple or dramaha)"; return false; }
    if (!parsePineMode(a.str("discard", "flop"), spec.pineMode)) { *err = "--discard is flop (after the flop betting), lazy (never) or pre (before the flop)"; return false; }
    if (spec.game != PINEAPPLE) spec.pineMode = PINE_FLOP;
    if (!sideFromArgs(a, (int)a.integer("players", 3), spec.side, err)) return false;
    std::vector<Card> flop;
    if (!parseCards(a.str("flop", ""), flop) || flop.size() != 3) { *err = "give a flop of three different cards, e.g. --flop Th9h2c"; return false; }
    for (int i = 0; i < 3; i++) spec.flop[i] = flop[i];
    spec.tree.players = (int)a.integer("players", 3);
    spec.tree.stack = a.num("stack", 20);
    if (spec.tree.stack <= 0) { *err = "--stack must be positive (antes behind)"; return false; }
    // --ante: what each player has in the pot when the flop comes, in whatever unit --stack and the
    // side-game payout use (big blinds for hold'em: a 2.5 open called by the big blind is --ante 2.75).
    spec.tree.ante = a.num("ante", 1);
    if (spec.tree.ante <= 0) { *err = "--ante must be positive"; return false; }
    if (a.has("range")) {
        if (spec.game != HOLDEM) { *err = "--range is for --game holdem"; return false; }
        const std::vector<std::string> r = splitStr(a.str("range"), ',');
        if ((int)r.size() != spec.tree.players) { *err = "--range needs one percentage per seat in betting order, e.g. --range 60,35"; return false; }
        for (int p = 0; p < spec.tree.players && p < MAX_PLAYERS; p++) {
            const double pct = atof(r[(size_t)p].c_str());
            if (pct < 1 || pct > 100) { *err = "--range percentages run from 1 to 100"; return false; }
            spec.rangePct[p] = pct;
            if (pct < 100) spec.range[p] = topRange(pct);
        }
    }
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

// --showdown-policy for `sgs solve` and `sgs check`: play showdowns on charts re-solved for real
// showdowns (`sgs bj-train --solve`) instead of the random-hands chart.  `keep` owns the charts.
static bool useShowdownPolicy(const Args& a, Engine& e, std::unique_ptr<BJLinePolicy>& keep) {
    if (!a.has("showdown-policy")) return true;
    if (e.spec.game != PLOJACK) { printf("--showdown-policy only applies to the split game (--game plojack)\n"); return false; }
    keep.reset(new BJLinePolicy());
    if (!keep->load(a.str("showdown-policy"))) { printf("cannot read %s (not a showdown hit/stand policy, or damaged)\n", a.str("showdown-policy").c_str()); return false; }
    e.bjLine = keep.get();
    printf("showdowns are played on the re-solved hit/stand charts in %s (they were solved for one table size: use the one that matches)\n",
           a.str("showdown-policy").c_str());
    return true;
}

// Share of hands taking each kind of action at a node, by how often each hand group gets there:
// out = {check or call, fold, smaller bets or raises (under pot), pot-sized and larger}.  Returns false if never reached.
static bool nodeMix(const Engine& e, const Strategy& st, int node, double* out) {
    const Node& nd = e.tree.nodes[(size_t)node];
    double w = 0;
    for (int k = 0; k < 4; k++) out[k] = 0;
    if (nd.type != DECISION) return false;
    for (int b = 0; b < e.nb[nd.street]; b++) {
        const double rw = st.rowWeight[e.rowBase[(size_t)node] + (uint64_t)b];
        w += rw;
        for (int x = 0; x < nd.nact; x++) {
            const char* l = nd.label[x];
            const int kind = l[0] == 'x' || l[0] == 'c' ? 0 : l[0] == 'f' ? 1 : (l[0] == 'a' || atoi(l + 1) >= 100) ? 3 : 2;
            out[kind] += rw * st.prob[nd.offset + (uint64_t)b * nd.nact + (uint64_t)x];
        }
    }
    if (w <= 0) return false;
    for (int k = 0; k < 4; k++) out[k] /= w;
    return true;
}

// --csv file: one line per solve with the numbers a sweep compares (tools/sweep.py reads them).
static void writeSolveCsv(const Args& a, const Engine& e, const Strategy& st, uint64_t iters, int threads) {
    const std::string path = a.str("csv");
    bool fresh = true;
    { std::ifstream in(path); fresh = !in.good() || in.peek() == EOF; }
    FILE* f = fopen(path.c_str(), "a");
    if (!f) { printf("cannot write %s\n", path.c_str()); return; }
    if (fresh)
        fprintf(f, "tag,game,flop,players,each_in_pot,behind,ranges_pct,side,payout,table,won,deals,"
                   "first_check,first_bet_small,first_bet_pot,last_check,last_bet_small,last_bet_pot,"
                   "vs_pot_bet_fold,vs_pot_bet_call,vs_pot_bet_raise,result_by_seat,largest_gain,gain_noise\n");
    const SolveSpec& sp = e.spec;
    const int n = sp.tree.players;
    std::string ranges, won, evs, checks;
    char b[64];
    for (int p = 0; p < n; p++) { snprintf(b, sizeof b, "%s%.4g", p ? " " : "", sp.rangePct[p]); ranges += b; }
    const int nt = sp.side.table > n ? sp.side.table : n;
    for (int i = 0; i < nt; i++) won += (i == n ? " | " : i ? " " : "") + std::to_string(sp.side.won[i]);
    double root[4], last[4] = {0, 0, 0, 0}, vs[4] = {0, 0, 0, 0};
    nodeMix(e, st, 0, root);
    for (int i = 0; i < n - 1; i++) checks += i ? "/x" : "x";  // checked round to the last seat
    const int lastNode = e.tree.walk(checks), vsNode = e.tree.walk("b100");
    const bool haveLast = lastNode >= 0 && nodeMix(e, st, lastNode, last), haveVs = vsNode >= 0 && nodeMix(e, st, vsNode, vs);
    const std::vector<float>* seats[MAX_PLAYERS];
    for (int p = 0; p < MAX_PLAYERS; p++) seats[p] = &st.prob;
    double ev[MAX_PLAYERS] = {0};
    e.simulate(seats, nullptr, (uint64_t)a.num("csv-sim", 1000000), 9, ev, threads);
    for (int p = 0; p < n; p++) { snprintf(b, sizeof b, "%s%+.4f", p ? " " : "", ev[p]); evs += b; }
    double gain = -1, noise = -1;
    if (a.has("csv-check")) {
        const uint64_t q = (uint64_t)a.num("csv-check", 1000000);
        const Engine::CheckResult cr = e.check(st, q, q, threads);
        gain = cr.worst;
        noise = 2 * cr.worstSE;
    }
    fprintf(f, "%s,%s,%s,%d,%g,%g,%s,%s,%g,%d,%s,%llu,%.4f,%.4f,%.4f,", a.str("tag", "").c_str(), gameName(sp.game), cardsStr(sp.flop, 3).c_str(), n, sp.tree.ante,
            sp.tree.stack, ranges.c_str(), sp.side.on() ? (sp.side.kind == SIDE_NIT ? "nit" : sp.side.scoring == SQUID_RISING ? "squid-rising" : sp.side.scoring == SQUID_DOUBLING ? "squid-doubling" : "squid") : "none", sp.side.on() ? sp.side.val : 0.0, nt, won.c_str(),
            (unsigned long long)iters, root[0], root[2], root[3]);
    if (haveLast) fprintf(f, "%.4f,%.4f,%.4f,", last[0], last[2], last[3]); else fprintf(f, ",,,");
    if (haveVs) fprintf(f, "%.4f,%.4f,%.4f,", vs[1], vs[0], vs[2] + vs[3]); else fprintf(f, ",,,");
    fprintf(f, "%s,%.4f,%.4f\n", evs.c_str(), gain, noise);
    fclose(f);
    printf("added a line to %s\n", path.c_str());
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
    std::unique_ptr<BJLinePolicy> linePol;
    if (!useShowdownPolicy(a, e, linePol)) return 1;
    printf("%s bomb pot on %s: %s\n", gameTitle(spec).c_str(), cardsStr(spec.flop, 3).c_str(), spec.tree.describe().c_str());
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
    // --float keeps the 32-bit file and --bytes the unpacked 8-bit one; the default is 8-bit and packed.
    const Engine::SolveFormat fmt = a.has("float") ? Engine::SOLVE_FLOAT32 : a.has("bytes") ? Engine::SOLVE_BYTES : Engine::SOLVE_PACKED;
    if (!e.save(st, out, fmt)) { printf("cannot write %s\n", out.c_str()); return 1; }
    printf("saved %s\n\n", out.c_str());
    printf("%s", e.describeNode(st, 0, {}, -1, -1).c_str());
    if (a.has("csv")) writeSolveCsv(a, e, st, iters, threads);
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
    if (spec.game == HOLDEM && a.has("range")) {  // ranges are not stored in the file
        const std::vector<std::string> r = splitStr(a.str("range"), ',');
        for (int p = 0; p < spec.tree.players && p < (int)r.size(); p++) {
            spec.rangePct[p] = atof(r[(size_t)p].c_str());
            if (spec.rangePct[p] >= 1 && spec.rangePct[p] < 100) spec.range[p] = topRange(spec.rangePct[p]);
        }
    }
    // --on-flop plays the stored strategy on another flop: same betting tree, hand groups rebuilt
    // for that flop.  For measuring how well one flop's solution carries over to another.
    if (a.has("on-flop")) {
        std::vector<Card> flop;
        if (!parseCards(a.str("on-flop"), flop) || flop.size() != 3) { printf("--on-flop needs three different cards, e.g. --on-flop Kd7s2h\n"); return false; }
        for (int i = 0; i < 3; i++) spec.flop[i] = flop[i];
    }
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
    if (!parseCards(a.str("hand", ""), hand) || !handSizeFits(e.spec, hand.size())) { printf("%s\n", handSizeHelp(e.spec)); return 1; }
    if (!parseCards(a.str("turn", ""), tc) || tc.size() > 1 || !parseCards(a.str("river", ""), rc) || rc.size() > 1) { printf("bad --turn / --river\n"); return 1; }
    printf("%s bomb pot, flop %s, %s, %llu deals\n", gameTitle(e.spec).c_str(), cardsStr(e.spec.flop, 3).c_str(),
           e.spec.tree.describe().c_str(), (unsigned long long)st.iterations);
    printf("%s", e.describeNode(st, node, hand, tc.empty() ? -1 : tc[0], rc.empty() ? -1 : rc[0]).c_str());
    return 0;
}

// `sgs bj-ev --solve a.bin[,b.bin,...]`: the hit/stand chart against the showdowns a solved strategy
// reaches.  Several solves of the same game, table size and betting tree (other flops) are added up.
// Split-game solves of one table size, loaded together so that deals can be taken from them in turn.
namespace {
struct LoadedSolves {
    std::vector<std::unique_ptr<Engine>> engines;
    std::vector<Strategy> strategies;
    std::vector<ShowdownSource> src;
    int players = 0;
    std::string tree, flops;
};
bool loadSplitSolves(const Args& a, LoadedSolves& out) {
    const std::vector<std::string> paths = splitStr(a.str("solve", ""), ',');
    if (paths.empty() || paths[0].empty()) { printf("--solve needs one or more solve files, separated by commas\n"); return false; }
    out.strategies.resize(paths.size());
    for (size_t i = 0; i < paths.size(); i++) {
        SolveSpec spec;
        if (!Engine::loadSpec(paths[i], spec)) { printf("cannot read %s\n", paths[i].c_str()); return false; }
        if (spec.game != PLOJACK) { printf("%s is a PLO4 solve; hit/stand only exists in the split game (--game plojack)\n", paths[i].c_str()); return false; }
        out.engines.emplace_back(new Engine());
        Engine& e = *out.engines.back();
        std::string err;
        if (!e.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threadArg(a), &err, false)) { printf("error: %s\n", err.c_str()); return false; }
        if (!e.load(out.strategies[i], paths[i])) { printf("%s is damaged or does not match this build\n", paths[i].c_str()); return false; }
        const std::string desc = spec.tree.describe() + (spec.bjButtonFirst ? "" : ", button hits or stands last");
        if (i == 0) { out.players = spec.tree.players; out.tree = desc; }
        else if (desc != out.tree) { printf("%s was solved with a different table size or betting tree than %s; they cannot be used together\n", paths[i].c_str(), paths[0].c_str()); return false; }
        out.flops += (i ? " " : "") + cardsStr(spec.flop, 3);
    }
    for (size_t i = 0; i < paths.size(); i++) out.src.push_back({out.engines[i].get(), &out.strategies[i].prob});
    return true;
}
}  // namespace

// `sgs bj-train --solve a.bin,b.bin`: the hit/stand phase re-solved on the showdowns those stored
// betting strategies reach.  --iters is deals per solve.
int cmdBjShowdownTrain(const Args& a) {
    const uint64_t iters = (uint64_t)a.num("iters", 20000000);
    if (iters < 1000) { printf("--iters must be at least 1000 (deals per solve)\n"); return 1; }
    if (!a.has("out")) { printf("--out is required with --solve (data/bj_policy.bin is the random-hands chart and is not overwritten)\n"); return 1; }
    LoadedSolves ls;
    if (!loadSplitSolves(a, ls)) return 1;
    BJLinePolicy pol;
    const double t0 = nowSec();
    trainShowdownBJ(ls.src, pol, nullptr, -1, iters * ls.src.size(), (uint64_t)a.integer("seed", 1), threadArg(a));
    printf("%s bomb pot, %s\n", gameName(PLOJACK), ls.tree.c_str());
    printf("hit/stand re-solved on the showdowns of %zu flop%s (%s): %llu deals each in %.1fs\n", ls.src.size(), ls.src.size() == 1 ? "" : "s",
           ls.flops.c_str(), (unsigned long long)iters, nowSec() - t0);
    if (!pol.save(a.str("out"))) { printf("cannot write %s\n", a.str("out").c_str()); return 1; }
    printf("saved %s\n", a.str("out").c_str());
    return 0;
}

// `sgs bj-check --solve a.bin,b.bin [--showdown-policy file]`: best-response check of a hit/stand
// chart on those showdowns.  Without --showdown-policy the random-hands chart is checked, playing
// the same chart on both lines.
int cmdBjShowdownCheck(const Args& a) {
    const uint64_t iters = (uint64_t)a.num("iters", 4000000);
    if (iters < 1000) { printf("--iters must be at least 1000 (deals per solve)\n"); return 1; }
    LoadedSolves ls;
    if (!loadSplitSolves(a, ls)) return 1;
    std::unique_ptr<BJLinePolicy> pol(new BJLinePolicy());
    const bool resolved = a.has("showdown-policy");
    if (resolved) {
        if (!pol->load(a.str("showdown-policy"))) { printf("cannot read %s (not a showdown hit/stand policy, or damaged)\n", a.str("showdown-policy").c_str()); return 1; }
    } else {
        pol->line[0] = ls.engines[0]->bj;
        pol->line[1] = ls.engines[0]->bj;
    }
    ShowdownChartCheck ck;
    const double t0 = nowSec();
    const uint64_t deals = iters * ls.src.size();
    checkShowdownBJ(ls.src, *pol, deals, deals, (uint64_t)a.integer("seed", 1), threadArg(a), ck, a.has("from-scratch"));
    printf("%s bomb pot, %s\n", gameName(PLOJACK), ls.tree.c_str());
    printf("Best-response check of %s at the showdowns of %zu flop%s (%s):\n%llu deals per flop to train each responder and %llu to compare (%.1fs).\n\n",
           resolved ? "the re-solved showdown charts" : "the random-hands chart", ls.src.size(), ls.src.size() == 1 ? "" : "s", ls.flops.c_str(),
           (unsigned long long)iters, (unsigned long long)iters, nowSec() - t0);
    static const char* LINE[2] = {"nobody bet", "bets went in"};
    std::string tsv = "line\tseat\tshowdowns\tsolved\tbest\tgain\tgain_se\n";
    char buf[200];
    for (int line = 0; line < 2; line++) {
        if (ck.cell[line][0].showdowns < 1) continue;
        printf("%s - share of the blackjack half by hit/stand position, per showdown with a player there:\n", LINE[line]);
        for (int s = 0; s < ck.players; s++) {
            const ShowdownChartCheck::Cell& c = ck.cell[line][s];
            if (c.showdowns < 1) continue;
            printf("  position %d (%.0f showdowns): chart %.3f%%   best responder %.3f%%   gain %+.3f%% of the half (+/- %.3f)\n", s + 1, c.showdowns,
                   100 * c.share(), 100 * (c.share() + c.gain()), 100 * c.gain(), 100 * 2 * c.gainSE());
            snprintf(buf, sizeof buf, "%s\t%d\t%.0f\t%.6f\t%.6f\t%+.6f\t%.6f\n", line ? "bet" : "checked", s + 1, c.showdowns, c.share(),
                     c.share() + c.gain(), c.gain(), c.gainSE());
            tsv += buf;
        }
    }
    printf("\nlargest gain from deviating: %.3f%% of the half (+/- %.3f)\n", 100 * ck.worst, 100 * 2 * ck.worstSE);
    printf("Each responder sees what the chart sees and is one fixed strategy, so this is a lower bound on what a perfect opponent could gain.\n"
           "%s\n", a.has("from-scratch") ? "Responders started from nothing (--from-scratch)." : "Responders started from the chart they were trained against.");
    if (a.has("tsv")) {
        std::ofstream f(a.str("tsv"));
        if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
        f << tsv;
        printf("wrote %s\n", a.str("tsv").c_str());
    }
    return 0;
}

int cmdBjShowdown(const Args& a) {
    const uint64_t iters = (uint64_t)a.num("iters", 4000000);
    if (iters < 1000) { printf("--iters must be at least 1000\n"); return 1; }
    const double sigmas = a.num("sigmas", 4), minDeals = a.num("min-deals", 400);
    const std::vector<std::string> paths = splitStr(a.str("solve", ""), ',');
    if (paths.empty()) { printf("--solve needs one or more solve files, separated by commas\n"); return 1; }
    ShowdownBJ sb;
    int n = 0;
    std::string tree, flops;
    double t0 = nowSec();
    // --showdown-policy: every player is on the charts re-solved for these showdowns (`sgs bj-train --solve`).
    std::unique_ptr<BJLinePolicy> resolved;
    if (a.has("showdown-policy")) {
        resolved.reset(new BJLinePolicy());
        if (!resolved->load(a.str("showdown-policy"))) { printf("cannot read %s (not a showdown hit/stand policy, or damaged)\n", a.str("showdown-policy").c_str()); return 1; }
    }
    // --dump-showdowns writes the showdowns themselves instead of measuring them, so that other
    // code can repeat the measurement (tools/verify_library.py does).
    FILE* dump = nullptr;
    long long dumped = 0;
    if (a.has("dump-showdowns") && !(dump = fopen(a.str("dump-showdowns").c_str(), "w"))) { printf("cannot write %s\n", a.str("dump-showdowns").c_str()); return 1; }
    for (size_t i = 0; i < paths.size(); i++) {
        Engine e;
        Strategy st;
        SolveSpec spec;
        if (!Engine::loadSpec(paths[i], spec)) { printf("cannot read %s\n", paths[i].c_str()); return 1; }
        if (spec.game != PLOJACK) { printf("%s is a PLO4 solve; hit/stand only exists in the split game (--game plojack)\n", paths[i].c_str()); return 1; }
        std::string err;
        if (!e.init(spec, a.str("cache", ""), a.str("policy", "data/bj_policy.bin"), threadArg(a), &err, false)) { printf("error: %s\n", err.c_str()); return 1; }
        if (!e.load(st, paths[i])) { printf("%s is damaged or does not match this build\n", paths[i].c_str()); return 1; }
        const std::string desc = spec.tree.describe() + (spec.bjButtonFirst ? "" : ", button hits or stands last");
        if (i == 0) { n = spec.tree.players; tree = desc; }
        else if (desc != tree) { printf("%s was solved with a different table size or betting tree than %s; they cannot be added up\n", paths[i].c_str(), paths[0].c_str()); return 1; }
        if (dump) {
            dumped += e.dumpShowdowns(st.prob, iters, (uint64_t)a.integer("seed", 1) + i, dump, a.has("dump-detail"));
            continue;
        }
        ShowdownBJ one;
        e.showdownBJ(st.prob, iters, (uint64_t)a.integer("seed", 1) + i, threadArg(a), one, resolved.get(), a.has("after-hit"));
        sb.add(one);
        flops += (i ? " " : "") + cardsStr(spec.flop, 3);
    }
    if (dump) {
        fclose(dump);
        printf("wrote %lld showdowns from %zu solve%s (%llu deals each) to %s\n", dumped, paths.size(), paths.size() == 1 ? "" : "s",
               (unsigned long long)iters, a.str("dump-showdowns").c_str());
        return 0;
    }
    printf("%s bomb pot, %s\n", gameName(PLOJACK), tree.c_str());
    printf("%zu flop%s (%s), %llu deals each played with every seat on the solved strategy (%.1fs)\n\n", paths.size(), paths.size() == 1 ? "" : "s",
           flops.c_str(), (unsigned long long)(sb.deals / paths.size()), nowSec() - t0);
    static const char* LINE[2] = {"nobody bet", "bets went in"};
    printf("How the hand ends:\n");
    for (int line = 0; line < 2; line++)
        for (int m = n; m >= 2; m--)
            if (sb.reached[line][m] > 0) printf("  %-13s %d at showdown   %5.1f%%\n", LINE[line], m, 100 * sb.reached[line][m] / (double)sb.deals);
    printf("  everyone but one folds        %5.1f%%\n\n", 100 * (sb.reached[0][1] + sb.reached[1][1]) / (double)sb.deals);
    printf("Two-card blackjack hands, share of players holding each kind:\n  %-26s", "");
    for (int c = 0; c < 4; c++) printf(" %15s", Engine::bjClassName(c) + 3);
    static const char* WHO[3] = {"at showdown, nobody bet", "at showdown, bets went in", "every hand dealt"};
    for (int row : {2, 0, 1}) {
        double tot = 0;
        for (int c = 0; c < 4; c++) tot += sb.startClass[row][c];
        if (tot <= 0) continue;
        printf("\n  %-26s", WHO[row]);
        for (int c = 0; c < 4; c++) printf(" %14.1f%%", 100 * sb.startClass[row][c] / tot);
    }
    if (a.has("after-hit")) {
        // Decisions after a first card: stand now, or one more and then follow the chart.
        printf("\n\n%s at these showdowns, for hands that have taken a card: stand now, or take one more and then\nfollow the chart.  "
               "A situation counts as decided when the two differ by more than %.0f standard errors and it came up at least 200 times.\n",
               resolved ? "The hit/stand charts re-solved for these showdowns (\"the chart\" below)" : "The hit/stand chart", sigmas);
        int disagreements = 0, decided = 0;
        for (int line = 0; line < 2; line++)
            for (int m = n; m >= 2; m--) {
                const BJAfterHitValues& v = sb.after[line][m];
                if (v.deals == 0) continue;
                const BJActionAudit au = bjAfterHitAudit(v, sigmas);
                printf("\n  %s, %d at showdown (%llu showdowns): %d situations decided, chart plays the better action in %d, the worse in %d; %d too close to call\n",
                       LINE[line], m, (unsigned long long)v.deals, au.decided, au.agree, au.disagree, au.tooClose);
                printf("%s", au.detail.c_str());
                disagreements += au.disagree;
                decided += au.decided;
            }
        printf("\nAll showdowns together, after a card: %d situations decided, the chart plays the worse action in %d of them.\n", decided, disagreements);
        if (a.has("tsv")) {
            std::ofstream f(a.str("tsv"));
            if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
            f << sb.tsvAfterHit();
            printf("wrote %s\n", a.str("tsv").c_str());
        }
        return a.has("strict") && disagreements ? 2 : 0;
    }
    printf("\n\n%s at these showdowns.  Each situation's value of hitting and of standing is measured\n"
           "with the other players on the chart; a situation counts as decided when the two differ by more than\n"
           "%.0f standard errors and it came up at least %.0f times.\n",
           resolved ? "The hit/stand charts re-solved for these showdowns (\"the chart\" below), measured" : "The hit/stand chart", sigmas, minDeals);
    int disagreements = 0, decided = 0;
    double lossSum = 0, playerShowdowns = 0;
    for (int line = 0; line < 2; line++)
        for (int m = n; m >= 2; m--) {
            const BJActionValues& v = sb.values[line][m];
            if (v.deals == 0) continue;
            BJActionAudit au = bjAudit(v, sigmas, minDeals);
            printf("\n  %s, %d at showdown (%llu showdowns): %d situations decided, chart plays the better action in %d, the worse in %d; %d too close to call\n",
                   LINE[line], m, (unsigned long long)v.deals, au.decided, au.agree, au.disagree, au.tooClose);
            printf("%s", au.detail.c_str());
            printf("    given up by the chart in decided situations, %% of the blackjack half per showdown by hit/stand position:");
            for (int s = 0; s < m; s++) {
                printf(" %.3f", 100 * au.lossPerDeal[s]);
                lossSum += au.lossPerDeal[s] * (double)v.deals;
            }
            printf("\n");
            playerShowdowns += (double)m * (double)v.deals;
            disagreements += au.disagree;
            decided += au.decided;
        }
    if (playerShowdowns > 0)
        printf("\nAll showdowns together: %d situations decided, the chart plays the worse action in %d of them; a player following the chart\n"
               "gives up %.4f%% of the blackjack half per showdown in decided situations.\n", decided, disagreements, 100 * lossSum / playerShowdowns);
    if (resolved)
        printf("Every player is on the re-solved charts in this measurement: one chart for pots nobody bet into and one for pots\n"
               "with a bet.  The betting strategies are the stored ones, which were solved with the random-hands chart at showdown.\n");
    else
        printf("The other players stay on the chart in this measurement, so it shows where the chart is a poor reply to the hands\n"
               "that really reach showdown, not what a re-solved hit/stand strategy would be (`sgs bj-train --solve` is that).\n");
    if (a.has("tsv")) {
        std::ofstream f(a.str("tsv"));
        if (!f) { printf("cannot write %s\n", a.str("tsv").c_str()); return 1; }
        f << sb.tsv();
        printf("wrote %s\n", a.str("tsv").c_str());
    }
    return a.has("strict") && disagreements ? 2 : 0;
}

// Rewrites a solve file in the packed format and proves the strategy did not change.
int cmdRepack(const Args& a) {
    const std::string in = a.str("solve", ""), out = a.str("out", "");
    if (in.empty() || out.empty()) { printf("usage: sgs repack --solve old.bin --out new.bin  [--bytes for the unpacked 8-bit format]\n"); return 1; }
    if (in == out) { printf("--out must be a different file from --solve (move it into place afterwards)\n"); return 1; }
    const std::string was = Engine::fileFormat(in);
    SolveSpec spec;
    if (was.empty() || !Engine::loadSpec(in, spec)) { printf("cannot read %s as a solve file\n", in.c_str()); return 1; }
    Engine e;
    std::string err;
    if (!e.initShape(spec, &err)) { printf("error: %s\n", err.c_str()); return 1; }
    Strategy st, back;
    if (!e.load(st, in)) { printf("%s is damaged or does not match this build\n", in.c_str()); return 1; }
    if (!e.save(st, out, a.has("bytes") ? Engine::SOLVE_BYTES : Engine::SOLVE_PACKED)) { printf("cannot write %s\n", out.c_str()); return 1; }
    if (!e.load(back, out)) { printf("error: %s does not read back\n", out.c_str()); return 1; }
    // Rows seen in training must come back exactly.  A row never seen carries no information: it
    // reads back as an even split, which the oldest 8-bit files stored rounded to steps of 1/255.
    double worst = 0, worstUnseen = 0;
    uint64_t unseen = 0;
    const bool fromFloat = was == "float32";  // 32-bit input is rounded: weights to 0.1%, probabilities to 1/255
    bool same = back.iterations == st.iterations && back.prob.size() == st.prob.size() && back.rowWeight.size() == st.rowWeight.size();
    for (size_t i = 0; same && i < st.rowWeight.size(); i++) {
        const float x = st.rowWeight[i], y = back.rowWeight[i];
        same = fromFloat ? (x > 0) == (y > 0) && (x <= 0 || std::fabs((double)y / x - 1) < 1e-3) : x == y;
    }
    for (size_t i = 0; same && i < e.tree.nodes.size(); i++) {
        const Node& nd = e.tree.nodes[i];
        if (nd.type != DECISION) continue;
        for (int b = 0; b < e.nb[nd.street]; b++) {
            const bool seen = st.rowWeight[e.rowBase[i] + b] != 0;
            unseen += !seen;
            for (int k = 0; k < nd.nact; k++) {
                const uint64_t at = nd.offset + (uint64_t)b * nd.nact + k;
                const double d = std::fabs((double)st.prob[at] - (double)back.prob[at]);
                if (seen) worst = std::max(worst, d);
                else worstUnseen = std::max(worstUnseen, std::max(d, std::fabs((double)back.prob[at] - (double)(1.f / nd.nact))));
            }
        }
    }
    auto size = [](const std::string& p) { std::ifstream f(p, std::ios::binary | std::ios::ate); return (long long)f.tellg(); };
    printf("%s (%s, %lld bytes) -> %s (%s, %lld bytes)\n", in.c_str(), was.c_str(), size(in), out.c_str(),
           Engine::fileFormat(out).c_str(), size(out));
    if (fromFloat && same && worst <= 1.0 / 255 + 1e-6) {
        printf("rounded to 8 bits: the largest change in any probability is %.5f (one step is %.5f); row weights within 0.1%%\n", worst, 1.0 / 255);
        return 0;
    }
    if (!fromFloat && same && worst == 0 && worstUnseen <= 1.0 / 255 + 1e-6) {
        printf("identical strategy: every row seen in training reads back the same, weights included");
        if (worstUnseen > 0) printf("; the %llu rows never seen were stored rounded and are now an exact even split", (unsigned long long)unseen);
        printf("\n");
        return 0;
    }
    printf("error: the strategy changed (largest difference %.5f); %s should not be used\n", std::max(worst, worstUnseen), out.c_str());
    return 1;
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
    std::unique_ptr<BJLinePolicy> linePol;
    if (!useShowdownPolicy(a, e, linePol)) return 1;
    // The seat results print as they arrive, after a header that needs the baseline: so the
    // baseline line is printed from the first callback.
    printf("%s bomb pot, flop %s, %s\n", gameTitle(e.spec).c_str(), cardsStr(e.spec.flop, 3).c_str(), e.spec.tree.describe().c_str());
    const Engine::CheckResult r = e.check(st, iters, simIters, threads, [&](int seat, const Engine::CheckResult& sofar) {
        if (seat == 0) {
            printf("winnings per hand by seat under the solved strategy (antes): ");
            for (int i = 0; i < n; i++) printf("%+.3f ", sofar.ev[i]);
            printf("\n");
        }
        printf("  %-22s solved %+.3f   best responder %+.3f   gain %+.3f antes (%.1f%% of the starting pot), measured to +/- %.3f\n",
               e.seatName(seat).c_str(), sofar.ev[seat], sofar.best[seat], sofar.gain[seat], 100 * sofar.gain[seat] / n, 2 * sofar.gainSE[seat]);
        fflush(stdout);
    }, 1e300, a.has("from-scratch"));
    const double worst = r.worst;
    printf("largest gain from deviating: %.3f antes per hand (%.1f%% of the starting pot)\n", worst, 100 * worst / n);
    return 0;
}

}  // namespace sg
