// `sgs draw` (dramaha) and `sgs discard` (pineapple): the rule's numbers for one hand, and the same
// choices measured again by dealing the hand out against opponents who follow the rule.
#include "args.h"
#include "variants.h"
#include "side.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace sg {

static double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

namespace {
struct Tally {
    double sum = 0, sum2 = 0, part[2] = {0, 0};
    uint64_t n = 0;
    void add(double a, double b) {  // the two halves' shares (a hand with one pot passes the same share twice)
        const double x = 0.5 * (a + b);
        sum += x; sum2 += x * x; part[0] += a; part[1] += b; n++;
    }
    void merge(const Tally& o) { sum += o.sum; sum2 += o.sum2; part[0] += o.part[0]; part[1] += o.part[1]; n += o.n; }
    double mean() const { return n ? sum / (double)n : 0; }
    double se() const { return n > 1 ? std::sqrt(std::max(0.0, sum2 / (double)n - mean() * mean()) / (double)n) : 0; }
};

// Share of one half of the pot for player 0 given everyone's ranks.
inline double shareOf0(const uint16_t* r, int n) {
    int ties = 1;
    for (int p = 1; p < n; p++) {
        if (r[p] > r[0]) return 0;
        if (r[p] == r[0]) ties++;
    }
    return 1.0 / ties;
}

bool flopFromArgs(const Args& a, Card* flop) {
    std::vector<Card> f;
    const std::string s = a.has("flop") ? a.str("flop") : a.str("board", "");
    if (!parseCards(s, f) || f.size() != 3) return false;
    for (int i = 0; i < 3; i++) flop[i] = f[(size_t)i];
    return true;
}
}  // namespace

// Deals `hand` out `iters` times for each option in `masks` (cards to keep, as bits over the sorted
// hand): the opponents get random hands and draw by the rule, then turn and river.  Every option
// sees the same opponents' hands and the same boards.
void dramahaSimulateDraw(const DramahaAbs& da, const Card* hand, int players, const int* masks, int nm, uint64_t iters, uint64_t seed,
                         int threads, double* total, double* se, double* omaha, double* draw) {
    std::vector<std::vector<Tally>> acc((size_t)threads, std::vector<Tally>((size_t)nm));
    uint64_t used = (1ULL << da.flop[0]) | (1ULL << da.flop[1]) | (1ULL << da.flop[2]);
    for (int i = 0; i < 5; i++) used |= 1ULL << hand[i];
    Card base[44];
    int m = 0;
    for (int c = 0; c < 52; c++) if (!(used >> c & 1)) base[m++] = (Card)c;
    auto worker = [&](int tid) {
        Card deck[44];
        for (uint64_t it = (uint64_t)tid; it < iters; it += (uint64_t)threads) {
            Rng rng(seed * 0x9E3779B97F4A7C15ULL + it * 2654435761ULL + 17);
            memcpy(deck, base, 44);
            dealFront(deck, 44, 43, rng);
            const int opp = players - 1;
            const int turn = deck[5 * opp], river = deck[5 * opp + 1];
            const int rid = runoutId(turn, river);
            const Card* stock0 = deck + 5 * opp + 2;
            const int stockN = 44 - 5 * opp - 2;
            for (int k = 0; k < nm; k++) {
                Card stock[44 + 30];
                int sn = stockN, sp = 0;
                memcpy(stock, stock0, (size_t)stockN);
                uint16_t om[MAX_DRAMAHA_PLAYERS], dr[MAX_DRAMAHA_PLAYERS];
                Card h[5];
                memcpy(h, hand, 5);
                for (int j = 0; j < 5; j++) if (!(masks[k] >> j & 1)) { stock[sn++] = h[j]; h[j] = stock[sp++]; }
                om[0] = da.omahaRank5(h, rid);
                dr[0] = rank5(h);
                for (int o = 0; o < opp; o++) {
                    memcpy(h, deck + 5 * o, 5);
                    sortCards(h, 5);
                    const int keep = da.choose(h);
                    for (int j = 0; j < 5; j++) if (!(keep >> j & 1)) { stock[sn++] = h[j]; h[j] = stock[sp++]; }
                    om[o + 1] = da.omahaRank5(h, rid);
                    dr[o + 1] = rank5(h);
                }
                acc[(size_t)tid][(size_t)k].add(shareOf0(om, players), shareOf0(dr, players));
            }
        }
    };
    std::vector<std::thread> th;
    for (int t = 1; t < threads; t++) th.emplace_back(worker, t);
    worker(0);
    for (auto& t : th) t.join();
    for (int k = 0; k < nm; k++) {
        Tally t;
        for (int i = 0; i < threads; i++) t.merge(acc[(size_t)i][(size_t)k]);
        total[k] = t.mean();
        se[k] = t.se();
        omaha[k] = t.n ? t.part[0] / (double)t.n : 0;
        draw[k] = t.n ? t.part[1] / (double)t.n : 0;
    }
}


