// Checks for the pineapple and dramaha bomb pots: the rules, the discard and draw rules, the hand
// groups, and the betting engine on both games.  As elsewhere, each check compares the fast code
// with something worked out a second, slower way.
#include "solver.h"
#include "variants.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <unistd.h>

namespace sg {

void dramahaSimulateDraw(const DramahaAbs& da, const Card* hand, int players, const int* masks, int nm, uint64_t iters, uint64_t seed,
                         int threads, double* total, double* se, double* omaha, double* draw);  // variant_cmd.cpp
void pineSimulateDiscard(const PineAbs* pa, int mode, const Card* flop, const Card* hand, int players, uint64_t iters, uint64_t seed, int threads,
                         double* total, double* se);

bool preflopSelfCheck(int players, double nit, const int* won, uint64_t iters, double* vpip, double* ev, double* worstGain, double* evSum);  // preflop.cpp

namespace {

int failures = 0;
#define VCHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

std::vector<Card> cards(const char* s) {
    std::vector<Card> c;
    parseCards(s, c);
    return c;
}

// Best five of n cards, every combination in turn.
uint16_t bestSlow(const Card* c, int n) {
    uint16_t best = 0;
    for (int a = 0; a < n; a++) for (int b = a + 1; b < n; b++) for (int d = b + 1; d < n; d++)
        for (int e = d + 1; e < n; e++) for (int f = e + 1; f < n; f++) {
            Card h[5] = {c[a], c[b], c[d], c[e], c[f]};
            best = std::max(best, rank5(h));
        }
    return best;
}
uint16_t holdemSlow(Card a, Card b, const Card* board, int nb) {
    Card c[7] = {a, b};
    for (int i = 0; i < nb; i++) c[2 + i] = board[i];
    return bestSlow(c, 2 + nb);
}
uint16_t omahaSlow5(const Card* h, const Card* b) {
    uint16_t best = 0;
    for (int i = 0; i < 5; i++) for (int j = i + 1; j < 5; j++)
        for (int x = 0; x < 5; x++) for (int y = x + 1; y < 5; y++) for (int z = y + 1; z < 5; z++) {
            Card c[5] = {h[i], h[j], b[x], b[y], b[z]};
            best = std::max(best, rank5(c));
        }
    return best;
}

// Share of a pot for seat `who` among the seats in `alive`, given ranks.
double shareOf(const uint16_t* r, int n, unsigned alive, int who) {
    uint16_t best = 0;
    int cnt = 0;
    for (int p = 0; p < n; p++) {
        if (!(alive >> p & 1)) continue;
        if (r[p] > best) { best = r[p]; cnt = 1; }
        else if (r[p] == best) cnt++;
    }
    return r[who] == best ? 1.0 / cnt : 0.0;
}

// A strategy that checks when it can and calls otherwise.
std::vector<float> passive(const Engine& e) {
    std::vector<float> s(e.entries, 0.f);
    for (const Node& nd : e.tree.nodes) {
        if (nd.type != DECISION) continue;
        int act = 0;
        for (int a = 0; a < nd.nact; a++) if (!strcmp(nd.label[a], "x") || !strcmp(nd.label[a], "c")) act = a;
        for (int b = 0; b < e.nb[nd.street]; b++) s[nd.offset + (uint64_t)b * nd.nact + (uint64_t)act] = 1.f;
    }
    return s;
}
// Makes the player at `path` bet pot with the hand groups `pick` says, and check the rest.
void betWith(const Engine& e, std::vector<float>& s, const char* path, const std::function<bool(int)>& pick) {
    const int node = e.tree.walk(path);
    const Node& nd = e.tree.nodes[(size_t)node];
    int bet = -1, chk = -1;
    for (int a = 0; a < nd.nact; a++) {
        if (!strcmp(nd.label[a], "b100")) bet = a;
        if (!strcmp(nd.label[a], "x")) chk = a;
    }
    for (int b = 0; b < e.nb[nd.street]; b++) {
        float* row = &s[nd.offset + (uint64_t)b * nd.nact];
        for (int a = 0; a < nd.nact; a++) row[a] = 0;
        row[pick(b) ? bet : chk] = 1.f;
    }
}

void pineappleTests() {
    printf("[33] pineapple: card indexing, hold'em ranks, the discard rule and the hand groups on Th9h2c\n");
    {
        std::set<uint32_t> seen;
        uint32_t mx = 0;
        for (int a = 0; a < 52; a++) for (int b = a + 1; b < 52; b++) for (int c = b + 1; c < 52; c++) { uint32_t i = handIndex3(a, b, c); seen.insert(i); mx = std::max(mx, i); }
        VCHECK(seen.size() == NUM_HANDS3 && mx == NUM_HANDS3 - 1, "three-card index: %zu distinct, max %u", seen.size(), mx);
        VCHECK(handIndex5(0, 1, 2, 3, 4) == 0 && handIndex5(47, 48, 49, 50, 51) == NUM_HANDS5 - 1, "five-card index ends");
        Rng rng(7);
        Card d[52];
        for (int i = 0; i < 52; i++) d[i] = (Card)i;
        int bad = 0;
        for (int n = 0; n < 30000; n++) {
            dealFront(d, 52, 7, rng);
            const int nb = 3 + n % 3;
            if (holdemRank(d[0], d[1], d + 2, nb) != holdemSlow(d[0], d[1], d + 2, nb)) bad++;
        }
        VCHECK(bad == 0, "hold'em rank differs from brute force in %d of 30000 spots", bad);
    }
    const std::vector<Card> flop = cards("Th9h2c");
    PineAbs pa;
    pa.build(flop.data(), PINE_FLOP, 2, 2);
    {
        int badB = 0, badT = 0, badArg = 0, n = 0;
        for (int a = 0; a < 52; a++) for (int b = a + 1; b < 52; b++) for (int c = b + 1; c < 52; c++) {
            const uint32_t i = handIndex3(a, b, c);
            const bool onFlop = a == flop[0] || a == flop[1] || a == flop[2] || b == flop[0] || b == flop[1] || b == flop[2] || c == flop[0] || c == flop[1] || c == flop[2];
            if (onFlop) { if (pa.flopBucket[i] != 255) badB++; continue; }
            n++;
            if (pa.flopBucket[i] >= PineAbs::FT_BUCKETS) badB++;
            for (int t = 0; t < 52; t++) {
                const bool dead = t == a || t == b || t == c || t == flop[0] || t == flop[1] || t == flop[2];
                const uint8_t tb = pa.turnBucket[(size_t)t * NUM_HANDS3 + i];
                if (dead ? tb != 255 : tb >= PineAbs::FT_BUCKETS) badT++;
            }
            const float* v = &pa.keepValue[(size_t)i * 3];
            const int th = pa.thrown[i];
            if (th > 2 || v[th] < v[0] || v[th] < v[1] || v[th] < v[2]) badArg++;
        }
        VCHECK(n == 18424 && badB == 0 && badT == 0, "%d live hands, %d bad flop groups, %d bad turn groups", n, badB, badT);
        VCHECK(badArg == 0, "the thrown card is not the best by the rule's own numbers for %d hands", badArg);
        auto throws = [&](const char* hand) {
            std::vector<Card> h = cards(hand);
            sortCards(h.data(), 3);
            return cardStr(h[pa.thrown[handIndex3(h[0], h[1], h[2])]]);
        };
        VCHECK(throws("AhKh7s") == "7s", "AhKh7s on Th9h2c throws %s, want 7s", throws("AhKh7s").c_str());
        VCHECK(throws("AsAd7c") == "7c", "AsAd7c throws %s, want 7c", throws("AsAd7c").c_str());
        VCHECK(throws("8h7h2s") == "2s", "8h7h2s throws %s, want 2s", throws("8h7h2s").c_str());
        VCHECK(throws("TsTd4c") == "4c", "TsTd4c (a set) throws %s, want 4c", throws("TsTd4c").c_str());
        VCHECK(throws("JsQd3c") == "3c", "JsQd3c (open-ended) throws %s, want 3c", throws("JsQd3c").c_str());
    }
    {
        // River groups by hand: every three-card hand that can be there, cut down by the rule,
        // ranked by brute force, percentile counted directly.
        const char* runs[3][2] = {{"5d", "Kc"}, {"Qh", "3h"}, {"2s", "2d"}};
        int bad = 0, total = 0;
        for (auto& run : runs) {
            const Card t = cards(run[0])[0], r = cards(run[1])[0];
            Card board[5] = {flop[0], flop[1], flop[2], t, r};
            std::vector<uint16_t> ranks;
            for (int a = 0; a < 52; a++) for (int b = a + 1; b < 52; b++) for (int c = b + 1; c < 52; c++) {
                bool dead = false;
                for (Card x : board) if (x == a || x == b || x == c) dead = true;
                if (dead) continue;
                const Card h[3] = {(Card)a, (Card)b, (Card)c};
                const int th = pa.thrown[handIndex3(a, b, c)];
                ranks.push_back(holdemSlow(h[th == 0 ? 1 : 0], h[th == 2 ? 1 : 2], board, 5));
            }
            for (uint16_t v : ranks) {
                double below = 0, ties = 0;
                for (uint16_t w : ranks) { if (w < v) below++; else if (w == v) ties++; }
                const double pct = (below + 0.5 * ties) / (double)ranks.size();
                int bin = 0;
                while (bin + 1 < PineAbs::RIVER_BINS && (float)pct >= Abstraction::RIVER_Q[bin + 1]) bin++;
                total++;
                if (pa.riverBin[(size_t)runoutId(t, r) * 7463 + v] != bin) bad++;
                if (total > 60000) break;
            }
        }
        VCHECK(bad == 0, "river group differs from a direct count for %d of %d hands", bad, total);
    }
    {
        // The same flop with hearts and spades swapped and clubs and diamonds swapped.
        const std::vector<Card> flop2 = cards("Ts9s2d");
        PineAbs pb;
        pb.build(flop2.data(), PINE_FLOP, 2, 2);
        auto sw = [](int c) { static const int m[4] = {1, 0, 3, 2}; return rankOf(c) * 4 + m[suitOf(c)]; };
        Rng rng(3);
        int bad = 0;
        for (int n = 0; n < 20000; n++) {
            Card h[4];
            uint64_t used = (1ULL << flop[0]) | (1ULL << flop[1]) | (1ULL << flop[2]);
            for (int i = 0; i < 4; i++) { int x; do x = (int)rng.below(52); while (used >> x & 1); used |= 1ULL << x; h[i] = (Card)x; }
            Card g[3] = {(Card)sw(h[0]), (Card)sw(h[1]), (Card)sw(h[2])};
            const int t = h[3], t2 = sw(t);
            sortCards(h, 3);
            sortCards(g, 3);
            const uint32_t i = handIndex3(h[0], h[1], h[2]), j = handIndex3(g[0], g[1], g[2]);
            if (pa.flopBucket[i] != pb.flopBucket[j] || pa.turnBucket[(size_t)t * NUM_HANDS3 + i] != pb.turnBucket[(size_t)t2 * NUM_HANDS3 + j]) bad++;
        }
        VCHECK(bad == 0, "groups change when the suits are renamed for %d of 20000 hands", bad);
    }
    {
        // The rule against dealing the three choices out.
        const char* hands[4] = {"AhKh7s", "8h7h2s", "JsQd3c", "5c5dAs"};
        for (const char* hs : hands) {
            std::vector<Card> h = cards(hs);
            sortCards(h.data(), 3);
            double tot[3], se[3];
            pineSimulateDiscard(&pa, PINE_FLOP, flop.data(), h.data(), 3, 60000, 5, 2, tot, se);
            const int th = pa.thrown[handIndex3(h[0], h[1], h[2])];
            const double best = std::max(tot[0], std::max(tot[1], tot[2]));
            VCHECK(tot[th] > best - 0.01, "%s: the rule's discard earns %.3f of the pot dealt out, the best discard %.3f", hs, tot[th], best);
        }
    }
    printf("[34] pineapple: lazy and before-the-flop discards\n");
    {
        PineAbs lazy;
        lazy.build(flop.data(), PINE_LAZY, 2, 2);
        Rng rng(11);
        int bad = 0, worse = 0;
        for (int n = 0; n < 20000; n++) {
            Card d[5];
            uint64_t used = (1ULL << flop[0]) | (1ULL << flop[1]) | (1ULL << flop[2]);
            for (int i = 0; i < 5; i++) { int x; do x = (int)rng.below(52); while (used >> x & 1); used |= 1ULL << x; d[i] = (Card)x; }
            sortCards(d, 3);
            const Card board[5] = {flop[0], flop[1], flop[2], d[3], d[4]};
            const uint32_t i = handIndex3(d[0], d[1], d[2]);
            const uint16_t want = std::max(holdemSlow(d[0], d[1], board, 5), std::max(holdemSlow(d[0], d[2], board, 5), holdemSlow(d[1], d[2], board, 5)));
            if (lazy.thrown[i] != 3 || lazy.showdownRank(d, i, board, 5) != want) bad++;
            if (pa.showdownRank(d, i, board, 5) > want) worse++;
        }
        VCHECK(bad == 0, "lazy pineapple: the best two of three differ from brute force in %d of 20000 hands", bad);
        VCHECK(worse == 0, "a discarded hand beat the same hand with all three cards %d times", worse);
        const std::vector<float>& pre = holdemPreflopValue(2);
        auto val = [&](const char* s) { std::vector<Card> c = cards(s); return pre[(size_t)pairId(c[0], c[1])]; };
        VCHECK(val("AsAd") > val("KsKd") && val("KsKd") > val("QsQd") && val("QsQd") > val("AsKs"), "AA > KK > QQ > AKs before the flop");
        VCHECK(val("AsKs") > val("AsKd") && val("7s2d") < 0.25 && val("AsAd") > 0.70, "AKs > AKo, 72o %.3f, AA %.3f three-handed", val("7s2d"), val("AsAd"));
        PineAbs early;
        early.build(flop.data(), PINE_PRE, 2, 2);
        std::vector<Card> h = cards("AsAd7h");  // on Th9h2c the 7h has a backdoor; before the flop it is just a seven
        sortCards(h.data(), 3);
        VCHECK(cardStr(h[early.thrown[handIndex3(h[0], h[1], h[2])]]) == "7h", "before the flop AsAd7h throws the seven");
        h = cards("KhQh2s");
        sortCards(h.data(), 3);
        VCHECK(cardStr(h[early.thrown[handIndex3(h[0], h[1], h[2])]]) == "2s", "before the flop KhQh2s throws the deuce");
    }
    printf("[35] pineapple: the betting engine pays what a separate deal-out says\n");
    {
        SolveSpec spec;
        spec.game = PINEAPPLE;
        for (int i = 0; i < 3; i++) spec.flop[i] = flop[(size_t)i];
        spec.tree.players = 3;
        Engine e;
        std::string err;
        const bool ok = e.init(spec, "", "", 2, &err, false);
        VCHECK(ok, "engine init: %s", err.c_str());
        if (ok) {
            // Everyone checks to the river; there the button bets pot with the top river group and is called twice.
            std::vector<float> s = passive(e);
            betWith(e, s, "x/x/x/x/x/x/x/x", [](int b) { return b == PineAbs::RIVER_BINS - 1; });
            const std::vector<float>* seats[MAX_PLAYERS] = {&s, &s, &s};
            double ev[3];
            const uint64_t N = 600000;
            e.simulate(seats, nullptr, N, 21, ev, 2);
            VCHECK(std::fabs(ev[0] + ev[1] + ev[2]) < 1e-6, "chips are not conserved (%.6f)", ev[0] + ev[1] + ev[2]);
            // The same hand dealt here, with brute-force ranks.
            Rng rng(99);
            Card deck[49];
            int m = 0;
            for (int c = 0; c < 52; c++) if (c != flop[0] && c != flop[1] && c != flop[2]) deck[m++] = (Card)c;
            double sum[3] = {0, 0, 0}, bets = 0;
            for (uint64_t n = 0; n < N; n++) {
                dealFront(deck, 49, 11, rng);
                const Card board[5] = {flop[0], flop[1], flop[2], deck[9], deck[10]};
                uint16_t r[3];
                for (int p = 0; p < 3; p++) {
                    Card h[3] = {deck[3 * p], deck[3 * p + 1], deck[3 * p + 2]};
                    sortCards(h, 3);
                    const int th = e.pine.thrown[handIndex3(h[0], h[1], h[2])];
                    r[p] = holdemSlow(h[th == 0 ? 1 : 0], h[th == 2 ? 1 : 2], board, 5);
                }
                const bool bet = e.pine.riverBin[(size_t)runoutId(deck[9], deck[10]) * 7463 + r[2]] == PineAbs::RIVER_BINS - 1;
                bets += bet;
                const double pot = bet ? 12 : 3, in = bet ? 4 : 1;
                for (int p = 0; p < 3; p++) sum[p] += shareOf(r, 3, 7, p) * pot - in;
            }
            for (int p = 0; p < 3; p++)
                VCHECK(std::fabs(sum[p] / (double)N - ev[p]) < 0.02, "seat %d: engine %.4f antes, separate deal-out %.4f", p + 1, ev[p], sum[p] / (double)N);
            printf("    button bets %.1f%% of rivers; results by seat %.3f, %.3f, %.3f antes (deal-out %.3f, %.3f, %.3f)\n", 100 * bets / (double)N, ev[0], ev[1],
                   ev[2], sum[0] / (double)N, sum[1] / (double)N, sum[2] / (double)N);
            // A hand looked up by its two kept cards lands in the group of the three it came from, or
            // the one next to it (the thrown card cannot come on the river, which the two-card
            // lookup cannot know).
            Rng r2(5);
            int far = 0, none = 0, same = 0;
            for (int n = 0; n < 5000; n++) {
                dealFront(deck, 49, 4, r2);
                Card h[3] = {deck[0], deck[1], deck[2]};
                sortCards(h, 3);
                const int th = e.pine.thrown[handIndex3(h[0], h[1], h[2])];
                const std::vector<Card> three = {h[0], h[1], h[2]}, two = {h[th == 0 ? 1 : 0], h[th == 2 ? 1 : 2]};
                const int b3 = e.handBucket(1, three, deck[3], -1), b2 = e.handBucket(1, two, deck[3], -1);
                if (b2 < 0) none++;
                else if (std::abs(b2 / 2 - b3 / 2) > 1) far++;
                else if (b2 == b3) same++;
            }
            VCHECK(far == 0 && none == 0 && same > 4000, "two-card lookups: %d more than one strength band away, %d not found, %d identical, of 5000", far, none, same);
        }
    }
    printf("[36] pineapple: the solver learns a heads-up pot, and solve files remember the discard rule\n");
    {
        SolveSpec spec;
        spec.game = PINEAPPLE;
        spec.pineMode = PINE_LAZY;
        const std::vector<Card> f = cards("Kd7s2h");
        for (int i = 0; i < 3; i++) spec.flop[i] = f[(size_t)i];
        spec.tree.players = 2;
        spec.tree.stack = 10;
        Engine e;
        std::string err;
        const bool ok = e.init(spec, "", "", 2, &err, false);
        VCHECK(ok, "engine init: %s", err.c_str());
        if (ok) {
            Tables t;
            e.allocate(t);
            e.train(t, nullptr, -1, 1500000, 2, 3, 0.1, nullptr);
            Strategy st = e.finish(t, 1500000);
            Strategy uni = st;
            for (const Node& nd : e.tree.nodes)
                if (nd.type == DECISION)
                    for (int b = 0; b < e.nb[nd.street]; b++)
                        for (int a = 0; a < nd.nact; a++) uni.prob[nd.offset + (uint64_t)b * nd.nact + (uint64_t)a] = 1.f / (float)nd.nact;
            const Engine::CheckResult good = e.check(st, 600000, 600000, 2), bad = e.check(uni, 600000, 600000, 2);
            VCHECK(good.worst < 0.12 && bad.worst > 0.5, "responder gains %.3f antes against solved play (want < 0.12) and %.3f against coin flips (want > 0.5)", good.worst, bad.worst);
            printf("    responder gains %.3f antes vs solved play, %.3f vs coin flips\n", good.worst, bad.worst);
            char tmpl[] = "/tmp/sgs_pine_XXXXXX";
            const int fd = mkstemp(tmpl);
            if (fd >= 0) close(fd);
            SolveSpec back;
            Strategy st2;
            VCHECK(e.save(st, tmpl) && Engine::loadSpec(tmpl, back) && back.game == PINEAPPLE && back.pineMode == PINE_LAZY, "a saved lazy-pineapple solve reads back as one");
            VCHECK(e.load(st2, tmpl) && st2.prob.size() == st.prob.size(), "and its strategy loads");
            unlink(tmpl);
            SolveSpec plo;
            VCHECK(Engine::loadSpec("out/plo4_3way.bin", plo) && plo.game == PLO4 && plo.pineMode == PINE_FLOP, "older solve files still read as PLO4");
        }
    }
}

void dramahaTests() {
    printf("[37] dramaha: showdown, and the tables behind the draw rule on Th9h2c\n");
    {
        // Showdown through the equity calculator: the Omaha half and the draw half are paid separately.
        EquitySpec sp;
        sp.game = DRAMAHA;
        sp.hands = {cards("AsAdAc7s7d"), cards("KhQh3s4d5c")};  // full house in hand; nut flush on the board's hearts
        sp.boards = {cards("Th9h2c6h8s")};
        EquityResult r = computeEquity(sp);
        VCHECK(r.error.empty() && r.exact && std::fabs(r.equity[0] - 0.5) < 1e-9 && std::fabs(r.part[0][1] - 1) < 1e-9 && std::fabs(r.part[1][0] - 1) < 1e-9,
               "aces full in hand against a made flush on board should split: %s", r.error.c_str());
        sp.hands = {cards("AhKh3h4h5h"), cards("KsQs3s4d5c")};  // a flush in hand that is also the nut flush in Omaha
        r = computeEquity(sp);
        VCHECK(r.error.empty() && std::fabs(r.equity[0] - 1) < 1e-9 && std::fabs(r.scoop[0] - 1) < 1e-9, "a hand that wins both halves scoops");
        sp.hands = {cards("AsKsQdJd2s"), cards("AdKdQsJs2d")};  // the same draw hand; nobody has a flush
        sp.boards = {cards("Th9h2c6c8s")};
        r = computeEquity(sp);
        VCHECK(r.error.empty() && std::fabs(r.part[1][0] - 0.5) < 1e-9 && std::fabs(r.equity[0] - 0.5) < 1e-9, "equal draw hands and equal Omaha hands split both halves");
    }
    const std::vector<Card> flop = cards("Th9h2c");
    DramahaAbs da;
    da.build(flop.data(), 2, 2);
    Rng rng(17);
    Card deck[49];
    int m = 0;
    for (int c = 0; c < 52; c++) if (c != flop[0] && c != flop[1] && c != flop[2]) deck[m++] = (Card)c;
    {
        int bad = 0, badB = 0;
        for (int n = 0; n < 20000; n++) {
            dealFront(deck, 49, 7, rng);
            Card h[5];
            memcpy(h, deck, 5);
            sortCards(h, 5);
            const Card board[5] = {flop[0], flop[1], flop[2], deck[5], deck[6]};
            if (da.omahaRank5(h, runoutId(deck[5], deck[6])) != omahaSlow5(h, board)) bad++;
            const int fb = da.flopBucket(h), tb = da.turnBucket(h, deck[5]);
            const int rb = da.riverBucket(omahaSlow5(h, board), rank5(h), runoutId(deck[5], deck[6]));
            if (fb < 0 || fb >= DramahaAbs::FLOP_BUCKETS || tb < 0 || tb >= DramahaAbs::TURN_BUCKETS || rb < 0 || rb >= DramahaAbs::RIVER_BUCKETS) badB++;
        }
        VCHECK(bad == 0, "five-card Omaha rank differs from brute force in %d of 20000 spots", bad);
        VCHECK(badB == 0, "%d hands fell outside the hand groups", badB);
        int mono = 0;
        for (int v = 2; v < 7463; v++) if (da.drawPctK[(size_t)v] < da.drawPctK[(size_t)v - 1] || da.drawClass[(size_t)v] < da.drawClass[(size_t)v - 1]) mono++;
        const size_t rid = (size_t)runoutId(deck[5], deck[6]);
        for (int v = 2; v < 7463; v++) if (da.riverPctK[rid * 7463 + (size_t)v] < da.riverPctK[rid * 7463 + (size_t)v - 1] || da.riverBin[rid * 7463 + (size_t)v] < da.riverBin[rid * 7463 + (size_t)v - 1]) mono++;
        VCHECK(mono == 0 && da.drawClass[1] == 0 && da.drawClass[7462] == DramahaAbs::DRAW_CLASSES - 1, "a better hand must never score lower (%d breaks)", mono);
        double tot = 0;
        for (double c : da.drawCounts) tot += c;
        VCHECK(std::fabs(tot - 1) < 1e-9 && da.drawCounts[0] < 0.03 && da.drawCounts[0] > 0.002, "draw counts sum to %.4f, pat %.4f", tot, da.drawCounts[0]);
    }
    {
        // Draw-half tables against a separate loop over every way to fill the hand.
        double worst = 0;
        for (int n = 0; n < 12; n++) {
            dealFront(deck, 49, 3, rng);
            Card k[5] = {deck[0], deck[1], deck[2]};
            sortCards(k, 3);
            double s = 0;
            int cnt = 0;
            for (int x = 3; x < 49; x++) for (int y = x + 1; y < 49; y++) { k[3] = deck[x]; k[4] = deck[y]; s += da.drawPctK[rank5(k)]; cnt++; }
            worst = std::max(worst, std::fabs(s / cnt - da.d3[handIndex3(k[0], k[1], k[2])]));
            s = 0; cnt = 0;
            Card p2[5] = {deck[0], deck[1]};
            for (int x = 2; x < 49; x++) for (int y = x + 1; y < 49; y++) for (int z = y + 1; z < 49; z++) { p2[2] = deck[x]; p2[3] = deck[y]; p2[4] = deck[z]; s += da.drawPctK[rank5(p2)]; cnt++; }
            worst = std::max(worst, std::fabs(s / cnt - da.d2[(size_t)pairId(deck[0], deck[1])]));
        }
        VCHECK(worst < 1e-4, "draw-half tables are off by up to %.6f", worst);
        // Omaha-half tables against a separate sample: kept cards, random new ones, random runout.
        double worstO = 0;
        for (int n = 0; n < 6; n++) {
            dealFront(deck, 49, 4, rng);
            for (int kn = 3; kn <= 4; kn++) {
                Card k[4];
                memcpy(k, deck, (size_t)kn);
                sortCards(k, kn);
                Rng r2(1000 + (uint64_t)n);
                Card rest[49];
                memcpy(rest, deck + kn, (size_t)(49 - kn));
                double s = 0;
                const int S = 30000;
                for (int i = 0; i < S; i++) {
                    dealFront(rest, 49 - kn, 5 - kn + 2, r2);
                    Card h[5];
                    memcpy(h, k, (size_t)kn);
                    memcpy(h + kn, rest, (size_t)(5 - kn));
                    const int rid = runoutId(rest[5 - kn], rest[5 - kn + 1]);
                    const Card board[5] = {flop[0], flop[1], flop[2], rest[5 - kn], rest[5 - kn + 1]};
                    s += da.riverPctK[(size_t)rid * 7463 + omahaSlow5(h, board)] / 255.0;
                }
                const double table = kn == 3 ? da.o3[handIndex3(k[0], k[1], k[2])] : da.o4[handIndex4(k[0], k[1], k[2], k[3])];
                worstO = std::max(worstO, std::fabs(s / S - table));
            }
        }
        VCHECK(worstO < 0.05, "Omaha-half tables are off by up to %.4f against a separate sample", worstO);
        printf("    draw-half tables exact to %.1e, Omaha-half tables within %.3f of a separate sample\n", worst, worstO);
    }
    printf("[38] dramaha: the draw rule\n");
    {
        auto rule = [&](const char* hs, std::string* thrown) {
            std::vector<Card> h = cards(hs);
            sortCards(h.data(), 5);
            DrawOption o[32], best;
            int bi = 0;
            const int n = da.options(h.data(), o, &bi);
            const int keep = da.choose(h.data(), &best);
            for (int i = 0; i < n; i++) VCHECK(o[i].value() <= best.value() + 1e-9, "%s: the rule's choice is not its own best option", hs);
            if (thrown) { thrown->clear(); for (int i = 0; i < 5; i++) if (!(keep >> i & 1)) *thrown += cardStr(h[(size_t)i]); }
            return 5 - best.kept;
        };
        std::string th;
        VCHECK(rule("KsKdKc4s4d", &th) == 0, "a full house stands pat (threw %s)", th.c_str());
        VCHECK(rule("AcQc8c6c3c", &th) == 0, "an ace-high flush stands pat (threw %s)", th.c_str());
        VCHECK(rule("8s7d6c5s4d", &th) == 0, "a straight stands pat (threw %s)", th.c_str());
        rule("QsQdQc7c4d", &th);
        VCHECK(th.find('Q') == std::string::npos, "three queens are kept (threw %s)", th.c_str());
        rule("AsAd7c4s3d", &th);
        VCHECK(th.find('A') == std::string::npos, "a pair of aces is kept (threw %s)", th.c_str());
        VCHECK(rule("KsKd5c5s3d", &th) == 1 && th == "3d", "two pair draws one (threw %s)", th.c_str());
        // Against dealing the options out: the rule's choice should be within a point or so of the best.
        const char* hands[5] = {"AhAdKh7s2d", "8h7h6h5hKs", "QsQdQc7c4d", "JsTs8d7d3c", "AsKsQs4s3d"};
        double worst = 0;
        for (const char* hs : hands) {
            std::vector<Card> h = cards(hs);
            sortCards(h.data(), 5);
            DrawOption o[32];
            int bi = 0;
            const int n = da.options(h.data(), o, &bi, true);
            std::vector<int> order((size_t)n);
            for (int i = 0; i < n; i++) order[(size_t)i] = i;
            std::sort(order.begin(), order.end(), [&](int x, int y) { return o[x].value() > o[y].value(); });
            const int ruleMask = da.choose(h.data());
            int masks[7], nm = 0;
            masks[nm++] = ruleMask;
            for (int i = 0; i < n && nm < 7; i++) if (o[order[(size_t)i]].keepMask != ruleMask) masks[nm++] = o[order[(size_t)i]].keepMask;
            double tot[7], se[7], om[7], dr[7];
            dramahaSimulateDraw(da, h.data(), 3, masks, nm, 30000, 9, 2, tot, se, om, dr);
            double best = tot[0];
            for (int i = 1; i < nm; i++) best = std::max(best, tot[i]);
            worst = std::max(worst, best - tot[0]);
            VCHECK(tot[0] > best - 0.02, "%s: the rule's draw earns %.3f of the pot dealt out, the best of its top seven %.3f", hs, tot[0], best);
            VCHECK(std::fabs(om[0] + dr[0] - 2 * tot[0]) < 1e-9, "halves do not add up");
        }
        printf("    dealt out, the rule's choice is within %.1f%% of the pot of the best option on five test hands\n", 100 * worst);
    }
    printf("[39] dramaha: the betting engine pays what a separate deal-out says\n");
    SolveSpec spec;
    spec.game = DRAMAHA;
    for (int i = 0; i < 3; i++) spec.flop[i] = flop[(size_t)i];
    spec.tree.players = 3;
    Engine e;
    std::string err;
    const bool ok = e.init(spec, "", "", 2, &err, false);
    VCHECK(ok, "engine init: %s", err.c_str());
    if (ok) {
        // Everyone checks to the river; there the button bets pot with a top-class draw hand and is called twice.
        std::vector<float> s = passive(e);
        betWith(e, s, "x/x/x/x/x/x/x/x", [](int b) { return b % DramahaAbs::DRAW_CLASSES == DramahaAbs::DRAW_CLASSES - 1; });
        const std::vector<float>* seats[MAX_PLAYERS] = {&s, &s, &s};
        double ev[3];
        const uint64_t N = 600000;
        e.simulate(seats, nullptr, N, 21, ev, 2);
        VCHECK(std::fabs(ev[0] + ev[1] + ev[2]) < 1e-6, "chips are not conserved (%.6f)", ev[0] + ev[1] + ev[2]);
        Rng r3(123);
        double sum[3] = {0, 0, 0}, bets = 0, drawn = 0;
        for (uint64_t n = 0; n < N; n++) {
            // Deal by hand: five each, turn, river, then replacement cards straight off the deck.
            dealFront(deck, 49, 17 + 15, r3);
            const Card board[5] = {flop[0], flop[1], flop[2], deck[15], deck[16]};
            uint16_t om[3], dr[3];
            int next = 17;
            for (int p = 0; p < 3; p++) {
                Card h[5];
                memcpy(h, deck + 5 * p, 5);
                sortCards(h, 5);
                const int keep = e.dra.choose(h);
                for (int j = 0; j < 5; j++) if (!(keep >> j & 1)) { h[j] = deck[next++]; drawn++; }
                om[p] = omahaSlow5(h, board);
                dr[p] = rank5(h);
            }
            const bool bet = e.dra.drawClass[dr[2]] == DramahaAbs::DRAW_CLASSES - 1;
            bets += bet;
            const double pot = bet ? 12 : 3, in = bet ? 4 : 1;
            for (int p = 0; p < 3; p++) sum[p] += (0.5 * shareOf(om, 3, 7, p) + 0.5 * shareOf(dr, 3, 7, p)) * pot - in;
        }
        for (int p = 0; p < 3; p++)
            VCHECK(std::fabs(sum[p] / (double)N - ev[p]) < 0.02, "seat %d: engine %.4f antes, separate deal-out %.4f", p + 1, ev[p], sum[p] / (double)N);
        VCHECK(std::fabs(bets / (double)N - (1 - DramahaAbs::DRAW_Q[DramahaAbs::DRAW_CLASSES - 1])) < 0.02, "the top draw class holds %.1f%% of hands, meant to be about %.0f%%",
               100 * bets / (double)N, 100 * (1 - DramahaAbs::DRAW_Q[DramahaAbs::DRAW_CLASSES - 1]));
        printf("    button bets %.1f%% of rivers, %.2f cards drawn per player; results by seat %.3f, %.3f, %.3f antes (deal-out %.3f, %.3f, %.3f)\n",
               100 * bets / (double)N, drawn / (3.0 * (double)N), ev[0], ev[1], ev[2], sum[0] / (double)N, sum[1] / (double)N, sum[2] / (double)N);
    }
    printf("[40] dramaha: the solver learns a heads-up pot\n");
    {
        SolveSpec hu = spec;
        hu.tree.players = 2;
        hu.tree.stack = 10;
        for (int st = 0; st < 3; st++) hu.tree.betSizes[st] = {1.0};
        Engine e2;
        const bool ok2 = e2.init(hu, "", "", 2, &err, false);
        VCHECK(ok2, "engine init: %s", err.c_str());
        if (ok2) {
            Tables t;
            e2.allocate(t);
            e2.train(t, nullptr, -1, 1500000, 2, 3, 0.1, nullptr);
            Strategy st = e2.finish(t, 1500000);
            Strategy uni = st;
            for (const Node& nd : e2.tree.nodes)
                if (nd.type == DECISION)
                    for (int b = 0; b < e2.nb[nd.street]; b++)
                        for (int a = 0; a < nd.nact; a++) uni.prob[nd.offset + (uint64_t)b * nd.nact + (uint64_t)a] = 1.f / (float)nd.nact;
            const Engine::CheckResult good = e2.check(st, 600000, 600000, 2), bad = e2.check(uni, 600000, 600000, 2);
            VCHECK(good.worst < 0.12 && bad.worst > 0.5, "responder gains %.3f antes against solved play (want < 0.12) and %.3f against coin flips (want > 0.5)", good.worst, bad.worst);
            printf("    responder gains %.3f antes vs solved play, %.3f vs coin flips\n", good.worst, bad.worst);
        }
    }
}

void sideGameTests() {
    printf("[41] nit game and squid game: what a round is worth, against rounds played out\n");
    {
        struct Case { int kind; int n; int won[6]; int scoring; };
        const Case cases[] = {{SIDE_NIT, 6, {0, 0, 0, 0, 0, 0}, 0}, {SIDE_NIT, 5, {0, 1, 0, 1, 0, 0}, 0}, {SIDE_NIT, 3, {0, 0, 1, 0, 0, 0}, 0},
                              {SIDE_SQUID, 6, {0, 0, 0, 0, 0, 0}, SQUID_FLAT}, {SIDE_SQUID, 5, {2, 0, 1, 0, 0, 0}, SQUID_FLAT}, {SIDE_SQUID, 3, {0, 0, 3, 0, 0, 0}, SQUID_FLAT},
                              {SIDE_SQUID, 6, {0, 0, 0, 0, 0, 0}, SQUID_RISING}, {SIDE_SQUID, 4, {2, 0, 1, 0, 0, 0}, SQUID_RISING}};
        double worst = 0, worstSum = 0;
        for (const Case& c : cases) {
            SideGame g;
            g.kind = c.kind;
            g.val = 2;
            g.scoring = c.scoring;
            for (int i = 0; i < 6; i++) g.won[i] = c.won[i];
            double v[6], sum = 0;
            sideValues(g, c.n, v);
            for (int i = 0; i < c.n; i++) sum += v[i];
            worstSum = std::max(worstSum, std::fabs(sum));
            // Play the round out: pots go to a random player until one player is left without a win.
            Rng rng(77 + (uint64_t)c.n * 10 + (uint64_t)c.kind);
            double tot[6] = {0};
            const int R = 400000;
            for (int r = 0; r < R; r++) {
                int w[6], none = 0;
                for (int i = 0; i < c.n; i++) { w[i] = c.won[i]; if (!w[i]) none++; }
                while (none > 1) {
                    const int x = (int)rng.below((uint32_t)c.n);
                    if (!w[x]) none--;
                    w[x] = c.kind == SIDE_NIT ? 1 : w[x] + 1;
                }
                int loser = 0;
                for (int i = 0; i < c.n; i++) if (!w[i]) loser = i;
                for (int i = 0; i < c.n; i++) {
                    if (i == loser) continue;
                    const double pay = g.val * (c.kind == SIDE_NIT ? 1 : squidWorth(c.scoring, w[i]));
                    tot[i] += pay;
                    tot[loser] -= pay;
                }
            }
            double scale = 1;
            for (int i = 0; i < c.n; i++) scale = std::max(scale, std::fabs(v[i]) / 4);
            for (int i = 0; i < c.n; i++) worst = std::max(worst, std::fabs(tot[i] / R - v[i]) / scale);
        }
        VCHECK(worstSum < 1e-9, "side-game values do not sum to zero (%.2e)", worstSum);
        VCHECK(worst < 0.08, "side-game values are off by up to %.3f against rounds played out (payout 2; in antes, or as a share of a quarter of the largest value where that is bigger)", worst);
        {
            // Doubling squids have too heavy a tail to check by playing rounds out, so one case by hand:
            // three players, one has a squid. Before one of the other two wins, the holder collects X more
            // with P(X = j) = (1/3)^j * 2/3, and a stack of k is worth 2^k - 1, so its stack is worth
            // 2 * (2/3) / (1 - 2/3) - 1 = 3 payouts on average.
            SideGame d;
            d.kind = SIDE_SQUID;
            d.val = 2;
            d.scoring = SQUID_DOUBLING;
            d.won[0] = 1;
            double v[6];
            sideValues(d, 3, v);
            VCHECK(std::fabs(v[0] - 6) < 1e-6 && std::fabs(v[0] + v[1] + v[2]) < 1e-6 && std::fabs(v[1] - v[2]) < 1e-12, "doubling squids, three players, one holder: %.6f, %.6f, %.6f (want 6, -3, -3)", v[0], v[1], v[2]);
        }
        // The published stand-up game number: six players, a fresh round, payout 3: winning instead of
        // another chip-holder winning is worth 6 x 3 / 5 = 3.6.
        SideGame g;
        g.kind = SIDE_NIT;
        g.val = 3;
        double mine[6], theirs[6];
        sideDelta(g, 6, 0, mine);
        sideDelta(g, 6, 1, theirs);
        VCHECK(std::fabs((mine[0] - theirs[0]) - 3.6) < 1e-9, "fresh six-handed nit game at 3: a pot is worth %.3f more won than lost to another chip-holder, want 3.6", mine[0] - theirs[0]);
        printf("    values within %.3f of 400,000 rounds played out in eight states (flat and rising squid scoring)\n", worst);
    }
    printf("[42] nit game on top of pineapple: the engine pays chips plus the change in the round's value\n");
    {
        SolveSpec spec;
        spec.game = PINEAPPLE;
        const std::vector<Card> flop = cards("Th9h2c");
        for (int i = 0; i < 3; i++) spec.flop[i] = flop[(size_t)i];
        spec.tree.players = 3;
        spec.side.kind = SIDE_NIT;
        spec.side.val = 3;
        spec.side.won[1] = 1;
        Engine e;
        std::string err;
        const bool ok = e.init(spec, "", "", 2, &err, false);
        VCHECK(ok, "engine init: %s", err.c_str());
        if (ok) {
            std::vector<float> s = passive(e);
            const std::vector<float>* seats[MAX_PLAYERS] = {&s, &s, &s};
            double ev[3];
            const uint64_t N = 600000;
            e.simulate(seats, nullptr, N, 21, ev, 2);
            VCHECK(std::fabs(ev[0] + ev[1] + ev[2]) < 1e-4, "chips and side-game value are not conserved (%.6f)", ev[0] + ev[1] + ev[2]);
            Rng rng(99);
            Card deck[49];
            int m = 0;
            for (int c = 0; c < 52; c++) if (c != flop[0] && c != flop[1] && c != flop[2]) deck[m++] = (Card)c;
            double sum[3] = {0, 0, 0};
            for (uint64_t n = 0; n < N; n++) {
                dealFront(deck, 49, 11, rng);
                const Card board[5] = {flop[0], flop[1], flop[2], deck[9], deck[10]};
                uint16_t r[3];
                for (int p = 0; p < 3; p++) {
                    Card h[3] = {deck[3 * p], deck[3 * p + 1], deck[3 * p + 2]};
                    sortCards(h, 3);
                    const int th = e.pine.thrown[handIndex3(h[0], h[1], h[2])];
                    r[p] = holdemSlow(h[th == 0 ? 1 : 0], h[th == 2 ? 1 : 2], board, 5);
                }
                int w = -1;
                for (int p = 0; p < 3; p++) if (shareOf(r, 3, 7, p) == 1.0) w = p;
                double d[6] = {0};
                sideDelta(spec.side, 3, w, d);
                for (int p = 0; p < 3; p++) sum[p] += shareOf(r, 3, 7, p) * 3 - 1 + d[p];
            }
            for (int p = 0; p < 3; p++)
                VCHECK(std::fabs(sum[p] / (double)N - ev[p]) < 0.03, "seat %d: engine %.4f antes, separate deal-out %.4f", p + 1, ev[p], sum[p] / (double)N);
            printf("    checked down, seat 2 already safe: results by seat %.3f, %.3f, %.3f antes (deal-out %.3f, %.3f, %.3f)\n", ev[0], ev[1], ev[2],
                   sum[0] / (double)N, sum[1] / (double)N, sum[2] / (double)N);
            // First to act bets and both others fold, every hand: it takes the two antes and clears its
            // chip, which leaves seat 3 as the one who pays (3 each to two players).
            std::vector<float> t = s;
            auto force = [&](const char* path, const char* label) {
                const Node& nd = e.tree.nodes[(size_t)e.tree.walk(path)];
                for (int b = 0; b < e.nb[nd.street]; b++)
                    for (int a = 0; a < nd.nact; a++) t[nd.offset + (uint64_t)b * nd.nact + (uint64_t)a] = strcmp(nd.label[a], label) ? 0.f : 1.f;
            };
            force("", "b100");
            force("b100", "f");
            force("b100/f", "f");
            const std::vector<float>* seats2[MAX_PLAYERS] = {&t, &t, &t};
            e.simulate(seats2, nullptr, 20000, 3, ev, 2);
            VCHECK(std::fabs(ev[0] - 6.5) < 1e-4 && std::fabs(ev[1] + 1) < 1e-4 && std::fabs(ev[2] + 5.5) < 1e-4,
                   "a folded-out pot: want +6.5, -1, -5.5 antes by seat, got %.3f, %.3f, %.3f", ev[0], ev[1], ev[2]);
            char tmpl[] = "/tmp/sgs_side_XXXXXX";
            const int fd = mkstemp(tmpl);
            if (fd >= 0) close(fd);
            Strategy st;
            st.prob = s;
            st.rowWeight.assign(e.rows, 1.f);
            SolveSpec back;
            VCHECK(e.save(st, tmpl) && Engine::loadSpec(tmpl, back) && back.side == spec.side && back.game == PINEAPPLE && back.bjButtonFirst == spec.bjButtonFirst,
                   "a solve with a side game reads back with it");
            unlink(tmpl);
            SolveSpec plo;
            VCHECK(Engine::loadSpec("out/plojack_3way.bin", plo) && !plo.side.on() && plo.bjButtonFirst, "older solve files read back with no side game");
        }
    }
}

void holdemTests() {
    printf("[43] hold'em before the flop: chips conserved, the check finds nothing, a nit game loosens every seat\n");
    {
        double vp[6], ev[6], gain, sum, vp2[6], ev2[6], gain2, sum2;
        preflopSelfCheck(2, 0, nullptr, 4000000, vp, ev, &gain, &sum);
        VCHECK(std::fabs(sum) < 1e-6 && gain < 0.02, "heads-up: results sum to %.6f, a re-trained seat gains %.3f big blinds", sum, gain);
        VCHECK(vp[0] > 0.6 && vp[0] < 0.97 && ev[1] > ev[0], "heads-up: the small blind plays %.0f%% of hands and earns %.3f against %.3f", 100 * vp[0], ev[0], ev[1]);
        preflopSelfCheck(3, 0, nullptr, 3000000, vp, ev, &gain, &sum);
        preflopSelfCheck(3, 3, nullptr, 3000000, vp2, ev2, &gain2, &sum2);
        // The nit-game run's gain comes out between about 0.02 and 0.04 from run to run (threads interleave,
        // and with 3 big blinds riding on every pot the stakes are bigger), so its limit is 0.05.
        VCHECK(std::fabs(sum) < 1e-6 && std::fabs(sum2) < 1e-4 && gain < 0.03 && gain2 < 0.05, "three-handed: sums %.6f / %.6f, gains %.3f / %.3f", sum, sum2, gain, gain2);
        VCHECK(vp2[0] > vp[0] + 0.05 && vp2[1] > vp[1] + 0.05, "a nit game at 3 big blinds should loosen the button (%.0f%% -> %.0f%%) and the small blind (%.0f%% -> %.0f%%)",
               100 * vp[0], 100 * vp2[0], 100 * vp[1], 100 * vp2[1]);
        printf("    three-handed, hands played by choice: button %.0f%% -> %.0f%%, small blind %.0f%% -> %.0f%%, big blind %.0f%% -> %.0f%% with a nit game at 3\n",
               100 * vp[0], 100 * vp2[0], 100 * vp[1], 100 * vp2[1], 100 * vp[2], 100 * vp2[2]);
    }
    printf("[44] hold'em from the flop: ranges, a heads-up pot at a six-handed nit table\n");
    {
        const std::vector<float> all = topRange(100), ten = topRange(10);
        double sAll = 0, sTen = 0;
        for (int i = 0; i < 1326; i++) { sAll += all[(size_t)i]; sTen += ten[(size_t)i]; }
        const std::vector<Card> aa = cards("AsAd"), junk = cards("7s2d");
        VCHECK(std::fabs(sAll - 1326) < 1e-6 && std::fabs(sTen - 132.6) < 0.01 && ten[(size_t)pairId(aa[0], aa[1])] == 1.f && ten[(size_t)pairId(junk[0], junk[1])] == 0.f,
               "ranges: all hands %.1f combinations, top 10%% %.1f", sAll, sTen);
        SolveSpec spec;
        spec.game = HOLDEM;
        const std::vector<Card> flop = cards("Ks7d2c");
        for (int i = 0; i < 3; i++) spec.flop[i] = flop[(size_t)i];
        spec.tree.players = 2;
        spec.tree.ante = 2.75;
        spec.tree.stack = 97.5;
        spec.range[0] = topRange(40);
        spec.rangePct[0] = 40;
        spec.side.kind = SIDE_NIT;
        spec.side.val = 3;
        spec.side.table = 6;
        spec.side.won[3] = 1;  // one of the four players not in the hand is already safe
        Engine e;
        std::string err;
        const bool ok = e.init(spec, "", "", 2, &err, false);
        VCHECK(ok, "engine init: %s", err.c_str());
        if (ok) {
            std::vector<float> s = passive(e);
            const std::vector<float>* seats[MAX_PLAYERS] = {&s, &s};
            double ev[2];
            const uint64_t N = 500000;
            e.simulate(seats, nullptr, N, 21, ev, 2);
            // Dealt here: seat 1 from the top 40%, seat 2 any two cards, checked down; five players hold a chip.
            Rng rng(5);
            Card deck[49];
            int m = 0;
            for (int c = 0; c < 52; c++) if (c != flop[0] && c != flop[1] && c != flop[2]) deck[m++] = (Card)c;
            SideGame g = spec.side;
            double win[6], lose[6], sum[2] = {0, 0};
            sideDelta(g, 6, 0, win);
            sideDelta(g, 6, 1, lose);
            VCHECK(std::fabs(win[0] - 3.6) < 1e-9 && std::fabs(win[1] + 0.9) < 1e-9, "five chips left at 3: scooping is worth %.3f and costs the other player %.3f (want 3.6 and -0.9)", win[0], win[1]);
            for (uint64_t n = 0; n < N;) {
                dealFront(deck, 49, 6, rng);
                const float w = spec.range[0][(size_t)pairId(deck[0], deck[1])];
                if (w < 1.f && rng.uniform() >= w) continue;
                n++;
                const Card board[5] = {flop[0], flop[1], flop[2], deck[4], deck[5]};
                const uint16_t r0 = holdemSlow(deck[0], deck[1], board, 5), r1 = holdemSlow(deck[2], deck[3], board, 5);
                sum[0] += r0 > r1 ? 2.75 + win[0] : r0 < r1 ? -2.75 + lose[0] : 0;
                sum[1] += r1 > r0 ? 2.75 + lose[1] : r1 < r0 ? -2.75 + win[1] : 0;
            }
            VCHECK(std::fabs(sum[0] / (double)N - ev[0]) < 0.04 && std::fabs(sum[1] / (double)N - ev[1]) < 0.04, "engine %.3f, %.3f; separate deal-out %.3f, %.3f", ev[0],
                   ev[1], sum[0] / (double)N, sum[1] / (double)N);
            VCHECK(ev[0] > ev[1] + 0.3, "the seat with the stronger range should do better checked down (%.3f against %.3f)", ev[0], ev[1]);
            printf("    checked down, top 40%% against any two: %.3f and %.3f big blinds (deal-out %.3f and %.3f)\n", ev[0], ev[1], sum[0] / (double)N, sum[1] / (double)N);
        }
    }
}

}  // namespace

int runVariantTests() {
    failures = 0;
    initEval();
    pineappleTests();
    dramahaTests();
    sideGameTests();
    holdemTests();
    return failures;
}

}  // namespace sg
