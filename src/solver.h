// Multiway bomb-pot solver: external-sampling MCCFR over the betting tree with bucketed hands.
#pragma once
#include "common.h"
#include "eval.h"
#include "tree.h"
#include "abstraction.h"
#include "bj.h"
#include "equity.h"
#include "variants.h"
#include "side.h"
#include <cstdio>
#include <functional>

namespace sg {

// From this many players up, the command line defaults to one pot-sized bet per street (see
// solveSpecFromArgs); below it, to half pot and pot.
static const int BIG_TABLE_PLAYERS = 5;

struct SolveSpec {
    Game game = PLO4;  // PLO4, PLOJACK, PINEAPPLE, DRAMAHA or HOLDEM
    int pineMode = PINE_FLOP;  // PINEAPPLE: when the third card goes (PineMode)
    TreeConfig tree;
    Card flop[3] = {0, 0, 0};
    bool bjButtonFirst = true;  // PLOJACK: button hits/stands first, then seats in order
    SideGame side;              // a nit or squid game running on top (any game)
    // HOLDEM: each seat's range as a weight per two-card combination (empty = any two cards), and
    // the percentage it was made from, for printing.  Not stored in solve files: give --range again.
    std::vector<float> range[MAX_PLAYERS];
    double rangePct[MAX_PLAYERS] = {100, 100, 100, 100, 100, 100};
};

// A hand-made small game for testing the trainer against exact answers.  Every possible deal is listed
// with its probability, the bucket each seat sees on each street and each seat's showdown rank, so the
// whole game can also be solved by plain enumeration.  Payoffs are the PLO4 ones (best rank takes the pot).
struct ToyDeal {
    double prob = 0;
    uint8_t bucket[3][MAX_PLAYERS] = {};
    uint16_t rank[MAX_PLAYERS] = {};
};
struct ToyGame {
    TreeConfig tree;
    int nb[3] = {1, 1, 1};  // buckets per street
    std::vector<ToyDeal> deals;
};

// What training reads at a node, packed into one cache line, with street-change nodes skipped
// (`child` points straight at the next decision or terminal node).
struct HotNode {
    uint64_t offset;
    int32_t child[MAX_ACTIONS];
    uint8_t type, player, street, nact, alive;
    float pot;
    float contrib[MAX_PLAYERS];
};

struct Tables {
    std::vector<float> regret;
    std::vector<double> strat;
};

// A finished strategy: probabilities per (node, bucket, action) and how much weight each row got.
struct Strategy {
    std::vector<float> prob;
    std::vector<float> rowWeight;
    uint64_t iterations = 0;
};

// Hit/stand decisions at the showdowns a solved betting strategy actually reaches, as opposed to
// the random hands the hit/stand charts were trained on.  "Line" 0 is a pot nobody bet into (all
// players check to the river), line 1 a pot with at least one bet.
struct ShowdownBJ {
    uint64_t deals = 0;
    // [line][players at showdown], as a count of deals; index 1 is "ended without a showdown".
    double reached[2][MAX_PLAYERS + 1] = {};
    // [line][players at showdown]: measured stand / hit values with everyone else on the chart;
    // seats are places in the hit/stand order, seatShare is a sum over .deals showdowns.
    BJActionValues values[2][MAX_PLAYERS + 1];
    // Two-card blackjack hands by class (20-21, 18-19, free hit, stiff 12-17), as counts of hands:
    // [0] and [1] the players at showdown on each line, [2] every hand dealt.
    double startClass[3][4] = {};
    // The same for decisions after a first card (Engine::showdownBJ with afterHit); empty otherwise.
    BJAfterHitValues after[2][MAX_PLAYERS + 1];
    // Adds another measurement's sums (for example the same table size on another flop).
    void add(const ShowdownBJ& o);
    // The after-a-card tables: line, then the columns of `sgs bj-ev --after-hit --tsv`.
    // readBjShowdownHitTsv in library.h reads it back.
    std::string tsvAfterHit() const;
    // One row per situation: line ("checked" or "bet"), players at showdown, then the columns of
    // `sgs bj-ev --tsv`.  readBjShowdownTsv in library.h reads it back.
    std::string tsv() const;
};

class Engine {
public:
    SolveSpec spec;
    Tree tree;
    Abstraction abs;
    PineAbs pine;     // PINEAPPLE: hand groups and the discard rule
    HoldemAbs hold;   // HOLDEM: hand groups
    DramahaAbs dra;   // DRAMAHA: hand groups and the draw rule
    BJPolicy bj;
    // If set (not owned), showdowns are played on these re-solved charts instead of `bj`: the chart
    // for pots nobody bet into or for pots with a bet, as the hand went.  Training, simulation and
    // the best-response check all follow it.  Stored solves and the library were built without it.
    const BJLinePolicy* bjLine = nullptr;
    int nb[3] = {0, 0, 0};  // buckets per street
    uint64_t entries = 0, rows = 0;
    std::vector<uint64_t> rowBase;  // per node
    std::vector<HotNode> hot;       // per node, for training
    bool sideOn = false;
    float sideD[MAX_PLAYERS + 1][MAX_PLAYERS] = {};  // [seat that scoops][seat]: change in expected side-game payout, antes

