// House-rule and symmetry checks, run as part of `sgs selftest`.
//
// Everything here is compared against something computed a second, slower way inside this file:
// a five-card-at-a-time Omaha scorer, a from-scratch blackjack total, a brute-force runout loop.
// None of the reference code shares tables or helpers with the fast paths beyond rank5().
#include "eval.h"
#include "bj.h"
#include "equity.h"
#include "solver.h"
#include "rangecoder.h"
#include <cstdio>
#include <cmath>
#include <memory>
#include <set>
#include <unistd.h>

namespace sg {

static int ruleFailures = 0;
#define RCHECK(cond, ...) do { if (!(cond)) { ruleFailures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Best rank one hole pair makes with exactly three board cards, five cards at a time.
static uint16_t pairRankSlow(Card a, Card b, const Card* board, int nb) {
    uint16_t best = 0;
    for (int x = 0; x < nb; x++) for (int y = x + 1; y < nb; y++) for (int z = y + 1; z < nb; z++) {
        Card c[5] = {a, b, board[x], board[y], board[z]};
        uint16_t r = rank5(c);
        if (r > best) best = r;
    }
    return best;
}

static uint16_t omahaSlow4(const Card* h, const Card* board, int nb) {
    uint16_t best = 0;
    for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) {
        uint16_t r = pairRankSlow(h[i], h[j], board, nb);
        if (r > best) best = r;
    }
    return best;
}

// Blackjack total written the way a player counts: aces as 11, then drop 10 per ace while over 21.
static int bjTotalSlow(const std::vector<Card>& cards, bool* softOut = nullptr) {
    int total = 0, aces = 0;
    for (Card c : cards) {
        int r = c >> 2;
        if (r == 12) { total += 11; aces++; }
        else total += r >= 8 ? 10 : r + 2;
    }
    while (total > 21 && aces > 0) { total -= 10; aces--; }
    if (softOut) *softOut = aces > 0;
    return total;
}

static std::vector<Card> cards(const char* s) {
    std::vector<Card> c;
    parseCards(s, c);
    return c;
}

static BJState bjOf(const char* s) {
    BJState b;
    for (Card c : cards(s)) b.add(c);
    return b;
}

static void testShares() {
    printf("[8] blackjack half: who gets paid\n");
    auto shares = [](std::vector<int> finals) {
        std::vector<double> out(finals.size());
        bjShares(finals.data(), (int)finals.size(), out.data());
        return out;
    };
    auto same = [](const std::vector<double>& a, std::vector<double> want) {
        for (size_t i = 0; i < a.size(); i++) if (std::fabs(a[i] - want[i]) > 1e-12) return false;
        return a.size() == want.size();
    };
    RCHECK(same(shares({20, 19, 18}), {1, 0, 0}), "highest total takes the half");
    RCHECK(same(shares({19, 20, 20}), {0, 0.5, 0.5}), "equal totals split");
    RCHECK(same(shares({-1, 12, -1}), {0, 1, 0}), "any live total beats a bust");
    RCHECK(same(shares({-1, -1}), {0.5, 0.5}), "everybody bust heads-up is a table split");
    RCHECK(same(shares({-1, -1, -1, -1, -1, -1}), {1 / 6., 1 / 6., 1 / 6., 1 / 6., 1 / 6., 1 / 6.}),
           "everybody bust six-handed is a table split");
    // A two-card 21 and a made 21 are the same hand under the house rules.
    int natural = bjOf("AsKd").total(), made = bjOf("7s7d7h").total(), madeSoft = bjOf("As4d6h").total();
    RCHECK(natural == 21 && made == 21 && madeSoft == 21, "three ways to 21 (%d %d %d)", natural, made, madeSoft);
    RCHECK(same(shares({natural, made, madeSoft, 20}), {1 / 3., 1 / 3., 1 / 3., 0}), "two-card 21 ties a made 21");

    // Totals from the fast state against the slow count, over every hand of up to 4 cards from a
    // reduced deck that still has every rank (one suit plus three more aces and tens).
    std::vector<Card> pool;
    for (int r = 0; r < 13; r++) pool.push_back((Card)(r * 4));
    for (int s = 1; s < 4; s++) { pool.push_back((Card)(12 * 4 + s)); pool.push_back((Card)(8 * 4 + s)); }
    int bad = 0, seen = 0;
    const int np = (int)pool.size();
    for (int mask = 1; mask < (1 << np); mask++) {
        if (__builtin_popcount(mask) > 4) continue;
        std::vector<Card> h;
        BJState st;
        for (int i = 0; i < np; i++) if (mask >> i & 1) { h.push_back(pool[i]); st.add(pool[i]); }
        bool soft;
        int want = bjTotalSlow(h, &soft);
        seen++;
        if (st.total() != want || (want <= 21 && st.soft() != soft)) bad++;
    }
    RCHECK(bad == 0, "%d of %d blackjack totals disagree with the slow count", bad, seen);

    // Random totals: shares always sum to one and never go to a busted player unless all busted.
    Rng rng(7);
    for (int it = 0; it < 20000; it++) {
        int n = 2 + (int)rng.below(5), finals[BJ_MAX_PLAYERS];
        bool allBust = true;
        for (int i = 0; i < n; i++) {
            finals[i] = rng.below(3) == 0 ? -1 : 4 + (int)rng.below(18);
            if (finals[i] >= 0) allBust = false;
        }
        double out[BJ_MAX_PLAYERS], sum = 0;
        bjShares(finals, n, out);
        for (int i = 0; i < n; i++) {
            sum += out[i];
            if (!allBust && finals[i] < 0 && out[i] != 0) bad++;
        }
        if (std::fabs(sum - 1) > 1e-12) bad++;
    }
    RCHECK(bad == 0, "%d random share vectors broke a rule", bad);
}

// Plays the hit/stand phase with the built-in fallback rule (hit hard 14 or less, hit soft 17 or
// less), which is what an empty policy does, on hand-built decks so every card is known.
static void testPlayOut() {
    printf("[9] hit/stand phase on scripted decks\n");
    BJPolicy rule;  // never trained: plays the fallback rule
    Rng rng(1);
    auto play = [&](std::vector<const char*> hands, const char* stub) {
        BJState st[BJ_MAX_PLAYERS];
        for (size_t i = 0; i < hands.size(); i++) st[i] = bjOf(hands[i]);
        std::vector<Card> s = cards(stub);
        std::vector<double> out(hands.size());
        bjPlayOut(rule, (int)hands.size(), st, s.data(), (int)s.size(), rng, out.data());
        return out;
    };
    auto same = [](const std::vector<double>& a, std::vector<double> want) {
        for (size_t i = 0; i < a.size(); i++) if (std::fabs(a[i] - want[i]) > 1e-12) return false;
        return a.size() == want.size();
    };
    RCHECK(same(play({"9s5d", "9h4c"}, "KsQs2c"), {0.5, 0.5}), "both players bust: table split");
    RCHECK(same(play({"KsQd", "7h5c", "9h5s"}, "9cKh2c"), {0, 1, 0}), "a made 21 beats a pat 20; third player busts");
    RCHECK(same(play({"AsKd", "7h7c"}, "7d2c"), {0.5, 0.5}), "two-card 21 splits with 7-7-7");
    RCHECK(same(play({"9s5d", "9h7c"}, "KsQs"), {0, 1}), "first player busts silently, second stands on 16 and wins");
    RCHECK(same(play({"As6d", "Th7c"}, "9s2c"), {0, 1}), "soft 17 hits, makes hard 16, loses to 17");
    RCHECK(same(play({"2s2d", "Th9c"}, "3s4sTs6s"), {1, 0}), "2-2 draws 3, 4, T for 21 and beats 19");
    RCHECK(same(play({"2h2c", "Td9d"}, "3h4h5h6h"), {0, 1}), "2-2 draws 3, 4, 5, stands on 16 and loses to 19");
    RCHECK(same(play({"KsQd"}, ""), {1}), "a lone player takes the half");
    // Cards come off the stub in order, one player at a time: seat 1 takes both of its cards
    // before seat 2 sees the next one.  (Dealt one card each in turn, seat 2 would make 20 and win.)
    RCHECK(same(play({"2s3d", "9h5c"}, "4s6sKd7c"), {1, 0}), "seat 1 draws 4 and 6 for 15, seat 2 then draws the K and busts");
}

// Hit/stand order: the house rule is "starting from the dealer button".  Checked against a plain
// walk round the table from the button for every table size and every set of players still in.
static void testOrder() {
    printf("[23] hit/stand order starts at the button and skips folded players\n");
    auto is = [](unsigned alive, int n, bool buttonFirst, std::vector<int> want) {
        int order[BJ_MAX_PLAYERS];
        const int m = bjOrder(alive, n, buttonFirst, order);
        return std::vector<int>(order, order + m) == want;
    };
    RCHECK(is(0b1111, 4, true, {3, 0, 1, 2}), "four players, all in: button, then the betting order");
    RCHECK(is(0b0111, 4, true, {0, 1, 2}), "button folded: the first live seat after the button starts");
    RCHECK(is(0b1010, 4, true, {3, 1}), "button and seat 2 left: button first");
    RCHECK(is(0b1100, 4, true, {3, 2}), "button and the seat on its right: button first");
    RCHECK(is(0b1000, 4, true, {3}), "a lone button");
    RCHECK(is(0b1111, 4, false, {0, 1, 2, 3}), "left-of-button variant: the button acts last");
    RCHECK(is(0b1010, 4, false, {1, 3}), "left-of-button variant with folds");
    int bad = 0, cases = 0;
    for (int n = 2; n <= BJ_MAX_PLAYERS; n++)
        for (unsigned alive = 1; alive < (1u << n); alive++)
            for (int first = 0; first < 2; first++) {
                // Walk the table one seat at a time, from the button or from the seat after it.
                std::vector<int> want;
                for (int k = 0; k < n; k++) {
                    const int p = (n - 1 + k + (first ? 0 : 1)) % n;
                    if (alive >> p & 1) want.push_back(p);
                }
                cases++;
                if (!is(alive, n, first != 0, want)) bad++;
            }
    RCHECK(bad == 0, "%d of %d (table size, players in, variant) cases disagree with a walk round the table", bad, cases);
    printf("    %d cases\n", cases);
}

