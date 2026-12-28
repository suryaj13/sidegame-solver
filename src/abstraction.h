// Card abstraction for one flop.
//
// Every 4-card hand is scored by where it ranks among all hands on each of the 1,176 possible
// turn+river runouts (exact enumeration, no sampling):
//   strength = average over runouts of (river percentile)^(opponents): the chance of ending up with
//              the best hand against that many random hands.  This is what makes the buckets
//              multiway-aware: nut draws climb, second-best made hands sink.
//   current  = the same number for the hand as it stands on this street
// Flop and turn buckets split hands by strength (finer near the top, where PLO pots are decided) and then
// by whether the value is already made or still has to arrive ("made" vs "draw").
// River buckets are plain percentile bands of the final hand.
#pragma once
#include "common.h"
#include "eval.h"
#include <vector>
#include <string>

namespace sg {

struct BucketStats {
    double weight = 0;  // share of all hands
    double ehs = 0, cur = 0;
    std::string example[3];
};

struct Abstraction {
    static const int PRIMARY = 12;
    static const int RIVER_BINS = 15;
    static const int FT_BUCKETS = PRIMARY * 2;
    Card flop[3];
    int power = 1;  // number of opponents the strength score assumes
    std::vector<uint8_t> flopBucket;  // [NUM_HANDS4]
    std::vector<uint8_t> turnBucket;  // [52 * NUM_HANDS4], indexed by turn card
    std::vector<uint8_t> riverBin;    // [52*52 * 7463], indexed by (turn*52 + river), then hand rank
    std::vector<float> flopEhs, flopCur;  // [NUM_HANDS4], for display
    BucketStats flopStats[FT_BUCKETS], turnStats[FT_BUCKETS];

    void build(const Card* flop3, int opponents, int threads);
    bool loadCache(const Card* flop3, int opponents, const std::string& dir);
    void saveCache(const std::string& dir) const;

    inline int flopB(uint32_t handIdx) const { return flopBucket[handIdx]; }
    inline int turnB(int turn, uint32_t handIdx) const { return turnBucket[(size_t)turn * NUM_HANDS4 + handIdx]; }
    inline int riverB(int turn, int river, uint16_t rank) const { return riverBin[((size_t)turn * 52 + river) * 7463 + rank]; }

    static std::string riverLabel(int bin);
    static std::string primaryLabel(int primary);
    static const double PRIMARY_Q[PRIMARY + 1];
    static const double RIVER_Q[RIVER_BINS + 1];
};

}  // namespace sg
