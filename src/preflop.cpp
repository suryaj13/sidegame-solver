// `sgs preflop`: no-limit hold'em before the flop, 2 to 6 players, with or without a nit or squid game.
//
// What is solved: the whole preflop betting round (fold, limp or call, raise, re-raise, all-in) for
// every one of the 169 kinds of starting hand, by the same Monte Carlo CFR as the bomb pots.
// What is NOT solved: anything after the flop.  Once the preflop betting is closed the hand is dealt
// out to showdown with no more betting.  So every player who sees the flop gets all of their hand's
// showdown value: calling is worth more here than in a real game, and position after the flop is
// worth nothing.  Read the results as "how the nit game moves preflop play", not as a preflop chart.
#include "args.h"
#include "side.h"
#include "variants.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>

namespace sg {

bool sideFromArgs(const Args& a, int players, SideGame& g, std::string* err);  // solve_cmd.cpp

namespace {

double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const int PF_MAX = 6;
const int PF_ACT = 3;  // fold, call (or check), raise
const int PF_CLASSES = 169;

struct PfSpec {
    int n = 6;
    double stack = 100, sb = 0.5, bb = 1, ante = 0;  // big blinds
    double open = 2.5, threeBet = 3.0, fourBet = 2.3;  // open to 2.5; re-raises as a multiple of the bet faced
    int maxRaises = 4;   // the last one allowed is all-in
    bool limp = true;
    SideGame side;
};

enum { PF_DECISION = 0, PF_FOLD_END = 1, PF_SHOWDOWN = 2 };
struct PfNode {
    uint8_t type = PF_DECISION, player = 0, nact = 0, alive = 0;
    int32_t child[PF_ACT] = {-1, -1, -1};
    char label[PF_ACT][16] = {"", "", ""};
    float pot = 0, contrib[PF_MAX] = {0};
    uint64_t offset = 0;
};

const char* seatNames(int n, int seat) {
    static const char* six[6] = {"UTG", "HJ", "CO", "BTN", "SB", "BB"};
    if (n == 2) return seat == 0 ? "SB/BTN" : "BB";
    return six[6 - n + seat];
}

inline int classOf(int a, int b) {
    const int ra = rankOf(a), rb = rankOf(b), hi = std::max(ra, rb), lo = std::min(ra, rb);
    return suitOf(a) == suitOf(b) ? hi * 13 + lo : lo * 13 + hi;  // pairs on the diagonal, suited below it
}
inline int classCombos(int c) { const int x = c / 13, y = c % 13; return x == y ? 6 : x > y ? 4 : 12; }

struct Preflop {
    PfSpec spec;
    std::vector<PfNode> nodes;
    uint64_t entries = 0;
    float sideD[PF_MAX][PF_MAX] = {};
    bool sideOn = false;

    struct St {
        double contrib[PF_MAX];
        unsigned in, acted;
        double bet;
        int raises, limpers;
    };