    // Builds the tree and the abstraction (cached on disk).  Returns false with a message on error.
    bool init(const SolveSpec& s, const std::string& cacheDir, const std::string& bjPolicyPath, int threads,
              std::string* err, bool verbose = true);

    // Sets the engine up for a toy game instead of a real flop: same tree builder, trainer, simulator
    // and tables, but deals are drawn from the list.  Returns false with a message on bad input.
    bool initToy(const ToyGame& g, std::string* err);
    // Only the betting tree and the table sizes, without hand buckets or the hit/stand policy:
    // enough to read, compare and rewrite solve files, not to train or to look hands up.
    bool initShape(const SolveSpec& s, std::string* err);
    std::vector<ToyDeal> toyDeals;  // empty for a real game
    std::vector<double> toyCdf;

    void allocate(Tables& t) const;

private:
    void indexTree();  // strategy offsets, row numbers and the packed training nodes
    void setBucketCounts();
    int variantBucket(int street, const std::vector<Card>& hand, int turn, int river, std::string* note) const;

public:
    // Self-play when frozen == nullptr; otherwise only devSeat learns and everyone else plays `frozen`.
    void train(Tables& t, const std::vector<float>* frozen, int devSeat, uint64_t iters, int threads, uint64_t seed,
               double warmup, const std::function<void(double)>& progress) const;
    Strategy finish(const Tables& t, uint64_t iters) const;

    // Expected winnings (in antes) per seat when seat i plays seatProb[i].
    void simulate(const std::vector<float>* const* seatProb, const bool* purify, uint64_t iters, uint64_t seed,
                  double* ev, int threads = 1) const;

