// The reference library: precomputed answers the solver checks before computing anything live.
//
// On disk it is a folder with a manifest.json and the files it lists.  Every entry records what it
// is, which rules and algorithm version produced it, the exact command, its parameters, how
// accurate it is, when and from which commit.  An entry is only used when
//   * its rules version is the one this build plays (RULES_VERSION),
//   * its algorithm version is the current one for its kind,
//   * its file is present and has the recorded hash, and
//   * every file it was computed from (for example the hit/stand policy) still has the hash it
//     had at build time.
// Anything else is reported as stale and the caller computes the answer live instead.
#pragma once
#include "common.h"
#include "json.h"
#include "solver.h"
#include <string>
#include <vector>

namespace sg {

// Bump when a house rule changes (card split, hit/stand order, payouts): every entry goes stale.
static const char* const RULES_VERSION = "house-1";
// Bump the one whose algorithm, abstraction or file format changes.
static const char* const ALGO_SOLVE = "mccfr-buckets-1";  // betting solves (SGSOLV2 to SGSOLV5 files; all four load)
static const char* const ALGO_BJ_EV = "bj-ev-1";          // measured hit/stand values (TSV)
static const char* const ALGO_HAND_RANK = "hand-rank-1";  // starting-hand rankings (TSV)
static const char* const ALGO_BJ_EV_HIT = "bj-ev-hit-1";  // hit/stand values after taking a card (TSV)
static const char* const ALGO_BJ_SHOWDOWN = "bj-showdown-1";  // hit/stand values at solved-strategy showdowns (TSV)
static const char* const ALGO_BJ_CHECK = "bj-check-1";  // best-response check of the hit/stand chart (TSV)
static const char* const ALGO_BJ_SHOWDOWN_POLICY = "bj-showdown-policy-1";  // hit/stand re-solved on solved-strategy showdowns (SGBJL01 file)
static const char* const ALGO_BJ_SHOWDOWN_SOLVED = "bj-showdown-solved-1";  // hit/stand values there with everyone on the re-solved charts (TSV)
static const char* const ALGO_BJ_SHOWDOWN_SOLVED_HIT = "bj-showdown-solved-hit-1";  // the same after taking a card (TSV)
// Current algorithm version for an entry kind, or "" if this build does not know the kind.
const char* algoVersion(const std::string& kind);

// "fnv1a64:<16 hex digits>" of a file's bytes.  Returns false if it cannot be read.
bool fileHash(const std::string& path, std::string& out);

// ---- Suit relabelling: a solve for Th9h2c also answers Ts9s2d ----
// The smallest sorted flop among the 24 suit relabellings.  Two flops are the same spot exactly
// when their canonical forms are equal.
void canonicalFlop(const Card* flop, Card* out);
// Finds a relabelling `perm` (old suit -> new suit) that turns `from` into `to` as a set of cards.
bool suitMapBetween(const Card* from, const Card* to, int perm[4]);
inline Card mapSuit(Card c, const int* perm) { return (Card)((c & ~3) | perm[c & 3]); }

// ---- Flop texture: which stored solve is worth trying on a flop that was never solved ----
// A solve's strategy is stored per hand group (how strong, made or drawing), so it can be played
// on another flop by regrouping the hands for that flop.  Measured on 2026-12-30 (README, "Flops
// that are not in the library"): that works about as well as a fresh solve when the two flops
// have the same shape, and very badly when they do not, so the shape is compared first and the
// result is always checked on the real flop before it is used.
struct FlopTexture {
    int suits = 3;    // distinct suits: 3 rainbow, 2 two-tone, 1 monotone
    int ranks = 3;    // distinct ranks: 3 unpaired, 2 paired, 1 trips
    int hi = 0, mid = 0, lo = 0;  // ranks sorted, 0 = deuce ... 12 = ace
    int two = 0;      // of the ten five-card straights (A-5 up to T-A), how many hold two or more of the flop's ranks
    int three = 0;    // ... and how many hold three (a straight is already possible)
};
FlopTexture flopTexture(const Card* flop);
// "rainbow, unpaired, king high, unconnected"
std::string describeTexture(const FlopTexture& t);
// How unlike two flops are.  Negative when they differ in suit pattern or pairing: such flops are
// never stand-ins for each other.  Otherwise 0 for the same ranks, growing with the difference in
// straight possibilities and in the ranks themselves.
double textureDistance(const FlopTexture& a, const FlopTexture& b);

struct LibEntry {
    std::string id, kind, file, rules, algo, date, commit, generatedBy, hash;
    JVal params, accuracy;
    std::vector<std::pair<std::string, std::string>> depends;  // path (relative to the library) -> hash
};

class Library {
public:
    std::string dir;
    int format = 0;
    std::vector<LibEntry> entries;