    int build(const St& s, int p) {
        const int n = spec.n;
        const int id = (int)nodes.size();
        nodes.emplace_back();
        auto fill = [&](PfNode& nd) {
            nd.alive = (uint8_t)s.in;
            double pot = spec.ante * n;
            for (int i = 0; i < n; i++) { nd.contrib[i] = (float)(s.contrib[i] + spec.ante); pot += s.contrib[i]; }
            nd.pot = (float)pot;
        };
        if (__builtin_popcount(s.in) == 1) { nodes[id].type = PF_FOLD_END; fill(nodes[id]); return id; }
        // Who still has a decision: in the hand, not all-in, and either has not acted since the last raise or owes chips.
        int next = -1;
        for (int k = 0; k < n; k++) {
            const int q = (p + k) % n;
            if (!(s.in >> q & 1) || s.contrib[q] >= spec.stack - 1e-9) continue;
            if (!(s.acted >> q & 1) || s.contrib[q] < s.bet - 1e-9) { next = q; break; }
        }
        if (next < 0) { nodes[id].type = PF_SHOWDOWN; fill(nodes[id]); return id; }
        PfNode nd;
        fill(nd);
        nd.type = PF_DECISION;
        nd.player = (uint8_t)next;
        int kids[PF_ACT];
        const double owe = s.bet - s.contrib[next];
        int na = 0;
        if (owe > 1e-9) {  // fold
            St t = s;
            t.in &= ~(1u << next);
            snprintf(nd.label[na], sizeof nd.label[na], "f");
            nodes[id] = nd;
            kids[na++] = build(t, (next + 1) % n);
        }
        if (owe < 1e-9 || s.raises > 0 || spec.limp) {  // check, call or limp
            St t = s;
            t.contrib[next] = std::min(spec.stack, s.bet);
            t.acted |= 1u << next;
            if (owe > 1e-9 && s.raises == 0) t.limpers++;
            snprintf(nd.label[na], sizeof nd.label[na], owe < 1e-9 ? "x" : "c");
            kids[na++] = build(t, (next + 1) % n);
        }
        // Raise: only if someone else can still respond and the cap allows it.
        int others = 0;
        for (int q = 0; q < n; q++) if (q != next && (s.in >> q & 1) && s.contrib[q] < spec.stack - 1e-9) others++;
        if (s.raises < spec.maxRaises && s.bet < spec.stack - 1e-9 && others > 0) {
            double to = s.raises == 0 ? spec.open * spec.bb + s.limpers * spec.bb : s.raises == 1 ? spec.threeBet * s.bet : spec.fourBet * s.bet;
            if (s.raises + 1 == spec.maxRaises || to > 0.55 * spec.stack) to = spec.stack;
            St t = s;
            t.contrib[next] = to;
            t.bet = to;
            t.raises++;
            t.acted = 1u << next;
            if (to >= spec.stack - 1e-9) snprintf(nd.label[na], sizeof nd.label[na], "allin");
            else snprintf(nd.label[na], sizeof nd.label[na], "r%.3g", to);
            kids[na++] = build(t, (next + 1) % n);
        }
        nd.nact = (uint8_t)na;
        for (int a = 0; a < na; a++) nd.child[a] = kids[a];
        nodes[id] = nd;
        return id;
    }

    void init(const PfSpec& sp) {
        spec = sp;
        nodes.clear();
        St s;
        const int n = spec.n;
        for (int i = 0; i < PF_MAX; i++) s.contrib[i] = 0;
        s.in = (1u << n) - 1;
        s.acted = 0;
        s.raises = 0;
        s.limpers = 0;
        s.bet = spec.bb;
        if (n == 2) { s.contrib[0] = spec.sb; s.contrib[1] = spec.bb; }
        else { s.contrib[n - 2] = spec.sb; s.contrib[n - 1] = spec.bb; }
        build(s, 0);
        entries = 0;
        for (PfNode& nd : nodes) if (nd.type == PF_DECISION) { nd.offset = entries; entries += (uint64_t)PF_CLASSES * nd.nact; }
        sideOn = spec.side.on();
        for (int w = 0; w < PF_MAX; w++) {
            double d[SIDE_MAX_PLAYERS] = {0};
            if (sideOn && w < n) sideDelta(spec.side, n, w, d);
            for (int p = 0; p < PF_MAX; p++) sideD[w][p] = (float)d[p];
        }
    }

    int walk(const std::string& path, std::string* err) const {
        int node = 0;
        if (path.empty()) return 0;
        for (const std::string& tok : splitStr(path, '/')) {
            const PfNode& nd = nodes[(size_t)node];
            int nx = -1;
            for (int a = 0; a < nd.nact; a++) if (tok == nd.label[a] || (tok == "r" && nd.label[a][0] == 'r') || (tok == "c" && !strcmp(nd.label[a], "x"))) nx = nd.child[a];
            if (nd.type != PF_DECISION || nx < 0) {
                if (err) {
                    *err = "cannot take '" + tok + "' here; choices:";
                    for (int a = 0; a < nd.nact; a++) *err += std::string(" ") + nd.label[a];
                }
                return -1;
            }
            node = nx;
        }
        return node;
    }