static void testSplitHand() {
    printf("[10] PLO / blackjack card split vs brute force, 200k random rivers\n");
    Rng rng(2026);
    Card d[52];
    for (int i = 0; i < 52; i++) d[i] = (Card)i;
    int bad = 0, choice = 0, badInfo = 0;
    const int N = 200000;
    for (int it = 0; it < N; it++) {
        dealFront(d, 52, 9, rng);
        const Card* h = d;
        const Card* board = d + 4;
        Triples t;
        makeTriples(board, 5, t);
        BJState bj;
        int left[2] = {-1, -1};
        uint16_t got = splitHand(h, t, bj, left);
        uint16_t want = omahaSlow4(h, board, 5);
        if (got != want) { bad++; continue; }
        // Every pair that makes the best PLO hand, and the blackjack hand it would leave.
        std::set<std::pair<int, int>> leftovers;  // (hard total, has ace)
        bool legal = false;
        for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) {
            if (pairRankSlow(h[i], h[j], board, 5) != want) continue;
            int o[2], m = 0;
            for (int k = 0; k < 4; k++) if (k != i && k != j) o[m++] = h[k];
            BJState s;
            s.add(o[0]);
            s.add(o[1]);
            leftovers.insert({s.hard, s.ace ? 1 : 0});
            if ((o[0] == left[0] && o[1] == left[1]) || (o[0] == left[1] && o[1] == left[0])) legal = true;
        }
        if (!legal) bad++;  // the blackjack hand must be what is left after locking a best PLO pair
        bool soft;
        int total = bjTotalSlow({(Card)left[0], (Card)left[1]}, &soft);
        if (bj.total() != total || bj.soft() != soft) bad++;
        if (leftovers.size() > 1) choice++;
        // The spelled-out split shown by `sgs advise --bj --hand ... --board ...` must say the same.
        const SplitInfo info = describeSplit(h, board);
        std::set<int> four = {info.plo[0], info.plo[1], info.bjCards[0], info.bjCards[1]}, mine(h, h + 4);
        if (info.rank != want || four != mine || info.bj.total() != total || info.bj.soft() != soft ||
            pairRankSlow((Card)info.plo[0], (Card)info.plo[1], board, 5) != want || info.tied != (leftovers.size() > 1))
            badInfo++;
    }
    RCHECK(badInfo == 0, "%d of %d spelled-out splits are wrong", badInfo, N);
    RCHECK(bad == 0, "%d of %d splits are wrong", bad, N);
    // How often the "which tied PLO pair do I lock" assumption matters at all.
    printf("    %d of %d river hands (%.2f%%) have tied best PLO pairs that leave different blackjack hands\n",
           choice, N, 100.0 * choice / N);
    // A known choice hand: on a rainbow broadway board A-K-T-x makes the nut straight three ways.
    std::vector<Card> h = cards("AsKdTh5c"), b = cards("AdKsQhJcTd");
    Triples t;
    makeTriples(b.data(), 5, t);
    BJState bj;
    int left[2];
    uint16_t r = splitHand(h.data(), t, bj, left);
    RCHECK(std::string(rankCategory(r)) == "straight", "broadway");
    RCHECK(bj.total() == 16 && bj.soft(), "keeps A-5 (soft 16) over K-5 or T-5 (got %s%d)", bj.soft() ? "soft " : "", bj.total());
    // Hands worked out by hand.
    auto split = [](const char* hand, const char* board) {
        std::vector<Card> hc = cards(hand), bc = cards(board);
        return describeSplit(hc.data(), bc.data());
    };
    auto pairIs = [](const int* got, const char* want) {
        std::vector<Card> w = cards(want);
        return (got[0] == w[0] && got[1] == w[1]) || (got[0] == w[1] && got[1] == w[0]);
    };
    SplitInfo a = split("AhKh7s5d", "Th9h2h5c3d");  // nut flush; the pair of fives is not the PLO hand
    RCHECK(pairIs(a.plo, "AhKh") && pairIs(a.bjCards, "7s5d") && a.bj.total() == 12 && !a.bj.soft() && !a.tied, "A-K suited flush leaves 7-5 = hard 12");
    SplitInfo b2 = split("AsKd7s5d", "Th9h2h5c3d");  // fives with an ace kicker: the ace is locked to PLO
    RCHECK(pairIs(b2.plo, "As5d") && pairIs(b2.bjCards, "Kd7s") && b2.bj.total() == 17 && !b2.tied,
           "a pair of fives with the ace kicker locks the ace: blackjack hand is K-7 = 17, not A-K");
    SplitInfo c = split("5s6d9hKc", "6h7c8s9dQs");  // 5-6 and 5-9 both make the nine-high straight
    RCHECK(c.tied && pairIs(c.plo, "5s6d") && pairIs(c.bjCards, "9hKc") && c.bj.total() == 19, "tied straights: keeps 9-K = 19 over 6-K = 16");
    SplitInfo d2 = split("AsAd9c2h", "AhKsQdJc3s");  // AA for trips, or A-9?  Trip aces K-Q wins.
    RCHECK(pairIs(d2.plo, "AsAd") && d2.bj.total() == 11 && !d2.bj.soft() && !d2.tied, "pocket aces make trips and leave 9-2 = 11");
    SplitInfo e2 = split("AsTd9c9h", "9s9d4c4h2s");  // quads
    RCHECK(pairIs(e2.plo, "9c9h") && e2.bj.total() == 21 && e2.bj.soft(), "pocket nines make quads and leave A-T = 21");
}

// Exact PLO4 equity by a plain double loop over turn and river.
static std::vector<double> ploEquitySlow(const std::vector<std::vector<Card>>& hands, const std::vector<Card>& flop) {
    uint64_t used = 0;
    for (auto& h : hands) for (Card c : h) used |= 1ULL << c;
    for (Card c : flop) used |= 1ULL << c;
    std::vector<double> eq(hands.size(), 0.0);
    long n = 0;
    for (int t = 0; t < 52; t++) {
        if (used >> t & 1) continue;
        for (int r = t + 1; r < 52; r++) {
            if (used >> r & 1) continue;
            Card board[5] = {flop[0], flop[1], flop[2], (Card)t, (Card)r};
            uint16_t best = 0;
            int cnt = 0;
            std::vector<uint16_t> rk(hands.size());
            for (size_t p = 0; p < hands.size(); p++) {
                rk[p] = omahaSlow4(hands[p].data(), board, 5);
                if (rk[p] > best) { best = rk[p]; cnt = 1; }
                else if (rk[p] == best) cnt++;
            }
            for (size_t p = 0; p < hands.size(); p++) if (rk[p] == best) eq[p] += 1.0 / cnt;
            n++;
        }
    }
    for (double& x : eq) x /= (double)n;
    return eq;
}

static void testSymmetry(const BJPolicy* bjPol) {
    printf("[11] equity: brute force, suit relabelling, seat order, sampling vs exact\n");
    Rng rng(99);
    Card d[52];
    for (int i = 0; i < 52; i++) d[i] = (Card)i;
    static const Game games[4] = {PLO4, PLO5, HOLDEM, PINEAPPLE};
    int bad = 0;
    double worst = 0;
    for (int it = 0; it < 40; it++) {
        dealFront(d, 52, 23, rng);
        const Game g = games[it % 4];
        const int hc = holeCards(g), np = 2 + it % 3;
        EquitySpec sp;
        sp.game = g;
        for (int p = 0; p < np; p++) sp.hands.push_back(std::vector<Card>(d + p * hc, d + (p + 1) * hc));
        sp.boards.push_back(std::vector<Card>(d + 20, d + 23));
        EquityResult base = computeEquity(sp);
        if (!base.exact) { bad++; continue; }
        if (g == PLO4) {
            std::vector<double> slow = ploEquitySlow(sp.hands, sp.boards[0]);
            for (int p = 0; p < np; p++) worst = std::max(worst, std::fabs(slow[p] - base.equity[p]));
        }
        // Relabel the suits: nothing about the answer may change.
        int perm[4] = {0, 1, 2, 3};
        for (int i = 3; i > 0; i--) std::swap(perm[i], perm[rng.below((uint32_t)i + 1)]);
        auto relabel = [&](std::vector<Card> v) { for (Card& c : v) c = (Card)((c & ~3) | perm[c & 3]); return v; };
        EquitySpec sw = sp;
        for (auto& h : sw.hands) h = relabel(h);
        sw.boards[0] = relabel(sw.boards[0]);
        EquityResult a = computeEquity(sw);
        for (int p = 0; p < np; p++) if (std::fabs(a.equity[p] - base.equity[p]) > 1e-12) bad++;
        // Reverse the seats: each hand keeps its own equity.
        EquitySpec rv = sp;
        std::reverse(rv.hands.begin(), rv.hands.end());
        EquityResult b = computeEquity(rv);
        for (int p = 0; p < np; p++) if (std::fabs(b.equity[np - 1 - p] - base.equity[p]) > 1e-12) bad++;
        double sum = 0;
        for (double x : base.equity) sum += x;
        if (std::fabs(sum - 1) > 1e-9) bad++;
    }
    RCHECK(bad == 0, "%d symmetry violations", bad);
    RCHECK(worst < 1e-12, "PLO4 exact equity differs from the brute-force loop by %.3g", worst);

    // Sampling against exact on one PLO4 flop spot, 3 players.
    EquitySpec sp;
    sp.game = PLO4;
    sp.hands = {cards("AsKsQdJd"), cards("TsTd8c7c"), cards("AhKh7d2d")};
    sp.boards = {cards("Th9h2c")};
    EquityResult ex = computeEquity(sp);
    sp.forceSampling = true;
    sp.iters = 400000;
    EquityResult mc = computeEquity(sp);
    RCHECK(ex.error.empty() && mc.error.empty() && ex.exact && !mc.exact, "exact and sampled paths (%s)", ex.error.c_str());
    if (!ex.error.empty() || !mc.error.empty()) return;
    for (int p = 0; p < 3; p++)
        RCHECK(std::fabs(ex.equity[p] - mc.equity[p]) < 0.004, "seat %d exact %.4f vs sampled %.4f", p, ex.equity[p], mc.equity[p]);
    printf("    wrap vs set vs nut flush draw on Th9h2c: %.4f / %.4f / %.4f (exact)\n", ex.equity[0], ex.equity[1], ex.equity[2]);

    // The split game: its PLO half must be the PLO4 equity, both halves sum to one, and with
    // identical random hands every seat gets a third of the PLO half.
    if (bjPol) {
        EquitySpec pj;
        pj.game = PLOJACK;
        pj.hands = sp.hands;
        pj.boards = sp.boards;
        pj.iters = 400000;
        pj.bjPolicy = bjPol;
        EquityResult r = computeEquity(pj);
        RCHECK(r.error.empty(), "split-game equity: %s", r.error.c_str());
        if (!r.error.empty()) return;
        double s0 = 0, s1 = 0, se = 0;
        for (int p = 0; p < 3; p++) {
            s0 += r.part[0][p];
            s1 += r.part[1][p];
            se += r.equity[p];
            RCHECK(std::fabs(r.part[0][p] - ex.equity[p]) < 0.004, "split-game PLO half %.4f vs PLO4 %.4f", r.part[0][p], ex.equity[p]);
            RCHECK(std::fabs(r.equity[p] - 0.5 * (r.part[0][p] + r.part[1][p])) < 1e-9, "pot share is the mean of the halves");
        }
        RCHECK(std::fabs(s0 - 1) < 1e-9 && std::fabs(s1 - 1) < 1e-9 && std::fabs(se - 1) < 1e-9, "halves sum to one (%.9f %.9f)", s0, s1);
    }
}

