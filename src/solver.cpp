#include "solver.h"
#include "rangecoder.h"
#include <thread>
#include <atomic>
#include <sstream>
#include <cstdio>
#include <cmath>
#include <sys/stat.h>

namespace sg {

static inline int bjClass(const BJState& s) {
    int t = s.total();
    if (t >= 20) return 0;                 // 20-21
    if (t >= 18) return 1;                 // 18-19
    if (s.soft() || t <= 11) return 2;     // can take a card without busting
    return 3;                              // hard 12-17
}
static const char* BJ_CLASS_NAME[4] = {"bj 20-21", "bj 18-19", "bj free hit", "bj stiff 12-17"};

std::string Engine::seatName(int seat) const {
    char b[48];
    const int n = spec.tree.players;
    snprintf(b, sizeof b, "seat %d%s", seat + 1, seat == 0 ? " (first to act)" : seat == n - 1 ? " (button)" : "");
    return b;
}

bool Engine::init(const SolveSpec& s, const std::string& cacheDir, const std::string& bjPath, int threads,
                  std::string* err, bool verbose) {
    initEval();
    spec = s;
    toyDeals.clear();
    toyCdf.clear();
    if (spec.game != PLO4 && spec.game != PLOJACK && spec.game != PINEAPPLE && spec.game != DRAMAHA && spec.game != HOLDEM) { if (err) *err = "solver games: plo4, plojack, pineapple, dramaha, holdem"; return false; }
    if (spec.pineMode < PINE_FLOP || spec.pineMode > PINE_PRE) { if (err) *err = "unknown pineapple discard rule"; return false; }
    if (spec.tree.players < 2 || spec.tree.players > MAX_PLAYERS) { if (err) *err = "players must be 2-6"; return false; }
    if (spec.flop[0] == spec.flop[1] || spec.flop[0] == spec.flop[2] || spec.flop[1] == spec.flop[2]) {
        if (err) *err = "flop needs three different cards";
        return false;
    }
    if (spec.game == PLOJACK && !bj.load(bjPath)) {
        if (err) *err = "cannot load hit/stand policy '" + bjPath + "' (run `sgs bj-train` first)";
        return false;
    }
    tree.build(spec.tree);
    const int opp = spec.tree.players - 1;
    if (spec.game == HOLDEM) {
        std::vector<float> avg(1326, 0.f);
        for (int p = 0; p < spec.tree.players; p++)
            for (int i = 0; i < 1326; i++) avg[(size_t)i] += (spec.range[p].empty() ? 1.f : spec.range[p][(size_t)i]) / (float)spec.tree.players;
        hold.build(spec.flop, avg, opp, threads);
        setBucketCounts();
        indexTree();
        return true;
    }
    if (spec.game == PINEAPPLE || spec.game == DRAMAHA) {
        // These two are rebuilt every time (about a second for pineapple, several for dramaha); no disk cache yet.
        if (verbose) { printf("building hand groups and the %s rule for %s ...\n", spec.game == DRAMAHA ? "draw" : "discard", cardsStr(spec.flop, 3).c_str()); fflush(stdout); }
        if (spec.game == PINEAPPLE) pine.build(spec.flop, spec.pineMode, opp, threads);
        else dra.build(spec.flop, opp, threads, verbose);
        setBucketCounts();
        indexTree();
        return true;
    }
    // Hand buckets take a second or two to build; pass a cache directory to keep them on disk (36 MB each).
    if (!cacheDir.empty()) mkdir(cacheDir.c_str(), 0755);
    if (cacheDir.empty() || !abs.loadCache(spec.flop, opp, cacheDir)) {
        if (verbose) { printf("building hand buckets for %s ...\n", cardsStr(spec.flop, 3).c_str()); fflush(stdout); }
        abs.build(spec.flop, opp, threads);
        if (!cacheDir.empty()) abs.saveCache(cacheDir);
    }
    setBucketCounts();
    indexTree();
    return true;
}

bool Engine::initShape(const SolveSpec& s, std::string* err) {
    spec = s;
    toyDeals.clear();
    toyCdf.clear();
    if (spec.game != PLO4 && spec.game != PLOJACK && spec.game != PINEAPPLE && spec.game != DRAMAHA && spec.game != HOLDEM) { if (err) *err = "solver games: plo4, plojack, pineapple, dramaha, holdem"; return false; }
    if (spec.pineMode < PINE_FLOP || spec.pineMode > PINE_PRE) { if (err) *err = "unknown pineapple discard rule"; return false; }
    if (spec.tree.players < 2 || spec.tree.players > MAX_PLAYERS) { if (err) *err = "players must be 2-6"; return false; }
    tree.build(spec.tree);
    setBucketCounts();
    indexTree();
    return true;
}

void Engine::setBucketCounts() {
    sideOn = spec.side.on();
    for (int w = 0; w < MAX_PLAYERS; w++) {
        double d[SIDE_MAX_PLAYERS] = {0};
        if (sideOn && w < spec.tree.players) sideDelta(spec.side, spec.side.table > spec.tree.players ? spec.side.table : spec.tree.players, w, d);
        for (int p = 0; p < MAX_PLAYERS; p++) sideD[w][p] = (float)d[p];
    }
    nb[0] = nb[1] = Abstraction::FT_BUCKETS;
    nb[2] = spec.game == PLOJACK ? Abstraction::RIVER_BINS * 4 : Abstraction::RIVER_BINS;
    if (spec.game == PINEAPPLE) {
        nb[0] = nb[1] = PineAbs::FT_BUCKETS;
        nb[2] = PineAbs::RIVER_BINS;
    } else if (spec.game == DRAMAHA) {
        nb[0] = DramahaAbs::FLOP_BUCKETS;
        nb[1] = DramahaAbs::TURN_BUCKETS;
        nb[2] = DramahaAbs::RIVER_BUCKETS;
    }
}

void Engine::indexTree() {
    entries = rows = 0;
    rowBase.assign(tree.nodes.size(), 0);
    for (size_t i = 0; i < tree.nodes.size(); i++) {
        Node& nd = tree.nodes[i];
        if (nd.type != DECISION) continue;
        nd.offset = entries;
        rowBase[i] = rows;
        entries += (uint64_t)nb[nd.street] * nd.nact;
        rows += (uint64_t)nb[nd.street];
    }
    hot.assign(tree.nodes.size(), HotNode());
    for (size_t i = 0; i < tree.nodes.size(); i++) {
        const Node& nd = tree.nodes[i];
        HotNode& h = hot[i];
        h.offset = nd.offset;
        h.type = nd.type;
        h.player = nd.player;
        h.street = nd.street;
        h.nact = nd.nact;
        h.alive = nd.alive;
        h.pot = nd.pot;
        for (int p = 0; p < MAX_PLAYERS; p++) h.contrib[p] = nd.contrib[p];
        for (int a = 0; a < MAX_ACTIONS; a++) {
            int c = a < nd.nact ? nd.child[a] : -1;
            while (c >= 0 && tree.nodes[(size_t)c].type == CHANCE) c = tree.nodes[(size_t)c].child[0];
            h.child[a] = c;
        }
    }
}

bool Engine::initToy(const ToyGame& g, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    spec = SolveSpec();
    spec.game = PLO4;
    spec.tree = g.tree;
    if (g.tree.players < 2 || g.tree.players > MAX_PLAYERS) return fail("players must be 2-6");
    if (g.deals.empty()) return fail("a toy game needs at least one deal");
    double total = 0;
    for (const ToyDeal& d : g.deals) {
        if (!(d.prob > 0)) return fail("every deal needs a positive probability");
        for (int s = 0; s < 3; s++) {
            if (g.nb[s] < 1 || g.nb[s] > 255) return fail("buckets per street must be 1-255");
            for (int p = 0; p < g.tree.players; p++)
                if (d.bucket[s][p] >= g.nb[s]) return fail("a deal names a bucket outside the street's range");
        }
        total += d.prob;
    }
    if (std::fabs(total - 1.0) > 1e-9) return fail("deal probabilities must sum to one");
    toyDeals = g.deals;
    toyCdf.clear();
    double acc = 0;
    for (const ToyDeal& d : toyDeals) toyCdf.push_back(acc += d.prob);
    toyCdf.back() = 2.0;  // rounding can never fall off the end
    tree.build(spec.tree);
    sideOn = false;
    for (int s = 0; s < 3; s++) nb[s] = g.nb[s];
    indexTree();
    return true;
}

void Engine::allocate(Tables& t) const {
    t.regret.assign(entries, 0.f);
    t.strat.assign(entries, 0.0);
}

namespace {

struct Iter {
    const Engine* e;
    Tables* learn;
    const float* frozen;  // the other seats' fixed strategy, or nullptr in self-play
    int trav;
    bool accumulate;
    Rng* rng;
    uint8_t bucket[3][MAX_PLAYERS];
    uint16_t rank[MAX_PLAYERS];
    uint16_t rank2[MAX_PLAYERS];  // dramaha: the draw hand (rank is the Omaha hand)
    BJState bjs[MAX_PLAYERS];
    Card stub[32];
    int nstub;
    // Blackjack playouts of this deal, one per slot (see bjSlot).
    bool bjDone[128];
    float bjShare[128][MAX_PLAYERS];
};

struct Dealer {
    Card live[49];
    explicit Dealer(const Card* flop) {
        int m = 0;
        for (int c = 0; c < 52; c++)
            if (c != flop[0] && c != flop[1] && c != flop[2]) live[m++] = (Card)c;
    }
    void deal(Iter& it) {
        const Engine& e = *it.e;
        const int n = e.spec.tree.players;
        if (!e.toyDeals.empty()) {  // test games: draw one of the listed deals
            const double u = it.rng->uniform();
            const ToyDeal& d = e.toyDeals[(size_t)(std::upper_bound(e.toyCdf.begin(), e.toyCdf.end(), u) - e.toyCdf.begin())];
            memcpy(it.bucket, d.bucket, sizeof it.bucket);
            memcpy(it.rank, d.rank, sizeof it.rank);
            it.nstub = 0;
            return;
        }
        if (e.spec.game == HOLDEM) {
            const HoldemAbs& ha = e.hold;
            int turn, river;
            for (;;) {  // deal until every seat holds a hand its range accepts
                dealFront(live, 49, 2 * n + 2, *it.rng);
                bool ok = true;
                for (int p = 0; p < n && ok; p++) {
                    const std::vector<float>& w = e.spec.range[p];
                    if (!w.empty()) { const float x = w[(size_t)pairId(live[2 * p], live[2 * p + 1])]; ok = x >= 1.f || it.rng->uniform() < x; }
                }
                if (ok) break;
            }
            turn = live[2 * n];
            river = live[2 * n + 1];
            const Card board[5] = {e.spec.flop[0], e.spec.flop[1], e.spec.flop[2], (Card)turn, (Card)river};
            const uint8_t* rb = &ha.riverBin[(size_t)runoutId(turn, river) * 7463];
            for (int p = 0; p < n; p++) {
                const int pid = pairId(live[2 * p], live[2 * p + 1]);
                it.bucket[0][p] = ha.flopBucket[(size_t)pid];
                it.bucket[1][p] = ha.turnBucket[(size_t)turn * 1326 + (size_t)pid];
                it.rank[p] = holdemRank(live[2 * p], live[2 * p + 1], board, 5);
                it.bucket[2][p] = rb[it.rank[p]];
            }
            it.nstub = 0;
            return;
        }
        if (e.spec.game == PINEAPPLE) {
            const PineAbs& pa = e.pine;
            dealFront(live, 49, 3 * n + 2, *it.rng);
            const int turn = live[3 * n], river = live[3 * n + 1];
            const Card board[5] = {e.spec.flop[0], e.spec.flop[1], e.spec.flop[2], (Card)turn, (Card)river};
            const uint8_t* rb = &pa.riverBin[(size_t)runoutId(turn, river) * 7463];
            for (int p = 0; p < n; p++) {
                Card h[3] = {live[3 * p], live[3 * p + 1], live[3 * p + 2]};
                sortCards(h, 3);
                const uint32_t idx = handIndex3(h[0], h[1], h[2]);
                it.bucket[0][p] = pa.flopBucket[idx];
                it.bucket[1][p] = pa.turnBucket[(size_t)turn * NUM_HANDS3 + idx];
                it.rank[p] = pa.showdownRank(h, idx, board, 5);
                it.bucket[2][p] = rb[it.rank[p]];
            }
            it.nstub = 0;
            return;
        }
        if (e.spec.game == DRAMAHA) {
            // Hole cards, turn and river, then the stock the draws come from.  Players draw in
            // betting order; cards thrown away go to the bottom of the stock, so it never runs out.
            const DramahaAbs& da = e.dra;
            dealFront(live, 49, 48, *it.rng);
            const int turn = live[5 * n], river = live[5 * n + 1];
            const int rid = runoutId(turn, river);
            Card stock[49 + 5 * MAX_PLAYERS];
            int sn = 49 - (5 * n + 2), sp = 0;
            memcpy(stock, live + 5 * n + 2, (size_t)sn);
            for (int p = 0; p < n; p++) {
                Card h[5];
                memcpy(h, live + 5 * p, 5);
                sortCards(h, 5);
                DrawOption o;
                const int keep = da.choose(h, &o);
                it.bucket[0][p] = (uint8_t)da.flopBucketOf(o);
                for (int j = 0; j < 5; j++)
                    if (!(keep >> j & 1)) { stock[sn++] = h[j]; h[j] = stock[sp++]; }
                it.rank[p] = da.omahaRank5(h, rid);
                it.rank2[p] = rank5(h);
                it.bucket[1][p] = (uint8_t)da.turnBucket(h, turn);
                it.bucket[2][p] = (uint8_t)da.riverBucket(it.rank[p], it.rank2[p], rid);
            }
            it.nstub = 0;
            return;
        }
        const bool jack = e.spec.game == PLOJACK;
        const int extra = jack ? std::min(49 - 4 * n - 2, 24) : 0;
        dealFront(live, 49, 4 * n + 2 + extra, *it.rng);
        const int turn = live[4 * n], river = live[4 * n + 1];
        Card board[5] = {e.spec.flop[0], e.spec.flop[1], e.spec.flop[2], (Card)turn, (Card)river};
        Triples tri;
        makeTriples(board, 5, tri);
        for (int p = 0; p < n; p++) {
            const Card* h = live + 4 * p;
            uint32_t idx = handIndex4Unsorted(h);
            it.bucket[0][p] = e.abs.flopBucket[idx];
            it.bucket[1][p] = e.abs.turnBucket[(size_t)turn * NUM_HANDS4 + idx];
            if (jack) {
                it.rank[p] = splitHand(h, tri, it.bjs[p]);
                it.bucket[2][p] = (uint8_t)(e.abs.riverB(turn, river, it.rank[p]) * 4 + bjClass(it.bjs[p]));
            } else {
                it.rank[p] = omahaRank(h, 4, tri);
                it.bucket[2][p] = (uint8_t)e.abs.riverB(turn, river, it.rank[p]);
            }
        }
        it.nstub = extra;
        if (extra) memcpy(it.stub, live + 4 * n + 2, (size_t)extra);
        memset(it.bjDone, 0, e.bjLine ? sizeof it.bjDone : sizeof it.bjDone / 2);  // the upper half is only used with bjLine
    }
};

// Where a showdown's blackjack playout is kept within one deal.  Normally one playout per set of
// players still in.  With re-solved showdown charts (Engine::bjLine) the play also depends on whether
// anyone bet, so a pot with a bet gets its own playout: 64 is added to the set.
template <class N>
inline int bjSlot(const Iter& it, const N& nd) {
    const Engine& e = *it.e;
    return nd.alive + (e.bjLine && nd.pot > e.spec.tree.players * e.spec.tree.ante + 1e-6 ? 64 : 0);
}

// Blackjack half for the players still in at showdown (cached per slot within one deal).
inline void ensureBJ(Iter& it, int alive, int slot) {
    if (it.bjDone[slot]) return;
    it.bjDone[slot] = true;
    const int n = it.e->spec.tree.players;
    int order[MAX_PLAYERS];
    const int m = bjOrder((unsigned)alive, n, it.e->spec.bjButtonFirst, order);
    BJState st[MAX_PLAYERS];
    double out[MAX_PLAYERS];
    for (int i = 0; i < m; i++) st[i] = it.bjs[order[i]];
    bjPlayOut(it.e->bjLine ? it.e->bjLine->line[slot >= 64] : it.e->bj, m, st, it.stub, it.nstub, *it.rng, out);
    for (int p = 0; p < n; p++) it.bjShare[slot][p] = 0;
    for (int i = 0; i < m; i++) it.bjShare[slot][order[i]] = (float)out[i];
}

// The one player who takes the whole pot, or -1 if it is shared (a tie, or the two halves of a
// split-pot game going to different players).  Only a scooped pot counts in the nit and squid games.
template <class N>
inline int scooper(Iter& it, const N& nd) {
    const int n = it.e->spec.tree.players;
    if (nd.type == FOLD_END) return __builtin_ctz((unsigned)nd.alive);
    const Game g = it.e->spec.game;
    uint16_t best = 0, dbest = 0;
    int cnt = 0, dcnt = 0, w = -1, dw = -1;
    for (int p = 0; p < n; p++) {
        if (!(nd.alive >> p & 1)) continue;
        if (it.rank[p] > best) { best = it.rank[p]; cnt = 1; w = p; }
        else if (it.rank[p] == best) cnt++;
        if (g == DRAMAHA) {
            if (it.rank2[p] > dbest) { dbest = it.rank2[p]; dcnt = 1; dw = p; }
            else if (it.rank2[p] == dbest) dcnt++;
        }
    }
    if (cnt != 1) return -1;
    if (g == DRAMAHA) return dcnt == 1 && dw == w ? w : -1;
    if (g == PLOJACK) {
        const int slot = bjSlot(it, nd);
        ensureBJ(it, nd.alive, slot);
        return it.bjShare[slot][w] > 0.999f ? w : -1;
    }
    return w;
}

template <class N>
inline double terminalChips(Iter& it, const N& nd, int who) {
    if (!(nd.alive >> who & 1)) return -nd.contrib[who];
    if (nd.type == FOLD_END) return nd.pot - nd.contrib[who];
    const int n = it.e->spec.tree.players;
    uint16_t best = 0;
    int cnt = 0;
    for (int p = 0; p < n; p++) {
        if (!(nd.alive >> p & 1)) continue;
        if (it.rank[p] > best) { best = it.rank[p]; cnt = 1; }
        else if (it.rank[p] == best) cnt++;
    }
    double share = it.rank[who] == best ? 1.0 / cnt : 0.0;
    if (it.e->spec.game == DRAMAHA) {
        uint16_t dbest = 0;
        int dcnt = 0;
        for (int p = 0; p < n; p++) {
            if (!(nd.alive >> p & 1)) continue;
            if (it.rank2[p] > dbest) { dbest = it.rank2[p]; dcnt = 1; }
            else if (it.rank2[p] == dbest) dcnt++;
        }
        share = 0.5 * share + (it.rank2[who] == dbest ? 0.5 / dcnt : 0.0);
    } else if (it.e->spec.game == PLOJACK) {
        const int slot = bjSlot(it, nd);
        ensureBJ(it, nd.alive, slot);
        share = 0.5 * share + 0.5 * it.bjShare[slot][who];
    }
    return share * nd.pot - nd.contrib[who];
}

// Chips won or lost, plus what the result did to the player's side-game prospects.
template <class N>
inline double terminalValue(Iter& it, const N& nd, int who) {
    const double chips = terminalChips(it, nd, who);
    if (!it.e->sideOn) return chips;
    const int w = scooper(it, nd);
    return w < 0 ? chips : chips + it.e->sideD[w][who];
}

inline int sampleAction(const double* p, int n, Rng& rng) {
    double u = rng.uniform(), acc = 0;
    for (int a = 0; a < n - 1; a++) {
        acc += p[a];
        if (u < acc) return a;
    }
    return n - 1;
}

// Regret matching: play each action in proportion to its positive regret, or evenly if none is positive.
inline void regretMatch(const float* R, int na, double* sigma) {
    double sum = 0;
    for (int a = 0; a < na; a++) { sigma[a] = R[a] > 0 ? R[a] : 0; sum += sigma[a]; }
    if (sum > 0) for (int a = 0; a < na; a++) sigma[a] /= sum;
    else for (int a = 0; a < na; a++) sigma[a] = 1.0 / na;
}

// One external-sampling pass for `it.trav`: every action at its own nodes, one sampled action at
// everyone else's.  The other seats' nodes are walked in a loop, so the recursion is only as deep
// as the traverser's own decisions.
double traverse(Iter& it, int nodeId, double ownReach) {
    const HotNode* const nodes = it.e->hot.data();
    double sigma[MAX_ACTIONS];
    for (;;) {
        const HotNode& nd = nodes[nodeId];
        if (nd.type != DECISION) return terminalValue(it, nd, it.trav);
        const int p = nd.player, na = nd.nact;
        const uint64_t off = nd.offset + (uint64_t)it.bucket[nd.street][p] * na;
        // Most of the time here is spent waiting for memory, so ask for the children early.
        for (int a = 0; a < na; a++) __builtin_prefetch(&nodes[nd.child[a]]);
        if (p == it.trav) {
            float* R = it.learn->regret.data() + off;
            // Every child is about to be visited: fetch the strategy rows they will read.
            for (int a = 0; a < na; a++) {
                const HotNode& c = nodes[nd.child[a]];
                if (c.type != DECISION) continue;
                const uint64_t co = c.offset + (uint64_t)it.bucket[c.street][c.player] * c.nact;
                if (c.player == it.trav || !it.frozen) __builtin_prefetch(it.learn->regret.data() + co, 1);
                if (c.player != it.trav) __builtin_prefetch(it.frozen ? (const void*)(it.frozen + co) : (const void*)(it.learn->strat.data() + co), 1);
            }
            regretMatch(R, na, sigma);
            double v[MAX_ACTIONS], ev = 0;
            for (int a = 0; a < na; a++) {
                v[a] = traverse(it, nd.child[a], ownReach * sigma[a]);
                ev += sigma[a] * v[a];
            }
            for (int a = 0; a < na; a++) R[a] += (float)(v[a] - ev);
            if (it.frozen && it.accumulate) {
                double* S = it.learn->strat.data() + off;
                for (int a = 0; a < na; a++) S[a] += ownReach * sigma[a];
            }
            return ev;
        }
        if (it.frozen) {
            const float* fp = it.frozen + off;
            for (int a = 0; a < na; a++) sigma[a] = fp[a];
        } else {
            regretMatch(it.learn->regret.data() + off, na, sigma);
            if (it.accumulate) {
                double* S = it.learn->strat.data() + off;
                for (int a = 0; a < na; a++) S[a] += sigma[a];
            }
        }
        nodeId = nd.child[sampleAction(sigma, na, *it.rng)];
    }
}

}  // namespace

void Engine::train(Tables& t, const std::vector<float>* frozen, int devSeat, uint64_t iters, int threads, uint64_t seed,
                   double warmup, const std::function<void(double)>& progress) const {
    std::atomic<uint64_t> done(0);
    auto worker = [&](int tid) {
        Rng rng(seed * 6364136223846793005ULL + (uint64_t)tid * 1442695040888963407ULL + 99);
        Iter it;
        it.e = this;
        it.learn = &t;
        it.frozen = frozen ? frozen->data() : nullptr;
        it.rng = &rng;
        Dealer dealer(spec.flop);
        const uint64_t per = iters / (uint64_t)threads;
        const uint64_t warm = (uint64_t)(warmup * (double)per);
        const uint64_t chunk = std::max<uint64_t>(1, per / 200);
        for (uint64_t i = 0; i < per; i++) {
            dealer.deal(it);
            it.accumulate = i >= warm;
            if (devSeat >= 0) {
                it.trav = devSeat;
                traverse(it, 0, 1.0);
            } else {
                for (int p = 0; p < spec.tree.players; p++) {
                    it.trav = p;
                    traverse(it, 0, 1.0);
                }
            }
            if ((i + 1) % chunk == 0) {
                uint64_t d = done.fetch_add(chunk) + chunk;
                if (tid == 0 && progress) progress((double)d / (double)(per * (uint64_t)threads));
            }
        }
    };
    std::vector<std::thread> th;
    for (int i = 0; i < threads; i++) th.emplace_back(worker, i);
    for (auto& x : th) x.join();
}

Strategy Engine::finish(const Tables& t, uint64_t iters) const {
    Strategy st;
    st.iterations = iters;
    st.prob.assign(entries, 0.f);
    st.rowWeight.assign(rows, 0.f);
    for (size_t i = 0; i < tree.nodes.size(); i++) {
        const Node& nd = tree.nodes[i];
        if (nd.type != DECISION) continue;
        for (int b = 0; b < nb[nd.street]; b++) {
            const uint64_t off = nd.offset + (uint64_t)b * nd.nact;
            double sum = 0;
            for (int a = 0; a < nd.nact; a++) sum += t.strat[off + a];
            st.rowWeight[rowBase[i] + b] = (float)sum;
            for (int a = 0; a < nd.nact; a++) st.prob[off + a] = sum > 0 ? (float)(t.strat[off + a] / sum) : 1.f / nd.nact;
        }
    }
    return st;
}

void Engine::simulate(const std::vector<float>* const* seatProb, const bool* purify, uint64_t iters, uint64_t seed,
                      double* ev, int threads) const {
    const int n = spec.tree.players;
    if (threads < 1) threads = 1;
    std::vector<std::vector<double>> sums((size_t)threads, std::vector<double>(MAX_PLAYERS, 0.0));
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    auto worker = [&](int tid) {
        Rng rng(seed + (uint64_t)tid * 0x9E3779B97F4A7C15ULL);
        Iter it;
        it.e = this;
        it.learn = nullptr;
        it.frozen = nullptr;
        it.rng = &rng;
        Dealer dealer(spec.flop);
        std::vector<double>& sum = sums[(size_t)tid];
        for (uint64_t i = 0; i < per; i++) {
            dealer.deal(it);
            int cur = 0;
            for (;;) {
                const Node& nd = tree.nodes[cur];
                if (nd.type == CHANCE) { cur = nd.child[0]; continue; }
                if (nd.type != DECISION) break;
                const int p = nd.player;
                const float* fp = seatProb[p]->data() + nd.offset + (uint64_t)it.bucket[nd.street][p] * nd.nact;
                int a;
                if (purify && purify[p]) {
                    a = 0;
                    for (int k = 1; k < nd.nact; k++) if (fp[k] > fp[a]) a = k;
                } else {
                    double sg[MAX_ACTIONS];
                    for (int k = 0; k < nd.nact; k++) sg[k] = fp[k];
                    a = sampleAction(sg, nd.nact, rng);
                }
                cur = nd.child[a];
            }
            const Node& nd = tree.nodes[cur];
            for (int p = 0; p < n; p++) sum[p] += terminalValue(it, nd, p);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    for (int p = 0; p < n; p++) {
        double s = 0;
        for (int t = 0; t < threads; t++) s += sums[(size_t)t][p];
        ev[p] = s / (double)(per * (uint64_t)threads);
    }
}

void Engine::simulatePaired(const std::vector<float>& base, const std::vector<float>& dev, int seat, uint64_t iters, uint64_t seed,
                            int threads, double* evBase, double* evMixed, double* evPure, double* seMixed, double* sePure) const {
    const int n = spec.tree.players;
    if (threads < 1) threads = 1;
    struct Sums { double base[MAX_PLAYERS] = {0}; double mixed = 0, pure = 0, dm2 = 0, dp2 = 0; };
    std::vector<Sums> sums((size_t)threads);
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    auto worker = [&](int tid) {
        // Every deal gets its own random streams, derived from (seed, thread, deal number), so
        // the cards do not depend on how many random numbers the play before them used up.
        Rng cards, acts;
        Iter it;
        it.e = this;
        it.learn = nullptr;
        it.frozen = nullptr;
        it.rng = &cards;
        Dealer dealer(spec.flop);
        Sums& sum = sums[(size_t)tid];
        for (uint64_t i = 0; i < per; i++) {
            const uint64_t key = seed * 0x9E3779B97F4A7C15ULL + (uint64_t)tid * 0xD1B54A32D192ED03ULL + i * 0x8CB92BA72F3D8DD7ULL;
            cards = Rng(key);
            dealer.deal(it);
            double own = 0;  // what `seat` got in the baseline playout of this deal
            for (int variant = 0; variant < 3; variant++) {
                acts = Rng(key + (uint64_t)(variant + 1) * 0x2545F4914F6CDD1DULL);
                int cur = 0;
                for (;;) {
                    const Node& nd = tree.nodes[(size_t)cur];
                    if (nd.type == CHANCE) { cur = nd.child[0]; continue; }
                    if (nd.type != DECISION) break;
                    const int p = nd.player;
                    const std::vector<float>& from = variant > 0 && p == seat ? dev : base;
                    const float* fp = from.data() + nd.offset + (uint64_t)it.bucket[nd.street][p] * nd.nact;
                    int a = 0;
                    if (variant == 2 && p == seat) {
                        for (int k = 1; k < nd.nact; k++) if (fp[k] > fp[a]) a = k;
                    } else {
                        double sg[MAX_ACTIONS];
                        for (int k = 0; k < nd.nact; k++) sg[k] = fp[k];
                        a = sampleAction(sg, nd.nact, acts);
                    }
                    cur = nd.child[a];
                }
                const Node& nd = tree.nodes[(size_t)cur];
                // The blackjack half for a given set of players is played out once per deal and
                // shared by the three variants; seeding it by that set makes it the same playout
                // whichever variant gets there first.
                if (spec.game == PLOJACK && nd.type == SHOWDOWN && !it.bjDone[bjSlot(it, nd)])
                    cards = Rng(key + (uint64_t)(bjSlot(it, nd) + 1) * 0xA24BAED4963EE407ULL);
                if (variant == 0) {
                    for (int p = 0; p < n; p++) {
                        const double v = terminalValue(it, nd, p);
                        sum.base[p] += v;
                        if (p == seat) own = v;
                    }
                } else {
                    const double v = terminalValue(it, nd, seat), d = v - own;
                    (variant == 1 ? sum.mixed : sum.pure) += v;
                    (variant == 1 ? sum.dm2 : sum.dp2) += d * d;
                }
            }
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    const double total = (double)(per * (uint64_t)threads);
    *evMixed = *evPure = 0;
    double dm2 = 0, dp2 = 0;
    for (int p = 0; p < n; p++) evBase[p] = 0;
    for (const Sums& s : sums) {
        for (int p = 0; p < n; p++) evBase[p] += s.base[p] / total;
        *evMixed += s.mixed / total;
        *evPure += s.pure / total;
        dm2 += s.dm2 / total;
        dp2 += s.dp2 / total;
    }
    const double dm = *evMixed - evBase[seat], dp = *evPure - evBase[seat];
    if (seMixed) *seMixed = std::sqrt(std::max(0.0, dm2 - dm * dm) / total);
    if (sePure) *sePure = std::sqrt(std::max(0.0, dp2 - dp * dp) / total);
}

Strategy Engine::responder(const Strategy& st, int seat, uint64_t iters, int threads, bool fromScratch) const {
    Tables dev;
    allocate(dev);
    if (!fromScratch)
        for (size_t i = 0; i < tree.nodes.size(); i++) {
            const Node& nd = tree.nodes[i];
            if (nd.type != DECISION || nd.player != seat) continue;
            const uint64_t end = nd.offset + (uint64_t)nb[nd.street] * nd.nact;
            for (uint64_t k = nd.offset; k < end; k++) {
                dev.regret[k] = (float)(CHECK_START_REGRET * st.prob[k]);
                dev.strat[k] = CHECK_START_VISITS * st.prob[k];
            }
        }
    train(dev, &st.prob, seat, iters, threads, 500 + (uint64_t)seat, 0.1, nullptr);
    return finish(dev, iters);
}

Engine::CheckResult Engine::check(const Strategy& st, uint64_t iters, uint64_t simIters, int threads,
                                  const std::function<void(int, const CheckResult&)>& onSeat, double stopAbove, bool fromScratch) const {
    const int n = spec.tree.players;
    CheckResult r;
    for (int seat = 0; seat < n; seat++) {
        const Strategy ds = responder(st, seat, iters, threads, fromScratch);
        // Every seat is measured on the same deals (same seed), so the baseline is the same each
        // time round; it is recorded from the first.
        double base[MAX_PLAYERS], mixed, pure, seMixed, sePure;
        simulatePaired(st.prob, ds.prob, seat, simIters, 4242, threads, base, &mixed, &pure, &seMixed, &sePure);
        if (seat == 0) for (int p = 0; p < n; p++) r.ev[p] = base[p];
        r.best[seat] = std::max(mixed, pure);
        r.gain[seat] = r.best[seat] - base[seat];
        r.gainSE[seat] = mixed >= pure ? seMixed : sePure;
        if (r.gain[seat] > r.worst) { r.worst = r.gain[seat]; r.worstSE = r.gainSE[seat]; }
        r.seats = seat + 1;
        if (onSeat) onSeat(seat, r);
        if (r.worst > stopAbove) break;
    }
    // With nothing gained anywhere, the noise of "nothing" is the noisiest seat's.
    if (r.worst <= 0) for (int seat = 0; seat < r.seats; seat++) r.worstSE = std::max(r.worstSE, r.gainSE[seat]);
    return r;
}

// Plays the betting of the hand dealt into `it` with every seat on `prob` and returns the node it
// ends on (a showdown, or the fold that ended it).
static inline const Node& playBetting(const Engine& e, const Iter& it, const std::vector<float>& prob, Rng& rng) {
    int cur = 0;
    for (;;) {
        const Node& nd = e.tree.nodes[(size_t)cur];
        if (nd.type == CHANCE) { cur = nd.child[0]; continue; }
        if (nd.type != DECISION) return nd;
        const float* fp = prob.data() + nd.offset + (uint64_t)it.bucket[nd.street][nd.player] * nd.nact;
        double sg[MAX_ACTIONS];
        for (int k = 0; k < nd.nact; k++) sg[k] = fp[k];
        cur = nd.child[sampleAction(sg, nd.nact, rng)];
    }
}
// Line 1 is a pot somebody bet into: any bet makes the pot bigger than the antes.
static inline int showdownLine(const Engine& e, const Node& nd) {
    return nd.pot > e.spec.tree.players * e.spec.tree.ante + 1e-6 ? 1 : 0;
}

const char* Engine::bjClassName(int cls) { return BJ_CLASS_NAME[cls & 3]; }

bool Engine::showdownBJ(const std::vector<float>& prob, uint64_t iters, uint64_t seed, int threads, ShowdownBJ& out,
                        const BJLinePolicy* resolved, bool afterHit) const {
    if (spec.game != PLOJACK || !toyDeals.empty() || prob.size() != entries) return false;
    const int n = spec.tree.players;
    if (threads < 1) threads = 1;
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    std::vector<ShowdownBJ> part((size_t)threads);
    auto worker = [&](int tid) {
        Rng rng(seed * 0x9E3779B97F4A7C15ULL + (uint64_t)tid * 0xD1B54A32D192ED03ULL + 7);
        Rng rngAfter(seed * 0xD6E8FEB86659FD93ULL + (uint64_t)tid * 0x9E3779B97F4A7C15ULL + 4099);  // for the after-a-card playouts only
        Iter it;
        it.e = this;
        it.learn = nullptr;
        it.frozen = nullptr;
        it.rng = &rng;
        Dealer dealer(spec.flop);
        ShowdownBJ& acc = part[(size_t)tid];
        for (uint64_t i = 0; i < per; i++) {
            dealer.deal(it);
            const Node& nd = playBetting(*this, it, prob, rng);
            const int line = showdownLine(*this, nd);
            for (int p = 0; p < n; p++) acc.startClass[2][bjClass(it.bjs[p])] += 1;
            if (nd.type != SHOWDOWN) { acc.reached[line][1] += 1; continue; }
            int order[MAX_PLAYERS];
            const int m = bjOrder(nd.alive, n, spec.bjButtonFirst, order);
            acc.reached[line][m] += 1;
            BJState st[MAX_PLAYERS];
            for (int k = 0; k < m; k++) {
                st[k] = it.bjs[order[k]];
                acc.startClass[line][bjClass(st[k])] += 1;
            }
            const BJPolicy& chart = resolved ? resolved->line[line] : bj;
            bjMeasureDeal(chart, m, st, it.stub, it.nstub, rng, acc.values[line][m]);
            if (afterHit) bjMeasureDealAfterHit(chart, m, st, it.stub, it.nstub, rngAfter, acc.after[line][m]);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    out = ShowdownBJ();
    for (ShowdownBJ& p : part) {
        p.deals = per;
        out.add(p);
    }
    return true;
}

long long Engine::dumpShowdowns(const std::vector<float>& prob, uint64_t deals, uint64_t seed, FILE* out, bool detail) const {
    if (spec.game != PLOJACK || !toyDeals.empty() || prob.size() != entries || !out) return -1;
    const int n = spec.tree.players;
    Rng rng(seed * 0x9E3779B97F4A7C15ULL + 0x5851F42D4C957F2DULL);
    Iter it;
    it.e = this;
    it.learn = nullptr;
    it.frozen = nullptr;
    it.rng = &rng;
    Dealer dealer(spec.flop);
    long long written = 0;
    for (uint64_t i = 0; i < deals; i++) {
        dealer.deal(it);
        const Node& nd = playBetting(*this, it, prob, rng);
        if (nd.type != SHOWDOWN && !detail) continue;
        std::string line = nd.type != SHOWDOWN ? "folded " : showdownLine(*this, nd) ? "bet " : "checked ";
        line += cardsStr(spec.flop, 3) + cardsStr(dealer.live + 4 * n, 2);
        for (int p = 0; p < n; p++) line += " " + ((nd.alive >> p & 1) ? cardsStr(dealer.live + 4 * p, 4) : std::string("-"));
        line += " " + cardsStr(it.stub, it.nstub);
        if (detail) {
            line += " #";
            for (int p = 0; p < n; p++) line += " " + std::to_string((nd.alive >> p & 1) && nd.type == SHOWDOWN ? 1 : 0) + ":" + std::to_string(it.rank[p]) + ":" + std::to_string(it.bjs[p].total());
            if (nd.type == SHOWDOWN) {
                // "@" and then, for the players at showdown in hit/stand order, the two blackjack cards.
                Card board[5] = {spec.flop[0], spec.flop[1], spec.flop[2], dealer.live[4 * n], dealer.live[4 * n + 1]};
                Triples tri;
                makeTriples(board, 5, tri);
                int order[MAX_PLAYERS];
                const int m = bjOrder(nd.alive, n, spec.bjButtonFirst, order);
                line += " @";
                for (int k = 0; k < m; k++) {
                    BJState b;
                    int idx[2];
                    splitHand(dealer.live + 4 * order[k], tri, b, idx);
                    line += " " + std::to_string(order[k]) + ":" + cardStr((Card)idx[0]) + cardStr((Card)idx[1]);
                }
            }
        }
        line += "\n";
        fputs(line.c_str(), out);
        written++;
    }
    return written;
}

static bool usableSources(const std::vector<ShowdownSource>& src) {
    if (src.empty()) return false;
    for (const ShowdownSource& s : src)
        if (!s.e || !s.prob || s.e->spec.game != PLOJACK || !s.e->toyDeals.empty() || s.prob->size() != s.e->entries ||
            s.e->spec.tree.players != src[0].e->spec.tree.players || s.e->spec.bjButtonFirst != src[0].e->spec.bjButtonFirst)
            return false;
    return true;
}

// One showdown reached by playing a source's betting strategy: the hands in hit/stand order.
struct ReachedShowdown {
    int line = 0, m = 0;
    BJState st[MAX_PLAYERS];
};
// Deals the next hand from source `i`, plays the betting, and fills `sd` if it ends in a showdown.
static inline bool nextShowdown(const ShowdownSource& s, Dealer& dealer, Iter& it, Rng& rng, ReachedShowdown& sd) {
    it.e = s.e;
    dealer.deal(it);
    const Node& nd = playBetting(*s.e, it, *s.prob, rng);
    if (nd.type != SHOWDOWN) return false;
    int order[MAX_PLAYERS];
    sd.line = showdownLine(*s.e, nd);
    sd.m = bjOrder(nd.alive, s.e->spec.tree.players, s.e->spec.bjButtonFirst, order);
    for (int k = 0; k < sd.m; k++) sd.st[k] = it.bjs[order[k]];
    return true;
}

bool trainShowdownBJ(const std::vector<ShowdownSource>& src, BJLinePolicy& pol, const BJLinePolicy* frozen, int devSeat,
                     uint64_t deals, uint64_t seed, int threads, double warmup) {
    if (!usableSources(src)) return false;
    if (threads < 1) threads = 1;
    const uint64_t per = std::max<uint64_t>(1, deals / (uint64_t)threads);
    const uint64_t warm = (uint64_t)(warmup * (double)per);
    auto worker = [&](int tid) {
        Rng rng(seed * 0x9E3779B97F4A7C15ULL + (uint64_t)tid * 0xD1B54A32D192ED03ULL + 1009);
        Iter it;
        it.learn = nullptr;
        it.frozen = nullptr;
        it.rng = &rng;
        std::vector<Dealer> dealers;
        for (const ShowdownSource& s : src) dealers.emplace_back(s.e->spec.flop);
        ReachedShowdown sd;
        for (uint64_t i = 0; i < per; i++) {
            const size_t k = (size_t)(i % src.size());
            if (!nextShowdown(src[k], dealers[k], it, rng, sd)) continue;
            bjTrainDeal(pol.line[sd.line], frozen ? &frozen->line[sd.line] : nullptr, devSeat, i >= warm, sd.m, sd.st, it.stub, it.nstub, rng);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    return true;
}

double ShowdownChartCheck::Cell::gain() const {
    if (showdowns <= 0) return 0;
    return std::max(mixed, pure) / showdowns;
}
double ShowdownChartCheck::Cell::gainSE() const {
    if (showdowns < 2) return 0;
    const bool useMixed = mixed >= pure;
    const double m = (useMixed ? mixed : pure) / showdowns, var = (useMixed ? mixed2 : pure2) / showdowns - m * m;
    return var > 0 ? std::sqrt(var / showdowns) : 0;
}

// Starts a responder from the charts it is about to be trained against: its regrets begin at
// `regret` times the chart's own probabilities, so its first strategy is the chart and a situation
// moves away only as evidence builds up, and its average begins with one visit of the chart, so a
// situation it never reaches keeps the chart's play.
static void startFromCharts(BJLinePolicy& dev, const BJLinePolicy& charts, double regret) {
    for (int l = 0; l < 2; l++)
        for (int k = 0; k < BJPolicy::KEYS; k++) {
            const double s = charts.line[l].strat[(size_t)k * 2], h = charts.line[l].strat[(size_t)k * 2 + 1];
            if (s + h <= 0) continue;  // never seen by the charts: both fall back to the same rule of thumb
            const double p = h / (s + h);
            dev.line[l].regret[(size_t)k * 2] = (float)(regret * (1 - p));
            dev.line[l].regret[(size_t)k * 2 + 1] = (float)(regret * p);
            dev.line[l].strat[(size_t)k * 2] = 1 - p;
            dev.line[l].strat[(size_t)k * 2 + 1] = p;
        }
}

bool checkShowdownBJ(const std::vector<ShowdownSource>& src, const BJLinePolicy& pol, uint64_t trainDeals, uint64_t simDeals,
                     uint64_t seed, int threads, ShowdownChartCheck& out, bool fromScratch) {
    if (!usableSources(src)) return false;
    if (threads < 1) threads = 1;
    const int n = src[0].e->spec.tree.players;
    out = ShowdownChartCheck();
    out.players = n;
    // One responder per hit/stand position, each trained against the frozen charts.
    std::vector<BJLinePolicy> dev((size_t)n);
    for (int seat = 0; seat < n; seat++) {
        if (!fromScratch) startFromCharts(dev[(size_t)seat], pol, SHOWDOWN_CHECK_START_REGRET);
        trainShowdownBJ(src, dev[(size_t)seat], &pol, seat, trainDeals, seed + 77 + (uint64_t)seat, threads, 0.1);
    }
    const uint64_t per = std::max<uint64_t>(1, simDeals / (uint64_t)threads);
    std::vector<ShowdownChartCheck> part((size_t)threads);
    auto worker = [&](int tid) {
        Rng rng(seed * 0x9E3779B97F4A7C15ULL + (uint64_t)tid * 0xD1B54A32D192ED03ULL + 2003);
        Iter it;
        it.learn = nullptr;
        it.frozen = nullptr;
        it.rng = &rng;
        std::vector<Dealer> dealers;
        for (const ShowdownSource& s : src) dealers.emplace_back(s.e->spec.flop);
        ReachedShowdown sd;
        ShowdownChartCheck& acc = part[(size_t)tid];
        for (uint64_t i = 0; i < per; i++) {
            const size_t k = (size_t)(i % src.size());
            if (!nextShowdown(src[k], dealers[k], it, rng, sd)) continue;
            const BJPolicy* seats[MAX_PLAYERS];
            bool pure[MAX_PLAYERS] = {false};
            double base[MAX_PLAYERS], alt[MAX_PLAYERS];
            for (int s = 0; s < sd.m; s++) seats[s] = &pol.line[sd.line];
            bjPlayOutSeats(seats, nullptr, sd.m, sd.st, it.stub, it.nstub, rng, base);
            for (int s = 0; s < sd.m; s++) {
                ShowdownChartCheck::Cell& c = acc.cell[sd.line][s];
                c.showdowns += 1;
                c.solved += base[s];
                seats[s] = &dev[(size_t)s].line[sd.line];
                bjPlayOutSeats(seats, nullptr, sd.m, sd.st, it.stub, it.nstub, rng, alt);
                c.mixed += alt[s] - base[s];
                c.mixed2 += (alt[s] - base[s]) * (alt[s] - base[s]);
                pure[s] = true;
                bjPlayOutSeats(seats, pure, sd.m, sd.st, it.stub, it.nstub, rng, alt);
                c.pure += alt[s] - base[s];
                c.pure2 += (alt[s] - base[s]) * (alt[s] - base[s]);
                pure[s] = false;
                seats[s] = &pol.line[sd.line];
            }
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    for (const ShowdownChartCheck& p : part)
        for (int l = 0; l < 2; l++)
            for (int s = 0; s < MAX_PLAYERS; s++) {
                ShowdownChartCheck::Cell& c = out.cell[l][s];
                const ShowdownChartCheck::Cell& q = p.cell[l][s];
                c.showdowns += q.showdowns; c.solved += q.solved;
                c.mixed += q.mixed; c.mixed2 += q.mixed2; c.pure += q.pure; c.pure2 += q.pure2;
            }
    out.deals = per * (uint64_t)threads;
    for (int l = 0; l < 2; l++)
        for (int s = 0; s < n; s++) {
            const ShowdownChartCheck::Cell& c = out.cell[l][s];
            if (c.showdowns < 1) continue;
            if (c.gain() > out.worst) { out.worst = c.gain(); out.worstSE = c.gainSE(); }
        }
    return true;
}

void ShowdownBJ::add(const ShowdownBJ& o) {
    deals += o.deals;
    for (int l = 0; l < 2; l++)
        for (int m = 0; m <= MAX_PLAYERS; m++) {
            reached[l][m] += o.reached[l][m];
            values[l][m].add(o.values[l][m]);
            after[l][m].add(o.after[l][m]);
        }
    for (int l = 0; l < 3; l++) for (int c = 0; c < 4; c++) startClass[l][c] += o.startClass[l][c];
}

// Appends one table's TSV to `out` with the line name in front of every row (and of the header, once).
static void appendWithLine(std::string& out, const std::string& t, int line) {
    size_t pos = 0;
    bool header = true;
    while (pos < t.size()) {
        const size_t eol = t.find('\n', pos);
        const std::string row = t.substr(pos, eol - pos);
        if (header) { if (out.empty()) out = "line\t" + row + "\n"; }
        else out += std::string(line ? "bet" : "checked") + "\t" + row + "\n";
        header = false;
        pos = eol + 1;
    }
}

std::string ShowdownBJ::tsv() const {
    std::string out;
    for (int line = 0; line < 2; line++)
        for (int m = MAX_PLAYERS; m >= 2; m--)
            if (values[line][m].deals != 0) appendWithLine(out, bjActionTsv(values[line][m]), line);
    return out;
}

std::string ShowdownBJ::tsvAfterHit() const {
    std::string out;
    for (int line = 0; line < 2; line++)
        for (int m = MAX_PLAYERS; m >= 2; m--)
            if (after[line][m].deals != 0) appendWithLine(out, bjAfterHitTsv(after[line][m]), line);
    return out;
}

// ------------------------------------------------------------------------------------------------
// Files.
namespace {
struct FileHeader {
    char magic[8];
    int32_t game, players, bjButtonFirst;
    int32_t nSizes[3], maxAgg[3];
    double ante, stack, raiseSize;
    double sizes[3][4];
    uint8_t flop[4];
    uint64_t iterations, entries, rows;
};
}  // namespace

// Rounds one row of probabilities to bytes that sum to exactly 255 (largest remainders get the
// leftover steps), so the row still sums to one when read back as q / 255.
static void quantizeRow(const float* p, int n, uint8_t* q) {
    double sum = 0;
    for (int a = 0; a < n; a++) sum += p[a] > 0 ? p[a] : 0;
    int total = 0;
    double frac[MAX_ACTIONS];
    for (int a = 0; a < n; a++) {
        const double x = sum > 0 ? 255.0 * (p[a] > 0 ? p[a] : 0) / sum : 255.0 / n;
        const int fl = (int)x;
        q[a] = (uint8_t)fl;
        frac[a] = x - fl;
        total += fl;
    }
    for (; total < 255; total++) {
        int best = 0;
        for (int a = 1; a < n; a++) if (frac[a] > frac[best]) best = a;
        q[best]++;
        frac[best] = -1;
    }
}

// Row weights span many orders of magnitude and are only used as "how often was this row seen",
// so the compact format keeps them on a log scale: 16 bits, 512 steps per doubling (0.07% error).
static inline uint16_t packWeight(float w) {
    if (!(w > 0)) return 0;
    double x = (std::log2((double)w) + 64.0) * 512.0;
    return (uint16_t)(1 + (x < 0 ? 0 : x > 65534 ? 65534 : (int)x));
}
static inline float unpackWeight(uint16_t c) {
    return c == 0 ? 0.f : (float)std::exp2(((double)(c - 1) + 0.5) / 512.0 - 64.0);
}

static inline uint64_t fnv1a(const uint8_t* p, size_t n, uint64_t h = 0xcbf29ce484222325ULL) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ULL;
    return h;
}

namespace {
// What the packed format learns as it goes: one adaptive probability per (question, context).
struct PackModel {
    static const int PROB_CTX = 4 * 4 * 5 * 4 * 4;
    uint16_t seen[3][2][2];
    std::vector<uint16_t> hi, lo, prob;
    PackModel() : hi(256 * 256, RC_PROB_INIT), lo(256 * 256, RC_PROB_INIT), prob((size_t)PROB_CTX * 256, RC_PROB_INIT) {
        for (auto& a : seen) for (auto& b : a) for (uint16_t& p : b) p = RC_PROB_INIT;
    }
};

// The packed layout, written once and run in both directions: `c` is a RangeEncoder (w and q are
// read) or a RangeDecoder (w and q are filled in).  w holds one 16-bit weight code per row, q the
// probability bytes of the rows whose weight is not zero, in tree order.
//
// Per row: was it seen (given the row before it and the same hand group at the previous decision
// point of the street); the weight's high byte given the previous seen row's; its low byte given
// the high byte (rows seen a handful of times have only a few possible codes); then each
// probability byte except the last, which is whatever is left of 255.  A probability is coded
// given the number of actions, which action it is, how much of the 255 is still unassigned, how
// often the row was seen, and what the row before it did with the same action.
template <class Coder>
bool codeRows(const Engine& e, Coder& c, std::vector<uint16_t>& w, std::vector<uint8_t>& q, bool decoding) {
    PackModel m;
    size_t qpos = 0;
    uint8_t lastSeen[3][256];
    memset(lastSeen, 1, sizeof lastSeen);
    for (size_t i = 0; i < e.tree.nodes.size(); i++) {
        const Node& nd = e.tree.nodes[i];
        if (nd.type != DECISION) continue;
        const int s = nd.street, na = nd.nact;
        if (na < 2 || na > MAX_ACTIONS) return false;
        int prevSeen = 1, prevHi = 0;
        bool havePrev = false;
        uint8_t prevRow[MAX_ACTIONS] = {0};
        for (int b = 0; b < e.nb[s]; b++) {
            uint16_t& wr = w[e.rowBase[i] + b];
            const int seen = c.bit(m.seen[s][prevSeen][lastSeen[s][b]], wr != 0);
            lastSeen[s][b] = (uint8_t)seen;
            prevSeen = seen;
            if (!seen) { wr = 0; continue; }
            const int hi = c.byte(&m.hi[(size_t)prevHi * 256], wr >> 8);
            const int lo = c.byte(&m.lo[(size_t)hi * 256], wr & 0xFF);
            wr = (uint16_t)(hi << 8 | lo);
            if (wr == 0) return false;  // a seen row cannot have weight code 0
            prevHi = hi;
            if (decoding) q.resize(qpos + (size_t)na);
            if (qpos + (size_t)na > q.size()) return false;
            uint8_t* row = q.data() + qpos;
            qpos += (size_t)na;
            // Weight codes start at 32768 for a row seen once and gain 512 per doubling.
            const int often = hi < 134 ? 0 : hi < 142 ? 1 : hi < 150 ? 2 : 3;
            int left = 255;
            for (int a = 0; a < na - 1; a++) {
                if (left == 0) { row[a] = 0; continue; }
                const int before = !havePrev ? 0 : prevRow[a] == 0 ? 1 : prevRow[a] == 255 ? 2 : 3;
                const int room = left == 255 ? 0 : 1 + (left >> 6);
                const int ctx = ((((na - 2) * 4 + a) * 5 + room) * 4 + often) * 4 + before;
                const int v = c.byte(&m.prob[(size_t)ctx * 256], row[a]);
                if (v > left) return false;
                row[a] = (uint8_t)v;
                left -= v;
            }
            row[na - 1] = (uint8_t)left;
            memcpy(prevRow, row, (size_t)na);
            havePrev = true;
        }
    }
    return decoding || qpos == q.size();
}

struct PackedHeader {
    uint64_t bytes;     // length of the range-coded data that follows
    uint64_t checksum;  // FNV-1a 64 of the weight codes followed by the probability bytes
};
uint64_t rowsChecksum(const std::vector<uint16_t>& w, const std::vector<uint8_t>& q) {
    return fnv1a(q.data(), q.size(), fnv1a((const uint8_t*)w.data(), w.size() * sizeof(uint16_t)));
}
}  // namespace

bool Engine::save(const Strategy& st, const std::string& path, SolveFormat format) const {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    FileHeader h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, format == SOLVE_PACKED ? "SGSOLV5" : format == SOLVE_BYTES ? "SGSOLV4" : "SGSOLV2", 7);
    h.game = spec.game;
    h.players = spec.tree.players;
    // Bit 0: the hit/stand order.  With a side game on: bits 1-18 the pots each seat has won this
    // round (three bits a seat), bits 19-27 the payout in quarter antes, bits 28-30 the table size.  Zero in every older file.
    h.bjButtonFirst = spec.bjButtonFirst ? 1 : 0;
    if (spec.side.on()) {
        for (int i = 0; i < SIDE_MAX_PLAYERS; i++) h.bjButtonFirst |= (std::min(spec.side.won[i], SIDE_MAX_WON) & 7) << (1 + 3 * i);
        h.bjButtonFirst |= ((int)std::lround(spec.side.val * 4) & 0x1FF) << 19;  // up to 127.75
        h.bjButtonFirst |= (spec.side.table & 7) << 28;
    }
    for (int s = 0; s < 3; s++) {
        h.nSizes[s] = (int32_t)std::min<size_t>(4, spec.tree.betSizes[s].size());
        for (int i = 0; i < h.nSizes[s]; i++) h.sizes[s][i] = spec.tree.betSizes[s][i];
        h.maxAgg[s] = spec.tree.maxAggression[s];
    }
    h.ante = spec.tree.ante;
    h.stack = spec.tree.stack;
    h.raiseSize = spec.tree.raiseSize;
    for (int i = 0; i < 3; i++) h.flop[i] = spec.flop[i];
    // The spare byte, 0 in every older file: bits 0-1 the pineapple discard rule, bits 2-3 the side game.
    h.flop[3] = (uint8_t)((spec.game == PINEAPPLE ? spec.pineMode : 0) | ((spec.side.on() ? spec.side.kind : 0) << 2) |
                          ((spec.side.on() && spec.side.kind == SIDE_SQUID ? spec.side.scoring : 0) << 4));  // bits 4-5: squid scoring
    h.iterations = st.iterations;
    h.entries = entries;
    h.rows = rows;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1;
    if (format != SOLVE_FLOAT32) {
        // Row weights first, then the probabilities of the rows that were seen at least once.
        // A row never seen in training holds no information (it reads back as "every action
        // equally often"), and on big tables such rows are half the file or more.
        std::vector<uint16_t> w(rows);
        for (uint64_t i = 0; i < rows; i++) w[i] = packWeight(st.rowWeight[i]);
        std::vector<uint8_t> q;
        q.reserve(entries);
        for (size_t i = 0; i < tree.nodes.size(); i++) {
            const Node& nd = tree.nodes[i];
            if (nd.type != DECISION) continue;
            for (int b = 0; b < nb[nd.street]; b++) {
                if (w[rowBase[i] + b] == 0) continue;
                q.resize(q.size() + nd.nact);
                quantizeRow(st.prob.data() + nd.offset + (uint64_t)b * nd.nact, nd.nact, q.data() + q.size() - nd.nact);
            }
        }
        if (format == SOLVE_PACKED) {
            RangeEncoder enc;
            ok = ok && codeRows(*this, enc, w, q, false);
            enc.finish();
            PackedHeader ph = {enc.out.size(), rowsChecksum(w, q)};
            ok = ok && fwrite(&ph, sizeof ph, 1, f) == 1 && fwrite(enc.out.data(), 1, enc.out.size(), f) == enc.out.size();
        } else {
            ok = ok && fwrite(w.data(), sizeof(uint16_t), w.size(), f) == w.size() && fwrite(q.data(), 1, q.size(), f) == q.size();
        }
    } else {
        ok = ok && fwrite(st.prob.data(), sizeof(float), st.prob.size(), f) == st.prob.size() &&
             fwrite(st.rowWeight.data(), sizeof(float), st.rowWeight.size(), f) == st.rowWeight.size();
    }
    return fclose(f) == 0 && ok;
}

static const char* const SOLVE_MAGICS[4] = {"SGSOLV2", "SGSOLV3", "SGSOLV4", "SGSOLV5"};

std::string Engine::fileFormat(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    char magic[8] = {0};
    const bool ok = fread(magic, 1, 8, f) == 8;
    fclose(f);
    static const char* const names[4] = {"float32", "bytes", "bytes", "packed"};
    for (int i = 0; ok && i < 4; i++) if (memcmp(magic, SOLVE_MAGICS[i], 8) == 0) return names[i];
    return "";
}

bool Engine::loadSpec(const std::string& path, SolveSpec& spec) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    FileHeader h;
    memset(&h, 0, sizeof h);
    bool ok = fread(&h, sizeof h, 1, f) == 1;
    fclose(f);
    bool known = false;
    for (const char* m : SOLVE_MAGICS) known = known || memcmp(h.magic, m, 8) == 0;
    if (!ok || !known) return false;
    if (h.game < 0 || h.game > (int)DRAMAHA || (h.flop[3] & 3) > PINE_PRE || ((h.flop[3] >> 2) & 3) > SIDE_SQUID || (h.flop[3] >> 4) > SQUID_DOUBLING) return false;
    spec.game = (Game)h.game;
    spec.pineMode = h.flop[3] & 3;
    spec.tree.players = h.players;
    spec.bjButtonFirst = (h.bjButtonFirst & 1) != 0;
    spec.side = SideGame();
    spec.side.kind = (h.flop[3] >> 2) & 3;
    spec.side.scoring = h.flop[3] >> 4;
    if (spec.side.kind != SIDE_NONE) {
        for (int i = 0; i < SIDE_MAX_PLAYERS; i++) spec.side.won[i] = (h.bjButtonFirst >> (1 + 3 * i)) & 7;
        spec.side.val = ((h.bjButtonFirst >> 19) & 0x1FF) / 4.0;
        spec.side.table = (h.bjButtonFirst >> 28) & 7;
    }
    for (int s = 0; s < 3; s++) {
        if (h.nSizes[s] < 0 || h.nSizes[s] > 4) return false;
        spec.tree.betSizes[s].assign(h.sizes[s], h.sizes[s] + h.nSizes[s]);
        spec.tree.maxAggression[s] = h.maxAgg[s];
    }
    spec.tree.ante = h.ante;
    spec.tree.stack = h.stack;
    spec.tree.raiseSize = h.raiseSize;
    for (int i = 0; i < 3; i++) spec.flop[i] = h.flop[i];
    return true;
}

bool Engine::load(Strategy& st, const std::string& path) const {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    FileHeader h;
    bool ok = fread(&h, sizeof h, 1, f) == 1 && h.entries == entries && h.rows == rows;
    if (ok) {
        st.iterations = h.iterations;
        st.prob.resize(entries);
        st.rowWeight.resize(rows);
        const bool packed = memcmp(h.magic, "SGSOLV5", 8) == 0;
        if (packed || memcmp(h.magic, "SGSOLV4", 8) == 0) {
            std::vector<uint16_t> w(rows);
            std::vector<uint8_t> q;
            if (packed) {
                // The stated length must be exactly what is left of the file, the data must decode
                // using every byte and no more, and the decoded rows must have the recorded checksum.
                PackedHeader ph;
                std::vector<uint8_t> data;
                ok = fread(&ph, sizeof ph, 1, f) == 1 && ph.bytes <= (uint64_t)3 * (entries + 2 * rows) + 64;
                if (ok) {
                    data.resize(ph.bytes);
                    ok = fread(data.data(), 1, data.size(), f) == data.size() && fgetc(f) == EOF;
                }
                if (ok) {
                    RangeDecoder dec(data.data(), data.size());
                    ok = codeRows(*this, dec, w, q, true) && !dec.overrun() && dec.atEnd() && rowsChecksum(w, q) == ph.checksum;
                }
            } else {
                ok = fread(w.data(), sizeof(uint16_t), rows, f) == rows;
                uint64_t need = 0;
                for (size_t i = 0; ok && i < tree.nodes.size(); i++) {
                    const Node& nd = tree.nodes[i];
                    if (nd.type != DECISION) continue;
                    for (int b = 0; b < nb[nd.street]; b++) if (w[rowBase[i] + b] != 0) need += nd.nact;
                }
                q.resize(ok ? need : 0);
                ok = ok && fread(q.data(), 1, q.size(), f) == q.size() && fgetc(f) == EOF;  // nothing may follow the last row
            }
            size_t qpos = 0;
            for (size_t i = 0; ok && i < tree.nodes.size(); i++) {
                const Node& nd = tree.nodes[i];
                if (nd.type != DECISION) continue;
                for (int b = 0; b < nb[nd.street]; b++) {
                    float* p = st.prob.data() + nd.offset + (uint64_t)b * nd.nact;
                    st.rowWeight[rowBase[i] + b] = unpackWeight(w[rowBase[i] + b]);
                    if (w[rowBase[i] + b] == 0) {
                        for (int a = 0; a < nd.nact; a++) p[a] = 1.f / nd.nact;
                        continue;
                    }
                    for (int a = 0; a < nd.nact; a++) p[a] = (float)q[qpos + a] / 255.f;
                    qpos += nd.nact;
                }
            }
        } else if (memcmp(h.magic, "SGSOLV3", 8) == 0) {
            std::vector<uint8_t> q(entries);
            std::vector<uint16_t> w(rows);
            ok = fread(q.data(), 1, entries, f) == entries && fread(w.data(), sizeof(uint16_t), rows, f) == rows;
            for (uint64_t i = 0; ok && i < entries; i++) st.prob[i] = (float)q[i] / 255.f;
            for (uint64_t i = 0; ok && i < rows; i++) st.rowWeight[i] = unpackWeight(w[i]);
        } else {
            ok = memcmp(h.magic, "SGSOLV2", 8) == 0 && fread(st.prob.data(), sizeof(float), entries, f) == entries &&
                 fread(st.rowWeight.data(), sizeof(float), rows, f) == rows;
        }
    }
    fclose(f);
    return ok;
}

double Engine::rowDisagreement(const Strategy& a, const Strategy& b, int node, int bucket) const {
    const Node& nd = tree.nodes[(size_t)node];
    const uint64_t off = nd.offset + (uint64_t)bucket * nd.nact;
    double d = 0;
    for (int k = 0; k < nd.nact; k++) d += std::fabs((double)a.prob[off + k] - (double)b.prob[off + k]);
    return 0.5 * d;
}

double Engine::disagreement(const Strategy& a, const Strategy& b, int node) const {
    const Node& nd = tree.nodes[(size_t)node];
    if (nd.type != DECISION) return -1;
    double wsum = 0, dsum = 0;
    for (int bk = 0; bk < nb[nd.street]; bk++) {
        const double w = a.rowWeight[rowBase[(size_t)node] + bk];
        wsum += w;
        dsum += w * rowDisagreement(a, b, node, bk);
    }
    return wsum > 0 ? dsum / wsum : -1;
}

// ------------------------------------------------------------------------------------------------
// Reporting.
std::string Engine::bucketLabel(int street, int b) const {
    char buf[96];
    if (spec.game == DRAMAHA) {
        if (street == 0) snprintf(buf, sizeof buf, "%-12s %s", Abstraction::primaryLabel(b / 2).c_str(), (b & 1) ? "draw hand leads" : "Omaha hand leads");
        else if (street == 1) snprintf(buf, sizeof buf, "%-18s %s", DramahaAbs::turnOmahaLabel(b / DramahaAbs::DRAW_CLASSES).c_str(), DramahaAbs::drawClassLabel(b % DramahaAbs::DRAW_CLASSES).c_str());
        else snprintf(buf, sizeof buf, "%-16s %s", Abstraction::riverLabel(b / DramahaAbs::DRAW_CLASSES).c_str(), DramahaAbs::drawClassLabel(b % DramahaAbs::DRAW_CLASSES).c_str());
        return buf;
    }
    if (street < 2) {
        snprintf(buf, sizeof buf, "%-12s %s", Abstraction::primaryLabel(b / 2).c_str(), (b & 1) ? "draw" : "made");
        return buf;
    }
    if (spec.game == PLOJACK) {
        snprintf(buf, sizeof buf, "%-16s %s", Abstraction::riverLabel(b / 4).c_str(), BJ_CLASS_NAME[b & 3]);
        return buf;
    }
    return Abstraction::riverLabel(b);
}

// Pineapple and dramaha: the hand group, and a line or two about what the rule does with the hand.
int Engine::variantBucket(int street, const std::vector<Card>& handIn, int turn, int river, std::string* note) const {
    char buf[256];
    std::vector<Card> hand(handIn);
    sortCards(hand.data(), (int)hand.size());
    const Card board[5] = {spec.flop[0], spec.flop[1], spec.flop[2], (Card)(turn < 0 ? 0 : turn), (Card)(river < 0 ? 0 : river)};
    if (spec.game == HOLDEM) {
        if (hand.size() != 2) return -1;
        const size_t pid = (size_t)pairId(hand[0], hand[1]);
        if (street == 0) return hold.flopBucket[pid];
        if (street == 1) return hold.turnBucket[(size_t)turn * 1326 + pid];
        const uint16_t r = holdemRank(hand[0], hand[1], board, 5);
        if (note) { snprintf(buf, sizeof buf, "your hand makes: %s\n", rankCategory(r)); *note = buf; }
        return hold.riverBin[(size_t)runoutId(turn, river) * 7463 + r];
    }
    if (spec.game == PINEAPPLE) {
        const bool discards = spec.pineMode != PINE_LAZY;
        if (hand.size() == 2) {
            // The third card is already gone.  Any three-card hand the rule cuts down to this
            // pair is in the same group, so find one.
            if (!discards) { if (note) *note = "(lazy pineapple keeps all three cards: give three)\n"; return -1; }
            if (street == 0 && spec.pineMode == PINE_FLOP) { if (note) *note = "(on the flop you still hold three cards: give all three)\n"; return -1; }
            if (street == 2) return pine.riverBin[(size_t)runoutId(turn, river) * 7463 + holdemRank(hand[0], hand[1], board, 5)];
            for (int x = 0; x < 52; x++) {
                if (x == hand[0] || x == hand[1] || x == spec.flop[0] || x == spec.flop[1] || x == spec.flop[2] || x == turn) continue;
                Card h[3] = {hand[0], hand[1], (Card)x};
                sortCards(h, 3);
                const uint32_t idx = handIndex3(h[0], h[1], h[2]);
                if (h[pine.thrown[idx]] != x) continue;
                if (note) *note = "(looked up by the two cards you kept. The card you threw cannot come on the river, which can move a\n hand near the edge of a group into the next one: give all three cards for the exact group)\n";
                return street == 0 ? pine.flopBucket[idx] : pine.turnBucket[(size_t)turn * NUM_HANDS3 + idx];
            }
            if (note) *note = "(the solver's discard rule never ends up with this pair: whatever the third card was, it keeps a different two)\n";
            return -1;
        }
        if (hand.size() != 3) return -1;
        const uint32_t idx = handIndex3(hand[0], hand[1], hand[2]);
        if (note && discards) {
            const int t = pine.thrown[idx];
            snprintf(buf, sizeof buf, "discard rule: throw %s, keep %s%s%s\n", cardStr(hand[t]).c_str(), cardStr(hand[t == 0 ? 1 : 0]).c_str(),
                     cardStr(hand[t == 2 ? 1 : 2]).c_str(), street == 0 && spec.pineMode == PINE_FLOP ? " (after this betting round)" : "");
            *note = buf;
        }
        if (street == 0) return pine.flopBucket[idx];
        if (street == 1) return pine.turnBucket[(size_t)turn * NUM_HANDS3 + idx];
        const uint16_t r = pine.showdownRank(hand.data(), idx, board, 5);
        if (note) { snprintf(buf, sizeof buf, "your hand makes: %s\n", rankCategory(r)); *note += buf; }
        return pine.riverBin[(size_t)runoutId(turn, river) * 7463 + r];
    }
    if (hand.size() != 5) return -1;
    if (street == 0) {
        DrawOption o;
        const int keep = dra.choose(hand.data(), &o);
        if (note) {
            std::string k, th;
            for (int i = 0; i < 5; i++) (keep >> i & 1 ? k : th) += cardStr(hand[i]);
            if (th.empty()) snprintf(buf, sizeof buf, "draw rule: stand pat (after this betting round)\n");
            else if (k.empty()) snprintf(buf, sizeof buf, "draw rule: throw all five (after this betting round)\n");
            else snprintf(buf, sizeof buf, "draw rule: keep %s, throw %s and draw %d (after this betting round)\n", k.c_str(), th.c_str(), 5 - o.kept);
            *note = buf;
        }
        return dra.flopBucketOf(o);
    }
    const uint16_t dr = rank5(hand.data());
    if (street == 1) {
        if (note) { snprintf(buf, sizeof buf, "your draw hand: %s (this is the hand after the draw)\n", rankCategory(dr)); *note = buf; }
        return dra.turnBucket(hand.data(), turn);
    }
    const int rid = runoutId(turn, river);
    const uint16_t om = dra.omahaRank5(hand.data(), rid);
    if (note) { snprintf(buf, sizeof buf, "your Omaha hand: %s; your draw hand: %s\n", rankCategory(om), rankCategory(dr)); *note = buf; }
    return dra.riverBucket(om, dr, rid);
}

int Engine::handBucket(int street, const std::vector<Card>& hand, int turn, int river) const {
    if (spec.game == PINEAPPLE || spec.game == DRAMAHA || spec.game == HOLDEM) {
        if (street < 0 || street > 2) return -1;
        uint64_t used = 0;
        for (int i = 0; i < 3; i++) used |= 1ULL << spec.flop[i];
        if (street >= 1) { if (turn < 0 || (used >> turn & 1)) return -1; used |= 1ULL << turn; }
        if (street == 2) { if (river < 0 || (used >> river & 1)) return -1; used |= 1ULL << river; }
        for (Card c : hand) { if (used >> c & 1) return -1; used |= 1ULL << c; }
        const int b = variantBucket(street, hand, turn, river, nullptr);
        return b == 255 ? -1 : b;
    }
    if (hand.size() != 4 || street < 0 || street > 2) return -1;
    uint64_t used = 0;
    for (int i = 0; i < 3; i++) used |= 1ULL << spec.flop[i];
    if (street >= 1) { if (turn < 0 || (used >> turn & 1)) return -1; used |= 1ULL << turn; }
    if (street == 2) { if (river < 0 || (used >> river & 1)) return -1; used |= 1ULL << river; }
    for (Card c : hand) { if (used >> c & 1) return -1; used |= 1ULL << c; }
    const uint32_t idx = handIndex4Unsorted(hand.data());
    int b;
    if (street == 0) b = abs.flopBucket[idx];
    else if (street == 1) b = abs.turnBucket[(size_t)turn * NUM_HANDS4 + idx];
    else {
        Card board[5] = {spec.flop[0], spec.flop[1], spec.flop[2], (Card)turn, (Card)river};
        Triples tri;
        makeTriples(board, 5, tri);
        BJState bjs;
        const uint16_t r = spec.game == PLOJACK ? splitHand(hand.data(), tri, bjs) : omahaRank(hand.data(), 4, tri);
        b = abs.riverB(turn, river, r);
        if (b != 255 && spec.game == PLOJACK) b = b * 4 + bjClass(bjs);
    }
    return b == 255 ? -1 : b;
}

std::string Engine::describeNode(const Strategy& st, int node, const std::vector<Card>& hand, int turn, int river) const {
    std::ostringstream o;
    const Node& nd = tree.nodes[node];
    static const char* streetName[3] = {"flop", "turn", "river"};
    char buf[256];
    std::string path = tree.pathOf(node);
    o << "path: " << (path.empty() ? "(start of hand)" : path) << "\n";
    if (nd.type != DECISION) {
        snprintf(buf, sizeof buf, "hand over: %s, pot %.2f antes\n", nd.type == FOLD_END ? "everyone else folded" : "showdown", nd.pot);
        o << buf;
        return o.str();
    }
    double toCall = 0;
    for (int p = 0; p < spec.tree.players; p++) toCall = std::max(toCall, (double)nd.contrib[p]);
    toCall -= nd.contrib[nd.player];
    snprintf(buf, sizeof buf, "%s, %s to act, pot %.2f antes", streetName[nd.street], seatName(nd.player).c_str(), nd.pot);
    o << buf;
    if (toCall > 1e-9) { snprintf(buf, sizeof buf, ", %.2f to call", toCall); o << buf; }
    int aliveCnt = __builtin_popcount(nd.alive);
    snprintf(buf, sizeof buf, ", %d players in\n", aliveCnt);
    o << buf;

    int myBucket = -1;
    if ((spec.game == PINEAPPLE || spec.game == DRAMAHA || spec.game == HOLDEM) && !hand.empty()) {
        uint64_t used = 0;
        bool clash = false;
        for (int i = 0; i < 3; i++) used |= 1ULL << spec.flop[i];
        if (nd.street >= 1 && turn >= 0) { clash = clash || (used >> turn & 1); used |= 1ULL << turn; }
        if (nd.street == 2 && river >= 0) { clash = clash || (used >> river & 1); used |= 1ULL << river; }
        for (Card c : hand) { clash = clash || (used >> c & 1); used |= 1ULL << c; }
        if (clash) o << "(that hand shares a card with the board)\n";
        else if ((nd.street >= 1 && turn < 0) || (nd.street == 2 && river < 0)) o << "(give --turn / --river to look this hand up on this street)\n";
        else {
            std::string note;
            myBucket = variantBucket(nd.street, hand, turn, river, &note);
            o << note;
            if (myBucket == 255) { myBucket = -1; if (spec.game == HOLDEM) o << "(that hand is not in any seat's range)\n"; }
        }
    } else if (hand.size() == 4) {
        uint32_t idx = handIndex4Unsorted(hand.data());
        bool clash = false;
        for (Card c : hand) for (int i = 0; i < 3; i++) if (c == spec.flop[i]) clash = true;
        if (clash) o << "(that hand shares a card with the flop)\n";
        else if (nd.street == 0) myBucket = abs.flopBucket[idx];
        else if (nd.street == 1 && turn >= 0) myBucket = abs.turnBucket[(size_t)turn * NUM_HANDS4 + idx];
        else if (nd.street == 2 && turn >= 0 && river >= 0) {
            Card board[5] = {spec.flop[0], spec.flop[1], spec.flop[2], (Card)turn, (Card)river};
            Triples tri;
            makeTriples(board, 5, tri);
            BJState bjs;
            uint16_t r = spec.game == PLOJACK ? splitHand(hand.data(), tri, bjs) : omahaRank(hand.data(), 4, tri);
            myBucket = abs.riverB(turn, river, r);
            if (spec.game == PLOJACK) myBucket = myBucket * 4 + bjClass(bjs);
            snprintf(buf, sizeof buf, "your hand makes: %s", rankCategory(r));
            o << buf;
            if (spec.game == PLOJACK) { snprintf(buf, sizeof buf, ", blackjack hand %s%d", bjs.soft() ? "soft " : "", bjs.total()); o << buf; }
            o << "\n";
        } else o << "(give --turn / --river to look this hand up on this street)\n";
        if (myBucket == 255) { o << "(that hand shares a card with the board)\n"; myBucket = -1; }
    }

    snprintf(buf, sizeof buf, "\n  %-32s", "hand group");
    o << buf;
    for (int a = 0; a < nd.nact; a++) { snprintf(buf, sizeof buf, "%7s", nd.label[a]); o << buf; }
    o << "   seen\n";
    double wtot = 0;
    for (int b = 0; b < nb[nd.street]; b++) wtot += st.rowWeight[rowBase[node] + b];
    double mix[MAX_ACTIONS] = {0};
    for (int b = nb[nd.street] - 1; b >= 0; b--) {
        double w = st.rowWeight[rowBase[node] + b];
        const float* p = st.prob.data() + nd.offset + (uint64_t)b * nd.nact;
        for (int a = 0; a < nd.nact; a++) mix[a] += w * p[a];
        if (wtot > 0 && w / wtot < 0.0005 && b != myBucket) continue;  // practically never here
        snprintf(buf, sizeof buf, "%s %-32s", b == myBucket ? ">>" : "  ", bucketLabel(nd.street, b).c_str());
        o << buf;
        for (int a = 0; a < nd.nact; a++) { snprintf(buf, sizeof buf, "%6.0f%%", 100 * p[a]); o << buf; }
        snprintf(buf, sizeof buf, "  %5.1f%%", wtot > 0 ? 100 * w / wtot : 0.0);
        o << buf << "\n";
    }
    snprintf(buf, sizeof buf, "  %-32s", "ALL HANDS");
    o << buf;
    for (int a = 0; a < nd.nact; a++) { snprintf(buf, sizeof buf, "%6.0f%%", wtot > 0 ? 100 * mix[a] / wtot : 0.0); o << buf; }
    o << "\n";
    if (wtot <= 0) o << "  (this spot was never reached in training)\n";
    o << "\nnext: ";
    for (int a = 0; a < nd.nact; a++) {
        std::string np = path.empty() ? std::string(nd.label[a]) : path + "/" + nd.label[a];
        o << "--path " << np << (a + 1 < nd.nact ? "   " : "\n");
    }
    return o.str();
}

std::string Engine::exportJson(const Strategy& st, double minReach) const {
    std::ostringstream o;
    o.precision(3);
    o << "{\"game\":\"" << (spec.game == PLOJACK ? "plojack" : spec.game == PINEAPPLE ? "pineapple" : spec.game == DRAMAHA ? "dramaha" : spec.game == HOLDEM ? "holdem" : "plo4")
      << "\",\"discard\":\"" << (spec.game == PINEAPPLE ? pineModeName(spec.pineMode) : "") << "\",\"side\":\""
      << (spec.side.on() ? sideDescribe(spec.side, spec.tree.players) : std::string()) << "\",\"flop\":\"" << cardsStr(spec.flop, 3)
      << "\",\"players\":" << spec.tree.players << ",\"stack\":" << spec.tree.stack << ",\"iterations\":" << st.iterations
      << ",\n\"buckets\":[";
    for (int s = 0; s < 3; s++) {
        o << (s ? ",[" : "[");
        for (int b = 0; b < nb[s]; b++) {
            std::string lab = bucketLabel(s, b);
            // collapse padding
            std::string clean;
            for (char c : lab) if (!(c == ' ' && !clean.empty() && clean.back() == ' ')) clean += c;
            o << (b ? "," : "") << "\"" << clean << "\"";
        }
        o << "]";
    }
    o << "],\n\"nodes\":{";
    int count = 0;
    double wRoot = 0;
    for (int b = 0; b < nb[0]; b++) wRoot += st.rowWeight[rowBase[0] + b];
    for (size_t i = 0; i < tree.nodes.size(); i++) {
        const Node& nd = tree.nodes[i];
        if (nd.type != DECISION) continue;
        double wtot = 0;
        for (int b = 0; b < nb[nd.street]; b++) wtot += st.rowWeight[rowBase[i] + b];
        if (wtot <= 0 || (wRoot > 0 && wtot / wRoot < minReach)) continue;
        o << (count++ ? ",\n" : "\n") << "\"" << tree.pathOf((int)i) << "\":{\"s\":" << (int)nd.street << ",\"p\":" << (int)nd.player
          << ",\"pot\":" << nd.pot << ",\"r\":" << (wRoot > 0 ? std::round(10000 * wtot / wRoot) / 10000 : 0) << ",\"a\":[";
        for (int a = 0; a < nd.nact; a++) o << (a ? "," : "") << "\"" << nd.label[a] << "\"";
        o << "],\"t\":[";  // 1 = this action ends the hand (fold-out or showdown)
        for (int a = 0; a < nd.nact; a++) {
            int c = nd.child[a];
            while (tree.nodes[c].type == CHANCE) c = tree.nodes[c].child[0];
            o << (a ? "," : "") << (tree.nodes[c].type == DECISION ? 0 : 1);
        }
        o << "],\"w\":[";
        for (int b = 0; b < nb[nd.street]; b++) o << (b ? "," : "") << (std::round(1000 * st.rowWeight[rowBase[i] + b] / wtot) / 1000);
        o << "],\"f\":[";
        for (int b = 0; b < nb[nd.street]; b++) {
            o << (b ? ",[" : "[");
            const float* p = st.prob.data() + nd.offset + (uint64_t)b * nd.nact;
            for (int a = 0; a < nd.nact; a++) o << (a ? "," : "") << (std::round(100 * p[a]) / 100);
            o << "]";
        }
        o << "]}";
    }
    o << "\n}}\n";
    return o.str();
}

}  // namespace sg