    struct Deal {
        uint8_t cls[PF_MAX];
        uint16_t rank[PF_MAX];
    };
    void deal(Card* deck, Rng& rng, Deal& d) const {
        const int n = spec.n;
        dealFront(deck, 52, 2 * n + 5, rng);
        const Card* board = deck + 2 * n;
        for (int p = 0; p < n; p++) {
            d.cls[p] = (uint8_t)classOf(deck[2 * p], deck[2 * p + 1]);
            d.rank[p] = holdemRank(deck[2 * p], deck[2 * p + 1], board, 5);
        }
    }
    inline double payoff(const PfNode& nd, const Deal& d, int who) const {
        const int n = spec.n;
        double v;
        int w = -1;
        if (nd.type == PF_FOLD_END) {
            w = __builtin_ctz((unsigned)nd.alive);
            v = w == who ? nd.pot - nd.contrib[who] : -nd.contrib[who];
        } else {
            uint16_t best = 0;
            int cnt = 0;
            for (int p = 0; p < n; p++) {
                if (!(nd.alive >> p & 1)) continue;
                if (d.rank[p] > best) { best = d.rank[p]; cnt = 1; w = p; }
                else if (d.rank[p] == best) cnt++;
            }
            if (cnt != 1) w = -1;
            v = ((nd.alive >> who & 1) && d.rank[who] == best ? nd.pot / cnt : 0.0) - nd.contrib[who];
        }
        return sideOn && w >= 0 ? v + sideD[w][who] : v;
    }

    static inline void match(const float* R, int na, double* sig) {
        double sum = 0;
        for (int a = 0; a < na; a++) { sig[a] = R[a] > 0 ? R[a] : 0; sum += sig[a]; }
        for (int a = 0; a < na; a++) sig[a] = sum > 0 ? sig[a] / sum : 1.0 / na;
    }
    static inline int pick(const double* p, int n, Rng& rng) {
        double u = rng.uniform(), acc = 0;
        for (int a = 0; a < n - 1; a++) { acc += p[a]; if (u < acc) return a; }
        return n - 1;
    }

    struct Ctx {
        std::vector<float>* regret;
        std::vector<double>* strat;
        const std::vector<float>* frozen;  // the other seats' fixed strategy (responder training), or null
        int trav;
        bool accumulate;
        Rng* rng;
        const Deal* d;
    };
    double traverse(Ctx& c, int id) const {
        const PfNode& nd = nodes[(size_t)id];
        if (nd.type != PF_DECISION) return payoff(nd, *c.d, c.trav);
        const int p = nd.player, na = nd.nact;
        const uint64_t off = nd.offset + (uint64_t)c.d->cls[p] * na;
        double sig[PF_ACT];
        if (p == c.trav) {
            float* R = c.regret->data() + off;
            match(R, na, sig);
            double v[PF_ACT], ev = 0;
            for (int a = 0; a < na; a++) { v[a] = traverse(c, nd.child[a]); ev += sig[a] * v[a]; }
            for (int a = 0; a < na; a++) R[a] += (float)(v[a] - ev);
            if (c.frozen && c.accumulate) { double* S = c.strat->data() + off; for (int a = 0; a < na; a++) S[a] += sig[a]; }
            return ev;
        }
        if (c.frozen) { for (int a = 0; a < na; a++) sig[a] = (*c.frozen)[off + a]; }
        else {
            match(c.regret->data() + off, na, sig);
            if (c.accumulate) { double* S = c.strat->data() + off; for (int a = 0; a < na; a++) S[a] += sig[a]; }
        }
        return traverse(c, nd.child[pick(sig, na, *c.rng)]);
    }

