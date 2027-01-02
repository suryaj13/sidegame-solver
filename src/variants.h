// Hand groups, discard rule and draw rule for the pineapple and dramaha bomb pots.
//
// Both games have a private choice in the middle of the hand that the betting tree does not have:
// which card to throw away (pineapple) and which cards to draw to (dramaha).  The betting solver
// does not learn that choice.  It is made by a fixed rule, computed per flop from the tables here
// (see README, "Pineapple" and "Dramaha"), and betting is then solved around it.  `sgs discard`
// and `sgs draw` print the rule's numbers for one hand and re-measure them by simulation.
#pragma once
#include "common.h"
#include "eval.h"
#include <string>
#include <vector>

namespace sg {

// ---- small helpers shared by both games ----

// Index of a sorted 3-card hand among C(52,3) = 22,100 and of a sorted 5-card hand among 2,598,960.
static const uint32_t NUM_HANDS3 = 22100;
static const uint32_t NUM_HANDS5 = 2598960;
inline uint32_t handIndex3(int a, int b, int c) { return NCK[a][1] + NCK[b][2] + NCK[c][3]; }
inline uint32_t handIndex5(int a, int b, int c, int d, int e) { return NCK[a][1] + NCK[b][2] + NCK[c][3] + NCK[d][4] + NCK[e][5]; }

// Hold'em rank of two hole cards with a board of 3 to 5 cards (best five of all of them).
inline uint16_t holdemRank(int a, int b, const Card* board, int nb) {
    Card c[7];
    c[0] = (Card)a;
    c[1] = (Card)b;
    for (int i = 0; i < nb; i++) c[2 + i] = board[i];
    return bestOfN(c, 2 + nb);
}

// A turn and river as one number, whichever came first (0..1325).
inline int runoutId(int turn, int river) { return pairId(turn, river); }

// First rank value of each made-hand category (see eval.h: 1 .. 7462).
static const uint16_t RANK_FIRST_STRAIGHT = 5854;

// ---- pineapple ----

// When the third card goes.
enum PineMode {
    PINE_FLOP = 0,  // "crazy pineapple": after the flop betting round (the default)
    PINE_LAZY = 1,  // never: all three stay, at most two play at showdown
    PINE_PRE = 2    // before the flop is dealt
};
bool parsePineMode(const std::string& s, int& mode);
const char* pineModeName(int mode);  // flop, lazy, pre
const char* pineModeText(int mode);  // a few words for printing

// Share of the pot a hold'em starting hand wins against `opponents` random hands with all five
// board cards to come, per two-card combination (pairId).  Sampled once per table size and kept
// (4,000 deals per starting-hand class, fixed seeds).  The rule for PINE_PRE keeps the best pair.
const std::vector<float>& holdemPreflopValue(int opponents);
const std::vector<float>& pinePreflopValue(int opponents);  // kept pair against opponents who kept their best two of three
const int PINE_RULE_PASSES = 2;  // rounds of "measure against the hands people keep" after the first discard rule

struct PineAbs {
    static const int PRIMARY = 12;
    static const int FT_BUCKETS = PRIMARY * 2;
    static const int RIVER_BINS = 15;
    Card flop[3] = {0, 0, 0};
    int mode = PINE_FLOP;
    int power = 1;                    // opponents the strength score assumes
    std::vector<uint8_t> thrown;      // [NUM_HANDS3] which of the three cards goes (0..2, cards sorted), 3 = none
    std::vector<float> keepValue;     // [NUM_HANDS3 * 3] the rule's number for throwing card 0, 1, 2
    std::vector<uint8_t> flopBucket;  // [NUM_HANDS3], 255 = shares a card with the flop
    std::vector<uint8_t> turnBucket;  // [52 * NUM_HANDS3]
    std::vector<uint8_t> riverBin;    // [1326 * 7463], by runoutId then rank
    std::vector<float> flopEhs, flopCur;  // [NUM_HANDS3], for display

    void build(const Card* flop3, int mode, int opponents, int threads);