// ---- rule studies ----------------------------------------------------------------------------
// A study deals many random hands on one flop and, for each, deals every choice out twice with
// different cards.  The first set picks the choice that did best; the second set measures how much
// better that choice is than the rule's.  Picking and measuring on the same deals would make the rule
// look worse than it is (the "best" of several noisy numbers is partly luck), so the two are kept apart.
struct StudyRow {
    std::string hand, rule, best;
    double loss;   // measured on the second set: share of the pot the rule gives up to the first set's pick
    double noise;  // 1.96 standard errors of one choice on the second set
};

static void studyReport(const char* what, std::vector<StudyRow>& rows, int agree, double t0, const Args& a) {
    const int n = (int)rows.size();
    double sum = 0, sumSq = 0;
    int big = 0, clear = 0;
    for (const StudyRow& r : rows) {
        sum += r.loss;
        sumSq += r.loss * r.loss;
        if (r.loss > 0.01) big++;
        if (r.loss > 0.01 && r.loss > 2 * r.noise) clear++;
    }
    const double mean = sum / n, sd = std::sqrt(std::max(0.0, sumSq / n - mean * mean)), ci = 1.96 * sd / std::sqrt((double)n);
    printf("\n  hands dealt                                         %d\n", n);
    printf("  the rule's %s is the best one dealt out          %.1f%%\n", what, 100.0 * agree / n);
    printf("  pot given up by following the rule, on average      %.2f%% of the pot  (+/- %.2f)\n", 100 * mean, 100 * ci);
    printf("  hands where the rule gives up more than 1%%          %.1f%%   (clearly more than noise: %.1f%%)\n", 100.0 * big / n, 100.0 * clear / n);
    std::sort(rows.begin(), rows.end(), [](const StudyRow& x, const StudyRow& y) { return x.loss > y.loss; });
    const int show = std::min(n, (int)a.integer("worst", 8));
    printf("\n  the %d hands where the rule did worst:\n", show);
    printf("  %-14s %-22s %-22s %s\n", "hand", "the rule", "better dealt out", "pot given up");
    for (int i = 0; i < show; i++)
        printf("  %-14s %-22s %-22s %5.1f%%  +/- %.1f\n", rows[(size_t)i].hand.c_str(), rows[(size_t)i].rule.c_str(), rows[(size_t)i].best.c_str(),
               100 * rows[(size_t)i].loss, 100 * rows[(size_t)i].noise);
    const std::string csv = a.str("csv", "");
    if (!csv.empty()) {
        FILE* f = fopen(csv.c_str(), "w");
        if (f) {
            fprintf(f, "hand,rule,best_dealt_out,pot_given_up,noise\n");
            for (const StudyRow& r : rows) fprintf(f, "%s,%s,%s,%.5f,%.5f\n", r.hand.c_str(), r.rule.c_str(), r.best.c_str(), r.loss, r.noise);
            fclose(f);
            printf("\n  every hand written to %s\n", csv.c_str());
        }
    }
    printf("\nHow to read it: every hand is dealt out twice. The first deals pick the choice that did best; the second deals\n"
           "measure how much better that pick is than the rule's, so luck in the picking does not count against the rule.\n"
           "Everyone goes to showdown and opponents follow the rule; there is no betting.\n  (%.1fs)\n", nowSec() - t0);
}