    // Self-play (frozen == nullptr), or one seat learning against `frozen`.  Returns the average strategy.
    std::vector<float> train(uint64_t iters, int threads, uint64_t seed, const std::vector<float>* frozen, int devSeat) const {
        std::vector<float> regret(entries, 0.f);
        std::vector<double> strat(entries, 0.0);
        // A responder starts from the strategy it is checking (regrets of 50 big blinds times that
        // strategy, and one visit of it), so a row moves away only as evidence against it builds up.
        // Starting from nothing, a short check could not re-learn a big tree and reported losses.
        if (frozen) for (uint64_t i = 0; i < entries; i++) { regret[i] = 50.f * (*frozen)[i]; strat[i] = (*frozen)[i]; }
        auto worker = [&](int tid) {
            Rng rng(seed * 6364136223846793005ULL + (uint64_t)tid * 1442695040888963407ULL + 7);
            Card deck[52];
            for (int i = 0; i < 52; i++) deck[i] = (Card)i;
            Deal d;
            Ctx c = {&regret, &strat, frozen, 0, false, &rng, &d};
            const uint64_t per = iters / (uint64_t)threads, warm = per / 10;
            for (uint64_t i = 0; i < per; i++) {
                deal(deck, rng, d);
                c.accumulate = i >= warm;
                if (frozen) { c.trav = devSeat; traverse(c, 0); }
                else for (int p = 0; p < spec.n; p++) { c.trav = p; traverse(c, 0); }
            }
        };
        std::vector<std::thread> th;
        for (int t = 1; t < threads; t++) th.emplace_back(worker, t);
        worker(0);
        for (auto& t : th) t.join();
        std::vector<float> out(entries);
        for (const PfNode& nd : nodes) {
            if (nd.type != PF_DECISION) continue;
            for (int b = 0; b < PF_CLASSES; b++) {
                const uint64_t o = nd.offset + (uint64_t)b * nd.nact;
                double sum = 0;
                for (int a = 0; a < nd.nact; a++) sum += strat[o + a];
                for (int a = 0; a < nd.nact; a++) {
                    // A row the responder never reached keeps the strategy it was checking.
                    out[o + a] = sum > 0 ? (float)(strat[o + a] / sum) : frozen ? (*frozen)[o + a] : 1.f / nd.nact;
                }
            }
        }
        return out;
    }

