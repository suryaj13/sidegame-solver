// Starting-hand rankings: every distinct starting hand of a game (suits interchangeable) with its
// share of the pot against random hands, all five board cards still to come.
#pragma once
#include "common.h"
#include "equity.h"
#include <functional>
#include <string>
#include <vector>

namespace sg {

// The smallest sorted hand among the 24 suit relabellings (n <= 5 cards).
void canonicalHand(const Card* hand, int n, Card* out);

struct HandClass {
    Card cards[5] = {0, 0, 0, 0, 0};  // canonical representative, sorted
    int n = 0;
    uint32_t combos = 0;  // how many real hands it stands for
};
// Every distinct n-card starting hand (n = 2, 3 or 4), in canonical order.
// 169 for two cards, 1,755 for three, 16,432 for four.
std::vector<HandClass> handClasses(int n);

struct HandRankRow {
    HandClass cls;
    double equity = 0;      // share of the whole pot
    double se = 0;          // standard error of equity (binomial bound, so slightly pessimistic)
    double part[2] = {0, 0};  // split game: PLO half, blackjack half
    double beats = 0;       // share of all starting hands (by combos) that rank below this one
};
struct HandRankTable {
    Game game = PLO4;
    int players = 0;
    uint64_t samples = 0;  // per hand
    std::vector<HandRankRow> rows;  // best first
    // Row for any hand of the right size, whatever its suits; nullptr if not found.
    const HandRankRow* find(const Card* hand, int n) const;
};

// Samples every starting hand against players-1 random hands.  The result does not depend on the
// thread count: each hand has its own random stream derived from `seed`.
void buildHandRanks(Game game, int players, uint64_t samplesPerHand, uint64_t seed, int threads, const BJPolicy* bjPolicy,
                    HandRankTable& out, const std::function<void(double)>& progress = nullptr);

std::string handRankTsv(const HandRankTable& t);
bool readHandRankTsv(const std::string& path, HandRankTable& t, std::string* err);

}  // namespace sg