// Random hand of `k` cards that misses the flop.
static void studyHand(Rng& rng, const Card* flop, bool useFlop, Card* h, int k) {
    uint64_t used = 0;
    if (useFlop) for (int i = 0; i < 3; i++) used |= 1ULL << flop[i];
    for (int i = 0; i < k;) {
        const int c = (int)(rng.next() % 52);
        if (used >> c & 1) continue;
        used |= 1ULL << c;
        h[i++] = (Card)c;
    }
    sortCards(h, k);
}
static int drawStudy(const Args& a, const Card* flop, int players, int threads) {
    const int hands = (int)a.integer("study", 300);
    const uint64_t iters = (uint64_t)a.num("iters", 6000);
    const int top = std::max(2, std::min(31, (int)a.integer("top", 8)));
    const double t0 = nowSec();
    printf("dramaha draw rule study: %d players, flop %s, %d random hands, %llu deals x 2 per hand, the rule's top %d plays and standing pat\n", players,
           cardsStr(flop, 3).c_str(), hands, (unsigned long long)iters, top);
    fflush(stdout);
    DramahaAbs da;
    da.build(flop, players - 1, threads);
    Rng rng((uint64_t)a.integer("seed", 1) * 7919 + 5);
    std::vector<StudyRow> rows;
    int agree = 0;
    for (int hnum = 0; hnum < hands; hnum++) {
        Card h[5];
        studyHand(rng, flop, true, h, 5);
        DrawOption opt[32];
        int rb = 0;
        const int n = da.options(h, opt, &rb, true);
        const int ruleMask = da.choose(h);
        std::vector<int> order((size_t)n);
        for (int i = 0; i < n; i++) order[(size_t)i] = i;
        std::sort(order.begin(), order.end(), [&](int x, int y) { return opt[x].value() > opt[y].value(); });
        std::vector<int> masks;
        for (int i = 0; i < std::min(n, top); i++) masks.push_back(opt[order[(size_t)i]].keepMask);
        auto add = [&](int m) { if (std::find(masks.begin(), masks.end(), m) == masks.end()) masks.push_back(m); };
        add(ruleMask);
        add(31);
        const int nm = (int)masks.size();
        std::vector<double> t1((size_t)nm), t2((size_t)nm), se((size_t)nm), om((size_t)nm), dr((size_t)nm);
        dramahaSimulateDraw(da, h, players, masks.data(), nm, iters, 1000003ULL + 2 * (uint64_t)hnum, threads, t1.data(), se.data(), om.data(), dr.data());
        dramahaSimulateDraw(da, h, players, masks.data(), nm, iters, 1000004ULL + 2 * (uint64_t)hnum, threads, t2.data(), se.data(), om.data(), dr.data());
        int pick = 0, ruleK = 0;
        for (int k = 0; k < nm; k++) { if (t1[(size_t)k] > t1[(size_t)pick]) pick = k; if (masks[(size_t)k] == ruleMask) ruleK = k; }
        if (pick == ruleK) agree++;
        auto keepStr = [&](int mask) {
            std::string k;
            for (int i = 0; i < 5; i++) if (mask >> i & 1) k += cardStr(h[i]);
            return k.empty() ? std::string("draw five") : mask == 31 ? std::string("stand pat") : "keep " + k;
        };
        rows.push_back({cardsStr(h, 5), keepStr(ruleMask), pick == ruleK ? "-" : keepStr(masks[(size_t)pick]), t2[(size_t)pick] - t2[(size_t)ruleK], 1.96 * se[(size_t)ruleK]});
    }
    studyReport("play", rows, agree, t0, a);
    return 0;
}