    struct Stats {
        double ev[PF_MAX] = {0}, vpip[PF_MAX] = {0}, pfr[PF_MAX] = {0}, limp[PF_MAX] = {0}, scoop[PF_MAX] = {0};
        double sawFlop = 0, foldedOut = 0, avgPot = 0;
        uint64_t n = 0;
    };
    // Plays `iters` hands with seat i on seatStrat[i].  The same seed gives the same cards.
    Stats simulate(const std::vector<float>* const* seatStrat, uint64_t iters, uint64_t seed, int threads) const {
        std::vector<Stats> acc((size_t)threads);
        auto worker = [&](int tid) {
            Stats& s = acc[(size_t)tid];
            Card deck[52];
            for (int i = 0; i < 52; i++) deck[i] = (Card)i;
            Deal d;
            for (uint64_t it = (uint64_t)tid; it < iters; it += (uint64_t)threads) {
                Rng rng(seed * 0x9E3779B97F4A7C15ULL + it * 2654435761ULL + 3);
                deal(deck, rng, d);
                int id = 0;
                unsigned vp = 0, pr = 0, lp = 0;
                bool raised = false;
                for (;;) {
                    const PfNode& nd = nodes[(size_t)id];
                    if (nd.type != PF_DECISION) break;
                    const float* p = seatStrat[nd.player]->data() + nd.offset + (uint64_t)d.cls[nd.player] * nd.nact;
                    double sig[PF_ACT];
                    for (int a = 0; a < nd.nact; a++) sig[a] = p[a];
                    const int a = pick(sig, nd.nact, rng);
                    const char* lab = nd.label[a];
                    if (lab[0] == 'c') { vp |= 1u << nd.player; if (!raised) lp |= 1u << nd.player; }
                    if (lab[0] == 'r' || lab[0] == 'a') { vp |= 1u << nd.player; pr |= 1u << nd.player; raised = true; }
                    id = nd.child[a];
                }
                const PfNode& nd = nodes[(size_t)id];
                for (int q = 0; q < spec.n; q++) {
                    s.ev[q] += payoff(nd, d, q);
                    s.vpip[q] += vp >> q & 1;
                    s.pfr[q] += pr >> q & 1;
                    s.limp[q] += lp >> q & 1;
                }
                if (nd.type == PF_FOLD_END) { s.foldedOut++; s.scoop[__builtin_ctz((unsigned)nd.alive)]++; }
                else {
                    s.sawFlop += __builtin_popcount(nd.alive);
                    uint16_t best = 0; int cnt = 0, w = -1;
                    for (int q = 0; q < spec.n; q++) if (nd.alive >> q & 1) { if (d.rank[q] > best) { best = d.rank[q]; cnt = 1; w = q; } else if (d.rank[q] == best) cnt++; }
                    if (cnt == 1) s.scoop[w]++;
                }
                s.avgPot += nd.pot;
                s.n++;
            }
        };
        std::vector<std::thread> th;
        for (int t = 1; t < threads; t++) th.emplace_back(worker, t);
        worker(0);
        for (auto& t : th) t.join();
        Stats r;
        for (const Stats& s : acc) {
            for (int q = 0; q < PF_MAX; q++) { r.ev[q] += s.ev[q]; r.vpip[q] += s.vpip[q]; r.pfr[q] += s.pfr[q]; r.limp[q] += s.limp[q]; r.scoop[q] += s.scoop[q]; }
            r.sawFlop += s.sawFlop; r.foldedOut += s.foldedOut; r.avgPot += s.avgPot; r.n += s.n;
        }
        const double inv = 1.0 / (double)r.n;
        for (int q = 0; q < PF_MAX; q++) { r.ev[q] *= inv; r.vpip[q] *= inv; r.pfr[q] *= inv; r.limp[q] *= inv; r.scoop[q] *= inv; }
        r.sawFlop *= inv; r.foldedOut *= inv; r.avgPot *= inv;
        return r;
    }

