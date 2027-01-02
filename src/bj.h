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
#include <cmath>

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

// The card split spelled out for one hand on a finished board, for showing to a person.
struct SplitInfo {
    uint16_t rank = 0;        // PLO hand rank
    int plo[2] = {0, 0};      // the two cards locked to PLO
    int bjCards[2] = {0, 0};  // the two cards left for blackjack
    BJState bj;
    bool tied = false;        // another pair makes the same PLO hand and leaves a different blackjack total
};
SplitInfo describeSplit(const Card* hand4, const Card* board5);

// Who hits or stands in which order.  Seats are numbered in betting order, 0 first and the button
// last (seat n - 1); bit p of `alive` says seat p is still in the hand.  House rule: start at the
// button and go round the table the way the betting does, skipping players who folded, so with the
// button gone the first live seat after it starts.  buttonFirst = false is the variant in which the
// player left of the button starts and the button acts last.  Writes the seats to `order` and
// returns how many there are.
inline int bjOrder(unsigned alive, int n, bool buttonFirst, int* order) {
    int m = 0;
    if (buttonFirst && (alive >> (n - 1) & 1)) order[m++] = n - 1;
    for (int p = 0; p < n; p++)
        if ((alive >> p & 1) && !(buttonFirst && p == n - 1)) order[m++] = p;
    return m;
}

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

// One training pass on a deal supplied by the caller (see trainShowdownBJ in solver.h): start[i] is
// the blackjack hand of the i-th player to act, `stub` the cards hits are dealt from.  With
// devSeat < 0 every seat learns in turn (self-play); otherwise only devSeat learns, the other seats
// play the average strategy of `frozen`, and nothing happens when the deal has no such seat.
// `accumulate` says whether this pass counts towards the average strategy.
void bjTrainDeal(BJPolicy& learn, const BJPolicy* frozen, int devSeat, bool accumulate, int n, const BJState* start,
                 const Card* stub, int nstub, Rng& rng);