int cmdDraw(const Args& a) {
    Card flop[3];
    std::vector<Card> hand;
    const bool study = a.has("study");
    const bool haveFlop = flopFromArgs(a, flop);
    if (!haveFlop || (!study && (!parseCards(a.str("hand", ""), hand) || hand.size() != 5))) {
        printf("sgs draw - dramaha: which cards to keep\n\n"
               "  sgs draw --flop Th9h2c --hand AhAdKh7s2c [--players 3] [--iters 40000] [--top 6]\n"
               "  sgs draw --flop Th9h2c --study 300 [--players 3] [--iters 6000] [--top 8] [--worst 8] [--csv file]\n\n"
               "Prints the draw rule's numbers for every way to play the hand and deals the best of them out\n"
               "against opponents who draw by the same rule.  --study: how good the rule is over many random hands.\n");
        return 1;
    }
    const int players = (int)a.integer("players", 3);
    if (players < 2 || players > MAX_DRAMAHA_PLAYERS) { printf("--players must be 2 to %d\n", MAX_DRAMAHA_PLAYERS); return 1; }
    if (study) {
        if (flop[0] == flop[1] || flop[0] == flop[2] || flop[1] == flop[2]) { printf("the flop needs three different cards\n"); return 1; }
        return drawStudy(a, flop, players, threadArg(a));
    }
    uint64_t seen = 0;
    for (int i = 0; i < 3; i++) seen |= 1ULL << flop[i];
    if (__builtin_popcountll(seen) != 3) { printf("the flop needs three different cards\n"); return 1; }
    for (Card c : hand) {
        if (seen >> c & 1) { printf("%s appears twice between the flop and your hand\n", cardStr(c).c_str()); return 1; }
        seen |= 1ULL << c;
    }
    const int threads = threadArg(a);
    const uint64_t iters = (uint64_t)a.num("iters", 40000);
    const double t0 = nowSec();
    DramahaAbs da;
    printf("dramaha, %d players, flop %s, hand %s\n", players, cardsStr(flop, 3).c_str(), cardsStr(hand.data(), 5).c_str());
    printf("building the draw rule for this flop ...\n");
    fflush(stdout);
    da.build(flop, players - 1, threads);
    sortCards(hand.data(), 5);
    DrawOption opt[32];
    int ruleBest = 0;
    const int n = da.options(hand.data(), opt, &ruleBest, true);
    const int ruleMask = da.choose(hand.data());
    // Best first by the rule's number; deal out the top few, and always standing pat and the rule's choice.
    std::vector<int> order((size_t)n);
    for (int i = 0; i < n; i++) order[(size_t)i] = i;
    std::sort(order.begin(), order.end(), [&](int x, int y) { return opt[x].value() > opt[y].value(); });
    const int top = std::max(1, std::min(n, (int)a.integer("top", 6)));
    std::vector<int> show(order.begin(), order.begin() + top);
    auto has = [&](int mask) { for (int i : show) if (opt[i].keepMask == mask) return true; return false; };
    for (int i = 0; i < n; i++) if ((opt[i].keepMask == 31 || opt[i].keepMask == ruleMask) && !has(opt[i].keepMask)) show.push_back(i);
    std::vector<int> masks;
    for (int i : show) masks.push_back(opt[i].keepMask);
    std::vector<double> tot(masks.size()), se(masks.size()), om(masks.size()), dr(masks.size());
    dramahaSimulateDraw(da, hand.data(), players, masks.data(), (int)masks.size(), iters, (uint64_t)a.integer("seed", 1), threads, tot.data(),
                        se.data(), om.data(), dr.data());
    printf("\n  %-11s %-11s %5s | %-26s | %s\n", "keep", "throw", "draw", "the rule's numbers", "dealt out against the rule");
    printf("  %-11s %-11s %5s | %8s %8s %8s | %8s %8s %8s  %s\n", "", "", "", "Omaha", "draw", "pot", "Omaha", "draw", "pot", "+/-");
    int simBest = 0;
    for (size_t k = 1; k < masks.size(); k++) if (tot[k] > tot[(size_t)simBest]) simBest = (int)k;
    for (size_t k = 0; k < show.size(); k++) {
        const DrawOption& o = opt[show[k]];
        std::string keep, thr;
        for (int i = 0; i < 5; i++) (o.keepMask >> i & 1 ? keep : thr) += cardStr(hand[(size_t)i]);
        printf("  %-11s %-11s %5d | %7.1f%% %7.1f%% %7.1f%% | %7.1f%% %7.1f%% %7.1f%%  %.1f%s%s\n", keep.empty() ? "-" : keep.c_str(),
               thr.empty() ? "-" : thr.c_str(), 5 - o.kept, 100 * o.omaha, 100 * o.draw, 100 * o.value(), 100 * om[k], 100 * dr[k], 100 * tot[k],
               100 * 1.96 * se[k], o.keepMask == ruleMask ? "   <= the rule" : "", (int)k == simBest ? "   <= best dealt out" : "");
    }
    size_t ruleK = 0;
    for (size_t k = 0; k < masks.size(); k++) if (masks[k] == ruleMask) ruleK = k;
    printf("\n");
    if ((int)ruleK == simBest) printf("The rule's choice is also the best of these when dealt out.\n");
    else {
        const double gap = tot[(size_t)simBest] - tot[ruleK];
        const double noise = 1.96 * std::sqrt(se[(size_t)simBest] * se[(size_t)simBest] + se[ruleK] * se[ruleK]);
        printf("Dealt out, another play does %.1f%% of the pot better than the rule's choice (+/- %.1f%%): %s\n", 100 * gap, 100 * noise,
               gap > noise ? "here the rule is wrong." : "too close to call at this sample size.");
    }
    printf("\nWhat the numbers are:\n"
           "  the rule's numbers: for each half of the pot, the chance of beating %d opponent%s who each hold a typical hand after\n"
           "    the draw, as if they were independent of your cards. Pot is the average of the two. The solver's betting uses the\n"
           "    play with the highest pot number. Standing pat is only considered with a straight or better.\n"
           "  dealt out: your share of each half over %llu deals against %d random hand%s that draw by the same rule, everyone\n"
           "    going to showdown. No betting, no folding, and nobody reacts to how many cards anyone drew.\n",
           players - 1, players == 2 ? "" : "s", (unsigned long long)iters, players - 1, players == 2 ? "" : "s");
    printf("On this flop the rule stands pat with %.1f%% of hands and draws one %.1f%%, two %.1f%%, three %.1f%%, four %.1f%%, five %.1f%%.\n",
           100 * da.drawCounts[0], 100 * da.drawCounts[1], 100 * da.drawCounts[2], 100 * da.drawCounts[3], 100 * da.drawCounts[4], 100 * da.drawCounts[5]);
    printf("  (%.1fs)\n", nowSec() - t0);
    return 0;
}

