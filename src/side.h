// Side games that sit on top of the poker: the nit game (also called the stand-up game) and the
// squid game.  Both pay nothing during the round; they pay when it ends, and until then all they do
// is make winning a pot worth more than the chips in it.  The solver handles that by adding, at the
// end of every hand, what the result did to each player's expected side-game payout.
//
//   nit game    Everyone starts with a nit chip.  Scooping a pot clears yours.  The round ends when
//               one player still holds a chip; that player pays every other player `val`.
//   squid game  Every pot scooped earns a squid, and a player can hold several.  The round ends
//               when one player has none; that player pays every other player `val` per squid
//               that player holds.
//
// What a state of the round is worth is reckoned with one assumption: every later pot of the round
// is scooped by one of the players at random, all equally likely.  Nobody's later play is modelled,
// so the desperate do not win more pots than the safe.  With that assumption the values are exact,
// and they are the numbers below (selftest 41 re-derives them by playing rounds out).
#pragma once
#include <string>

namespace sg {

enum SideKind { SIDE_NONE = 0, SIDE_NIT = 1, SIDE_SQUID = 2 };
static const int SIDE_MAX_PLAYERS = 6;
static const int SIDE_MAX_WON = 7;  // pots already won this round, per seat, as stored in solve files

struct SideGame {
    int kind = SIDE_NONE;
    double val = 0;                            // antes
    int won[SIDE_MAX_PLAYERS] = {0, 0, 0, 0, 0, 0};  // pots each seat has scooped this round: the seats in the hand first (betting order), then the rest of the table
    int table = 0;                             // players in the side game; 0 = just the players in the hand
    bool on() const { return kind != SIDE_NONE && val > 0; }
    bool operator==(const SideGame& o) const {
        if (on() != o.on()) return false;
        if (!on()) return true;
        if (kind != o.kind || val != o.val || table != o.table) return false;
        for (int i = 0; i < SIDE_MAX_PLAYERS; i++) if (won[i] != o.won[i]) return false;
        return true;
    }
};

// Expected payout of the round to each of n seats, in antes, from this state on.  Sums to zero.
// A round that is already over (fewer than two players without a win) is worth what it pays.
inline void sideValues(const SideGame& g, int n, double* v) {
    int N = 0, K = 0;
    for (int i = 0; i < n; i++) { if (g.won[i] == 0) N++; K += g.won[i]; }
    for (int i = 0; i < n; i++) v[i] = 0;
    if (!g.on() || N == 0) return;
    if (g.kind == SIDE_NIT) {
        // One of the N players still holding a chip ends up paying n-1 others; each is equally likely.
        for (int i = 0; i < n; i++) v[i] = g.won[i] ? g.val : g.val * (double)(N - n) / (double)N;
        return;
    }
    // Squid.  While m players have none, a player who has one collects 1/m more squids on average
    // before the next first-time winner, so H = 1/2 + ... + 1/N more by the end of the round.
    double H[SIDE_MAX_PLAYERS + 1] = {0};
    for (int m = 2; m <= n; m++) H[m] = H[m - 1] + 1.0 / m;
    double late = 0;  // a player with none who gets one while m are left ends with 1 + H[m-1]
    for (int m = 2; m <= N; m++) late += 1 + H[m - 1];
    for (int i = 0; i < n; i++)
        v[i] = g.won[i] ? g.val * (g.won[i] + H[N]) : g.val * (late - (K + n * H[N])) / (double)N;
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