// Hit/stand values measured at the showdowns a betting strategy reaches (`sgs bj-ev --solve`).
// `e` is a three-handed split-game engine on `flop`, `allCheck` the strategy that always checks.
// Hit/stand re-solved on the showdowns a betting strategy reaches (trainShowdownBJ), on the two
// hand-made strategies of test 26.  `tellValues` is the shipped chart measured at the tell
// strategy's showdowns.
static void testResolvedShowdown(Engine& e, const std::vector<float>& allCheck, const std::vector<float>& tell, const ShowdownBJ& tellValues) {
    printf("[32] hit/stand re-solved at the showdowns a betting strategy reaches\n");
    const std::vector<ShowdownSource> tellSrc = {{&e, &tell}}, checkSrc = {{&e, &allCheck}};
    std::unique_ptr<BJLinePolicy> rs(new BJLinePolicy()), a1(new BJLinePolicy()), a2(new BJLinePolicy());
    // Input that is not a set of split-game strategies of one table size is refused.
    {
        std::vector<float> wrongSize(tell.size() + 1, 0.f);
        ShowdownChartCheck none;
        RCHECK(!trainShowdownBJ({}, *a1, nullptr, -1, 1000, 1, 1), "no sources must be refused");
        RCHECK(!trainShowdownBJ({{&e, &wrongSize}}, *a1, nullptr, -1, 1000, 1, 1), "a strategy of the wrong size must be refused");
        RCHECK(!trainShowdownBJ({{&e, nullptr}}, *a1, nullptr, -1, 1000, 1, 1) && !checkShowdownBJ({}, *a1, 1000, 1000, 1, 1, none),
               "a source without a strategy, and a check without sources, must be refused");
        bool untouched = true;
        for (const BJPolicy& pol : a1->line) for (double x : pol.strat) if (x != 0) untouched = false;
        RCHECK(untouched, "a refused training run must not touch the tables");
    }
    // One thread repeats exactly.
    trainShowdownBJ(tellSrc, *a1, nullptr, -1, 200000, 5, 1);
    trainShowdownBJ(tellSrc, *a2, nullptr, -1, 200000, 5, 1);
    RCHECK(a1->line[0].strat == a2->line[0].strat && a1->line[1].strat == a2->line[1].strat, "same deals, seed and one thread must give the same charts");

    // The tell strategy: after a bet the second player to hit or stand holds 20 or 21, every time.
    // Standing on 19 or less can then never win outright, so the button (first to act) and the last
    // player must take a card on 17, 18 and 19, which the random-hands chart stands on.
    RCHECK(trainShowdownBJ(tellSrc, *rs, nullptr, -1, 4000000, 3, 2), "training on the tell strategy's showdowns");
    const BJPolicy& bet = rs->line[1];
    for (int total = 17; total <= 19; total++) {
        const double first = bet.hitProb(BJPolicy::key(3, 0, 0, 0, 0, false, total), false, total);
        const double last = bet.hitProb(BJPolicy::key(3, 2, 1, 0, 0, false, total), false, total);
        RCHECK(first > 0.9 && last > 0.9, "after a bet, hard %d: re-solved chart hits %.2f first to act and %.2f last behind a pat bettor (want both near 1)", total, first, last);
    }
    const double shippedFirst19 = e.bj.hitProb(BJPolicy::key(3, 0, 0, 0, 0, false, 19), false, 19);
    RCHECK(shippedFirst19 < 0.1, "the random-hands chart should stand on hard 19 first to act (hits %.2f)", shippedFirst19);
    // In checked pots the tell says nothing that needs a different play on 19: still a stand.
    RCHECK(rs->line[0].hitProb(BJPolicy::key(3, 0, 0, 0, 0, false, 19), false, 19) < 0.1, "nobody bet, hard 19 first to act must still stand");
    // No table for a number of players that never reaches showdown here.
    bool noHeadsUp = true;
    for (int k = 0; k < 6 * 49 * 4 * 2 * 18 * 2; k++) if (rs->line[0].strat[(size_t)k] != 0 || rs->line[1].strat[(size_t)k] != 0) noHeadsUp = false;
    RCHECK(noHeadsUp, "every showdown is three-way here, so the heads-up part of the charts must stay empty");

    // The referee of test 26, now with everyone on the re-solved charts: no decided situation where
    // they play the worse action; the random-hands chart has several after a bet.
    ShowdownBJ rv;
    RCHECK(e.showdownBJ(tell, 1500000, 11, 2, rv, rs.get()), "showdown measurement on the re-solved charts");
    const BJActionAudit oldBet = bjAudit(tellValues.values[1][3], 4, 400), newBet = bjAudit(rv.values[1][3], 4, 400), newChecked = bjAudit(rv.values[0][3], 4, 400);
    // Training runs on two threads that share tables, so a close call can land either way from run
    // to run: what must hold is that the re-solved charts give up next to nothing anywhere (the
    // most any decided situation costs, as a share of the half), while the random-hands chart
    // gives up a lot somewhere after a bet.
    RCHECK(oldBet.disagree >= 3 && oldBet.worstLoss > 0.03, "the random-hands chart should be caught after a bet (%d of %d decided situations, worst %.4f)", oldBet.disagree,
           oldBet.decided, oldBet.worstLoss);
    RCHECK(newBet.worstLoss < 0.01 && newBet.disagree <= 1 && newBet.decided >= 20, "re-solved, after a bet: worse action in %d of %d decided situations, worst %.4f\n%s",
           newBet.disagree, newBet.decided, newBet.worstLoss, newBet.detail.c_str());
    RCHECK(newChecked.worstLoss < 0.01 && newChecked.disagree <= 1 && newChecked.decided >= 100, "re-solved, nobody bet: worse action in %d of %d decided situations, worst %.4f\n%s",
           newChecked.disagree, newChecked.decided, newChecked.worstLoss, newChecked.detail.c_str());

    // The best-response check must separate the two: a responder gains a lot against the
    // random-hands chart after a bet and next to nothing against the re-solved one.
    std::unique_ptr<BJLinePolicy> shipped(new BJLinePolicy());
    shipped->line[0] = e.bj;
    shipped->line[1] = e.bj;
    ShowdownChartCheck ckOld, ckNew;
    RCHECK(checkShowdownBJ(tellSrc, *shipped, 1500000, 1500000, 21, 2, ckOld) && checkShowdownBJ(tellSrc, *rs, 1500000, 1500000, 21, 2, ckNew), "chart checks run");
    RCHECK(ckOld.cell[1][0].gain() > 0.01 && ckOld.cell[1][2].gain() > 0.01, "against the random-hands chart after a bet a responder should gain over 1%% of the half first and last to act (%.4f, %.4f)",
           ckOld.cell[1][0].gain(), ckOld.cell[1][2].gain());
    RCHECK(ckNew.worst < 0.004, "against the re-solved charts no position should gain 0.4%% of the half (largest %.4f +/- %.4f)", ckNew.worst, 2 * ckNew.worstSE);
    // A responder with almost no deals to learn from: started from the charts it stays level with
    // them, started from nothing it falls far behind, which would say nothing about the charts.
    ShowdownChartCheck shortChart, shortScratch;
    checkShowdownBJ(tellSrc, *rs, 3000, 1500000, 22, 2, shortChart);
    checkShowdownBJ(tellSrc, *rs, 3000, 1500000, 22, 2, shortScratch, true);
    double lowChart = 0, lowScratch = 0;
    for (int l = 0; l < 2; l++)
        for (int s = 0; s < 3; s++) {
            lowChart = std::min(lowChart, shortChart.cell[l][s].gain());
            lowScratch = std::min(lowScratch, shortScratch.cell[l][s].gain());
        }
    RCHECK(lowChart > -0.004 && lowScratch < -0.02, "after 3000 deals the responder that starts from the charts should be within 0.4%% of them in every position (%.4f) "
           "and the one from scratch more than 2%% below somewhere (%.4f)", lowChart, lowScratch);
    double shareSum = 0;
    for (int s = 0; s < 3; s++) shareSum += ckNew.cell[1][s].share();
    RCHECK(std::fabs(shareSum - 1) < 1e-9 && ckNew.cell[1][0].showdowns == ckNew.cell[1][2].showdowns && ckNew.cell[0][0].showdowns + ckNew.cell[1][0].showdowns == (double)ckNew.deals,
           "the three positions' shares must add up to the whole half (%.6f) and every deal must be a three-way showdown", shareSum);

    // With everyone checking, the showdown hands are the dealt hands: only the nobody-bet chart is
    // trained, and it passes the same referee.
    std::unique_ptr<BJLinePolicy> ac(new BJLinePolicy());
    trainShowdownBJ(checkSrc, *ac, nullptr, -1, 3000000, 4, 2);
    bool betEmpty = true;
    for (double x : ac->line[1].strat) if (x != 0) betEmpty = false;
    ShowdownBJ av;
    e.showdownBJ(allCheck, 1500000, 12, 2, av, ac.get());
    const BJActionAudit acAudit = bjAudit(av.values[0][3], 4, 400);
    RCHECK(betEmpty && acAudit.worstLoss < 0.01 && acAudit.disagree <= 1 && acAudit.decided >= 100, "all-check: bet chart %s, worse action in %d of %d decided situations, worst %.4f",
           betEmpty ? "empty" : "NOT empty", acAudit.disagree, acAudit.decided, acAudit.worstLoss);

    // The file: reads back to the same hit probabilities; damaged files and other files are refused.
    char tmpl[] = "/tmp/sgs-linepol-XXXXXX";
    const int fd = mkstemp(tmpl);
    RCHECK(fd >= 0, "cannot create a temporary file");
    if (fd >= 0) {
        close(fd);
        std::unique_ptr<BJLinePolicy> back(new BJLinePolicy());
        RCHECK(rs->save(tmpl) && back->load(tmpl), "a written showdown policy must read back");
        int keys = 0, off = 0;
        for (int l = 0; l < 2; l++)
            for (int k = 0; k < BJPolicy::KEYS; k++) {
                const double s0 = rs->line[l].strat[(size_t)k * 2], h0 = rs->line[l].strat[(size_t)k * 2 + 1];
                const double s1 = back->line[l].strat[(size_t)k * 2], h1 = back->line[l].strat[(size_t)k * 2 + 1];
                if (s0 + h0 <= 0) { off += s1 + h1 != 0; continue; }
                keys++;
                if (s1 + h1 <= 0 || std::fabs(h0 / (s0 + h0) - h1 / (s1 + h1)) > 1e-6 || std::fabs((s1 + h1) / (s0 + h0) - 1) > 1e-5) off++;
            }
        RCHECK(keys > 500 && off == 0, "read back: %d of %d visited situations differ", off, keys);
        std::vector<uint8_t> bytes;
        {
            FILE* f = fopen(tmpl, "rb");
            uint8_t buf[4096];
            size_t got;
            while (f && (got = fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
            if (f) fclose(f);
        }
        auto loads = [&](const std::vector<uint8_t>& b) {
            FILE* f = fopen(tmpl, "wb");
            fwrite(b.data(), 1, b.size(), f);
            fclose(f);
            BJLinePolicy junk;
            return junk.load(tmpl);
        };
        std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 12), longer = bytes, flipped = bytes;
        longer.push_back(0);
        flipped[bytes.size() / 2] ^= 0x10;
        RCHECK(bytes.size() == 8 + 2 * 4 + (size_t)keys * 12 + 8, "file size %zu for %d situations", bytes.size(), keys);
        RCHECK(loads(bytes) && !loads(cut) && !loads(longer) && !loads(flipped) && !loads({}), "a file cut short, with a byte added, with a bit flipped, or empty must be refused");
        unlink(tmpl);
        BJLinePolicy junk;
        RCHECK(!junk.load("data/bj_policy.bin") && !junk.load("/nonexistent/file"), "the random-hands policy file and a missing file are not showdown policies");
    }
    // The betting engine can play showdowns on such charts (Engine::bjLine).  With everyone checking
    // there is never a bet, so charts whose nobody-bet line is the random-hands chart must give
    // exactly the results of the engine without them.  With the tell strategy and the re-solved
    // charts the bettor, who shows 20 or 21, must earn less: the others now draw to beat it.
    const std::vector<float>* allSeats[MAX_PLAYERS] = {&allCheck, &allCheck, &allCheck};
    const std::vector<float>* tellSeats[MAX_PLAYERS] = {&tell, &tell, &tell};
    double plainCheck[3], lineCheck[3], plainTell[3], lineTell[3], sameTell[3];
    const uint64_t M = 3000000;
    e.simulate(allSeats, nullptr, 400000, 31, plainCheck, 2);
    e.simulate(tellSeats, nullptr, M, 32, plainTell, 2);
    e.bjLine = shipped.get();
    e.simulate(allSeats, nullptr, 400000, 31, lineCheck, 2);
    e.simulate(tellSeats, nullptr, M, 32, sameTell, 2);
    e.bjLine = rs.get();
    e.simulate(tellSeats, nullptr, M, 32, lineTell, 2);
    e.bjLine = nullptr;
    RCHECK(plainCheck[0] == lineCheck[0] && plainCheck[1] == lineCheck[1] && plainCheck[2] == lineCheck[2],
           "all-check with the random-hands chart on both lines must reproduce the plain engine exactly (%.6f vs %.6f)", plainCheck[0], lineCheck[0]);
    for (int p = 0; p < 3; p++)
        RCHECK(std::fabs(sameTell[p] - plainTell[p]) < 0.01, "tell strategy, random-hands chart on both lines: seat %d earns %.4f, plain engine %.4f", p + 1, sameTell[p], plainTell[p]);
    RCHECK(std::fabs(lineTell[0] + lineTell[1] + lineTell[2]) < 1e-6, "chips must be conserved with showdown charts (%.8f)", lineTell[0] + lineTell[1] + lineTell[2]);
    RCHECK(lineTell[0] < plainTell[0] - 0.005 && lineTell[2] > plainTell[2] + 0.001 && lineTell[1] > plainTell[1] + 0.001,
           "re-solved charts at showdown: the bettor should earn less and both callers more (antes: %.4f %.4f %.4f against %.4f %.4f %.4f)", lineTell[0], lineTell[1], lineTell[2],
           plainTell[0], plainTell[1], plainTell[2]);
    printf("    betting engine on the re-solved charts: the tell bettor earns %+.4f antes a hand instead of %+.4f, the callers %+.4f and %+.4f instead of %+.4f and %+.4f\n",
           lineTell[0], plainTell[0], lineTell[1], lineTell[2], plainTell[1], plainTell[2]);
    printf("    tell strategy, after a bet: random-hands chart plays the worse action in %d of %d decided situations (worst costs %.1f%% of the half), re-solved in %d of %d (worst %.2f%%; nobody bet %.2f%%)\n",
           oldBet.disagree, oldBet.decided, 100 * oldBet.worstLoss, newBet.disagree, newBet.decided, 100 * newBet.worstLoss, 100 * newChecked.worstLoss);
    printf("    a responder gains %.2f%% of the half against the random-hands chart there (first to act) and at most %.2f%% against the re-solved charts\n",
           100 * ckOld.cell[1][0].gain(), 100 * ckNew.worst);
    printf("    after 3000 deals of training the responder's worst position is %+.2f%% of the half from the charts when it starts from them, %+.2f%% from scratch\n",
           100 * lowChart, 100 * lowScratch);
}

static void testShowdownBJ(Engine& e, const std::vector<float>& allCheck, const std::vector<Card>& flop) {
    printf("[26] hit/stand values at the showdowns a betting strategy reaches\n");
    const uint64_t N = 600000;
    ShowdownBJ sb, again;
    RCHECK(e.showdownBJ(allCheck, N, 9, 2, sb) && e.showdownBJ(allCheck, N, 9, 2, again), "showdown measurement runs on a split-game engine");
    {
        std::vector<float> wrongSize(allCheck.size() + 1, 0.f);
        ShowdownBJ none;
        RCHECK(!e.showdownBJ(wrongSize, 1000, 1, 1, none), "a strategy of the wrong size must be refused");
    }
    // Everyone checks: every deal is a three-way showdown nobody bet into, and the players at
    // showdown are exactly the players dealt in.
    RCHECK(sb.deals == N && sb.reached[0][3] == (double)N && sb.values[0][3].deals == N, "all-check: %0.f of %llu deals reach a checked-down three-way showdown",
           sb.reached[0][3], (unsigned long long)N);
    bool nothingElse = sb.values[1][3].deals == 0 && sb.values[0][2].deals == 0 && sb.values[1][2].deals == 0 && sb.reached[1][1] == 0 && sb.reached[0][1] == 0;
    double classTotal = 0;
    for (int c = 0; c < 4; c++) {
        if (sb.startClass[0][c] != sb.startClass[2][c] || sb.startClass[1][c] != 0) nothingElse = false;
        classTotal += sb.startClass[2][c];
    }
    RCHECK(nothingElse && classTotal == 3.0 * (double)N, "all-check: no other kind of ending, and the showdown hands are the dealt hands");
    // The same thing built by hand: deal from the 49 cards, split each hand, put the button first.
    BJActionValues ref;
    BJAfterHitValues refAfter;
    {
        Rng rng(77), rngAfter(78);
        Card live[49];
        int m = 0;
        for (int c = 0; c < 52; c++) if (c != flop[0] && c != flop[1] && c != flop[2]) live[m++] = (Card)c;
        for (uint64_t i = 0; i < N; i++) {
            dealFront(live, 49, 49, rng);
            Card board[5] = {flop[0], flop[1], flop[2], live[12], live[13]};
            Triples tri;
            makeTriples(board, 5, tri);
            BJState st[3];
            const int seatOf[3] = {2, 0, 1};  // hit/stand order: button (seat 3), then seats 1 and 2
            for (int k = 0; k < 3; k++) splitHand(live + 4 * seatOf[k], tri, st[k]);
            bjMeasureDeal(e.bj, 3, st, live + 14, 24, rng, ref);
            bjMeasureDealAfterHit(e.bj, 3, st, live + 14, 24, rngAfter, refAfter);
        }
    }
    int compared = 0, off = 0;
    double worst = 0;
    for (int i = 0; i < BJActionValues::CELLS; i++) {
        const BJActionCell& a = sb.values[0][3].cell[(size_t)i];
        const BJActionCell& b = ref.cell[(size_t)i];
        if (a.n < 2000 || b.n < 2000) continue;
        compared++;
        const double z = std::fabs(a.gap() - b.gap()) / std::sqrt(a.gapSE() * a.gapSE() + b.gapSE() * b.gapSE() + 1e-12);
        const double zn = std::fabs(a.n - b.n) / std::sqrt(a.n + b.n);
        worst = std::max(worst, std::max(z, zn));
        if (z > 5 || zn > 5) off++;
    }
    RCHECK(compared > 80 && off == 0, "all-check showdowns vs hands dealt by hand: %d of %d situations differ", off, compared);
    bool same = true;
    for (int i = 0; i < BJActionValues::CELLS; i++)
        if (sb.values[0][3].cell[(size_t)i].hit != again.values[0][3].cell[(size_t)i].hit) same = false;
    RCHECK(same, "same seed and threads must reproduce the showdown table exactly");
    printf("    all-check: %d situations agree with hands dealt by hand, largest difference %.1f standard errors\n", compared, worst);
    // Decisions after a first card, measured at the same showdowns on request: the fresh-hand tables
    // must not move by a single deal, and the after-a-card table must match hands dealt by hand.
    {
        ShowdownBJ withAfter;
        RCHECK(e.showdownBJ(allCheck, N, 9, 2, withAfter, nullptr, true), "showdown measurement with after-a-card decisions");
        bool freshSame = true;
        for (int i = 0; i < BJActionValues::CELLS; i++) {
            const BJActionCell& x = sb.values[0][3].cell[(size_t)i];
            const BJActionCell& y = withAfter.values[0][3].cell[(size_t)i];
            if (x.n != y.n || x.hit != y.hit || x.stand != y.stand) freshSame = false;
        }
        RCHECK(freshSame, "asking for after-a-card decisions must leave the fresh-hand table exactly as it was");
        RCHECK(sb.after[0][3].cell.empty() && sb.tsvAfterHit().empty(), "no after-a-card table unless asked for");
        const BJAfterHitValues& got = withAfter.after[0][3];
        RCHECK(got.deals == N && got.players == 3 && withAfter.after[1][3].cell.empty() && withAfter.after[0][2].cell.empty(),
               "all-check: the after-a-card table covers every deal and only checked-down three-way pots");
        int cmp = 0, bad = 0;
        double worstAfter = 0;
        for (int i = 0; i < BJAfterHitValues::CELLS && !got.cell.empty(); i++) {
            const BJActionCell& x = got.cell[(size_t)i];
            const BJActionCell& y = refAfter.cell[(size_t)i];
            if (x.n < 2000 || y.n < 2000) continue;
            cmp++;
            const double z = std::fabs(x.gap() - y.gap()) / std::sqrt(x.gapSE() * x.gapSE() + y.gapSE() * y.gapSE() + 1e-12);
            const double zn = std::fabs(x.n - y.n) / std::sqrt(x.n + y.n);
            worstAfter = std::max(worstAfter, std::max(z, zn));
            if (z > 5 || zn > 5) bad++;
        }
        RCHECK(cmp > 60 && bad == 0, "all-check, after a card, vs hands dealt by hand: %d of %d situations differ", bad, cmp);
        const std::string tsv = withAfter.tsvAfterHit();
        RCHECK(tsv.rfind("line\tplayers\tseat\tpat\tone\tdrawn\tsoft\ttotal\t", 0) == 0 && tsv.find("\nchecked\t3\t1\t0\t0\t1\t") != std::string::npos &&
               tsv.find("\nbet\t") == std::string::npos, "after-a-card table text: header, checked rows, no bet rows");
        printf("    after a card: %d situations agree with hands dealt by hand, largest difference %.1f standard errors\n", cmp, worstAfter);
    }

    // A strategy that gives its blackjack hand away: the first seat bets the river exactly when it
    // holds 20 or 21, everyone calls, nothing else is ever bet.  So "bets went in" must happen as
    // often as that seat is dealt 20-21, and at those showdowns the first seat, who is second to
    // hit or stand, must hold 20 or 21 every time; when nobody bet it never does.
    std::vector<float> tell = allCheck;
    int riverRoots = 0;
    for (const Node& nd : e.tree.nodes) {
        if (nd.type != DECISION) continue;
        int check = -1, call = -1, bet = -1;
        for (int a = 0; a < nd.nact; a++) {
            const std::string l = nd.label[a];
            if (l == "x") check = a;
            else if (l == "c") call = a;
            else if (l[0] == 'b' && bet < 0) bet = a;
        }
        const bool root = nd.street == 2 && nd.player == 0 && check >= 0 && bet >= 0;
        riverRoots += root;
        for (int b = 0; b < e.nb[nd.street]; b++) {
            int play = check >= 0 ? check : call;
            if (root && (b & 3) == 0) play = bet;
            for (int a = 0; a < nd.nact; a++) tell[nd.offset + (uint64_t)b * nd.nact + a] = a == play ? 1.f : 0.f;
        }
    }
    RCHECK(riverRoots >= 1, "no river node where the first seat opens the betting");  // one per flop-and-turn line; only the checked one is reached
    ShowdownBJ ts;
    RCHECK(e.showdownBJ(tell, N, 10, 2, ts), "showdown measurement with the tell strategy");
    const double dealt2021 = ts.startClass[2][0] / (3.0 * (double)N), betRate = ts.reached[1][3] / (double)N;
    RCHECK(ts.reached[0][3] + ts.reached[1][3] == (double)N && std::fabs(betRate - dealt2021) < 0.002,
           "bets went in on %.4f of deals; 20-21 is dealt %.4f of the time", betRate, dealt2021);
    double wrongTotals = 0, rightTotals = 0, checked20 = 0;
    for (int pat = 0; pat <= 1; pat++)
        for (int one = 0; pat + one <= 1; one++)
            for (int soft = 0; soft < 2; soft++)
                for (int total = 4; total <= 20; total++) {
                    (total == 20 ? rightTotals : wrongTotals) += ts.values[1][3].at(1, pat, one, soft != 0, total).n;
                    if (total == 20) checked20 += ts.values[0][3].at(1, pat, one, soft != 0, total).n;
                }
    RCHECK(wrongTotals == 0 && rightTotals > 1000 && checked20 == 0,
           "the bettor's hands: %.0f below 20 after a bet (want 0), %.0f on 20, %.0f on 20 in checked pots (want 0)", wrongTotals, rightTotals, checked20);
    const double share2021 = ts.startClass[1][0] / (3.0 * ts.reached[1][3]);
    RCHECK(share2021 > 1.0 / 3 + 0.02 && share2021 < 1.0 / 3 + 0.12, "after a bet %.3f of showdown hands are 20-21 (the bettor's third plus the callers')", share2021);
    printf("    tell strategy: bets on %.2f%% of deals (20-21 dealt %.2f%%); after a bet the bettor holds 20-21 every time\n", 100 * betRate, 100 * dealt2021);
    testResolvedShowdown(e, allCheck, tell, ts);
}

// The betting solver's showdown must pay the same as the equity calculator when nobody bets:
// two separate implementations of "half to the best PLO hand, half to the best blackjack hand".
static void testSolverShowdown() {
    printf("[12] betting solver showdown vs equity calculator, 3-way split game, everyone checks\n");
    SolveSpec spec;
    spec.game = PLOJACK;
    std::vector<Card> f = cards("Th9h2c");
    for (int i = 0; i < 3; i++) spec.flop[i] = f[i];
    spec.tree.players = 3;
    spec.tree.stack = 5;
    Engine e;
    std::string err;
    if (!e.init(spec, "", "data/bj_policy.bin", 2, &err, false)) { RCHECK(false, "engine init: %s", err.c_str()); return; }
    std::vector<float> prob(e.entries, 0.f);
    for (const Node& nd : e.tree.nodes) {
        if (nd.type != DECISION) continue;
        int check = -1;
        for (int a = 0; a < nd.nact; a++) if (std::string(nd.label[a]) == "x") check = a;
        for (int b = 0; b < e.nb[nd.street]; b++)
            for (int a = 0; a < nd.nact; a++)
                prob[nd.offset + (uint64_t)b * nd.nact + a] = check < 0 ? 1.f / nd.nact : (a == check ? 1.f : 0.f);
    }
    // Solve files: the 32-bit format must round-trip exactly, the 8-bit format to within one step,
    // and every row must still be a probability distribution after reading it back.  The 8-bit
    // format leaves out rows that were never seen; they must come back as an even split.
    {
        Rng rng(3);
        Strategy st;
        st.iterations = 123;
        st.prob.assign(e.entries, 0.f);
        st.rowWeight.assign(e.rows, 0.f);
        for (float& w : st.rowWeight) w = rng.below(4) == 0 ? 0.f : (float)std::exp(30 * rng.uniform() - 8);  // 3e-4 .. 3e9
        for (const Node& nd : e.tree.nodes) {
            if (nd.type != DECISION) continue;
            for (int b = 0; b < e.nb[nd.street]; b++) {
                float* p = st.prob.data() + nd.offset + (uint64_t)b * nd.nact;
                double sum = 0;
                for (int a = 0; a < nd.nact; a++) { p[a] = rng.below(3) == 0 ? 0.f : (float)rng.uniform(); sum += p[a]; }
                for (int a = 0; a < nd.nact; a++) p[a] = sum > 0 ? (float)(p[a] / sum) : 1.f / nd.nact;
            }
        }
        const std::string base = "/tmp/sgs-selftest-" + std::to_string((long)getpid());
        Strategy f32, u8;
        RCHECK(e.save(st, base + ".f32", Engine::SOLVE_FLOAT32) && e.load(f32, base + ".f32"), "32-bit solve file round trip");
        RCHECK(e.save(st, base + ".u8", Engine::SOLVE_BYTES) && e.load(u8, base + ".u8"), "8-bit solve file round trip");
        RCHECK(!e.save(st, "/nonexistent-folder/x.bin"), "saving to a missing folder must fail");
        double worst8 = 0, worstSum = 0;
        bool unseenEven = true;
        bool exact = f32.prob == st.prob && f32.rowWeight == st.rowWeight && f32.iterations == 123 && u8.iterations == 123;
        double worstW = 0;
        for (size_t i = 0; i < st.rowWeight.size() && i < u8.rowWeight.size(); i++) {
            if (st.rowWeight[i] == 0) { if (u8.rowWeight[i] != 0) exact = false; }  // "never seen" must survive
            else worstW = std::max(worstW, std::fabs((double)u8.rowWeight[i] / st.rowWeight[i] - 1));
        }
        RCHECK(u8.rowWeight.size() == st.rowWeight.size() && worstW < 1e-3, "8-bit file: row weights off by %.4f%%", 100 * worstW);
        if (u8.prob.size() == st.prob.size())
            for (const Node& nd : e.tree.nodes) {
                if (nd.type != DECISION) continue;
                for (int b = 0; b < e.nb[nd.street]; b++) {
                    const uint64_t off = nd.offset + (uint64_t)b * nd.nact;
                    double sum = 0;
                    const bool seen = st.rowWeight[e.rowBase[(size_t)(&nd - e.tree.nodes.data())] + b] != 0;
                    for (int a = 0; a < nd.nact; a++) {
                        sum += u8.prob[off + a];
                        if (!seen) { if (u8.prob[off + a] != 1.f / nd.nact) unseenEven = false; continue; }
                        worst8 = std::max(worst8, (double)std::fabs(u8.prob[off + a] - st.prob[off + a]));
                        if (st.prob[off + a] == 0 && u8.prob[off + a] != 0) exact = false;  // never invent an action
                    }
                    worstSum = std::max(worstSum, std::fabs(sum - 1));
                }
            }
        RCHECK(exact, "32-bit file must be exact and zeros must stay zero");
        RCHECK(unseenEven, "8-bit file: a row never seen in training must read back as an even split");
        {
            // A cut-off file and a file with bytes left over must both be refused.
            FILE* f = fopen((base + ".u8").c_str(), "rb");
            std::vector<uint8_t> bytes;
            for (int c; f && (c = fgetc(f)) != EOF;) bytes.push_back((uint8_t)c);
            if (f) fclose(f);
            auto writeBytes = [&](size_t n, bool extra) {
                FILE* g = fopen((base + ".bad").c_str(), "wb");
                if (!g) return;
                fwrite(bytes.data(), 1, n, g);
                if (extra) fputc(7, g);
                fclose(g);
            };
            Strategy bad;
            writeBytes(bytes.size() - 1, false);
            RCHECK(bytes.size() > 300 && !e.load(bad, base + ".bad"), "a solve file cut short by one byte must not load");
            writeBytes(bytes.size(), true);
            RCHECK(!e.load(bad, base + ".bad"), "a solve file with a stray byte at the end must not load");
            unlink((base + ".bad").c_str());
        }
        {
            // The packed format holds exactly what the 8-bit format holds: both must read back
            // the same, number for number.  Any damage must be refused: a file cut short, a
            // file with something appended, and a single changed byte anywhere in the data.
            Strategy pk;
            RCHECK(e.save(st, base + ".pk") && e.load(pk, base + ".pk"), "packed solve file round trip");
            RCHECK(Engine::fileFormat(base + ".pk") == "packed" && Engine::fileFormat(base + ".u8") == "bytes" &&
                   Engine::fileFormat(base + ".f32") == "float32" && Engine::fileFormat(base + ".missing") == "",
                   "solve file format names");
            RCHECK(pk.prob == u8.prob && pk.rowWeight == u8.rowWeight && pk.iterations == 123,
                   "the packed file must read back exactly as the 8-bit file does");
            FILE* f = fopen((base + ".pk").c_str(), "rb");
            std::vector<uint8_t> bytes;
            for (int c; f && (c = fgetc(f)) != EOF;) bytes.push_back((uint8_t)c);
            if (f) fclose(f);
            auto writeBytes = [&](const std::vector<uint8_t>& v) {
                FILE* g = fopen((base + ".bad").c_str(), "wb");
                if (!g) return;
                fwrite(v.data(), 1, v.size(), g);
                fclose(g);
            };
            Strategy bad;
            std::vector<uint8_t> v(bytes.begin(), bytes.end() - (bytes.empty() ? 0 : 1));
            writeBytes(v);
            RCHECK(bytes.size() > 300 && !e.load(bad, base + ".bad"), "a packed file cut short by one byte must not load");
            v = bytes;
            v.push_back(0);
            writeBytes(v);
            RCHECK(!e.load(bad, base + ".bad"), "a packed file with a stray byte at the end must not load");
            int accepted = 0, tried = 0;
            for (size_t at = 200; at < bytes.size(); at += std::max<size_t>(1, bytes.size() / 64)) {  // past the spot header
                v = bytes;
                v[at] ^= (uint8_t)(1 + rng.below(255));
                writeBytes(v);
                tried++;
                accepted += e.load(bad, base + ".bad");
            }
            RCHECK(tried >= 60 && accepted == 0, "a packed file with one changed byte must not load (%d of %d did)", accepted, tried);
            unlink((base + ".bad").c_str());
            unlink((base + ".pk").c_str());
        }
        {
            // The coder underneath, on its own: bits that are mostly 0, mostly 1 and coin flips,
            // plus whole bytes, must come back as written, and the decoder must use every byte.
            for (int trial = 0; trial < 20; trial++) {
                const int nsym = 1 + (int)rng.below(5000);
                std::vector<int> bit((size_t)nsym), ctx((size_t)nsym), byt((size_t)nsym);
                const double skew[3] = {0.02, 0.5, 0.97};
                for (int i = 0; i < nsym; i++) {
                    ctx[i] = (int)rng.below(3);
                    bit[i] = rng.uniform() < skew[ctx[i]];
                    byt[i] = rng.below(4) ? 255 : (int)rng.below(256);
                }
                RangeEncoder enc;
                uint16_t p[3] = {RC_PROB_INIT, RC_PROB_INIT, RC_PROB_INIT};
                std::vector<uint16_t> tree(256, RC_PROB_INIT);
                for (int i = 0; i < nsym; i++) { enc.bit(p[ctx[i]], bit[i]); enc.byte(tree.data(), byt[i]); }
                enc.finish();
                RangeDecoder dec(enc.out.data(), enc.out.size());
                uint16_t dp[3] = {RC_PROB_INIT, RC_PROB_INIT, RC_PROB_INIT};
                std::vector<uint16_t> dtree(256, RC_PROB_INIT);
                bool same = true;
                for (int i = 0; i < nsym; i++) same = same && dec.bit(dp[ctx[i]]) == bit[i] && dec.byte(dtree.data()) == byt[i];
                RCHECK(same && !dec.overrun() && dec.atEnd(), "range coder round trip, %d symbols", nsym);
                RCHECK(enc.out.size() < (size_t)nsym * 9 / 8 + 16, "range coder output is %zu bytes for %d bits and %d bytes", enc.out.size(), nsym, nsym);
            }
        }
        RCHECK(u8.prob.size() == st.prob.size() && worst8 <= 1.0 / 255 + 1e-6 && worstSum < 1e-5,
               "8-bit file: worst error %.5f (limit %.5f), worst row sum error %.2g", worst8, 1.0 / 255, worstSum);
        SolveSpec back;
        RCHECK(Engine::loadSpec(base + ".u8", back) && back.game == PLOJACK && back.tree.players == 3 && back.tree.stack == 5, "8-bit header");
        unlink((base + ".f32").c_str());
        unlink((base + ".u8").c_str());
    }
    const std::vector<float>* seats[3] = {&prob, &prob, &prob};
    double ev[3];
    const uint64_t N = 1000000;
    e.simulate(seats, nullptr, N, 5, ev, 2);
    RCHECK(std::fabs(ev[0] + ev[1] + ev[2]) < 1e-6, "payoffs sum to zero (%.9f)", ev[0] + ev[1] + ev[2]);
    EquitySpec pj;
    pj.game = PLOJACK;
    pj.hands = {{}, {}, {}};
    pj.boards = {f};
    pj.iters = N;
    pj.bjPolicy = &e.bj;
    EquityResult r = computeEquity(pj);
    for (int p = 0; p < 3; p++)
        RCHECK(std::fabs(ev[p] - (3 * r.equity[p] - 1)) < 0.01, "seat %d: solver %.4f antes vs equity calculator %.4f", p + 1, ev[p],
               3 * r.equity[p] - 1);
    printf("    checked-down result by seat (antes): solver %+.4f %+.4f %+.4f, equity calculator %+.4f %+.4f %+.4f\n", ev[0], ev[1],
           ev[2], 3 * r.equity[0] - 1, 3 * r.equity[1] - 1, 3 * r.equity[2] - 1);
    // Who hits or stands first is the only thing that tells the seats apart in a checked-down pot
    // (acting first is a small disadvantage).  So the two order variants must give the same three
    // results, moved round by one seat: button, seat 1, seat 2 against seat 1, seat 2, button.
    double bf[3], lf[3];
    const uint64_t M = 4000000;
    e.simulate(seats, nullptr, M, 6, bf, 2);
    e.spec.bjButtonFirst = false;
    e.simulate(seats, nullptr, M, 7, lf, 2);
    e.spec.bjButtonFirst = true;
    for (int k = 0; k < 3; k++)
        RCHECK(std::fabs(lf[k] - bf[(k + 2) % 3]) < 0.004, "%d%s to hit or stand: %.4f antes with the button first, %.4f with the button last",
               k + 1, k == 0 ? "st" : k == 1 ? "nd" : "rd", bf[(k + 2) % 3], lf[k]);
    RCHECK(bf[2] < bf[1] - 0.005 && bf[2] < bf[0], "button-first: the button acts first and should do worst (%.4f %.4f %.4f)", bf[0], bf[1], bf[2]);
    RCHECK(lf[0] < lf[2] - 0.005 && lf[0] < lf[1], "button-last: seat 1 acts first and should do worst (%.4f %.4f %.4f)", lf[0], lf[1], lf[2]);
    printf("    by hit/stand position, 1st 2nd 3rd (antes): button first %+.4f %+.4f %+.4f, button last %+.4f %+.4f %+.4f\n", bf[2], bf[0],
           bf[1], lf[0], lf[1], lf[2]);
    testShowdownBJ(e, prob, f);
}

// The measured hit/stand values are plain simulation, so they can referee the trained charts.
static void testActionValues(const BJPolicy& pol) {
    printf("[13] hit/stand charts vs measured action values, 3 players\n");
    const uint64_t N = 1500000;
    BJActionValues v, again;
    bjActionValues(pol, 3, N, 4, 2, v);
    bjActionValues(pol, 3, N, 4, 2, again);
    bool sameRun = true;
    for (int i = 0; i < BJActionValues::CELLS; i++)
        if (v.cell[(size_t)i].hit != again.cell[(size_t)i].hit || v.cell[(size_t)i].n != again.cell[(size_t)i].n) sameRun = false;
    RCHECK(sameRun, "same seed and threads must reproduce the table exactly");
    // Things that are true whatever the opponents do.
    for (int seat = 0; seat < 3; seat++)
        for (int pat = 0; pat <= seat; pat++) {
            BJActionCell h20 = v.byPat(seat, pat, false, 20), h11 = v.byPat(seat, pat, false, 11);
            RCHECK(h20.n > 100 && h20.gap() < -0.2, "seat %d/%d pat: hitting hard 20 should cost a lot (%.3f)", seat + 1, pat, h20.gap());
            RCHECK(h11.n > 100 && h11.gap() > 0.1, "seat %d/%d pat: hitting hard 11 should gain a lot (%.3f)", seat + 1, pat, h11.gap());
        }
    // The table's own bookkeeping must reproduce the plain simulator's share by seat.
    const BJPolicy* pols[3] = {&pol, &pol, &pol};
    double share[BJ_MAX_PLAYERS];
    bjSimulate(pols, nullptr, 3, N, 8, share, 2);
    for (int s = 0; s < 3; s++)
        RCHECK(std::fabs(share[s] - v.seatShare[s]) < 0.004, "seat %d share: simulator %.4f vs action table %.4f", s + 1, share[s], v.seatShare[s]);
    BJActionAudit good = bjAudit(v);
    RCHECK(good.disagree == 0, "shipped chart plays the worse action in %d decided situations:\n%s", good.disagree, good.detail.c_str());
    // And the referee must be able to see a bad chart: the untrained rule of thumb stands on 15 and 16.
    BJPolicy naive;
    BJActionValues nv;
    bjActionValues(naive, 3, N, 4, 2, nv);
    BJActionAudit bad = bjAudit(nv);
    RCHECK(bad.disagree >= 3, "the rule-of-thumb chart should be caught out (only %d disagreements)", bad.disagree);
    printf("    shipped chart: %d situations decided, %d disagreements; rule of thumb: %d disagreements\n", good.decided, good.disagree,
           bad.disagree);
}

// Decisions after the first card: stand, or take another.  The chart is refereed the same way as
// for fresh hands, by plain simulation of both actions.
static void testAfterHit(const BJPolicy& pol) {
    printf("[25] hit/stand charts after taking a card vs measured action values, 3 players\n");
    const uint64_t N = 2000000;
    BJAfterHitValues v, again;
    bjAfterHitValues(pol, 3, N, 4, 2, v);
    bjAfterHitValues(pol, 3, N, 4, 2, again);
    bool sameRun = true;
    double deals = 0;
    for (int i = 0; i < BJAfterHitValues::CELLS; i++) {
        if (v.cell[(size_t)i].hit != again.cell[(size_t)i].hit || v.cell[(size_t)i].n != again.cell[(size_t)i].n) sameRun = false;
        const BJActionCell& c = v.cell[(size_t)i];
        deals += c.n;
        RCHECK(c.stand >= 0 && c.stand <= c.n + 1e-9 && c.hit >= 0 && c.hit <= c.n + 1e-9, "cell %d: shares must lie between 0 and 1", i);
    }
    RCHECK(sameRun, "same seed and threads must reproduce the table exactly");
    RCHECK(deals > 0.5 * (double)N, "decisions after a card should be common (%.0f in %llu deals)", deals, (unsigned long long)N);
    // True whatever the opponents do: a total that cannot bust gains from a card, and 20 loses.
    int cannotBust = 0;
    for (int seat = 0; seat < 3; seat++)
        for (int pat = 0; pat <= seat; pat++)
            for (int drawn = 1; drawn <= 2; drawn++) {
                for (int total = 6; total <= 11; total++) {
                    const BJActionCell c = v.byPat(seat, pat, drawn, false, total);
                    if (c.n < 2000) continue;
                    cannotBust++;
                    RCHECK(c.gap() > 0, "seat %d, %d pat, after %d card(s), hard %d cannot bust but hitting measures %+.3f", seat + 1, pat, drawn,
                           total, c.gap());
                }
                const BJActionCell h20 = v.byPat(seat, pat, drawn, false, 20);
                if (h20.n > 2000) RCHECK(h20.gap() < -0.15, "seat %d, %d pat, after %d card(s): hitting hard 20 should cost a lot (%+.3f)", seat + 1, pat, drawn, h20.gap());
            }
    RCHECK(cannotBust >= 10, "too few cannot-bust situations to check (%d)", cannotBust);
    // Unreachable combinations must stay empty: nobody holds hard 4 after taking a card.
    RCHECK(v.byPat(0, 0, 1, false, 4).n == 0 && v.byPat(2, 1, 2, false, 5).n == 0, "impossible totals after a hit must not appear");
    BJActionAudit good = bjAfterHitAudit(v);
    RCHECK(good.decided >= 250 && good.disagree == 0, "shipped chart, after a card: %d decided, plays the worse action in %d:\n%s", good.decided,
           good.disagree, good.detail.c_str());
    BJPolicy naive;
    BJAfterHitValues nv;
    bjAfterHitValues(naive, 3, N, 4, 2, nv);
    BJActionAudit bad = bjAfterHitAudit(nv);
    RCHECK(bad.disagree >= 10, "the rule-of-thumb chart should be caught out after a card too (only %d disagreements)", bad.disagree);
    printf("    shipped chart: %d situations decided, %d disagreements; rule of thumb: %d disagreements\n", good.decided, good.disagree,
           bad.disagree);
}

// Hit/stand values for one player's exact cards (bjValuesForCards, behind `sgs advise --bj --hand`).
// Three properties that pin it down without sharing its code path:
//   * first to act, the first card taken is equally likely to be any unseen card, so the share of
//     deals on which it busts must be the plain count over 43;
//   * averaged over random hands and boards, the card-aware values must come back to the table
//     values for the same situation, for the first seat and (weighting each hand by how often the
//     player before does what was seen) for the second seat;
//   * a deck stripped of the cards that help must make hitting worse than a deck stripped of the
//     cards that bust.
static void testCardsValues(const BJPolicy& pol) {
    printf("[29] hit/stand values for exact cards: bust counts, and the average over hands is the table\n");
    BJCardsValues cv;
    const Card bad[9] = {0, 0, 1, 2, 3, 4, 5, 6, 7};
    RCHECK(!bjValuesForCards(pol, 3, 0, 0, -1, bad, bad + 4, 1000, 1000, 1, 1, cv), "a repeated card must be refused");
    std::vector<Card> h, b;
    parseCards("AsKd7s5d", h);
    parseCards("Th9h2h5c3d", b);
    RCHECK(!bjValuesForCards(pol, 3, 0, 1, -1, h.data(), b.data(), 1000, 1000, 1, 1, cv), "nobody acts before the first seat, so --pat 1 must be refused");
    RCHECK(!bjValuesForCards(pol, 7, 0, 0, -1, h.data(), b.data(), 1000, 1000, 1, 1, cv), "seven players must be refused");
    RCHECK(!bjValuesForCards(pol, 3, 2, 1, 2, h.data(), b.data(), 1000, 1000, 1, 1, cv), "pat + one above the players before must be refused");
    // K-7 against a deck with T 9 2 5 3 A K 7 5 gone: 43 unseen, of which A 2 3 4 do not bust.
    RCHECK(bjValuesForCards(pol, 3, 0, 0, -1, h.data(), b.data(), 200000, 200000, 3, 2, cv), "a legal spot must be measured");
    RCHECK(cv.start.total() == 17 && !cv.start.soft(), "A-5 goes to PLO, K-7 is the blackjack hand (got %d)", cv.start.total());
    RCHECK(cv.unseen == 43, "nine cards seen leave 43 (%d)", cv.unseen);
    RCHECK(cv.bustCards == 43 - (3 + 3 + 3 + 4), "bust cards for hard 17 with A, 2, 3 seen once each: %d", cv.bustCards);
    RCHECK(cv.cell.n == 200000 && cv.tried == 200000, "first to act every deal matches (%.0f of %llu)", cv.cell.n, (unsigned long long)cv.tried);
    const double pb = cv.bustCards / 43.0, got = cv.bustFirst / cv.cell.n;
    RCHECK(std::fabs(got - pb) < 4 * std::sqrt(pb * (1 - pb) / cv.cell.n), "first card busts %.4f of the time, the count says %.4f", got, pb);
    BJCardsValues again;
    bjValuesForCards(pol, 3, 0, 0, -1, h.data(), b.data(), 200000, 200000, 3, 2, again);
    RCHECK(again.cell.hit == cv.cell.hit && again.cell.stand == cv.cell.stand, "same seed and threads must reproduce the measurement exactly");
    // After taking cards: the cards taken leave the deck too and the next card busts by the count again.
    std::vector<Card> h4, b4, t4;
    parseCards("Ts9s5c3d", h4);
    parseCards("TdTc9h2s2h", b4);   // T-9 makes tens full; 5-3 is the blackjack hand
    parseCards("4h4d", t4);         // 8, then 12, then 16
    BJCardsValues after;
    RCHECK(bjValuesForCards(pol, 3, 0, 0, -1, h4.data(), b4.data(), 200000, 200000, 3, 2, after, t4.data(), 2), "a hand that took two cards must be measured");
    RCHECK(after.start.total() == 16 && after.unseen == 41, "5-3 plus two fours is 16 with 41 cards unseen (%d, %d)", after.start.total(), after.unseen);
    // Bust cards for 16 are 6 and up: 32 in a full deck, less T T T 9 9 seen.
    RCHECK(after.bustCards == 32 - 5, "bust cards after two fours: %d", after.bustCards);
    const double pa = after.bustCards / 41.0, ga = after.bustFirst / after.cell.n;
    RCHECK(std::fabs(ga - pa) < 4 * std::sqrt(pa * (1 - pa) / after.cell.n), "after two cards the next one busts %.4f of the time, the count says %.4f", ga, pa);
    RCHECK(!bjValuesForCards(pol, 3, 0, 0, -1, h4.data(), b4.data(), 1000, 1000, 1, 1, cv, h4.data(), 1), "a taken card that is already in the hand must be refused");
    std::vector<Card> bustTook;
    parseCards("KhKdQh", bustTook);
    RCHECK(!bjValuesForCards(pol, 3, 0, 0, -1, h4.data(), b4.data(), 1000, 1000, 1, 1, cv, bustTook.data(), 2), "a bust hand has no decision and must be refused");
    RCHECK(!bjValuesForCards(pol, 3, 0, 0, -1, h4.data(), b4.data(), 1000, 1000, 1, 1, cv, bustTook.data(), 3), "cards taken after busting must be refused");
    // Hard 16 (9-7 left over) with the small cards gone, against hard 16 with the big cards gone.
    std::vector<Card> h2, b2, h3, b3;
    parseCards("2s3d7s9d", h2);
    parseCards("2h3h4h5c3c", b2);
    parseCards("KsKd7s9d", h3);
    parseCards("KhQhQsJcJd", b3);
    BJCardsValues low, high;
    bjValuesForCards(pol, 3, 0, 0, -1, h2.data(), b2.data(), 100000, 100000, 5, 2, low);
    bjValuesForCards(pol, 3, 0, 0, -1, h3.data(), b3.data(), 100000, 100000, 5, 2, high);
    RCHECK(low.start.total() == 16 && high.start.total() == 16, "both hands leave 9-7 for blackjack (%d, %d)", low.start.total(), high.start.total());
    RCHECK(low.bustCards == 30 && high.bustCards == 23, "bust cards: %d with small cards gone, %d with big cards gone", low.bustCards, high.bustCards);
    RCHECK(low.cell.gap() < high.cell.gap() - 0.03, "hitting 16 must be worse with the small cards gone (%+.3f against %+.3f)", low.cell.gap(), high.cell.gap());

    // Average over hands.  A fixed number of deals per hand, counted or not, weights each hand by how
    // often the earlier player does what was seen, which is what the table does.
    const int HANDS = 20000, PER = 40;
    BJActionValues table;
    bjActionValues(pol, 3, 3000000, 11, 2, table);
    struct Sum { double m = 0, x = 0, mm = 0, xm = 0, xx = 0; };
    const int situations[3][2] = {{0, 0}, {1, 0}, {1, 1}};  // seat, pat
    int compared = 0;
    double worst = 0;
    for (const auto& sit : situations) {
        Sum sum[2][21];
        Rng rng(1234 + (uint64_t)sit[0] * 10 + (uint64_t)sit[1]);
        Card deck[52];
        for (int i = 0; i < 52; i++) deck[i] = (Card)i;
        for (int it = 0; it < HANDS; it++) {
            dealFront(deck, 52, 9, rng);
            BJCardsValues one;
            bjValuesForCards(pol, 3, sit[0], sit[1], -1, deck, deck + 4, PER, PER, (uint64_t)it + 1, 1, one);
            if (one.start.total() >= 21) continue;
            Sum& q = sum[one.start.soft() ? 1 : 0][one.start.total()];
            const double m = one.cell.n, x = one.cell.hit - one.cell.stand;
            q.m += m; q.x += x; q.mm += m * m; q.xm += x * m; q.xx += x * x;
        }
        for (int soft = 0; soft < 2; soft++)
            for (int total = 4; total <= 20; total++) {
                const Sum& q = sum[soft][total];
                const BJActionCell t = table.byPat(sit[0], sit[1], soft, total);
                if (q.m < 8000 || t.n < 8000) continue;
                // Ratio estimate over hands: gap = sum x / sum m, with the spread taken between hands.
                const double r = q.x / q.m, var = (q.xx - 2 * r * q.xm + r * r * q.mm) / (q.m * q.m);
                const double z = std::fabs(r - t.gap()) / std::sqrt(var + t.gapSE() * t.gapSE());
                compared++;
                if (z > worst) worst = z;
                RCHECK(z < 4.5, "seat %d, %d pat, %s %d: averaged over hands %+.4f, table %+.4f (%.1f standard errors)", sit[0] + 1, sit[1],
                       soft ? "soft" : "hard", total, r, t.gap(), z);
            }
    }
    RCHECK(compared >= 30, "too few situations compared (%d)", compared);
    // The closing line of `sgs advise --bj`: every combination of the two answers.
    auto verdict = [](bool measured, double gap) { BJVerdict v; v.measured = measured; v.gap = gap; v.se = 0.004; return v; };
    const BJVerdict none = verdict(false, 0), hitV = verdict(true, 0.03), standV = verdict(true, -0.03), closeV = verdict(true, 0.005);
    auto starts = [](const std::string& line, const char* want) { return line.compare(0, strlen(want), want) == 0; };
    RCHECK(bjBottomLine(none, hitV, 0.01).empty(), "no closing line unless the cards were measured");
    RCHECK(starts(bjBottomLine(hitV, none, 0.01), "=> HIT") && starts(bjBottomLine(standV, none, 0.01), "=> STAND"), "cards alone decide");
    RCHECK(starts(bjBottomLine(closeV, none, 0.01), "=> TOO CLOSE"), "a gap inside two standard errors is too close to call");
    RCHECK(starts(bjBottomLine(hitV, hitV, 0.01), "=> HIT") && starts(bjBottomLine(standV, standV, 0.01), "=> STAND"), "two answers that agree");
    RCHECK(starts(bjBottomLine(hitV, standV, 0.01), "=> NO CLEAR PLAY") && starts(bjBottomLine(standV, hitV, 0.01), "=> NO CLEAR PLAY"),
           "two decided answers that point opposite ways must not be turned into one");
    RCHECK(starts(bjBottomLine(hitV, closeV, 0.01), "=> HIT") && starts(bjBottomLine(closeV, standV, 0.01), "=> STAND"), "the decided answer wins over the undecided one");
    RCHECK(starts(bjBottomLine(closeV, closeV, 0.01), "=> TOO CLOSE"), "neither decides");
    // +3% for the cards, -3% for the showdown, table +1%: both corrections applied come to -1%.
    RCHECK(bjBottomLine(hitV, standV, 0.01).find("gives -1.0% for hitting") != std::string::npos, "the rough guide is cards + showdown - table:\n%s",
           bjBottomLine(hitV, standV, 0.01).c_str());
    // The study built on it (`sgs bj-ev --cards-study`): its bookkeeping, and the same answer on any thread count.
    BJCardsStudy s1, s2;
    bjCardsStudy(pol, 3, 12, 4000, 3.0, 5, 1, s1);
    bjCardsStudy(pol, 3, 12, 4000, 3.0, 5, 2, s2);
    RCHECK(s1.gain == s2.gain && s1.differ == s2.differ && s1.decisions == s2.decisions, "the study must not depend on the thread count");
    RCHECK(s1.hands == 36 && s1.decisions + s1.unmeasured <= 36 && s1.decisions >= 24, "12 three-handed deals are 36 hands, most with a decision (%.0f, %.0f)",
           s1.hands, s1.decisions);
    double byTotal = 0, dec = 0;
    for (int t = 0; t < 21; t++) { byTotal += s1.hard[t].gain + s1.soft[t].gain; dec += s1.hard[t].decisions + s1.soft[t].decisions; }
    RCHECK(std::fabs(byTotal - s1.gain) < 1e-9 && dec == s1.decisions, "the by-total rows must add up to the totals");
    RCHECK(s1.differ <= s1.decisions && std::fabs(s1.gainPerHand()) < 0.2, "implausible study result (%.0f changes, gain %.3f)", s1.differ, s1.gainPerHand());
    printf("    first card busts K-7 on %.2f%% of deals (count: %.2f%%); %d table situations reproduced, largest difference %.1f standard errors\n",
           100 * got, 100 * pb, compared, worst);
}

int runRuleTests() {
    testShares();
    testPlayOut();
    testOrder();
    testSplitHand();
    BJPolicy pol;
    bool havePol = pol.load("data/bj_policy.bin");
    RCHECK(havePol, "data/bj_policy.bin is missing (run from the repo root)");
    testSymmetry(havePol ? &pol : nullptr);
    if (havePol) testSolverShowdown();
    if (havePol) testActionValues(pol);
    if (havePol) testAfterHit(pol);
    if (havePol) testCardsValues(pol);
    return ruleFailures;
}

}  // namespace sg