// Deals a pineapple hand out for each of the three discards against opponents who discard by the
// rule.  PINE_FLOP: `flop` is the flop.  PINE_PRE: no flop yet; all five board cards are dealt.
void pineSimulateDiscard(const PineAbs* pa, int mode, const Card* flop, const Card* hand, int players, uint64_t iters, uint64_t seed, int threads,
                         double* total, double* se) {
    const std::vector<float>* pre = mode == PINE_PRE ? &pinePreflopValue(players - 1) : nullptr;
    std::vector<std::vector<Tally>> acc((size_t)threads, std::vector<Tally>(3));
    uint64_t used = 0;
    for (int i = 0; i < 3; i++) used |= 1ULL << hand[i];
    if (mode != PINE_PRE) for (int i = 0; i < 3; i++) used |= 1ULL << flop[i];
    Card base[52];
    int m = 0;
    for (int c = 0; c < 52; c++) if (!(used >> c & 1)) base[m++] = (Card)c;
    auto worker = [&](int tid) {
        Card deck[52];
        for (uint64_t it = (uint64_t)tid; it < iters; it += (uint64_t)threads) {
            Rng rng(seed * 0x9E3779B97F4A7C15ULL + it * 2654435761ULL + 29);
            memcpy(deck, base, (size_t)m);
            const int opp = players - 1;
            const int nboard = mode == PINE_PRE ? 5 : 2;
            dealFront(deck, m, 3 * opp + nboard, rng);
            Card board[5];
            if (mode == PINE_PRE) memcpy(board, deck + 3 * opp, 5);
            else { board[0] = flop[0]; board[1] = flop[1]; board[2] = flop[2]; board[3] = deck[3 * opp]; board[4] = deck[3 * opp + 1]; }
            uint16_t r[10];
            for (int o = 0; o < opp; o++) {
                Card h[3] = {deck[3 * o], deck[3 * o + 1], deck[3 * o + 2]};
                sortCards(h, 3);
                int t;
                if (mode == PINE_PRE) {
                    const float v0 = (*pre)[(size_t)pairId(h[1], h[2])], v1 = (*pre)[(size_t)pairId(h[0], h[2])], v2 = (*pre)[(size_t)pairId(h[0], h[1])];
                    t = v0 >= v1 && v0 >= v2 ? 0 : v1 >= v2 ? 1 : 2;
                } else t = pa->thrown[handIndex3(h[0], h[1], h[2])];
                r[o + 1] = holdemRank(h[t == 0 ? 1 : 0], h[t == 2 ? 1 : 2], board, 5);
            }
            for (int t = 0; t < 3; t++) {
                r[0] = holdemRank(hand[t == 0 ? 1 : 0], hand[t == 2 ? 1 : 2], board, 5);
                const double s = shareOf0(r, players);
                acc[(size_t)tid][(size_t)t].add(s, s);
            }
        }
    };
    std::vector<std::thread> th;
    for (int t = 1; t < threads; t++) th.emplace_back(worker, t);
    worker(0);
    for (auto& t : th) t.join();
    for (int k = 0; k < 3; k++) {
        Tally t;
        for (int i = 0; i < threads; i++) t.merge(acc[(size_t)i][(size_t)k]);
        total[k] = t.mean();
        se[k] = t.se();
    }
}