    // Plays `iters` deals with every seat on `prob` and, at each showdown, measures the value of
    // standing and of hitting for every player in turn (bjMeasureDeal).  Split game only: returns
    // false otherwise.  Deterministic for a given (iters, seed, threads).
    // With `resolved`, every player is on the re-solved showdown charts (trainShowdownBJ) instead of
    // the random-hands chart, each pot on the chart for its line.
    // With afterHit, decisions after a first card are measured as well (out.after), from random
    // numbers of their own, so the fresh-hand tables are the same with and without it.
    bool showdownBJ(const std::vector<float>& prob, uint64_t iters, uint64_t seed, int threads, ShowdownBJ& out,
                    const BJLinePolicy* resolved = nullptr, bool afterHit = false) const;
    static const char* bjClassName(int cls);
    // Plays `deals` deals the same way and writes every showdown as one text line, for checking
    // showdownBJ with other code (tools/verify_library.py):
    //   checked|bet  <five board cards>  <one four-card hand per seat in betting order, "-" if folded>  <stub cards>
    // Returns the number of showdowns written, or -1 on error (not the split game, bad strategy).
    // With `detail`, every line also ends with " #" and, for every seat dealt in, alive:PLO rank:two-card
    // blackjack total (0 or 1, rank 1..7462, soft totals counted high), and deals that end without a
    // showdown are written too, with the line "folded" (for comparing who gets to showdown with who was dealt in).
    // Showdown lines then end with " @" and, for the players at showdown in hit/stand order, seat:two blackjack cards.
    long long dumpShowdowns(const std::vector<float>& prob, uint64_t deals, uint64_t seed, FILE* out, bool detail = false) const;
    // Plays every deal three times with the same cards: everyone on `base`; `seat` on `dev`
    // instead; `seat` on the most likely action of `dev` instead.  One deal serves all three (and,
    // in the split game, one hit/stand playout per set of players), which is where the time
    // goes; the measured noise of the differences is about what separate simulations give.  evBase gets every seat's result, evMixed and evPure the result of `seat` only.
    // Deterministic for a given (iters, seed, threads).
    // seMixed / sePure, if given, get the standard error of (evMixed - evBase[seat]) and of
    // (evPure - evBase[seat]), from the deal-by-deal differences.
    void simulatePaired(const std::vector<float>& base, const std::vector<float>& dev, int seat, uint64_t iters, uint64_t seed,
                        int threads, double* evBase, double* evMixed, double* evPure, double* seMixed = nullptr,
                        double* sePure = nullptr) const;
    // Best-response check: every other seat is frozen on `st` while one seat re-learns its play
    // for `iters` deals; its result (the better of its mixed and its most-likely-action strategy,
    // over `simIters` simulated deals) is compared with what it earned before on the same deals
    // (simulatePaired).
    // The responder starts from `st` itself, not from nothing: its regrets start at
    // CHECK_START_REGRET antes times the row of `st`, so its first strategy is `st` and a row moves
    // away only as evidence against it builds up, and its average starts with CHECK_START_VISITS
    // visits of `st`, so a row it never reaches keeps the play of `st` instead of falling back to
    // "every action equally often".  A responder that starts from nothing has to re-learn the whole
    // strategy before it can beat it; on big trees and short checks it did not get that far and
    // reported no gain at all (BENCHMARKS.md, 2026-12-31).  fromScratch = true is that older check.
    // Either way the gain is the measured result of one fixed strategy for the seat, so it never
    // overstates what can be gained.
    // The largest gain over the seats is a lower bound on how far `st` is from unbeatable inside
    // the bucketed game.  onSeat, if given, is called as each seat finishes.
    struct CheckResult {
        double ev[MAX_PLAYERS] = {0};    // antes per hand by seat under `st`
        double best[MAX_PLAYERS] = {0};  // the responder's result in that seat
        double gain[MAX_PLAYERS] = {0};
        double gainSE[MAX_PLAYERS] = {0};  // standard error of the gain's measurement (not of the responder's skill)
        double worst = 0;                // largest gain (over the seats measured)
        double worstSE = 0;              // its standard error (the largest of the seats' if nothing was gained)
        int seats = 0;                   // seats measured: all of them unless stopAbove cut it short
    };
    // stopAbove: give up as soon as one seat gains more than this (the strategy is already known
    // to be worse than an alternative); the remaining seats are then not measured.
    // The responder on its own: the strategy `seat` ends up with after `iters` deals against `st`.
    Strategy responder(const Strategy& st, int seat, uint64_t iters, int threads, bool fromScratch = false) const;
    CheckResult check(const Strategy& st, uint64_t iters, uint64_t simIters, int threads,
                      const std::function<void(int seat, const CheckResult&)>& onSeat = nullptr, double stopAbove = 1e300,
                      bool fromScratch = false) const;
    static constexpr double CHECK_START_REGRET = 100;  // antes; 100 beat 300, 1000 and 10000 in the 2026-12-31 measurements
    static constexpr double CHECK_START_VISITS = 1;
    // Three file formats, all of which load():
    //   SOLVE_FLOAT32  every probability and row weight as a 32-bit float;
    //   SOLVE_BYTES    16-bit log-scale row weights and 8-bit probabilities (each row rounded to
    //                  steps of 1/255 that still sum to one), leaving out rows that were never
    //                  seen in training: those read back as "every action equally often";
    //   SOLVE_PACKED   exactly the SOLVE_BYTES content, squeezed through an adaptive range coder
    //                  and protected by a length and a checksum (the default; about a third of
    //                  the SOLVE_BYTES size on the shipped library).
    // load() also reads the older 8-bit format that kept unseen rows.
    enum SolveFormat { SOLVE_FLOAT32, SOLVE_BYTES, SOLVE_PACKED };
    bool save(const Strategy& st, const std::string& path, SolveFormat format = SOLVE_PACKED) const;
    // "float32", "bytes", "packed", or "" if the file is not a solve file.
    static std::string fileFormat(const std::string& path);
    static bool loadSpec(const std::string& path, SolveSpec& spec);
    bool load(Strategy& st, const std::string& path) const;

    // How differently two strategies play one decision point: for each hand group, the share of
    // the time they would act differently (half the summed absolute difference of the action
    // probabilities, 0 = identical, 1 = never the same action), averaged over the groups by how
    // often `a` saw each one there.  Returns -1 if `a` never reached the node.  Two solves of the
    // same spot from different random deals differ only by sampling noise, so this says how far
    // to trust either of them.
    double disagreement(const Strategy& a, const Strategy& b, int node) const;
    // The same number for a single hand group.
    double rowDisagreement(const Strategy& a, const Strategy& b, int node, int bucket) const;

