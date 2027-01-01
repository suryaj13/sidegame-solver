// Side games that sit on top of the poker: the nit game (also called the stand-up game) and the
// squid game.  Both pay nothing during the round; they pay when it ends, and until then all they do
// is make winning a pot worth more than the chips in it.  The solver handles that by adding, at the
// end of every hand, what the result did to each player's expected side-game payout.
//
//   nit game    Everyone starts with a nit chip.  Scooping a pot clears yours.  The round ends when
//               one player still holds a chip; that player pays every other player `val`.
//   squid game  Every pot scooped earns a squid, and a player can hold several.  The round ends
//               when one player has none; that player pays every other player `val` times what
//               that player's stack of squids is worth (one each, or more for each extra squid:
//               see SquidScoring).
//
// What a state of the round is worth is reckoned with one assumption: every later pot of the round
// is scooped by one of the players at random, all equally likely.  Nobody's later play is modelled,
// so the desperate do not win more pots than the safe.  With that assumption the values are exact,
// and they are the numbers below (selftest 41 re-derives them by playing rounds out).
#pragma once
#include <string>

namespace sg {

enum SideKind { SIDE_NONE = 0, SIDE_NIT = 1, SIDE_SQUID = 2 };
// How much a stack of squids is worth at the end of the round, in payouts:
//   flat      every squid is worth one: 1, 2, 3, 4, ...
//   rising    every squid is worth one more than the last: 1, 3, 6, 10, ... ("progressive" squid)
//   doubling  every squid is worth twice the last: 1, 3, 7, 15, ...
enum SquidScoring { SQUID_FLAT = 0, SQUID_RISING = 1, SQUID_DOUBLING = 2 };
inline double squidWorth(int scoring, int k) {
    if (k <= 0) return 0;
    if (scoring == SQUID_RISING) return 0.5 * k * (k + 1);
    if (scoring == SQUID_DOUBLING) return k >= 50 ? 1.125899906842624e15 : (double)((1ULL << k) - 1);
    return k;
}
inline const char* squidScoringName(int s) { return s == SQUID_RISING ? "rising" : s == SQUID_DOUBLING ? "doubling" : "flat"; }
static const int SIDE_MAX_PLAYERS = 6;
static const int SIDE_MAX_WON = 7;  // pots already won this round, per seat, as stored in solve files

struct SideGame {
    int kind = SIDE_NONE;
    double val = 0;                            // antes
    int won[SIDE_MAX_PLAYERS] = {0, 0, 0, 0, 0, 0};  // pots each seat has scooped this round: the seats in the hand first (betting order), then the rest of the table
    int table = 0;                             // players in the side game; 0 = just the players in the hand
    int scoring = SQUID_FLAT;                  // squid game: how a stack of squids is paid (SquidScoring)
    bool on() const { return kind != SIDE_NONE && val > 0; }
    bool operator==(const SideGame& o) const {
        if (on() != o.on()) return false;
        if (!on()) return true;
        if (kind != o.kind || val != o.val || table != o.table || (kind == SIDE_SQUID && scoring != o.scoring)) return false;
        for (int i = 0; i < SIDE_MAX_PLAYERS; i++) if (won[i] != o.won[i]) return false;
        return true;
    }
};

// Expected payout of the round to each of n seats, in antes, from this state on.  Sums to zero.
// A round that is already over (fewer than two players without a win) is worth what it pays.
inline void sideValues(const SideGame& g, int n, double* v) {
    int N = 0;
    for (int i = 0; i < n; i++) if (g.won[i] == 0) N++;
    for (int i = 0; i < n; i++) v[i] = 0;
    if (!g.on() || N == 0) return;
    if (g.kind == SIDE_NIT) {
        // One of the N players still holding a chip ends up paying n-1 others; each is equally likely.
        for (int i = 0; i < n; i++) v[i] = g.won[i] ? g.val : g.val * (double)(N - n) / (double)N;
        return;
    }
    // Squid.  While m players have none, each pot goes to one of them with chance m/n and to a given
    // player who already has one with chance 1/n.  So before the next first-time winner that player
    // collects X more with P(X = j) = (1/(m+1))^j * m/(m+1), and over the rest of the round the sum of
    // those for m = N .. 2.  extra[m] is the distribution of that sum from the moment m players have
    // none (extra[1] is "no more").  With it the expected worth of any final stack is exact, for any
    // scoring.  Sums are cut off at TOP more squids (the chance of more is far below 1e-9).
    const int TOP = 96;
    static thread_local double extra[SIDE_MAX_PLAYERS + 1][TOP + 1];
    for (int j = 0; j <= TOP; j++) extra[1][j] = j == 0 ? 1.0 : 0.0;
    for (int m = 2; m <= N; m++) {
        const double q = 1.0 / (m + 1), stop = m * q;
        for (int j = 0; j <= TOP; j++) {
            double acc = 0, geo = stop;  // geo = P(X_m = x)
            for (int x = 0; x <= j; x++) { acc += geo * extra[m - 1][j - x]; geo *= q; }
            extra[m][j] = acc;
        }
    }
    // Expected worth of a stack that starts at k when m players have none.
    auto worth = [&](int k, int m) {
        double e = 0;
        for (int j = 0; j <= TOP; j++) e += extra[m][j] * squidWorth(g.scoring, k + j);
        return e;
    };
    // A player with none is equally likely to get the first squid at any of the stages m = N .. 2, or never.
    double late = 0;  // summed over the stages: worth of a stack that starts at 1 with m - 1 players left
    for (int m = 2; m <= N; m++) late += worth(1, m - 1);
    double safeTotal = 0;
    for (int i = 0; i < n; i++) if (g.won[i]) safeTotal += worth(g.won[i], N);
    for (int i = 0; i < n; i++) {
        if (g.won[i]) { v[i] = g.val * worth(g.won[i], N); continue; }
        // If this player ends with none it pays every safe player's stack, and each of the other N - 1
        // players who started with none (they all got one, at a stage that is equally likely to be any).
        const double pays = safeTotal + (N > 1 ? late : 0.0);
        v[i] = g.val * (late - pays) / (double)N;
    }
}

// What seat `winner` scooping this pot does to every seat's expected payout (winner < 0: nobody scoops).
inline void sideDelta(const SideGame& g, int n, int winner, double* d) {
    double before[SIDE_MAX_PLAYERS], after[SIDE_MAX_PLAYERS];
    for (int i = 0; i < n; i++) d[i] = 0;
    if (!g.on() || winner < 0) return;
    SideGame h = g;
    h.won[winner]++;
    sideValues(g, n, before);
    sideValues(h, n, after);
    for (int i = 0; i < n; i++) d[i] = after[i] - before[i];
}

inline const char* sideName(int kind) { return kind == SIDE_NIT ? "nit game" : kind == SIDE_SQUID ? "squid game" : "none"; }
std::string sideDescribe(const SideGame& g, int n);  // solve_cmd.cpp

}  // namespace sg
