// The blackjack half of the PLO / blackjack split-pot game ("PLO-jack").
//
// House rules implemented here:
//   * 4 hole cards.  At the river the two cards that make your best PLO hand are locked to PLO;
//     the other two are your blackjack hand.
//   * After river betting, players hit or stand one at a time.  Hit cards are face down, a player
//     who busts just says "stand", so the only public information is how many cards each took.
//   * Best total <= 21 wins the blackjack half (ties split).  A two-card 21 is the same as any 21.
//   * If everybody busts, the blackjack half is split between everyone still in the hand.
#pragma once
#include "common.h"
#include "eval.h"
#include <vector>
#include <string>

namespace sg {

inline int bjValue(int card) {
    int r = card >> 2;
    return r == 12 ? 1 : (r >= 8 ? 10 : r + 2);
}

struct BJState {
    int hard = 0;      // total counting every ace as 1
    bool ace = false;  // holds at least one ace
    inline void add(int card) {
        hard += bjValue(card);
        if ((card >> 2) == 12) ace = true;
    }
    inline bool soft() const { return ace && hard + 10 <= 21; }
    inline int total() const { return soft() ? hard + 10 : hard; }  // > 21 means bust
};

// Locks the best PLO pair and returns the blackjack hand made of the other two cards.
// If several pairs tie for the best PLO hand the player keeps the better blackjack leftover.
uint16_t splitHand(const Card* hand4, const Triples& river, BJState& bj, int* bjCards = nullptr);

static const int BJ_MAX_PLAYERS = 6;
static const int BJ_MAX_HITS = 5;  // nobody takes more than five cards

// Strategy tables for the hit/stand phase, for 2..6 players.
// Information a player has: how many players, their seat in the hit/stand order, how many earlier
// players took 0 cards ("pat"), how many took exactly 1, their own total / soft flag / hits so far.
struct BJPolicy {
    static const int KEYS = 5 * 6 * 49 * 4 * 2 * 18;
    std::vector<float> regret;  // [KEYS * 2]  (stand, hit)
    std::vector<double> strat;  // [KEYS * 2]  average-strategy numerators
    BJPolicy() : regret((size_t)KEYS * 2, 0.f), strat((size_t)KEYS * 2, 0.0) {}

    static inline int key(int n, int seat, int pat, int one, int hits, bool soft, int total) {
        if (hits > 3) hits = 3;
        return (((((n - 2) * 6 + seat) * 49 + pat * 7 + one) * 4 + hits) * 2 + (soft ? 1 : 0)) * 18 + (total - 4);
    }
    // Probability of hitting under the average strategy (falls back to a sane rule if never visited).
    inline double hitProb(int k, bool soft, int total) const {
        double s = strat[(size_t)k * 2], h = strat[(size_t)k * 2 + 1];
        if (s + h <= 0) return (soft ? total <= 17 : total <= 14) ? 1.0 : 0.0;
        return h / (s + h);
    }
    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

struct BJTrainOptions {
    int players = 3;
    uint64_t iters = 2000000;
    int threads = 2;
    uint64_t seed = 1;
    double warmup = 0.1;  // fraction of iterations before averaging starts
};

// Self-play external-sampling MCCFR for one table size.  Updates `pol` in place.
void bjTrain(BJPolicy& pol, const BJTrainOptions& opt);

// Trains a best responder for `devSeat` against the frozen average strategy in `frozen`.
// `dev` receives the responder's tables.
void bjTrainResponder(BJPolicy& dev, const BJPolicy& frozen, int devSeat, const BJTrainOptions& opt);

// Average share of the blackjack half won by each seat.  seatPolicy[i] is the policy seat i plays;
// if purify[i] is set that seat plays the most likely action instead of mixing.
void bjSimulate(const BJPolicy* const* seatPolicy, const bool* purify, int n, uint64_t iters, uint64_t seed,
                double* shareOut, int threads = 1);

// One sampled hit/stand phase between `n` players already holding blackjack hands.
// order[i] = index into `start` of the i-th player to act.  `stub` supplies hit cards.
// Writes each player's share of the blackjack half (sums to 1) into shareOut[order index].
void bjPlayOut(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng,
               double* shareOut);

// Splits the blackjack half between `n` players given their final totals (-1 = bust).
// Best total wins, equal totals split, and if everybody busted every player gets 1/n.
// A two-card 21 and a 21 made by hitting are the same total, so they tie.  shareOut sums to 1.
void bjShares(const int* finals, int n, double* shareOut);

// Human-readable chart for one table size.
std::string bjChart(const BJPolicy& pol, int n);
std::string bjPolicyJson(const BJPolicy& pol);

}  // namespace sg