    // The hand group a hand falls in on a street (0 flop, 1 turn, 2 river), or -1 if the hand has
    // the wrong number of cards, shares a card with the board, or the turn / river needed for that
    // street is not given.  Four cards in PLO4 and the split game; three in pineapple (the rule
    // then throws one, or two for a turn or river spot once the third is gone); five in dramaha
    // (the hand as dealt on the flop, the hand after the draw on the turn and river).
    int handBucket(int street, const std::vector<Card>& hand, int turn, int river) const;
    std::string bucketLabel(int street, int bucket) const;
    // Describes one decision point.  Hand/turn/river are optional (-1 / empty).
    std::string describeNode(const Strategy& st, int node, const std::vector<Card>& hand, int turn, int river) const;
    // JSON for the web viewer.  Spots reached less often than minReach (0..1) are left out.
    std::string exportJson(const Strategy& st, double minReach) const;
    std::string seatName(int seat) const;
};

// ---- Hit/stand re-solved at the showdowns stored betting strategies reach ----
// The hit/stand chart in data/bj_policy.bin was trained on random hands.  Players at a real showdown
// bet or checked their way there, so their blackjack hands are not random (ShowdownBJ above measures
// by how much).  These routines solve the hit/stand phase again on those showdowns: the betting
// strategies stay as stored, and the hit/stand strategy is learned separately for pots nobody bet
// into and pots with a bet, and for each number of players left.
struct ShowdownSource {
    const Engine* e = nullptr;                // a split-game engine ...
    const std::vector<float>* prob = nullptr;  // ... and the stored betting strategy every seat plays on it
};
// MCCFR self-play of the hit/stand phase over `deals` deals in all, taken from the sources in turn
// (deal i comes from source i mod the number of sources, so every flop is seen throughout
// training).  Deals that end in a fold are dealt and thrown away.  With `frozen` and devSeat >= 0
// only that hit/stand position learns and the others play `frozen`: the responder of the check
// below.  All sources must be the split game at one table size with one hit/stand order; returns
// false otherwise.  Deterministic for a given (deals, seed) on one thread; threads share the tables.
bool trainShowdownBJ(const std::vector<ShowdownSource>& src, BJLinePolicy& pol, const BJLinePolicy* frozen, int devSeat,
                     uint64_t deals, uint64_t seed, int threads, double warmup = 0.1);
// Best-response check of such a pair of charts on the same showdowns: for each hit/stand position a
// responder is trained against the charts (trainDeals deals), then simDeals deals are played and at
// every showdown each position's share of the blackjack half under the charts is compared with the
// responder's in its place, on the same cards.  A lower bound on what a perfect opponent could gain.
struct ShowdownChartCheck {
    struct Cell {
        double showdowns = 0;  // showdowns with a player in this position
        double solved = 0;     // sum of the position's share under the charts
        double mixed = 0, mixed2 = 0, pure = 0, pure2 = 0;  // sums of the responder's gain per showdown, mixing or on its most likely action
        double share() const { return showdowns > 0 ? solved / showdowns : 0; }
        double gain() const;    // the better of the two, share of the half per showdown
        double gainSE() const;  // standard error of that measurement
    };
    int players = 0;
    uint64_t deals = 0;
    Cell cell[2][MAX_PLAYERS];  // [line][hit/stand position]
    double worst = 0, worstSE = 0;  // largest gain of any position on either line
};
// Each responder starts from the charts themselves (see startFromCharts in solver.cpp), as the
// betting check's responder does: one that starts from nothing plays a rule of thumb wherever it has
// seen too few showdowns to learn, and in positions that are rare (the fifth and sixth to act after
// a bet) it then finishes far below the charts it was meant to beat, which says nothing about them.
// fromScratch = true is that weaker responder.
// Start weight in shares of the blackjack half.  Measured 2026-12-31 on self-test 32: after 3000 deals the
// responder's worst position was 0.89% of the half below the charts with 1, 0.01% with 10, 0.02% with 30
// and with 100; against the random-hands chart at the tell showdowns it found 2.58%, 2.68%, 2.60% and 2.17%.
static constexpr double SHOWDOWN_CHECK_START_REGRET = 10;
bool checkShowdownBJ(const std::vector<ShowdownSource>& src, const BJLinePolicy& pol, uint64_t trainDeals, uint64_t simDeals,
                     uint64_t seed, int threads, ShowdownChartCheck& out, bool fromScratch = false);

}  // namespace sg