static int discardStudy(const Args& a, int mode, const Card* flop, int players, int threads) {
    const int hands = (int)a.integer("study", 2000);
    const uint64_t iters = (uint64_t)a.num("iters", 20000);
    const double t0 = nowSec();
    if (mode == PINE_FLOP) printf("pineapple discard rule study (%s): %d players, flop %s, %d random hands, %llu deals x 2 per hand\n", pineModeText(mode), players, cardsStr(flop, 3).c_str(), hands, (unsigned long long)iters);
    else printf("pineapple discard rule study (%s): %d players, %d random hands, %llu deals x 2 per hand\n", pineModeText(mode), players, hands, (unsigned long long)iters);
    fflush(stdout);
    PineAbs pa;
    const std::vector<float>* pre = nullptr;
    if (mode == PINE_FLOP) pa.build(flop, mode, players - 1, threads);
    else pre = &pinePreflopValue(players - 1);
    Rng rng((uint64_t)a.integer("seed", 1) * 7919 + 3);
    std::vector<StudyRow> rows;
    int agree = 0;
    for (int hnum = 0; hnum < hands; hnum++) {
        Card h[3];
        studyHand(rng, flop, mode == PINE_FLOP, h, 3);
        int rule;
        if (mode == PINE_FLOP) rule = pa.thrown[handIndex3(h[0], h[1], h[2])];
        else {
            const float v0 = (*pre)[(size_t)pairId(h[1], h[2])], v1 = (*pre)[(size_t)pairId(h[0], h[2])], v2 = (*pre)[(size_t)pairId(h[0], h[1])];
            rule = v0 >= v1 && v0 >= v2 ? 0 : v1 >= v2 ? 1 : 2;
        }
        double t1[3], t2[3], se[3];
        pineSimulateDiscard(mode == PINE_FLOP ? &pa : nullptr, mode, flop, h, players, iters, 1000003ULL + 2 * (uint64_t)hnum, threads, t1, se);
        pineSimulateDiscard(mode == PINE_FLOP ? &pa : nullptr, mode, flop, h, players, iters, 1000004ULL + 2 * (uint64_t)hnum, threads, t2, se);
        int pick = 0;
        for (int k = 1; k < 3; k++) if (t1[k] > t1[pick]) pick = k;
        if (pick == rule) agree++;
        rows.push_back({cardsStr(h, 3), "throw " + cardStr(h[rule]), pick == rule ? "-" : "throw " + cardStr(h[pick]), t2[pick] - t2[rule], 1.96 * se[rule]});
    }
    studyReport("discard", rows, agree, t0, a);
    return 0;
}

