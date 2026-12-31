// Checks of the betting trainer itself, on games small enough to solve by listing every deal.
//
// The real bomb-pot games are far too large to compute an exact best response, so `sgs check` can only
// report a lower bound there.  Here the same Engine (same tree builder, traverse, averaging, simulator
// and responder) is pointed at Kuhn poker, a two-street Leduc-style game and three-player Kuhn, and
// everything it produces is compared with exact numbers from the enumerator in this file, which
// shares no code with the trainer beyond the tree.
#include "args.h"
#include "solver.h"
#include <cmath>
#include <cstdio>

namespace sg {

bool solveSpecFromArgs(const Args& a, SolveSpec& spec, std::string* err);  // solve_cmd.cpp
bool expandBoardArg(Args& a, std::string* err);                             // advise_cmd.cpp

namespace {

int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef const std::vector<float>* Profile[MAX_PLAYERS];

// Exact values by enumeration.  w[d] carries P(deal d) times the probability that every seat other
// than `who` takes the actions leading here; the result is `who`'s value summed over deals.
struct Exact {
    const Engine& e;
    const ToyGame& g;

    // Own statement of the payoff rule: fold loses what you put in, last player standing takes the
    // pot, the best rank at showdown takes it and equal ranks split.
    double payoff(const Node& nd, const ToyDeal& d, int who) const {
        if (!(nd.alive >> who & 1)) return -nd.contrib[who];
        int winners = 0;
        bool whoWins = true;
        for (int p = 0; p < g.tree.players; p++) {
            if (!(nd.alive >> p & 1)) continue;
            if (nd.type == SHOWDOWN && d.rank[p] > d.rank[who]) whoWins = false;
        }
        if (!whoWins) return -nd.contrib[who];
        for (int p = 0; p < g.tree.players; p++)
            if ((nd.alive >> p & 1) && (nd.type != SHOWDOWN || d.rank[p] == d.rank[who])) winners++;
        return nd.pot / winners - nd.contrib[who];
    }

    void rec(int node, const std::vector<double>& w, int who, const Profile& prof, bool best, std::vector<double>& out) const {
        const Node& nd = e.tree.nodes[node];
        const size_t D = g.deals.size();
        if (nd.type == CHANCE) { rec(nd.child[0], w, who, prof, best, out); return; }
        out.assign(D, 0.0);
        if (nd.type != DECISION) {
            for (size_t d = 0; d < D; d++) if (w[d] != 0) out[d] = w[d] * payoff(nd, g.deals[d], who);
            return;
        }
        const int p = nd.player, na = nd.nact;
        std::vector<double> v[MAX_ACTIONS];
        if (p != who) {
            std::vector<double> w2(D);
            for (int a = 0; a < na; a++) {
                for (size_t d = 0; d < D; d++)
                    w2[d] = w[d] * (*prof[p])[nd.offset + (uint64_t)g.deals[d].bucket[nd.street][p] * na + a];
                rec(nd.child[a], w2, who, prof, best, v[a]);
                for (size_t d = 0; d < D; d++) out[d] += v[a][d];
            }
            return;
        }
        for (int a = 0; a < na; a++) rec(nd.child[a], w, who, prof, best, v[a]);
        if (!best) {
            for (size_t d = 0; d < D; d++)
                for (int a = 0; a < na; a++)
                    out[d] += (*prof[p])[nd.offset + (uint64_t)g.deals[d].bucket[nd.street][p] * na + a] * v[a][d];
            return;
        }
        // Best response: one action per bucket, the one worth most summed over the deals in it.
        std::vector<double> tot((size_t)g.nb[nd.street] * na, 0.0);
        for (size_t d = 0; d < D; d++)
            for (int a = 0; a < na; a++) tot[(size_t)g.deals[d].bucket[nd.street][p] * na + a] += v[a][d];
        for (size_t d = 0; d < D; d++) {
            const size_t b = g.deals[d].bucket[nd.street][p];
            int arg = 0;
            for (int a = 1; a < na; a++) if (tot[b * na + a] > tot[b * na + arg]) arg = a;
            out[d] = v[arg][d];
        }
    }