    // `h` sorted ascending.  The two cards that play after the discard (or all three, lazy).
    inline uint16_t showdownRank(const Card* h, uint32_t idx, const Card* board, int nb) const {
        const int t = thrown[idx];
        if (t < 3) return holdemRank(h[t == 0 ? 1 : 0], h[t == 2 ? 1 : 2], board, nb);
        uint16_t a = holdemRank(h[0], h[1], board, nb), b = holdemRank(h[0], h[2], board, nb), c = holdemRank(h[1], h[2], board, nb);
        return std::max(a, std::max(b, c));
    }
};

// ---- hold'em (flop onward) ----
// Two hole cards.  Each seat can be given a range: a weight from 0 to 1 per two-card combination,
// the chance that the seat is still holding it when the flop comes.  Hand groups are cut from the
// average of the seats' ranges.
struct HoldemAbs {
    static const int FT_BUCKETS = 24;
    static const int RIVER_BINS = 15;
    Card flop[3] = {0, 0, 0};
    int power = 1;
    std::vector<uint8_t> flopBucket;  // [1326] by pairId, 255 = shares a card with the flop or is in nobody's range
    std::vector<uint8_t> turnBucket;  // [52 * 1326]
    std::vector<uint8_t> riverBin;    // [1326 runouts * 7463]
    void build(const Card* flop3, const std::vector<float>& weight, int opponents, int threads);
};
// A range of the best `percent` of hold'em starting hands (by share of the pot against one random
// hand), as a weight per two-card combination; the hand that straddles the line gets a part weight.
std::vector<float> topRange(double percent);

// ---- dramaha ----
// Five cards each.  Half the pot goes to the best five-card draw hand (the five cards you hold at
// the end, high only), half to the best Omaha hand (exactly two of your cards with exactly three
// from the board).  One draw, after the flop betting round.

static const int MAX_DRAMAHA_PLAYERS = 6;

struct DrawOption {
    uint8_t keepMask = 0;  // bit i set: keep card i of the (sorted) hand
    int kept = 0;
    float draw = 0;   // chance of holding the best draw hand against the table, as the rule reckons it
    float omaha = 0;  // the same for the Omaha half
    float value() const { return 0.5f * (draw + omaha); }
};

struct DramahaAbs {
    static const int PRIMARY = 12;
    static const int FLOP_BUCKETS = PRIMARY * 2;
    static const int TURN_OMAHA = 8;
    static const int DRAW_CLASSES = 4;
    static const int TURN_BUCKETS = TURN_OMAHA * DRAW_CLASSES;
    static const int RIVER_BINS = 15;
    static const int RIVER_BUCKETS = RIVER_BINS * DRAW_CLASSES;
    static const double TURN_Q[TURN_OMAHA + 1];
    static const double DRAW_Q[DRAW_CLASSES + 1];

    Card flop[3] = {0, 0, 0};
    int power = 1;
    std::vector<uint16_t> best2;    // [1326 runouts * 1326 pairs] Omaha rank of a hole pair on that board, 0 if a card clashes
    std::vector<uint8_t> riverBin;  // [1326 * 7463] percentile band of an Omaha rank among hands that reach that river
    std::vector<uint8_t> riverPctK; // [1326 * 7463] 255 * (chance of beating `power` such hands)
    std::vector<float> drawPctK;    // [7463] chance a draw hand of this rank beats `power` hands after the draw
    std::vector<uint8_t> drawClass; // [7463]
    // The rule's tables, by the cards kept (ignoring which cards were thrown away):
    std::vector<float> o4, o3, o2, o1;  // Omaha half: [NUM_HANDS4], [NUM_HANDS3], [1326], [52]
    std::vector<float> d3, d2, d1;      // draw half
    float o0 = 0, d0 = 0;
    std::vector<uint16_t> patRunouts;   // the runouts a pat hand's Omaha half is averaged over
    std::vector<uint64_t> runoutMask;   // [1326] the two cards of each runout, as a bit mask
    float flopEdge[PRIMARY + 1];
    float turnEdge[52][TURN_OMAHA + 1];
    // What the rule does over random hands on this flop: share standing pat, drawing 1 .. 5.
    double drawCounts[6] = {0, 0, 0, 0, 0, 0};

    void build(const Card* flop3, int opponents, int threads, bool verbose = false);

    // Every way to play the draw with this hand (`h` sorted ascending, no flop card in it).
    // Fills up to 32 options and returns how many; `best` gets the index of the rule's choice.
    // Standing pat is only listed (and only considered) with a straight or better unless allPat.
    int options(const Card* h, DrawOption* out, int* best, bool allPat = false) const;
    // The rule's choice: the cards to keep, as a mask over the sorted hand.
    inline int choose(const Card* h, DrawOption* chosen = nullptr) const {
        DrawOption o[32];
        int best = 0;
        options(h, o, &best);
        if (chosen) *chosen = o[best];
        return o[best].keepMask;
    }
    int flopBucket(const Card* h) const;
    inline int flopBucketOf(const DrawOption& o) const {
        const float v = o.value();
        int k = 0;
        while (k + 1 < PRIMARY && v >= flopEdge[k + 1]) k++;
        return k * 2 + (o.draw >= o.omaha ? 1 : 0);
    }
    // After the draw.
    inline uint16_t omahaRank5(const Card* h, int runout) const {
        const uint16_t* b = &best2[(size_t)runout * 1326];
        uint16_t best = 0;
        for (int i = 0; i < 5; i++)
            for (int j = i + 1; j < 5; j++) {
                const uint16_t r = b[pairId(h[i], h[j])];
                if (r > best) best = r;
            }
        return best;
    }
    // Average over the rivers this hand cannot see of its chance to hold the best Omaha hand.
    float turnOmaha(const Card* h, int turn) const;
    int turnBucket(const Card* h, int turn) const;
    inline int riverBucket(uint16_t omaha, uint16_t draw, int runout) const {
        return riverBin[(size_t)runout * 7463 + omaha] * DRAW_CLASSES + drawClass[draw];
    }
    static std::string drawClassLabel(int cls);
    static std::string turnOmahaLabel(int bin);
};

// Sorts a hand of up to five cards ascending (small insertion sort).
inline void sortCards(Card* h, int n) {
    for (int i = 1; i < n; i++) {
        Card x = h[i];
        int j = i - 1;
        while (j >= 0 && h[j] > x) { h[j + 1] = h[j]; j--; }
        h[j + 1] = x;
    }
}

}  // namespace sg