    // Share of hands (by combinations) taking each action at a node.
    void mix(const std::vector<float>& st, int node, double* out) const {
        const PfNode& nd = nodes[(size_t)node];
        for (int a = 0; a < PF_ACT; a++) out[a] = 0;
        for (int b = 0; b < PF_CLASSES; b++)
            for (int a = 0; a < nd.nact; a++) out[a] += classCombos(b) / 1326.0 * st[nd.offset + (uint64_t)b * nd.nact + (uint64_t)a];
    }
    std::string grid(const std::vector<float>& st, int node) const {
        const PfNode& nd = nodes[(size_t)node];
        std::ostringstream o;
        char buf[64];
        o << "  each cell: share of the time the hand does NOT fold (pairs on the diagonal, suited above it, offsuit below)\n     ";
        for (int c = 12; c >= 0; c--) { snprintf(buf, sizeof buf, "%4c", RANK_CHARS[c]); o << buf; }
        o << "\n";
        int fold = -1;
        for (int a = 0; a < nd.nact; a++) if (nd.label[a][0] == 'f') fold = a;
        for (int r = 12; r >= 0; r--) {
            snprintf(buf, sizeof buf, "  %c  ", RANK_CHARS[r]);
            o << buf;
            for (int c = 12; c >= 0; c--) {
                const int cls = r == c ? r * 13 + r : r > c ? r * 13 + c : r * 13 + c;  // row above column: suited; below: offsuit
                const float f = fold < 0 ? 0.f : st[nd.offset + (uint64_t)cls * nd.nact + (uint64_t)fold];
                snprintf(buf, sizeof buf, "%4.0f", 100 * (1 - f));
                o << buf;
            }
            o << "\n";
        }
        return o.str();
    }
};

}  // namespace

bool preflopSpecFromArgs(const Args& a, PfSpec& sp, std::string* err) {
    sp.n = (int)a.integer("players", 6);
    if (sp.n < 2 || sp.n > PF_MAX) { *err = "--players must be 2 to 6"; return false; }
    sp.stack = a.num("stack", 100);
    sp.ante = a.num("ante", 0);
    sp.open = a.num("open", 2.5);
    sp.limp = !a.has("no-limp");
    // Four raises (open, 3-bet, 4-bet, all-in) up to four players; three from five, where the tree is otherwise too large.
    sp.maxRaises = (int)a.integer("raises", sp.n >= 5 ? 3 : 4);
    if (sp.stack < 5 || sp.stack > 1000 || sp.open < 2 || sp.open > 10 || sp.maxRaises < 1 || sp.maxRaises > 5 || sp.ante < 0) { *err = "bad --stack, --open, --raises or --ante"; return false; }
    return sideFromArgs(a, sp.n, sp.side, err);
}

// One line of numbers per seat, for scripts: see tools/sweep.py.
static void writeCsvRow(FILE* f, const Preflop& g, const Preflop::Stats& s, const std::vector<float>& st, double worstGain, uint64_t iters, const std::string& tag) {
    const PfSpec& sp = g.spec;
    for (int q = 0; q < sp.n; q++) {
        // First in: everyone before this seat folded.
        std::string path;
        for (int k = 0; k < q; k++) path += (k ? "/f" : "f");
        double m[PF_ACT] = {0, 0, 0};
        double fiFold = -1, fiLimp = -1, fiRaise = -1;
        const int node = q < sp.n - 1 ? g.walk(path, nullptr) : -1;
        if (node >= 0) {
            g.mix(st, node, m);
            const PfNode& nd = g.nodes[(size_t)node];
            fiFold = fiLimp = fiRaise = 0;
            for (int a2 = 0; a2 < nd.nact; a2++) {
                if (nd.label[a2][0] == 'f') fiFold = m[a2];
                else if (nd.label[a2][0] == 'c') fiLimp = m[a2];
                else fiRaise = m[a2];
            }
        }
        std::string won;
        for (int i = 0; i < sp.n; i++) won += (i ? " " : "") + std::to_string(sp.side.won[i]);
        fprintf(f, "%s,%d,%g,%s,%g,%s,%s,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.3f,%.4f,%llu\n", tag.c_str(), sp.n, sp.stack,
                sp.side.on() ? (sp.side.kind == SIDE_NIT ? "nit" : sp.side.scoring == SQUID_RISING ? "squid-rising" : sp.side.scoring == SQUID_DOUBLING ? "squid-doubling" : "squid") : "none", sp.side.on() ? sp.side.val : 0.0, won.c_str(), seatNames(sp.n, q),
                sp.side.won[q], s.ev[q], s.vpip[q], s.pfr[q], s.limp[q], fiFold, fiLimp, fiRaise, s.scoop[q], s.foldedOut, s.avgPot, worstGain,
                (unsigned long long)iters);
    }
}

int cmdPreflop(const Args& a) {
    PfSpec sp;
    std::string err;
    if (a.has("help") || !preflopSpecFromArgs(a, sp, &err)) {
        if (!err.empty()) printf("%s\n\n", err.c_str());
        printf("sgs preflop - no-limit hold'em before the flop, with or without a nit or squid game\n\n"
               "  sgs preflop --players 6 [--stack 100] [--nit 3 --won 0,0,0,0,0,0] [--iters 20000000]\n"
               "              [--open 2.5] [--no-limp] [--raises 3] [--show f/f/f] [--check-iters N] [--csv file] [--tag name]\n\n"
               "Seats are in preflop order: UTG, HJ, CO, BTN, SB, BB (fewer players drop seats from the front; heads-up is SB/BTN, BB).\n"
               "--won lists pots won this round in that order. Amounts are big blinds.\n"
               "After the preflop betting the hand is dealt to showdown with NO more betting: see the note the command prints.\n");
        return 1;
    }
    const int threads = threadArg(a);
    const uint64_t iters = (uint64_t)a.num("iters", sp.n <= 3 ? 20000000 : 10000000);
    Preflop g;
    g.init(sp);
    int dec = 0;
    for (const PfNode& nd : g.nodes) dec += nd.type == PF_DECISION;
    printf("no-limit hold'em preflop, %d players, %g big blinds each%s%s\n", sp.n, sp.stack, sp.side.on() ? ", with the " : "",
           sp.side.on() ? sideDescribe(sp.side, sp.n).c_str() : "");
    printf("betting: open to %g, re-raise %gx, then %gx, at most %d raises (the last is all-in)%s\n", sp.open, sp.threeBet, sp.fourBet, sp.maxRaises,
           sp.limp ? ", limping allowed" : ", no limping");
    printf("tree: %zu nodes, %d decision points, %llu strategy numbers\n", g.nodes.size(), dec, (unsigned long long)g.entries);
    if (g.entries > 400000000ULL) { printf("that tree is too large to solve here: lower --raises or --players\n"); return 1; }
    fflush(stdout);
    const double t0 = nowSec();
    const std::vector<float> st = g.train(iters, threads, (uint64_t)a.integer("seed", 1), nullptr, -1);
    printf("solved %llu deals in %.1fs\n\n", (unsigned long long)iters, nowSec() - t0);
    const std::vector<float>* seats[PF_MAX];
    for (int q = 0; q < PF_MAX; q++) seats[q] = &st;
    const uint64_t simIters = (uint64_t)a.num("sim", 2000000);
    const Preflop::Stats s = g.simulate(seats, simIters, 11, threads);
    printf("  %-7s %8s %7s %7s %7s | first in (everyone before folded): %6s %6s %6s | %s\n", "seat", "result", "VPIP", "raise", "limp", "fold", "limp", "raise",
           "wins the whole pot");
    for (int q = 0; q < sp.n; q++) {
        std::string path;
        for (int k = 0; k < q; k++) path += (k ? "/f" : "f");
        printf("  %-7s %+8.3f %6.1f%% %6.1f%% %6.1f%% |", seatNames(sp.n, q), s.ev[q], 100 * s.vpip[q], 100 * s.pfr[q], 100 * s.limp[q]);
        if (q < sp.n - 1) {
            double m[PF_ACT];
            const int node = g.walk(path, nullptr);
            g.mix(st, node, m);
            const PfNode& nd = g.nodes[(size_t)node];
            double f = 0, l = 0, r = 0;
            for (int x = 0; x < nd.nact; x++) { if (nd.label[x][0] == 'f') f = m[x]; else if (nd.label[x][0] == 'c') l = m[x]; else r = m[x]; }
            printf("                                    %5.1f%% %5.1f%% %5.1f%% |", 100 * f, 100 * l, 100 * r);
        } else printf("                                    %6s %6s %6s |", "-", "-", "-");
        printf(" %5.1f%%\n", 100 * s.scoop[q]);
    }
    printf("\n  result: big blinds per hand%s. VPIP: puts chips in by choice. %.1f%% of hands end before the flop;\n"
           "  %.2f players see the flop on average; the average pot is %.2f big blinds.\n",
           sp.side.on() ? ", chips plus the change in the seat's side-game prospects" : "", 100 * s.foldedOut, s.sawFlop, s.avgPot);
    double worst = -1;
    if (!a.has("no-check")) {
        const uint64_t ci = (uint64_t)a.num("check-iters", (double)iters / 2);
        worst = 0;
        printf("\n  check: each seat in turn re-learns its play against the others (%llu deals), measured over %llu hands:\n", (unsigned long long)ci,
               (unsigned long long)simIters);
        for (int q = 0; q < sp.n; q++) {
            const std::vector<float> resp = g.train(ci, threads, 100 + (uint64_t)q, &st, q);
            const std::vector<float>* mixed[PF_MAX];
            for (int k = 0; k < PF_MAX; k++) mixed[k] = k == q ? &resp : &st;
            const Preflop::Stats r = g.simulate(mixed, simIters, 11, threads);
            const double gain = r.ev[q] - s.ev[q];
            worst = std::max(worst, gain);
            printf("    %-7s solved %+.3f, responder %+.3f, gain %+.3f big blinds\n", seatNames(sp.n, q), s.ev[q], r.ev[q], gain);
        }
        printf("  largest gain from deviating: %.3f big blinds per hand\n", worst);
    }
    if (a.has("show")) {
        const int node = g.walk(a.str("show") == "1" ? "" : a.str("show"), &err);
        if (node < 0) printf("\n--show: %s\n", err.c_str());
        else if (g.nodes[(size_t)node].type != PF_DECISION) printf("\n--show: the hand is over there\n");
        else {
            const PfNode& nd = g.nodes[(size_t)node];
            double m[PF_ACT];
            g.mix(st, node, m);
            printf("\n%s to act after \"%s\", pot %.2f:", seatNames(sp.n, nd.player), a.str("show") == "1" ? "" : a.str("show").c_str(), nd.pot);
            for (int x = 0; x < nd.nact; x++) printf("  %s %.1f%%", nd.label[x], 100 * m[x]);
            printf("\n%s", g.grid(st, node).c_str());
        }
    }
    if (a.has("csv")) {
        const std::string path = a.str("csv");
        bool fresh = true;
        { std::ifstream in(path); fresh = !in.good() || in.peek() == EOF; }
        FILE* f = fopen(path.c_str(), "a");
        if (!f) { printf("cannot write %s\n", path.c_str()); return 1; }
        if (fresh) fprintf(f, "tag,players,stack_bb,side,payout_bb,won_by_seat,seat,seat_won,result_bb,vpip,raise,limp,first_in_fold,first_in_limp,first_in_raise,wins_whole_pot,ends_preflop,avg_pot_bb,largest_gain_bb,deals\n");
        writeCsvRow(f, g, s, st, worst, iters, a.str("tag", ""));
        fclose(f);
    }
    printf("\nNOT MODELLED: play after the flop. Hands that see a flop are dealt to showdown with no more betting, so calling is\n"
           "worth more here than at a real table and position after the flop is worth nothing. The side game's value assumes\n"
           "later pots go to a random player. Use the differences between runs (payout, who is safe), not the ranges themselves.\n");
    return 0;
}

// For the self-test: solves a small game and returns what is needed to check it.
bool preflopSelfCheck(int players, double nit, const int* won, uint64_t iters, double* vpip, double* ev, double* worstGain, double* evSum) {
    PfSpec sp;
    sp.n = players;
    sp.maxRaises = players >= 5 ? 3 : 4;
    if (nit > 0) { sp.side.kind = SIDE_NIT; sp.side.val = nit; for (int i = 0; i < players; i++) sp.side.won[i] = won ? won[i] : 0; }
    Preflop g;
    g.init(sp);
    const std::vector<float> st = g.train(iters, 2, 1, nullptr, -1);
    const std::vector<float>* seats[PF_MAX];
    for (int q = 0; q < PF_MAX; q++) seats[q] = &st;
    const Preflop::Stats s = g.simulate(seats, 1000000, 11, 2);
    *evSum = 0;
    for (int q = 0; q < players; q++) { vpip[q] = s.vpip[q]; ev[q] = s.ev[q]; *evSum += s.ev[q]; }
    *worstGain = 0;
    for (int q = 0; q < players; q++) {
        const std::vector<float> resp = g.train(iters / 2, 2, 100 + (uint64_t)q, &st, q);
        const std::vector<float>* mixed[PF_MAX];
        for (int k = 0; k < PF_MAX; k++) mixed[k] = k == q ? &resp : &st;
        *worstGain = std::max(*worstGain, g.simulate(mixed, 1000000, 11, 2).ev[q] - s.ev[q]);
    }
    return true;
}

}  // namespace sg
