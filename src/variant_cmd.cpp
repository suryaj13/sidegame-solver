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

int cmdDraw(const Args& a) {
    Card flop[3];
    std::vector<Card> hand;
    if (!flopFromArgs(a, flop) || !parseCards(a.str("hand", ""), hand) || hand.size() != 5) {
        printf("sgs draw - dramaha: which cards to keep\n\n"
               "  sgs draw --flop Th9h2c --hand AhAdKh7s2c [--players 3] [--iters 40000] [--top 6]\n\n"
               "Prints the draw rule's numbers for every way to play the hand and deals the best of them out\n"
               "against opponents who draw by the same rule.\n");
        return 1;
    }
    const int players = (int)a.integer("players", 3);
    if (players < 2 || players > MAX_DRAMAHA_PLAYERS) { printf("--players must be 2 to %d\n", MAX_DRAMAHA_PLAYERS); return 1; }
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
    const std::vector<float>* pre = mode == PINE_PRE ? &holdemPreflopValue(players - 1) : nullptr;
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

int cmdDiscard(const Args& a) {
    int mode = PINE_FLOP;
    std::vector<Card> hand;
    Card flop[3] = {0, 0, 0};
    const bool modeOk = parsePineMode(a.str("discard", "flop"), mode);
    const bool haveFlop = flopFromArgs(a, flop);
    if (!modeOk || !parseCards(a.str("hand", ""), hand) || hand.size() != 3 || (mode == PINE_FLOP && !haveFlop)) {
        printf("sgs discard - pineapple: which card to throw away\n\n"
               "  sgs discard --flop Th9h2c --hand AhKh7s [--players 3] [--iters 200000]     thrown after the flop betting (crazy pineapple)\n"
               "  sgs discard --discard pre --hand AhKh7s [--players 3]                      thrown before the flop\n\n"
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
        const std::vector<float>& pre = holdemPreflopValue(players - 1);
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
               "  rule: the kept pair's chance of beating %d random two-card hand%s by the river, averaged over every turn and river.\n"
               "    The solver's betting has everyone throw the card with the highest number.\n",
               players - 1, players == 2 ? "" : "s");
    else
        printf("\nWhat the numbers are:\n"
               "  rule: the kept pair's share of the pot as a hold'em starting hand against %d random hand%s (4,000 deals per kind of hand).\n",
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
               "  sgs side --squid 2 --players 5 [--won 2,0,1,0,0]\n\n"
               "--nit X: everyone starts with a nit chip, scooping a pot clears it, the last player holding one pays X antes\n"
               "  to every other player.  --squid X: every scooped pot earns a squid, and when one player has none that player\n"
               "  pays every other player X antes per squid held.  --won: pots each seat has scooped so far this round.\n"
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
