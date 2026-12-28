// Pot-limit betting tree for a bomb pot: everyone antes, no preflop, action starts on the flop.
// Seats act in order 0, 1, ..., N-1 on every street; seat N-1 is the button.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sg {

static const int MAX_PLAYERS = 6;
static const int MAX_ACTIONS = 5;

struct TreeConfig {
    int players = 3;
    double ante = 1.0;    // every payoff is in antes
    double stack = 20.0;  // chips behind after the ante
    std::vector<double> betSizes[3] = {{0.5, 1.0}, {0.5, 1.0}, {0.5, 1.0}};  // fractions of the pot, per street
    double raiseSize = 1.0;           // pot-sized raise (the pot-limit maximum)
    int maxAggression[3] = {2, 2, 2};  // bets + raises allowed per street
    std::string describe() const;
};

enum NodeType : uint8_t { DECISION = 0, CHANCE = 1, FOLD_END = 2, SHOWDOWN = 3 };

struct Node {
    NodeType type;
    uint8_t player;  // to act (DECISION)
    uint8_t street;  // 0 flop, 1 turn, 2 river
    uint8_t nact;
    uint8_t alive;   // bitmask of players who have not folded
    int32_t child[MAX_ACTIONS];
    char label[MAX_ACTIONS][8];
    uint64_t offset;  // start of this node's strategy block
    float pot;
    float contrib[MAX_PLAYERS];  // total chips each player has put in (ante included)
};

struct Tree {
    TreeConfig cfg;
    std::vector<Node> nodes;
    int numDecision[3] = {0, 0, 0};
    int numTerminal = 0;
    void build(const TreeConfig& cfg);
    // Follows a path such as "x/b50/c/x/x/b100".  Chance nodes are skipped automatically.
    int walk(const std::string& path, std::string* err = nullptr) const;
    std::string pathOf(int node) const;

private:
    std::vector<int32_t> parent_;
    std::vector<int8_t> parentAct_;
};

}  // namespace sg