// A pair of hit/stand strategies for the showdowns of one table size, re-solved on the hands that
// really get there: line[0] is played in pots nobody bet into, line[1] in pots with a bet.  Inside
// each, the number of players is the number still in at showdown.
struct BJLinePolicy {
    BJPolicy line[2];
    // Compact file: only the situations that were visited, each as (key, hit probability, weight),
    // with a count and a checksum so that a damaged file is refused.
    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

// Average share of the blackjack half won by each seat.  seatPolicy[i] is the policy seat i plays;
// if purify[i] is set that seat plays the most likely action instead of mixing.
void bjSimulate(const BJPolicy* const* seatPolicy, const bool* purify, int n, uint64_t iters, uint64_t seed,
                double* shareOut, int threads = 1);

// One sampled hit/stand phase between `n` players already holding blackjack hands.
// order[i] = index into `start` of the i-th player to act.  `stub` supplies hit cards.
// Writes each player's share of the blackjack half (sums to 1) into shareOut[order index].
void bjPlayOut(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng,
               double* shareOut);

// The same playout with a policy per player (seatPolicy[i] for the i-th to act; purify[i] makes that
// player take its most likely action instead of mixing).
void bjPlayOutSeats(const BJPolicy* const* seatPolicy, const bool* purify, int n, const BJState* start, const Card* stub,
                    int nstub, Rng& rng, double* shareOut);

// Splits the blackjack half between `n` players given their final totals (-1 = bust).
// Best total wins, equal totals split, and if everybody busted every player gets 1/n.
// A two-card 21 and a 21 made by hitting are the same total, so they tie.  shareOut sums to 1.
void bjShares(const int* finals, int n, double* shareOut);

// ---- Measured value of standing and of hitting -------------------------------------------------
// For a fresh two-card hand in each public situation (seat, what the earlier players did):
// the share of the blackjack half won by standing, and by taking one card and then following the
// policy, with everyone else on the policy.  Plain simulation: no regrets, no learning, so it is
// a check on the trained charts that does not share their machinery.
struct BJActionCell {
    double n = 0;      // deals on which the situation came up
    double stand = 0;  // sum of shares when standing
    double hit = 0;    // sum of shares when hitting
    double diff2 = 0;  // sum of (hit - stand)^2
    double polHit = 0; // sum of the policy's hit probability (so polHit / n is what the chart does)
    inline double evStand() const { return n > 0 ? stand / n : 0; }
    inline double evHit() const { return n > 0 ? hit / n : 0; }
    inline double gap() const { return evHit() - evStand(); }  // > 0 means hitting is better
    double gapSE() const;                                       // standard error of gap()
};
struct BJActionValues {
    int players = 0;
    uint64_t deals = 0;
    std::vector<BJActionCell> cell;  // see index()
    double seatShare[BJ_MAX_PLAYERS] = {0};  // share by seat when the measured seat follows the policy
    // Situations are keyed the way the policy sees them: seat, earlier players who took no card
    // (`pat`), earlier players who took exactly one (`one`), soft flag, total 4..20.  Two-card 21s
    // have no decision and are not tabulated.
    static inline int index(int seat, int pat, int one, bool soft, int total) {
        return (((seat * BJ_MAX_PLAYERS + pat) * BJ_MAX_PLAYERS + one) * 2 + (soft ? 1 : 0)) * 17 + (total - 4);
    }
    static const int CELLS = BJ_MAX_PLAYERS * BJ_MAX_PLAYERS * BJ_MAX_PLAYERS * 2 * 17;
    const BJActionCell& at(int seat, int pat, int one, bool soft, int total) const {
        return cell[(size_t)index(seat, pat, one, soft, total)];
    }
    // The same situation with the one-card count summed out (what the printed charts show).
    BJActionCell byPat(int seat, int pat, bool soft, int total) const;
    // Adds another table's sums to this one (cells, seatShare and deals).
    void add(const BJActionValues& other);
};
// The same measurement on one deal supplied by the caller, for showdowns that are not random hands
// (see Engine::showdownBJ).  start[i] is the blackjack hand of the i-th player to act, `stub` the
// cards hits are dealt from.  Adds raw sums to `acc`: seatShare is a sum of shares and acc.deals
// counts the calls, so divide seatShare by deals when done.
void bjMeasureDeal(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, BJActionValues& acc);
// The same measurement for one player's exact cards.  A player sees nine cards: their own four and
// the board.  Those cards are missing from the hands the others can hold and from the cards a hit
// can bring, which the tables above average away.  Here the other players' hands are dealt from
// the 43 unseen cards and split on the real board; the players before the hero play the policy, and
// a deal counts only if they did what the hero saw (`pat` of them took no card and, when `one` >= 0,
// `one` took exactly one).  On each counted deal the hero stands, and takes one card and then
// follows the policy, against the same cards.  A hero who has already taken cards knows those too:
// `took` lists them, they leave the deck as well, and the question becomes "stand now, or one more".
struct BJCardsValues {
    BJActionCell cell;     // sums over the deals that matched what the hero saw
    uint64_t tried = 0;    // deals dealt, matching or not
    double bustFirst = 0;  // matching deals on which the first card taken busts the hero
    int unseen = 0;        // cards the hero cannot see: 43 less the cards already taken
    int bustCards = 0;     // of those, how many bust the hero as the next card
    BJState start;         // the hero's blackjack hand now: the two cards left by the split plus any cards taken
};
// seat is the hero's place in the hit/stand order, 0 first.  Deals until `wanted` deals matched or
// `maxTries` were dealt.  Deterministic for a given (wanted, maxTries, seed, threads).  Returns
// false, measuring nothing, on input that is not a possible situation.
bool bjValuesForCards(const BJPolicy& pol, int n, int seat, int pat, int one, const Card* hand4, const Card* board5,
                      uint64_t wanted, uint64_t maxTries, uint64_t seed, int threads, BJCardsValues& out,
                      const Card* took = nullptr, int ntook = 0, const Card* shown = nullptr);
// `shown` (optional): the house rule where everyone turns their two Omaha cards face up before the
// hitting starts.  Two cards for each other player, in hit/stand order.  Those cards leave the deck
// too, and each other player's blackjack hand is two unseen cards that really leave the shown pair as
// that player's best Omaha pair on this board (deals where it would not are thrown away).
// One measured answer to "hit or stand": the gap (hitting minus standing, share of the half) and its
// standard error.  Decided means at least two standard errors from zero, the rule `sgs advise` prints by.
struct BJVerdict {
    bool measured = false;
    double gap = 0, se = 0;
    bool decided() const { return measured && std::fabs(gap) >= 2 * se; }
    bool hit() const { return gap > 0; }
};
// The closing line of `sgs advise --bj` when the player's cards were measured.  `cards` is the answer
// for the exact cards, `showdown` the answer from the showdown tables (not measured when not asked
// for).  The two correct the table answer for different things and have not been measured together,
// so when they point opposite ways the line says so instead of picking one, and adds what the two
// corrections come to when both are applied to the table answer's gap (`tableGap`), labelled as the
// rough guide it is.  Empty when `cards` was not measured.
std::string bjBottomLine(const BJVerdict& cards, const BJVerdict& showdown, double tableGap);

// How much seeing your cards is worth over the chart.  Random deals are played on the chart; for
// every player with a decision the values for their exact cards are measured twice from different
// deals.  The first measurement picks the play (the better action if the gap is at least `sigmas`
// standard errors, otherwise the chart's own play); the second, which the choice never saw, says
// what that play gains over the chart, so the gain is not flattered by picking winners from noise.
struct BJCardsStudy {
    int players = 0;
    uint64_t deals = 0;
    double hands = 0;          // players at those showdowns (deals * players)
    double decisions = 0;      // of them, hands under 21 whose situation could be measured
    double unmeasured = 0;     // hands whose situation matched too few deals to measure
    double differ = 0;         // decisions where the card-aware play is not what the chart mostly does
    double gain = 0, gain2 = 0;  // sum and sum of squares, per deal, of the gain over the chart (share of the half, all seats added)
    struct ByTotal { double decisions = 0, differ = 0, gain = 0; };
    ByTotal hard[21], soft[21];  // by starting total
    // First to act only, hard totals: the gap by how many of the 43 unseen cards bust the hand.
    struct ByBust { double n = 0, gap = 0, gap2 = 0, hit = 0; };
    ByBust firstSeat[21][44];
    double gainPerHand() const { return hands > 0 ? gain / hands : 0; }
    double gainPerHandSE() const;
};
// `perHand` deals must match in each of the two measurements (at most 20 times that are dealt).
// Deterministic for a given (deals, perHand, seed), whatever the thread count.
void bjCardsStudy(const BJPolicy& pol, int n, uint64_t deals, uint64_t perHand, double sigmas, uint64_t seed, int threads, BJCardsStudy& out);
std::string bjCardsStudyReport(const BJCardsStudy& s);

// Deterministic for a given (iters, seed, threads).
void bjActionValues(const BJPolicy& pol, int n, uint64_t iters, uint64_t seed, int threads, BJActionValues& out);

// How the chart compares with the measured values: a situation is "decided" when the gap is more
// than `sigmas` standard errors from zero, and the chart "disagrees" when it then plays the worse
// action more than half the time.
struct BJActionAudit {
    int decided = 0, agree = 0, disagree = 0, tooClose = 0;
    double worstLoss = 0;  // largest gap the chart gives up in a decided situation, share of the half
    double lossPerDeal[BJ_MAX_PLAYERS] = {0};  // by seat: share given up per deal across decided situations
    std::string detail;    // one line per disagreement
};
// Situations seen fewer than `minDeals` times are left out: with a handful of deals the standard
// error is itself a guess (three identical outcomes give a standard error of zero).
BJActionAudit bjAudit(const BJActionValues& v, double sigmas = 3.0, double minDeals = 2);

// The same measurement for a player who has already taken cards: stand now, or take one more and
// then follow the policy.  Situations are the ones reached by playing the policy from a fresh hand,
// keyed by seat, earlier players who took no card / exactly one, cards taken so far (1, 2, or 3 and
// more, the policy's own grouping), soft flag and current total.
struct BJAfterHitValues {
    static const int DRAWN = 3;
    int players = 0;
    uint64_t deals = 0;
    std::vector<BJActionCell> cell;
    static inline int index(int seat, int pat, int one, int drawn, bool soft, int total) {
        if (drawn > DRAWN) drawn = DRAWN;
        return ((((seat * BJ_MAX_PLAYERS + pat) * BJ_MAX_PLAYERS + one) * DRAWN + (drawn - 1)) * 2 + (soft ? 1 : 0)) * 17 + (total - 4);
    }
    static const int CELLS = BJ_MAX_PLAYERS * BJ_MAX_PLAYERS * BJ_MAX_PLAYERS * DRAWN * 2 * 17;
    const BJActionCell& at(int seat, int pat, int one, int drawn, bool soft, int total) const {
        return cell[(size_t)index(seat, pat, one, drawn, soft, total)];
    }
    BJActionCell byPat(int seat, int pat, int drawn, bool soft, int total) const;  // one-card count summed out
    void add(const BJAfterHitValues& other);  // adds another table's sums (cells and deals)
};
// The same measurement on one deal supplied by the caller, for showdowns that are not random hands
// (see Engine::showdownBJ).  Arguments as for bjMeasureDeal; acc.deals counts the calls.
void bjMeasureDealAfterHit(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, BJAfterHitValues& acc);
// Deterministic for a given (iters, seed, threads).
void bjAfterHitValues(const BJPolicy& pol, int n, uint64_t iters, uint64_t seed, int threads, BJAfterHitValues& out);
std::string bjAfterHitTsv(const BJAfterHitValues& v);
// Decided / agree / disagree counts as in bjAudit (lossPerDeal is not filled in).
BJActionAudit bjAfterHitAudit(const BJAfterHitValues& v, double sigmas = 3.0);

std::string bjActionReport(const BJActionValues& v);  // tables for people
std::string bjActionTsv(const BJActionValues& v);     // one row per situation, for the library

// Human-readable chart for one table size.
std::string bjChart(const BJPolicy& pol, int n);
// Cells trained on less than `minWeight` visits are written as null ("almost never comes up"): for
// charts of rare showdowns, where a cell can exist and still be noise.
std::string bjPolicyJson(const BJPolicy& pol, double minWeight = 0);

}  // namespace sg
