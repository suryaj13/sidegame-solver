// Built-in correctness checks: `sgs selftest`.
#include "eval.h"
#include "bj.h"
#include "equity.h"
#include "solver.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace sg {

int runRuleTests();     // selftest_rules.cpp
int runLibraryTests();  // selftest_library.cpp
int runToyGameTests();  // selftest_toy.cpp
int runVariantTests();  // selftest_variants.cpp

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint16_t omahaSlow(const Card* h, int nh, const Card* b, int nb) {
    uint16_t best = 0;
    for (int i = 0; i < nh; i++) for (int j = i + 1; j < nh; j++)
        for (int x = 0; x < nb; x++) for (int y = x + 1; y < nb; y++) for (int z = y + 1; z < nb; z++) {
            Card c[5] = {h[i], h[j], b[x], b[y], b[z]};
            uint16_t r = rank5(c);
            if (r > best) best = r;
        }
    return best;
}

static EquityResult eq(Game g, const std::vector<std::string>& hands, const std::string& board, uint64_t iters = 400000) {
    EquitySpec sp;
    sp.game = g;
    for (auto& h : hands) { std::vector<Card> c; if (h != "random") parseCards(h, c); sp.hands.push_back(c); }
    std::vector<Card> b;
    parseCards(board, b);
    sp.boards.push_back(b);
    sp.iters = iters;
    return computeEquity(sp);
}