int cmdDiscard(const Args& a) {
    int mode = PINE_FLOP;
    std::vector<Card> hand;
    Card flop[3] = {0, 0, 0};
    const bool modeOk = parsePineMode(a.str("discard", "flop"), mode);
    const bool haveFlop = flopFromArgs(a, flop);
    const bool study = a.has("study");
    if (study && modeOk && mode != PINE_LAZY && (mode != PINE_FLOP || haveFlop)) {
        const int sp = (int)a.integer("players", 3);
        if (sp < 2 || sp > 9) { printf("--players must be 2 to 9\n"); return 1; }
        if (mode == PINE_FLOP && (flop[0] == flop[1] || flop[0] == flop[2] || flop[1] == flop[2])) { printf("the flop needs three different cards\n"); return 1; }
        return discardStudy(a, mode, flop, sp, threadArg(a));
    }
    if (!modeOk || !parseCards(a.str("hand", ""), hand) || hand.size() != 3 || (mode == PINE_FLOP && !haveFlop)) {
        printf("sgs discard - pineapple: which card to throw away\n\n"
               "  sgs discard --flop Th9h2c --hand AhKh7s [--players 3] [--iters 200000]     thrown after the flop betting (crazy pineapple)\n"
               "  sgs discard --discard pre --hand AhKh7s [--players 3]                      thrown before the flop\n"
               "  sgs discard --flop Th9h2c --study 2000 [--iters 20000] [--worst 8] [--csv file]   how good the rule is over many random hands\n\n"
               "Prints the discard rule's number for each of the three cards and deals each choice out against\n"
               "opponents who discard by the same rule.  (--discard lazy has nothing to throw.)\n");
        return 1;
    }
    if (mode == PINE_LAZY) { printf("lazy pineapple keeps all three cards to the end; at most two of them play at showdown.\n"); return 0; }
    const int players = (int)a.integer("players", 3);
    if (players < 2 || players > 9) { printf("--players must be 2 to 9\n"); return 1; }
    uint64_t seen = 0;
    if (mode == PINE_FLOP) for (int i = 0; i < 3; i++) seen |= 1ULL << flop[i];
    if (mode == PINE_FLOP && __builtin_popcountll(seen) != 3) { printf("the flop needs three different cards\n"); return 1; }
    for (Card c : hand) {
        if (seen >> c & 1) { printf("%s appears twice between the flop and your hand\n", cardStr(c).c_str()); return 1; }
        seen |= 1ULL << c;
    }
    const int threads = threadArg(a);
    const uint64_t iters = (uint64_t)a.num("iters", 200000);
    const double t0 = nowSec();
    sortCards(hand.data(), 3);
    PineAbs pa;
    float v[3];
    int rule;
    if (mode == PINE_FLOP) {
        printf("pineapple (%s), %d players, flop %s, hand %s\n", pineModeText(mode), players, cardsStr(flop, 3).c_str(), cardsStr(hand.data(), 3).c_str());
        pa.build(flop, mode, players - 1, threads);
        const uint32_t idx = handIndex3(hand[0], hand[1], hand[2]);
        for (int k = 0; k < 3; k++) v[k] = pa.keepValue[(size_t)idx * 3 + (size_t)k];
        rule = pa.thrown[idx];
    } else {
        printf("pineapple (%s), %d players, hand %s\n", pineModeText(mode), players, cardsStr(hand.data(), 3).c_str());
        const std::vector<float>& pre = pinePreflopValue(players - 1);
        v[0] = pre[(size_t)pairId(hand[1], hand[2])];
        v[1] = pre[(size_t)pairId(hand[0], hand[2])];
        v[2] = pre[(size_t)pairId(hand[0], hand[1])];
        rule = v[0] >= v[1] && v[0] >= v[2] ? 0 : v[1] >= v[2] ? 1 : 2;
    }
    double tot[3], se[3];
    pineSimulateDiscard(mode == PINE_FLOP ? &pa : nullptr, mode, flop, hand.data(), players, iters, (uint64_t)a.integer("seed", 1), threads, tot, se);
    int simBest = 0;
    for (int k = 1; k < 3; k++) if (tot[k] > tot[simBest]) simBest = k;
    printf("\n  %-6s %-6s | %-12s | %s\n", "throw", "keep", "rule", "dealt out against the rule");
    for (int k = 0; k < 3; k++) {
        const std::string keep = cardStr(hand[(size_t)(k == 0 ? 1 : 0)]) + cardStr(hand[(size_t)(k == 2 ? 1 : 2)]);
        printf("  %-6s %-6s | %10.1f%%  | %6.1f%% of the pot  +/- %.1f%s%s\n", cardStr(hand[(size_t)k]).c_str(), keep.c_str(), 100 * v[k], 100 * tot[k],
               100 * 1.96 * se[k], k == rule ? "   <= the rule" : "", k == simBest ? "   <= best dealt out" : "");
    }
    printf("\n");
    if (rule == simBest) printf("The rule's choice is also the best when dealt out.\n");
    else {
        const double gap = tot[simBest] - tot[rule];
        const double noise = 1.96 * std::sqrt(se[simBest] * se[simBest] + se[rule] * se[rule]);
        printf("Dealt out, another discard does %.1f%% of the pot better than the rule's (+/- %.1f%%): %s\n", 100 * gap, 100 * noise,
               gap > noise ? "here the rule is wrong." : "too close to call at this sample size.");
    }
    if (mode == PINE_FLOP)
        printf("\nWhat the numbers are:\n"
               "  rule: the kept pair's chance of beating %d opponent%s by the river, each holding the best two of three cards,\n"
               "    averaged over every turn and river.\n"
               "    The solver's betting has everyone throw the card with the highest number.\n",
               players - 1, players == 2 ? "" : "s");
    else
        printf("\nWhat the numbers are:\n"
               "  rule: the kept pair's share of the pot as a starting hand against %d opponent%s who kept the best two of three (12,000 deals per kind of hand).\n",
               players - 1, players == 2 ? "" : "s");
    printf("  dealt out: your share of the pot over %llu deals against %d random three-card hand%s that discard by the same rule,\n"
           "    everyone going to showdown. No betting and no folding.\n",
           (unsigned long long)iters, players - 1, players == 2 ? "" : "s");
    printf("  (%.1fs)\n", nowSec() - t0);
    return 0;
}

