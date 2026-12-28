#include "eval.h"
#include <vector>
#include <algorithm>

namespace sg {

uint32_t NCK[53][6];
void initCombinatorics() {
    for (int n = 0; n <= 52; n++)
        for (int k = 0; k <= 5; k++) {
            if (k == 0) NCK[n][k] = 1;
            else if (n == 0) NCK[n][k] = 0;
            else NCK[n][k] = NCK[n - 1][k - 1] + NCK[n - 1][k];
        }
    // NCK[n][k] = C(n, k), with C(n, k) = 0 when k > n.
}

uint16_t T5[371293];
uint16_t F5[8192];
uint32_t PAIR_BASE[1326];
int8_t PAIR_SUIT[1326];
uint16_t PAIR_MASK[1326];
static uint16_t CATEGORY_START[10];  // first dense rank of each category

// Category * 13^5 + kickers (base 13, most significant first).
uint32_t score5Slow(const int* r, bool flush) {
    int cnt[13] = {0};
    for (int i = 0; i < 5; i++) cnt[r[i]]++;
    int ord[5] = {0, 0, 0, 0, 0}, m = 0;
    for (int c = 4; c >= 1; c--)
        for (int rk = 12; rk >= 0; rk--)
            if (cnt[rk] == c) ord[m++] = rk;
    bool straight = false;
    int high = 0;
    if (m == 5) {
        if (ord[0] - ord[4] == 4) { straight = true; high = ord[0]; }
        else if (ord[0] == 12 && ord[1] == 3) { straight = true; high = 3; }  // wheel: A-5
    }
    int cat;
    int c0 = cnt[ord[0]], c1 = m > 1 ? cnt[ord[1]] : 0;
    if (straight && flush) cat = 8;
    else if (c0 == 4) cat = 7;
    else if (c0 == 3 && c1 == 2) cat = 6;
    else if (flush) cat = 5;
    else if (straight) cat = 4;
    else if (c0 == 3) cat = 3;
    else if (c0 == 2 && c1 == 2) cat = 2;
    else if (c0 == 2) cat = 1;
    else cat = 0;
    uint32_t kick = 0;
    if (straight) kick = (uint32_t)high;
    else
        for (int i = 0; i < 5; i++) kick = kick * 13 + (uint32_t)(i < m ? ord[i] : 0);
    return (uint32_t)cat * 371293u + kick;
}

void initEval() {
    static bool done = false;
    if (done) return;
    done = true;
    initCombinatorics();

    std::vector<uint32_t> all;
    all.reserve(380000);
    std::vector<uint32_t> tscore(371293, 0);
    for (int idx = 0; idx < 371293; idx++) {
        int r[5], x = idx;
        for (int i = 4; i >= 0; i--) { r[i] = x % 13; x /= 13; }
        int cnt[13] = {0};
        bool bad = false;
        for (int i = 0; i < 5; i++) if (++cnt[r[i]] > 4) bad = true;
        if (bad) continue;
        tscore[idx] = score5Slow(r, false);
        all.push_back(tscore[idx]);
    }
    std::vector<uint32_t> fscore(8192, 0);
    for (int mask = 0; mask < 8192; mask++) {
        if (__builtin_popcount(mask) != 5) continue;
        int r[5], m = 0;
        for (int rk = 0; rk < 13; rk++) if (mask >> rk & 1) r[m++] = rk;
        fscore[mask] = score5Slow(r, true);
        all.push_back(fscore[mask]);
    }
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    auto dense = [&all](uint32_t s) { return (uint16_t)(std::lower_bound(all.begin(), all.end(), s) - all.begin() + 1); };
    for (int idx = 0; idx < 371293; idx++) T5[idx] = tscore[idx] ? dense(tscore[idx]) : 0;
    // Every real hand scores above zero, so zero marks the impossible "five of one rank" slots.
    for (int mask = 0; mask < 8192; mask++) F5[mask] = fscore[mask] ? dense(fscore[mask]) : 0;
    for (int cat = 0; cat <= 9; cat++) {
        uint32_t lo = (uint32_t)cat * 371293u;
        CATEGORY_START[cat] = (uint16_t)(std::lower_bound(all.begin(), all.end(), lo) - all.begin() + 1);
    }

    for (int b = 1; b < 52; b++)
        for (int a = 0; a < b; a++) {
            int pid = pairId(a, b);
            PAIR_BASE[pid] = (uint32_t)((rankOf(a) * 13 + rankOf(b)) * 2197);
            PAIR_SUIT[pid] = (int8_t)(suitOf(a) == suitOf(b) ? suitOf(a) : -1);
            PAIR_MASK[pid] = (uint16_t)((1 << rankOf(a)) | (1 << rankOf(b)));
        }
}

const char* rankCategory(uint16_t rank) {
    static const char* names[9] = {"high card", "pair", "two pair", "trips", "straight",
                                   "flush", "full house", "quads", "straight flush"};
    int cat = 0;
    for (int c = 8; c >= 0; c--)
        if (rank >= CATEGORY_START[c]) { cat = c; break; }
    return names[cat];
}

uint16_t bestOfN(const Card* c, int n) {
    if (n == 5) return rank5(c);
    uint16_t best = 0;
    Card h[5];
    if (n == 6) {
        for (int skip = 0; skip < 6; skip++) {
            int m = 0;
            for (int i = 0; i < 6; i++) if (i != skip) h[m++] = c[i];
            uint16_t r = rank5(h);
            if (r > best) best = r;
        }
        return best;
    }
    for (int s1 = 0; s1 < 7; s1++)
        for (int s2 = s1 + 1; s2 < 7; s2++) {
            int m = 0;
            for (int i = 0; i < 7; i++) if (i != s1 && i != s2) h[m++] = c[i];
            uint16_t r = rank5(h);
            if (r > best) best = r;
        }
    return best;
}

void makeTriples(const Card* b, int nb, Triples& t) {
    t.n = 0;
    for (int i = 0; i < nb; i++)
        for (int j = i + 1; j < nb; j++)
            for (int k = j + 1; k < nb; k++) {
                int n = t.n++;
                t.idx[n] = (uint32_t)(rankOf(b[i]) * 169 + rankOf(b[j]) * 13 + rankOf(b[k]));
                int s = suitOf(b[i]);
                t.fs[n] = (int8_t)((suitOf(b[j]) == s && suitOf(b[k]) == s) ? s : -1);
                t.mask[n] = (uint16_t)((1 << rankOf(b[i])) | (1 << rankOf(b[j])) | (1 << rankOf(b[k])));
            }
}

}  // namespace sg