int runSelfTest() {
    if (getenv("SGS_ONLY_VARIANTS")) { initEval(); int f = runVariantTests(); printf("%s\n", f ? "SELF-TEST FAILED" : "variant self-tests passed"); return f ? 1 : 0; }
    setvbuf(stdout, nullptr, _IOLBF, 0);  // keep the log readable when output is piped and a check crashes
    initEval();
    printf("[1] five-card evaluator: category counts over all 2,598,960 hands\n");
    {
        long cnt[9] = {0};
        uint16_t maxr = 0, minr = 65535;
        Card c[5];
        for (c[0] = 0; c[0] < 52; c[0]++) for (c[1] = c[0] + 1; c[1] < 52; c[1]++) for (c[2] = c[1] + 1; c[2] < 52; c[2]++)
            for (c[3] = c[2] + 1; c[3] < 52; c[3]++) for (c[4] = c[3] + 1; c[4] < 52; c[4]++) {
                uint16_t r = rank5(c);
                if (r > maxr) maxr = r;
                if (r < minr) minr = r;
                const char* nm = rankCategory(r);
                static const char* names[9] = {"high card", "pair", "two pair", "trips", "straight", "flush", "full house", "quads", "straight flush"};
                for (int k = 0; k < 9; k++) if (nm == std::string(names[k])) cnt[k]++;
            }
        const long want[9] = {1302540, 1098240, 123552, 54912, 10200, 5108, 3744, 624, 40};
        for (int k = 0; k < 9; k++) CHECK(cnt[k] == want[k], "category %d count %ld, want %ld", k, cnt[k], want[k]);
        CHECK(maxr == 7462 && minr == 1, "rank range %d..%d, want 1..7462", minr, maxr);
        printf("    ranks span %d..%d\n", minr, maxr);
    }
    printf("[2] ordering spot checks\n");
    {
        auto r = [](const char* s) { std::vector<Card> c; parseCards(s, c); return rank5(c.data()); };
        CHECK(r("AsKsQsJsTs") > r("9h8h7h6h5h"), "royal > straight flush");
        CHECK(r("5h4h3h2hAh") > r("AsAdAhAcKs"), "steel wheel > quads");
        CHECK(r("AsAdAhAcKs") > r("KsKdKhAsAd"), "quads > boat");
        CHECK(r("2s2d2h3s3d") > r("AsKsQsJs9s"), "boat > flush");
        CHECK(r("As7s5s3s2s") > r("AsKdQhJcTs"), "flush > straight");
        CHECK(r("5h4d3s2cAh") < r("6h5d4s3c2h"), "wheel is the lowest straight");
        CHECK(r("5h4d3s2cAh") > r("AsAdAhKcQs"), "straight > trips");
        CHECK(r("AsAdKhKcQs") == r("AhAcKsKdQh"), "suits do not matter");
        CHECK(r("AsAdKhKcQs") > r("AsAdKhKcJs"), "kicker");
        CHECK(r("7s5d4h3c2s") == 1, "worst hand has rank 1");
    }
    printf("[3] Omaha evaluator vs brute force, 300k random flop/turn/river spots\n");
    {
        Rng rng(42);
        Card d[52];
        for (int i = 0; i < 52; i++) d[i] = (Card)i;
        int bad = 0;
        for (int it = 0; it < 300000; it++) {
            dealFront(d, 52, 10, rng);
            int nb = 3 + it % 3, nh = 4 + (it / 3) % 2;
            Triples t;
            makeTriples(d + 5, nb, t);
            if (omahaRank(d, nh, t) != omahaSlow(d, nh, d + 5, nb)) bad++;
        }
        CHECK(bad == 0, "%d Omaha mismatches", bad);
        auto om = [](const char* h, const char* b) {
            std::vector<Card> hc, bc; parseCards(h, hc); parseCards(b, bc);
            Triples t; makeTriples(bc.data(), (int)bc.size(), t);
            return omahaRank(hc.data(), (int)hc.size(), t);
        };
        // Must use exactly two: one ace-high spade in hand is NOT a flush on a four-spade board.
        CHECK(std::string(rankCategory(om("AsKdQdJh", "2s5s8sTs3c"))) != "flush", "one-card flush is not a flush in Omaha");
        CHECK(std::string(rankCategory(om("AsKs2d2h", "2s5s8sTc3c"))) == "flush", "two spades make the flush");
        // Quads on board: hole pair plays, not the fifth quad kicker alone.
        CHECK(std::string(rankCategory(om("AsKdQdJh", "7s7d7h7c2c"))) == "trips", "board quads only give trips + two hole cards");
    }
    printf("[4] equity vs known numbers\n");
    {
        // Exact enumeration and Monte Carlo are separate code paths and must agree.
        EquityResult a = eq(HOLDEM, {"AsAh", "KsKh"}, "");
        EquitySpec mc;
        mc.game = HOLDEM;
        mc.hands = {{}, {}};
        parseCards("AsAh", mc.hands[0]);
        parseCards("KsKh", mc.hands[1]);
        mc.boards.push_back({});
        mc.iters = 1500000;
        mc.forceSampling = true;
        EquityResult am = computeEquity(mc);
        CHECK(a.exact, "two known hands should enumerate exactly");
        CHECK(!am.exact && std::fabs(a.equity[0] - am.equity[0]) < 0.002,
              "AA vs KK exact %.4f vs sampled %.4f", a.equity[0], am.equity[0]);
        EquityResult b = eq(HOLDEM, {"AsAh", "random"}, "", 800000);
        CHECK(std::fabs(b.equity[0] - 0.852) < 0.003, "AA vs random = %.4f, want ~0.852", b.equity[0]);
        EquityResult c = eq(HOLDEM, {"7h2c", "random"}, "", 800000);
        CHECK(std::fabs(c.equity[0] - 0.3458) < 0.003, "72o vs random = %.4f, want ~0.346", c.equity[0]);
        EquityResult d = eq(PLO4, {"AsAhKsKh", "random"}, "", 600000);
        CHECK(d.equity[0] > 0.70 && d.equity[0] < 0.745, "AAKKds vs random PLO = %.4f, want ~0.72", d.equity[0]);
        double s = 0;
        EquityResult e = eq(PLO4, {"random", "random", "random", "random"}, "Th9h2c", 200000);
        for (double x : e.equity) s += x;
        CHECK(std::fabs(s - 1) < 1e-9, "equities sum to %.6f", s);
        for (double x : e.equity) CHECK(std::fabs(x - 0.25) < 0.006, "symmetric 4-way equity %.4f", x);
        printf("    AA vs KK %.4f   AA vs random %.4f   72o vs random %.4f   AAKKds vs random (PLO) %.4f\n",
               a.equity[0], b.equity[0], c.equity[0], d.equity[0]);
    }
    printf("[5] blackjack rules\n");
    {
        auto st = [](const char* s) { std::vector<Card> c; parseCards(s, c); BJState b; for (Card x : c) b.add(x); return b; };
        CHECK(st("AsKd").total() == 21 && st("AsKd").soft(), "A+K = soft 21");
        CHECK(st("AsAd").total() == 12 && st("AsAd").soft(), "A+A = soft 12");
        CHECK(st("As6d9h").total() == 16 && !st("As6d9h").soft(), "A+6+9 = hard 16");
        CHECK(st("KsQd5h").total() == 25, "K+Q+5 busts");
        CHECK(st("9s2d").total() == 11, "9+2 = 11");
        // Forced split: the pair that makes the PLO hand is locked, the rest is the blackjack hand.
        std::vector<Card> h, b;
        parseCards("AsKsTd9d", h);
        parseCards("QsJs2s7c3h", b);
        Triples t;
        makeTriples(b.data(), 5, t);
        BJState bj;
        uint16_t r = splitHand(h.data(), t, bj);
        CHECK(std::string(rankCategory(r)) == "flush", "AsKs makes the nut flush");
        CHECK(bj.total() == 19 && !bj.soft(), "leftover T+9 = 19 (got %d)", bj.total());
        parseCards("AsAdKhQc", h);
        parseCards("Ah7c7d2s3h", b);
        makeTriples(b.data(), 5, t);
        r = splitHand(h.data(), t, bj);
        CHECK(std::string(rankCategory(r)) == "full house", "aces full");
        CHECK(bj.total() == 20, "leftover K+Q = 20 (got %d)", bj.total());
    }
    printf("[6] betting tree: chips are conserved and the rules hold\n");
    {
        for (int n = 2; n <= 5; n++) {
            TreeConfig c;
            c.players = n;
            c.stack = n <= 3 ? 20 : 10;
            Tree t;
            t.build(c);
            int bad = 0, terminals = 0;
            for (const Node& nd : t.nodes) {
                double sum = 0;
                for (int p = 0; p < n; p++) {
                    sum += nd.contrib[p];
                    if (nd.contrib[p] > c.ante + c.stack + 1e-6) bad++;   // nobody bets more than they have
                }
                if (std::fabs(sum - nd.pot) > 1e-4) bad++;                 // pot = money put in
                if (nd.type == FOLD_END) { terminals++; if (__builtin_popcount(nd.alive) != 1) bad++; }
                if (nd.type == SHOWDOWN) { terminals++; if (__builtin_popcount(nd.alive) < 2) bad++; }
                if (nd.type == DECISION) {
                    if (!(nd.alive >> nd.player & 1)) bad++;               // folded players never act
                    for (int a = 0; a < nd.nact; a++) if (nd.child[a] < 0) bad++;
                }
            }
            CHECK(bad == 0, "%d-player tree has %d broken nodes", n, bad);
            CHECK(terminals == t.numTerminal && terminals > 0, "terminal count");
            CHECK(t.walk("x") > 0 && t.walk("b100/f") > 0 && t.walk("zzz") < 0, "path walking");
        }
        printf("    2-5 player trees ok\n");
    }
    printf("[7] solver: learns a heads-up bomb pot, and the checker can tell good play from bad\n");
    {
        SolveSpec spec;
        std::vector<Card> f;
        parseCards("Kd7s2h", f);
        for (int i = 0; i < 3; i++) spec.flop[i] = f[i];
        spec.tree.players = 2;
        spec.tree.stack = 10;
        Engine e;
        std::string err;
        bool ok = e.init(spec, "", "data/bj_policy.bin", 2, &err, false);
        CHECK(ok, "engine init: %s", err.c_str());
        if (ok) {
            Tables t;
            e.allocate(t);
            e.train(t, nullptr, -1, 1500000, 2, 3, 0.1, nullptr);
            Strategy st = e.finish(t, 1500000);
            // A coin-flipping strategy to compare against.
            Strategy uni = st;
            for (const Node& nd : e.tree.nodes)
                if (nd.type == DECISION)
                    for (int b = 0; b < e.nb[nd.street]; b++)
                        for (int a = 0; a < nd.nact; a++) uni.prob[nd.offset + (uint64_t)b * nd.nact + a] = 1.f / nd.nact;
            const std::vector<float>* both[2] = {&st.prob, &st.prob};
            double ev[2];
            e.simulate(both, nullptr, 1000000, 9, ev);
            CHECK(std::fabs(ev[0] + ev[1]) < 1e-9, "payoffs sum to zero (%.6f)", ev[0] + ev[1]);
            CHECK(ev[1] > ev[0], "the button should out-earn the first player (%.3f vs %.3f)", ev[1], ev[0]);
            const std::vector<float>* vsUni[2] = {&st.prob, &uni.prob};
            double ev2[2];
            e.simulate(vsUni, nullptr, 1000000, 9, ev2);
            CHECK(ev2[0] > ev[0] + 0.3, "solved play should crush random play (%.3f vs %.3f)", ev2[0], ev[0]);
            auto gainAgainst = [&](const Strategy& target) {
                Tables dev;
                e.allocate(dev);
                e.train(dev, &target.prob, 0, 1500000, 2, 5, 0.1, nullptr);
                Strategy ds = e.finish(dev, 1);
                const std::vector<float>* base[2] = {&target.prob, &target.prob};
                const std::vector<float>* mix[2] = {&ds.prob, &target.prob};
                double a[2], b[2];
                e.simulate(base, nullptr, 1000000, 11, a);
                e.simulate(mix, nullptr, 1000000, 11, b);
                return b[0] - a[0];
            };
            double gSolved = gainAgainst(st), gUniform = gainAgainst(uni);
            CHECK(gUniform > 0.5, "responder should beat random play by a lot (%.3f antes)", gUniform);
            CHECK(gSolved < 0.12, "responder should gain little against the solved strategy (%.3f antes)", gSolved);
            printf("    button edge %.3f antes; responder gains %.3f vs solved play, %.3f vs random play\n", ev[1], gSolved, gUniform);
        }
    }
    failures += runRuleTests();
    failures += runLibraryTests();
    failures += runToyGameTests();
    failures += runVariantTests();
    printf("%s\n", failures ? "SELF-TEST FAILED" : "all self-tests passed");
    return failures ? 1 : 0;
}

}  // namespace sg