bool sideFromArgs(const Args& a, int players, SideGame& g, std::string* err);  // solve_cmd.cpp

// `sgs side`: what the nit or squid game makes a pot worth, by seat.
int cmdSide(const Args& a) {
    const int n = (int)a.integer("players", 6);
    SideGame g;
    std::string err;
    if (n < 2 || n > SIDE_MAX_PLAYERS || !sideFromArgs(a, n, g, &err) || !g.on()) {
        if (!err.empty()) printf("%s\n\n", err.c_str());
        printf("sgs side - what a pot is worth in the nit game or the squid game\n\n"
               "  sgs side --nit 3 --players 6 [--won 0,0,1,0,0,0]\n"
               "  sgs side --squid 2 --players 5 [--won 2,0,1,0,0] [--squid-scoring flat|rising|doubling]\n\n"
               "--nit X: everyone starts with a nit chip, scooping a pot clears it, the last player holding one pays X antes\n"
               "  to every other player.  --squid X: every scooped pot earns a squid, and when one player has none that player\n"
               "  pays every other player X antes per squid held.  --won: pots each seat has scooped so far this round.\n"
               "  --squid-scoring rising: a stack of k squids is worth 1 + 2 + ... + k (progressive squid); doubling: 1, 3, 7, 15, ...\n"
               "Add the same options to `sgs solve` or `sgs advise` to solve the betting with the side game on.\n");
        return 1;
    }
    double v[SIDE_MAX_PLAYERS];
    sideValues(g, n, v);
    printf("%s, %d players\n\n", sideDescribe(g, n).c_str(), n);
    printf("  %-8s %-22s %-24s", "seat", g.kind == SIDE_NIT ? "chip" : "squids", "round is worth (antes)");
    printf("  if this seat scoops the pot, every seat's change:\n");
    for (int w = 0; w < n; w++) {
        double d[SIDE_MAX_PLAYERS];
        sideDelta(g, n, w, d);
        char st[32];
        if (g.kind == SIDE_NIT) snprintf(st, sizeof st, "%s", g.won[w] ? "cleared" : "still holds it");
        else snprintf(st, sizeof st, "%d", g.won[w]);
        printf("  %-8d %-22s %+-24.2f ", w + 1, st, v[w]);
        for (int i = 0; i < n; i++) printf(" %+6.2f", d[i]);
        printf("\n");
    }
    int N = 0;
    for (int i = 0; i < n; i++) if (!g.won[i]) N++;
    printf("\nReading it: the last column block is what the solver adds to the chips at the end of a hand. A seat's own entry\n"
           "in its own row is what scooping this pot is worth to it beyond the chips; the other entries in a row are what that\n"
           "seat scooping costs or gives everyone else. %d player%s still without a win.\n", N, N == 1 ? " is" : "s are");
    printf("Model: every later pot of the round is scooped by one of the %d players at random, all equally likely. Only a\n"
           "scooped pot counts (a folded-out pot does; a tie or a split pot does not). Nobody's later play is modelled.\n", n);
    return 0;
}

}  // namespace sg
