// Hand evaluation.
//   rank values: 1 (worst high card) .. 7462 (royal flush); higher is better; equal means a tie.
#pragma once
#include "common.h"

namespace sg {

extern uint16_t T5[371293];  // 5 ranks in any order (r0*13^4 + ... + r4) -> rank, ignoring suits
extern uint16_t F5[8192];    // 13-bit rank mask of a 5-card flush -> rank

void initEval();  // builds the tables (a few ms); call once
uint32_t score5Slow(const int* ranks, bool flush);  // reference scorer used to build and test the tables

inline uint16_t rank5(const Card* c) {
    int s = c[0] & 3;
    if ((c[1] & 3) == s && (c[2] & 3) == s && (c[3] & 3) == s && (c[4] & 3) == s)
        return F5[(1 << (c[0] >> 2)) | (1 << (c[1] >> 2)) | (1 << (c[2] >> 2)) | (1 << (c[3] >> 2)) | (1 << (c[4] >> 2))];
    return T5[((((c[0] >> 2) * 13 + (c[1] >> 2)) * 13 + (c[2] >> 2)) * 13 + (c[3] >> 2)) * 13 + (c[4] >> 2)];
}

// Best 5-card rank out of n cards (5 <= n <= 7), hold'em style.
uint16_t bestOfN(const Card* c, int n);

// ---- Omaha: exactly two hole cards plus exactly three board cards ----

// Per two-card combination (1326 of them), indexed by pairId.
extern uint32_t PAIR_BASE[1326];
extern int8_t PAIR_SUIT[1326];   // suit if suited, else -1
extern uint16_t PAIR_MASK[1326];
inline int pairId(int a, int b) { return a < b ? b * (b - 1) / 2 + a : a * (a - 1) / 2 + b; }

// The 3-card subsets of a board (1 on the flop, 4 on the turn, 10 on the river).
struct Triples {
    int n;
    uint32_t idx[10];
    int8_t fs[10];  // suit if all three share one, else -1
    uint16_t mask[10];
};
void makeTriples(const Card* board, int nb, Triples& t);

// Best rank a given hole pair can make with this board.
inline uint16_t pairRank(int pid, const Triples& t) {
    uint16_t best = 0;
    const uint32_t pb = PAIR_BASE[pid];
    const int ps = PAIR_SUIT[pid];
    const uint16_t pm = PAIR_MASK[pid];
    for (int i = 0; i < t.n; i++) {
        uint16_t r = (ps >= 0 && ps == t.fs[i]) ? F5[pm | t.mask[i]] : T5[pb + t.idx[i]];
        if (r > best) best = r;
    }
    return best;
}

// Omaha rank of an nh-card hand (4 or 5 hole cards).
inline uint16_t omahaRank(const Card* h, int nh, const Triples& t) {
    uint16_t best = 0;
    for (int i = 0; i < nh; i++)
        for (int j = i + 1; j < nh; j++) {
            uint16_t r = pairRank(pairId(h[i], h[j]), t);
            if (r > best) best = r;
        }
    return best;
}

// Category name for a rank value (for printing).
const char* rankCategory(uint16_t rank);

}  // namespace sg