    // Reads <dir>/manifest.json.  Returns false with a message if it is missing or malformed.
    bool open(const std::string& dir, std::string* err);
    std::string path(const LibEntry& e) const { return dir + "/" + e.file; }
    // "" if the entry may be used, otherwise why not.
    std::string problem(const LibEntry& e) const;

    // First usable entry of a kind whose params contain every (key, value) in `want`.
    // Stale candidates are described in *skipped.
    const LibEntry* find(const std::string& kind, const std::vector<std::pair<std::string, std::string>>& want,
                         std::string* skipped = nullptr) const;
    // A stored solve for the same game, table size, stacks and bet sizes on the same flop up to a
    // suit relabelling.  perm maps the caller's suits to the stored solve's suits.
    const LibEntry* findSolve(const SolveSpec& want, int perm[4], std::string* skipped = nullptr) const;
    // Usable stored solves of the same game, table size, stacks and bet sizes on flops of the same
    // suit pattern and pairing, nearest texture first, at most `k`.
    std::vector<const LibEntry*> similarSolves(const SolveSpec& want, int k) const;
};

// Reads a `sgs bj-ev --tsv` file back into one table per player count (index = players).
bool readBjEvTsv(const std::string& path, std::vector<BJActionValues>& byPlayers, std::string* err);
// The same for a `sgs bj-ev --after-hit --tsv` file (decisions after taking a card).
bool readBjAfterHitTsv(const std::string& path, std::vector<BJAfterHitValues>& byPlayers, std::string* err);

// Hit/stand values at the showdowns solved betting strategies reach (`sgs bj-ev --solve ... --tsv`):
// one table per line (0 = nobody bet, 1 = bets went in) and number of players at showdown.
struct BJShowdownTable {
    BJActionValues v[2][BJ_MAX_PLAYERS + 1];
};
bool readBjShowdownTsv(const std::string& path, BJShowdownTable& out, std::string* err);
// The same for decisions after a first card (`sgs bj-ev --solve ... --after-hit --tsv`).
struct BJShowdownHitTable {
    BJAfterHitValues v[2][BJ_MAX_PLAYERS + 1];
};
bool readBjShowdownHitTsv(const std::string& path, BJShowdownHitTable& out, std::string* err);

// The best-response check of the hit/stand chart (`sgs bj-check --tsv`): for each seat in the
// hit/stand order, the share of the blackjack half the chart wins there and the share a responder
// trained against the chart wins in its place.  It says how far the chart itself is from
// unbeatable, which the measured hit/stand values (they assume everyone is on the chart) do not.
struct BJCheckRow {
    int players = 0, seat = 0;  // seat 1 acts first
    double deals = 0;           // deals per training run and per simulation
    double solved = 0, best = 0;  // shares of the half
    double noise = 0;           // the check's own rough two-sigma sampling noise, share of the half
    double gain() const { return best - solved; }
};
std::string bjCheckTsv(const std::vector<BJCheckRow>& rows);
// Refuses anything that is not a complete check: a wrong header, a short or out-of-range row, a
// table size with a seat missing or listed twice, a gain that is not best - solved.
bool readBjCheckTsv(const std::string& path, std::vector<BJCheckRow>& rows, std::string* err);
// Largest gain of any seat at a table size (never below zero) and the check's noise; false if the
// rows hold no check for that size.
bool bjCheckWorst(const std::vector<BJCheckRow>& rows, int players, double& worst, double& noise);
// The line `sgs advise --bj` adds under a table answer: what the library's check says about the
// chart at this table size.  Empty when there is no library or no usable check in it.
std::string chartCheckLine(const Library* lib, int players);

}  // namespace sg
