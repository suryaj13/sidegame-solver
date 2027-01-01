// Multiway equity calculator for bomb-pot games.
#pragma once
#include "common.h"
#include "bj.h"
#include <vector>
#include <string>

namespace sg {

enum Game {
    HOLDEM,     // 2 hole cards, best five of seven
    PINEAPPLE,  // 3 hole cards, at most two play (equals perfect discarding at showdown)
    PLO4,       // 4 hole cards, exactly two play
    PLO5,       // 5 hole cards, exactly two play
    PLOJACK,    // PLO4 for half the pot, blackjack for the other half
    DRAMAHA     // 5 hole cards: half the pot to the best Omaha hand, half to the best five-card draw hand
};
bool parseGame(const std::string& s, Game& g);
const char* gameName(Game g);
int holeCards(Game g);

struct EquitySpec {
    Game game = PLO4;
    std::vector<std::vector<Card>> hands;   // known hole cards per player (may be empty or partial)
    std::vector<std::vector<Card>> boards;  // 1 or 2 boards, each with 0..5 known cards
    std::vector<Card> dead;
    uint64_t iters = 200000;
    int threads = 2;
    uint64_t seed = 1;
    bool forceSampling = false;          // skip exact enumeration even when it is possible
    const BJPolicy* bjPolicy = nullptr;  // required for PLOJACK
    bool bjButtonFirst = true;           // hit/stand order: last seat (button) first, then seat 1, 2, ...
};

struct EquityResult {
    bool exact = false;
    uint64_t samples = 0;
    std::vector<double> equity;                // share of the whole pot
    std::vector<double> scoop;                 // wins every part outright
    std::vector<std::vector<double>> part;     // share of each part (board 1 / board 2, or PLO / blackjack)
    std::vector<std::string> partNames;
    std::string error;
};

EquityResult computeEquity(const EquitySpec& spec);
std::string formatEquity(const EquitySpec& spec, const EquityResult& r);

}  // namespace sg