    double value(int who, const Profile& prof, bool best) const {
        std::vector<double> w(g.deals.size()), out;
        for (size_t d = 0; d < w.size(); d++) w[d] = g.deals[d].prob;
        rec(0, w, who, prof, best, out);
        double s = 0;
        for (double x : out) s += x;
        return s;
    }
    // What `who` earns when everyone follows the profile.
    double ev(int who, const Profile& prof) const { return value(who, prof, false); }
    // What `who` earns with a perfect reply to the other seats.
    double br(int who, const Profile& prof) const { return value(who, prof, true); }
    // Sum over seats of what each could gain by deviating; zero exactly at an equilibrium.
    double nashConv(const Profile& prof) const {
        double s = 0;
        for (int p = 0; p < g.tree.players; p++) s += br(p, prof) - ev(p, prof);
        return s;
    }
};

void same(Profile& prof, const std::vector<float>& x, int n) {
    for (int i = 0; i < n; i++) prof[i] = &x;
}

// Kuhn poker for n players with n+1 cards: one card each, ante 1, one bet of 1, no raise.
// With pot-fraction bets that is "bet 1/n of the pot with 1 chip behind", which the tree labels allin.
ToyGame kuhn(int n) {
    ToyGame g;
    g.tree.players = n;
    g.tree.stack = 1;
    g.tree.betSizes[0] = {1.0 / n};
    g.tree.betSizes[1].clear();
    g.tree.betSizes[2].clear();
    g.tree.maxAggression[0] = 1;
    g.tree.maxAggression[1] = g.tree.maxAggression[2] = 0;
    const int cards = n + 1;
    g.nb[0] = g.nb[1] = g.nb[2] = cards;
    std::vector<int> pick((size_t)n, 0);
    std::vector<ToyDeal> deals;
    // every ordered way to hand out n different cards
    for (;;) {
        bool distinct = true;
        for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (pick[i] == pick[j]) distinct = false;
        if (distinct) {
            ToyDeal d;
            for (int p = 0; p < n; p++) {
                for (int s = 0; s < 3; s++) d.bucket[s][p] = (uint8_t)pick[p];
                d.rank[p] = (uint16_t)(pick[p] + 1);
            }
            deals.push_back(d);
        }
        int i = 0;
        while (i < n && ++pick[i] == cards) pick[i++] = 0;
        if (i == n) break;
    }
    for (ToyDeal& d : deals) d.prob = 1.0 / (double)deals.size();
    g.deals = deals;
    return g;
}

// A two-street game in the style of Leduc poker: six cards (three ranks, two of each), one private
// card each, a round of betting, one public card, another round.  A pair with the public card beats
// any unpaired hand; otherwise the higher card wins and equal cards split.
ToyGame leduc() {
    ToyGame g;
    g.tree.players = 2;
    g.tree.stack = 12;
    g.tree.betSizes[0] = {1.0};
    g.tree.betSizes[1] = {1.0};
    g.tree.betSizes[2].clear();
    g.tree.maxAggression[0] = g.tree.maxAggression[1] = 2;
    g.tree.maxAggression[2] = 0;
    g.nb[0] = 3;
    g.nb[1] = g.nb[2] = 9;
    for (int a = 0; a < 6; a++) for (int b = 0; b < 6; b++) for (int c = 0; c < 6; c++) {
        if (a == b || a == c || b == c) continue;
        ToyDeal d;
        d.prob = 1.0 / 120;
        const int priv[2] = {a / 2, b / 2}, pub = c / 2;
        for (int p = 0; p < 2; p++) {
            d.bucket[0][p] = (uint8_t)priv[p];
            d.bucket[1][p] = d.bucket[2][p] = (uint8_t)(priv[p] * 3 + pub);
            d.rank[p] = (uint16_t)(priv[p] == pub ? 10 + priv[p] : 1 + priv[p]);
        }
        g.deals.push_back(d);
    }
    return g;
}

std::vector<float> uniformProfile(const Engine& e) {
    std::vector<float> u(e.entries, 0.f);
    for (const Node& nd : e.tree.nodes)
        if (nd.type == DECISION)
            for (int b = 0; b < e.nb[nd.street]; b++)
                for (int a = 0; a < nd.nact; a++) u[nd.offset + (uint64_t)b * nd.nact + a] = 1.f / nd.nact;
    return u;
}

// Sets one row of a profile: at the node reached by `path`, with bucket `b`, play action 1 with
// probability q and action 0 otherwise (every Kuhn decision has two actions).
void setRow(const Engine& e, std::vector<float>& prof, const char* path, int b, double q) {
    const Node& nd = e.tree.nodes[(size_t)e.tree.walk(path)];
    prof[nd.offset + (uint64_t)b * nd.nact] = (float)(1 - q);
    prof[nd.offset + (uint64_t)b * nd.nact + 1] = (float)q;
}

struct Trained {
    Strategy st;
    double conv = 0;
    double ev[MAX_PLAYERS] = {0};
};

Trained trainAndMeasure(const Engine& e, const Exact& x, uint64_t iters, uint64_t seed) {
    Trained r;
    Tables t;
    e.allocate(t);
    e.train(t, nullptr, -1, iters, 1, seed, 0.1, nullptr);
    r.st = e.finish(t, iters);
    Profile prof;
    same(prof, r.st.prob, e.spec.tree.players);
    r.conv = x.nashConv(prof);
    for (int p = 0; p < e.spec.tree.players; p++) r.ev[p] = x.ev(p, prof);
    return r;
}

// The responder behind `sgs check` (Engine::responder): one seat re-learns against frozen opponents.
// Returns the exact value of what it learned (mixed, and purified to its most likely action).
void responder(const Engine& e, const Exact& x, const std::vector<float>& target, int seat, uint64_t iters, double* mixed,
               double* pure, bool fromScratch = false) {
    Strategy frozen;
    frozen.prob = target;
    frozen.rowWeight.assign(e.rows, 1.f);
    const Strategy ds = e.responder(frozen, seat, iters, 1, fromScratch);
    Profile prof;
    same(prof, target, e.spec.tree.players);
    prof[seat] = &ds.prob;
    *mixed = x.ev(seat, prof);
    std::vector<float> pp = ds.prob;
    for (const Node& nd : e.tree.nodes)
        if (nd.type == DECISION)
            for (int b = 0; b < e.nb[nd.street]; b++) {
                float* row = pp.data() + nd.offset + (uint64_t)b * nd.nact;
                int arg = 0;
                for (int a = 1; a < nd.nact; a++) if (row[a] > row[arg]) arg = a;
                for (int a = 0; a < nd.nact; a++) row[a] = a == arg ? 1.f : 0.f;
            }
    prof[seat] = &pp;
    *pure = x.ev(seat, prof);
}

}  // namespace

int runToyGameTests() {
    printf("[19] betting trainer on Kuhn poker against the textbook solution\n");
    {
        ToyGame g = kuhn(2);
        Engine e;
        std::string err;
        bool ok = e.initToy(g, &err);
        CHECK(ok, "toy init: %s", err.c_str());
        if (ok) {
            Exact x{e, g};
            // The textbook equilibrium in which the first player never bets (cards 0 J, 1 Q, 2 K).
            std::vector<float> eq = uniformProfile(e);
            for (int c = 0; c < 3; c++) setRow(e, eq, "", c, 0.0);
            setRow(e, eq, "x", 0, 1.0 / 3); setRow(e, eq, "x", 1, 0.0); setRow(e, eq, "x", 2, 1.0);
            setRow(e, eq, "x/allin", 0, 0.0); setRow(e, eq, "x/allin", 1, 1.0 / 3); setRow(e, eq, "x/allin", 2, 1.0);
            setRow(e, eq, "allin", 0, 0.0); setRow(e, eq, "allin", 1, 1.0 / 3); setRow(e, eq, "allin", 2, 1.0);
            Profile prof;
            same(prof, eq, 2);
            CHECK(std::fabs(x.ev(0, prof) + 1.0 / 18) < 1e-6, "enumerator: textbook strategy is worth %.6f to the first player, want -1/18",
                  x.ev(0, prof));
            CHECK(std::fabs(x.nashConv(prof)) < 1e-6, "enumerator: textbook strategy can be beaten by %.6f", x.nashConv(prof));
            std::vector<float> uni = uniformProfile(e);
            same(prof, uni, 2);
            // Brute force over all 64 pure strategies per seat (done separately, in exact fractions):
            // against coin flips the first player's best reply earns 1/2, the second's 5/12, and
            // coin flips against each other give the first player 1/8.
            CHECK(std::fabs(x.ev(0, prof) - 0.125) < 1e-6, "enumerator: coin flips are worth %.6f to the first player, want 1/8", x.ev(0, prof));
            CHECK(std::fabs(x.br(0, prof) - 0.5) < 1e-6 && std::fabs(x.br(1, prof) - 5.0 / 12) < 1e-6,
                  "enumerator: best replies to coin flips earn %.6f and %.6f, want 1/2 and 5/12", x.br(0, prof), x.br(1, prof));

            Trained t = trainAndMeasure(e, x, 2000000, 1);
            CHECK(std::fabs(t.ev[0] + 1.0 / 18) < 0.004, "trained Kuhn value %.5f, want -1/18 = -0.05556", t.ev[0]);
            CHECK(t.conv < 0.006, "trained Kuhn strategy can be beaten by %.5f antes in total", t.conv);
            // The simulator must agree with the exact value of the same strategy.
            same(prof, t.st.prob, 2);
            double sim[MAX_PLAYERS];
            e.simulate(prof, nullptr, 2000000, 7, sim);
            CHECK(std::fabs(sim[0] - t.ev[0]) < 0.004, "simulated value %.5f, exact %.5f", sim[0], t.ev[0]);
            // The responder behind `sgs check` must find (nearly) the whole exact best reply to coin
            // flips and can never exceed it.
            double worstMiss = 0;
            for (int seat = 0; seat < 2; seat++) {
                double mixed, pure;
                same(prof, uni, 2);
                const double exact = x.br(seat, prof);
                responder(e, x, uni, seat, 500000, &mixed, &pure);
                const double got = std::max(mixed, pure);
                CHECK(got <= exact + 1e-6, "responder in seat %d earned %.5f, more than the exact best reply %.5f", seat, got, exact);
                CHECK(got > exact - 0.01, "responder in seat %d earned %.5f, exact best reply %.5f", seat, got, exact);
                worstMiss = std::max(worstMiss, exact - got);
            }
            // Engine::check is the packaged form of the same procedure (what `sgs check` and
            // `sgs advise` call).  Against coin flips the exact gains are 1/2 - 1/8 for the first
            // player and 5/12 + 1/8 for the second; against the textbook strategy there is nothing
            // to gain.  It measures by simulation, so allow for sampling noise.
            Strategy coin, book;
            coin.prob = uni;
            coin.rowWeight.assign(e.rows, 1.f);
            book.prob = eq;
            book.rowWeight.assign(e.rows, 1.f);
            int calls = 0;
            const Engine::CheckResult cr = e.check(coin, 500000, 1000000, 1, [&](int, const Engine::CheckResult&) { calls++; });
            CHECK(std::fabs(cr.gain[0] - 0.375) < 0.02 && std::fabs(cr.gain[1] - (5.0 / 12 + 0.125)) < 0.02 && calls == 2,
                  "check() against coin flips: gains %.4f and %.4f, want 0.3750 and 0.5417", cr.gain[0], cr.gain[1]);
            CHECK(cr.worst == std::max(cr.gain[0], cr.gain[1]) && std::fabs(cr.ev[0] - 0.125) < 0.01 && std::fabs(cr.ev[0] + cr.ev[1]) < 1e-9,
                  "check() baseline: %.4f for the first player, want 0.125, and the seats must sum to zero", cr.ev[0]);
            const Engine::CheckResult early = e.check(coin, 500000, 1000000, 1, nullptr, 0.1);
            CHECK(early.seats == 1 && cr.seats == 2 && early.gain[0] == cr.gain[0] && early.worst == cr.gain[0],
                  "check() with a limit of 0.1 must stop after the first seat (measured %d seats)", early.seats);
            // The simulation underneath: one deal played three ways.  Against exact values for
            // coin flips with the first player switched to the textbook strategy (which never
            // mixes at its first decision but does later, so mixed and pure differ).
            {
                double b3[MAX_PLAYERS], m3, p3, sm, sp, b4[MAX_PLAYERS], m4, p4;
                e.simulatePaired(uni, eq, 0, 400000, 9, 1, b3, &m3, &p3, &sm, &sp);
                e.simulatePaired(uni, eq, 0, 400000, 9, 1, b4, &m4, &p4);
                CHECK(b3[0] == b4[0] && m3 == m4 && p3 == p4, "simulatePaired must repeat exactly for the same seed and threads");
                Profile pr;
                same(pr, uni, 2);
                const double exactBase = x.ev(0, pr);
                pr[0] = &eq;
                const double exactMixed = x.ev(0, pr);
                CHECK(std::fabs(b3[0] - exactBase) < 0.01 && std::fabs(b3[0] + b3[1]) < 1e-9, "paired baseline %.4f, exact %.4f, and seats must sum to zero", b3[0], exactBase);
                CHECK(sm > 0 && sm < 0.01 && sp > 0 && std::fabs((m3 - b3[0]) - (exactMixed - exactBase)) < 4 * sm,
                      "paired difference %.4f +/- %.4f, exact %.4f", m3 - b3[0], sm, exactMixed - exactBase);
                CHECK(std::fabs(cr.gainSE[0]) > 0 && cr.worstSE == (cr.gain[0] >= cr.gain[1] ? cr.gainSE[0] : cr.gainSE[1]), "check() reports the standard error of its largest gain");
            }
            const Engine::CheckResult cb = e.check(book, 500000, 1000000, 1);
            CHECK(cb.worst < 0.01, "check() against the textbook strategy found a gain of %.4f", cb.worst);
            printf("    2M deals: value %.4f (exact answer -0.0556), beatable by %.4f antes in total; responder misses %.4f of the exact best reply to coin flips\n",
                   t.ev[0], t.conv, worstMiss);
        }
        ToyGame bad = kuhn(2);
        bad.deals[0].prob = 0.5;
        CHECK(!e.initToy(bad, &err), "toy init should reject probabilities that do not sum to one");
        bad = kuhn(2);
        bad.deals[0].bucket[1][0] = 9;
        CHECK(!e.initToy(bad, &err), "toy init should reject a bucket outside the range");
    }

    printf("[20] betting trainer on a two-street Leduc-style game: exact distance from equilibrium\n");
    {
        ToyGame g = leduc();
        Engine e;
        std::string err;
        bool ok = e.initToy(g, &err);
        CHECK(ok, "toy init: %s", err.c_str());
        if (ok) {
            Exact x{e, g};
            Profile prof;
            std::vector<float> uni = uniformProfile(e);
            same(prof, uni, 2);
            const double convUni = x.nashConv(prof);
            CHECK(std::fabs(x.ev(0, prof) + x.ev(1, prof)) < 1e-9, "enumerator: payoffs must sum to zero");
            Trained a = trainAndMeasure(e, x, 200000, 1), b = trainAndMeasure(e, x, 3200000, 1);
            CHECK(std::fabs(b.ev[0] + b.ev[1]) < 1e-9, "trained payoffs must sum to zero");
            CHECK(b.conv < 0.03, "after 3.2M deals the strategy can still be beaten by %.4f antes", b.conv);
            CHECK(b.conv < 0.5 * a.conv, "16 times the deals should at least halve the distance (%.4f -> %.4f)", a.conv, b.conv);
            CHECK(a.conv < 0.1 * convUni, "200k deals should be far better than coin flips (%.4f vs %.4f)", a.conv, convUni);
            // `sgs check` on the trained strategy: its gain is a lower bound on the exact one.
            double worstMiss = 0;
            for (int seat = 0; seat < 2; seat++) {
                double mixed, pure;
                same(prof, b.st.prob, 2);
                const double exact = x.br(seat, prof);
                responder(e, x, b.st.prob, seat, 1000000, &mixed, &pure);
                const double got = std::max(mixed, pure);
                CHECK(got <= exact + 1e-6, "responder in seat %d earned %.5f, more than the exact best reply %.5f", seat, got, exact);
                CHECK(got > exact - 0.02, "responder in seat %d earned %.5f, exact best reply %.5f", seat, got, exact);
                worstMiss = std::max(worstMiss, exact - got);
            }
            printf("    beatable by (antes, both seats added): coin flips %.3f, 200k deals %.4f, 3.2M deals %.4f; first player's value %.4f\n",
                   convUni, a.conv, b.conv, b.ev[0]);
            printf("    the responder behind `sgs check` found all but %.4f antes of the exact best reply\n", worstMiss);
        }
    }

    printf("[31] best-response check: the responder starts from the strategy it checks\n");
    {
        ToyGame g = leduc();
        Engine e;
        std::string err;
        bool ok = e.initToy(g, &err);
        CHECK(ok, "toy init: %s", err.c_str());
        if (ok) {
            Exact x{e, g};
            const Trained t = trainAndMeasure(e, x, 3200000, 1);
            Profile prof;
            double warmShort[2], coldShort[2], warmLong[2], coldLong[2], exact[2];
            for (int seat = 0; seat < 2; seat++) {
                same(prof, t.st.prob, 2);
                exact[seat] = x.br(seat, prof);
                double mixed, pure;
                // Given almost no deals, a responder that starts from the strategy still nearly plays
                // it, so it earns about what the strategy earns; one that starts from nothing plays close to
                // coin flips and reports a large loss, which says nothing about the strategy.
                responder(e, x, t.st.prob, seat, 40, &mixed, &pure);
                warmShort[seat] = mixed;
                CHECK(std::fabs(mixed - t.ev[seat]) < 0.03, "seat %d: after 40 deals the responder earns %.4f, the strategy itself %.4f", seat, mixed, t.ev[seat]);
                responder(e, x, t.st.prob, seat, 40, &mixed, &pure, true);
                coldShort[seat] = std::max(mixed, pure);
                CHECK(coldShort[seat] < t.ev[seat] - 0.2, "seat %d: a from-scratch responder with 40 deals earned %.4f against %.4f for the strategy", seat,
                      coldShort[seat], t.ev[seat]);
                // Given enough deals both find nearly all of the exact best reply, and neither can exceed it.
                responder(e, x, t.st.prob, seat, 1000000, &mixed, &pure);
                warmLong[seat] = std::max(mixed, pure);
                responder(e, x, t.st.prob, seat, 1000000, &mixed, &pure, true);
                coldLong[seat] = std::max(mixed, pure);
                CHECK(warmLong[seat] <= exact[seat] + 1e-6 && coldLong[seat] <= exact[seat] + 1e-6, "seat %d: a responder beat the exact best reply %.5f (%.5f, %.5f)",
                      seat, exact[seat], warmLong[seat], coldLong[seat]);
                CHECK(warmLong[seat] > exact[seat] - 0.02 && warmLong[seat] > t.ev[seat] - 1e-3, "seat %d: the responder earned %.5f; exact best reply %.5f, the strategy itself %.5f",
                      seat, warmLong[seat], exact[seat], t.ev[seat]);
            }
            // Against a strategy that is far from solved it must still find the weakness.
            std::vector<float> uni = uniformProfile(e);
            same(prof, uni, 2);
            for (int seat = 0; seat < 2; seat++) {
                double mixed, pure;
                responder(e, x, uni, seat, 1000000, &mixed, &pure);
                CHECK(std::max(mixed, pure) > x.br(seat, prof) - 0.05 && std::max(mixed, pure) <= x.br(seat, prof) + 1e-6,
                      "seat %d against coin flips: responder %.4f, exact best reply %.4f", seat, std::max(mixed, pure), x.br(seat, prof));
            }
            // The packaged check: the default starts from the strategy, the flag gives the old one.
            const Engine::CheckResult warm = e.check(t.st, 40, 400000, 1), cold = e.check(t.st, 40, 400000, 1, nullptr, 1e300, true);
            CHECK(warm.gain[0] > -0.04 && warm.gain[1] > -0.04 && std::max(cold.gain[0], cold.gain[1]) < -0.2,
                  "check() with 40 deals: gains %.4f %.4f starting from the strategy, %.4f %.4f from scratch", warm.gain[0], warm.gain[1], cold.gain[0], cold.gain[1]);
            printf("    gain over the strategy, seat 1 / seat 2 (exact best reply %.4f / %.4f):\n"
                   "      40 deals:  from the strategy %+.4f / %+.4f, from scratch %+.4f / %+.4f\n"
                   "      1M deals:  from the strategy %+.4f / %+.4f, from scratch %+.4f / %+.4f\n",
                   exact[0] - t.ev[0], exact[1] - t.ev[1], warmShort[0] - t.ev[0], warmShort[1] - t.ev[1], coldShort[0] - t.ev[0], coldShort[1] - t.ev[1],
                   warmLong[0] - t.ev[0], warmLong[1] - t.ev[1], coldLong[0] - t.ev[0], coldLong[1] - t.ev[1]);
        }
    }

    printf("[21] betting trainer on three-player Kuhn poker\n");
    {
        ToyGame g = kuhn(3);
        Engine e;
        std::string err;
        bool ok = e.initToy(g, &err);
        CHECK(ok, "toy init: %s", err.c_str());
        if (ok) {
            Exact x{e, g};
            Trained t = trainAndMeasure(e, x, 3000000, 1);
            CHECK(std::fabs(t.ev[0] + t.ev[1] + t.ev[2]) < 1e-9, "payoffs must sum to zero");
            Profile prof;
            same(prof, t.st.prob, 3);
            double worst = 0;
            for (int p = 0; p < 3; p++) worst = std::max(worst, x.br(p, prof) - t.ev[p]);
            CHECK(worst < 0.01, "a seat can gain %.5f antes by deviating", worst);
            printf("    3M deals: values %.4f %.4f %.4f; the most one seat gains by deviating is %.4f antes (exact)\n", t.ev[0], t.ev[1],
                   t.ev[2], worst);
        }
    }

    printf("[22] command-line defaults by table size\n");
    {
        auto specFor = [&](std::vector<const char*> argv, SolveSpec& spec) {
            Args a((int)argv.size(), const_cast<char**>(argv.data()), 0);
            std::string err;
            return solveSpecFromArgs(a, spec, &err);
        };
        uint64_t numbers[7] = {0};
        for (int n = 2; n <= 6; n++) {
            const std::string ns = std::to_string(n);
            SolveSpec spec;
            CHECK(specFor({"--flop", "Th9h2c", "--players", ns.c_str()}, spec), "defaults for %d players should parse", n);
            const size_t sizes = n >= BIG_TABLE_PLAYERS ? 1 : 2;
            for (int s = 0; s < 3; s++)
                CHECK(spec.tree.betSizes[s].size() == sizes && spec.tree.betSizes[s].back() == 1.0,
                      "%d players: street %d should default to %zu bet size(s) ending in pot", n, s, sizes);
            Tree t;
            t.build(spec.tree);
            for (const Node& nd : t.nodes)
                if (nd.type == DECISION) numbers[n] += (uint64_t)nd.nact * (nd.street == 2 ? Abstraction::RIVER_BINS : Abstraction::FT_BUCKETS);
        }
        // The point of the big-table default: a tree small enough to solve in seconds.
        CHECK(numbers[5] < 500000 && numbers[6] < 1500000, "default trees for 5 and 6 players have %llu and %llu strategy numbers",
              (unsigned long long)numbers[5], (unsigned long long)numbers[6]);
        SolveSpec spec;
        CHECK(specFor({"--flop", "Th9h2c", "--players", "6", "--bets", "50,100"}, spec) && spec.tree.betSizes[0].size() == 2 &&
              spec.tree.betSizes[2][0] == 0.5, "--bets must override the six-player default");
        CHECK(specFor({"--flop", "Th9h2c", "--players", "6", "--river-bets", "33,75"}, spec) && spec.tree.betSizes[0].size() == 1 &&
              spec.tree.betSizes[2].size() == 2, "--river-bets must override one street only");
        CHECK(!specFor({"--flop", "Th9h", "--players", "6"}, spec), "a two-card flop must be rejected");
        CHECK(!specFor({"--flop", "Th9h2c", "--bets", "0"}, spec), "a zero bet size must be rejected");
        // --board in place of --flop / --turn / --river.
        auto board = [&](std::vector<const char*> argv, std::string* flop, std::string* turn, std::string* river) {
            Args a((int)argv.size(), const_cast<char**>(argv.data()), 0);
            std::string err;
            if (!expandBoardArg(a, &err)) return false;
            *flop = a.str("flop");
            *turn = a.str("turn");
            *river = a.str("river");
            return !a.has("board") || argv.size() == 0;
        };
        std::string fl, tu, ri;
        CHECK(board({"--board", "Th9h2c"}, &fl, &tu, &ri) && fl == "Th9h2c" && tu.empty() && ri.empty(), "--board with a flop");
        CHECK(board({"--board", "Th9h2c5d"}, &fl, &tu, &ri) && fl == "Th9h2c" && tu == "5d" && ri.empty(), "--board with a turn");
        CHECK(board({"--board", "th 9h 2c 5d 3H"}, &fl, &tu, &ri) && fl == "Th9h2c" && tu == "5d" && ri == "3h", "--board with a river, loosely typed");
        CHECK(board({"--flop", "Th9h2c", "--turn", "5d"}, &fl, &tu, &ri) && fl == "Th9h2c" && tu == "5d", "no --board leaves the others alone");
        CHECK(!board({"--board", "Th9h"}, &fl, &tu, &ri), "a two-card board must be rejected");
        CHECK(!board({"--board", "Th9h2c5d3h4s"}, &fl, &tu, &ri), "a six-card board must be rejected");
        CHECK(!board({"--board", "Th9h2cTh"}, &fl, &tu, &ri), "a repeated card must be rejected");
        CHECK(!board({"--board", "Th9h2c", "--flop", "Th9h2c"}, &fl, &tu, &ri), "--board together with --flop must be rejected");
        printf("    strategy numbers with default bets (PLO4): 3 players %llu, 4 players %llu, 5 players %llu, 6 players %llu\n",
               (unsigned long long)numbers[3], (unsigned long long)numbers[4], (unsigned long long)numbers[5], (unsigned long long)numbers[6]);
    }

    printf("[24] how differently two strategies play a spot\n");
    {
        ToyGame g = kuhn(2);
        Engine e;
        std::string err;
        if (e.initToy(g, &err)) {
            Strategy a, b;
            a.prob = uniformProfile(e);
            a.rowWeight.assign(e.rows, 0.f);
            b = a;
            const int root = 0, facingBet = e.tree.walk("allin");
            const uint64_t r0 = e.rowBase[(size_t)root];
            CHECK(e.disagreement(a, b, root) == -1, "a node the first strategy never reached has no answer");
            a.rowWeight[r0] = 1;      // jack seen once
            a.rowWeight[r0 + 1] = 3;  // queen three times, king never
            CHECK(e.disagreement(a, b, root) == 0, "identical strategies differ by 0");
            setRow(e, b.prob, "", 1, 1.0);  // b always bets the queen; a bets it half the time
            CHECK(std::fabs(e.rowDisagreement(a, b, root, 1) - 0.5) < 1e-6 && e.rowDisagreement(a, b, root, 0) == 0, "one row: 50%% against 100%% is 0.5");
            CHECK(std::fabs(e.disagreement(a, b, root) - 0.375) < 1e-6, "weighted over groups: 3/4 of the time a row that differs by 0.5 (%.4f)",
                  e.disagreement(a, b, root));
            setRow(e, a.prob, "", 1, 0.0);  // now a never bets it
            CHECK(std::fabs(e.rowDisagreement(a, b, root, 1) - 1.0) < 1e-6, "never against always is 1");
            setRow(e, b.prob, "", 2, 1.0);  // a group `a` never saw must not count
            CHECK(std::fabs(e.disagreement(a, b, root) - 0.75) < 1e-6, "unseen groups carry no weight (%.4f)", e.disagreement(a, b, root));
            CHECK(e.disagreement(a, b, facingBet) == -1, "another node with no weight has no answer");
            int showdown = e.tree.walk("allin/c");
            CHECK(e.tree.nodes[(size_t)showdown].type == SHOWDOWN && e.disagreement(a, b, showdown) == -1, "a finished hand has no answer");
        } else CHECK(false, "toy init: %s", err.c_str());
    }
    return failures;
}

}  // namespace sg
