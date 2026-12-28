// Shared basics: cards, RNG, combinatorics.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

namespace sg {

// A card is 0..51.  rank = c >> 2 (0 = deuce ... 12 = ace), suit = c & 3 (c, d, h, s).
typedef uint8_t Card;
inline int rankOf(int c) { return c >> 2; }
inline int suitOf(int c) { return c & 3; }

static const char RANK_CHARS[] = "23456789TJQKA";
static const char SUIT_CHARS[] = "cdhs";

inline std::string cardStr(int c) {
    std::string s;
    s += RANK_CHARS[rankOf(c)];
    s += SUIT_CHARS[suitOf(c)];
    return s;
}

inline std::string cardsStr(const Card* c, int n) {
    std::string s;
    for (int i = 0; i < n; i++) s += cardStr(c[i]);
    return s;
}

// Parses "AsKd7h" (case-insensitive, optional spaces).  Returns false on bad input or duplicates.
inline bool parseCards(const std::string& in, std::vector<Card>& out) {
    out.clear();
    std::string s;
    for (char ch : in) if (ch != ' ' && ch != ',') s += ch;
    if (s.size() % 2) return false;
    uint64_t seen = 0;
    for (size_t i = 0; i < s.size(); i += 2) {
        char r = (char)toupper(s[i]), su = (char)tolower(s[i + 1]);
        const char* rp = strchr(RANK_CHARS, r);
        const char* sp = strchr(SUIT_CHARS, su);
        if (!rp || !sp || !r || !su) return false;
        int c = (int)(rp - RANK_CHARS) * 4 + (int)(sp - SUIT_CHARS);
        if (seen >> c & 1) return false;
        seen |= 1ULL << c;
        out.push_back((Card)c);
    }
    return true;
}

// xoroshiro128+ : small, fast, good enough for Monte Carlo.
struct Rng {
    uint64_t s0, s1;
    explicit Rng(uint64_t seed = 0x9E3779B97F4A7C15ULL) {
        auto sm = [&seed]() {
            uint64_t z = (seed += 0x9E3779B97F4A7C15ULL);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            return z ^ (z >> 31);
        };
        s0 = sm();
        s1 = sm();
    }
    inline uint64_t next() {
        uint64_t a = s0, b = s1, r = a + b;
        b ^= a;
        s0 = ((a << 55) | (a >> 9)) ^ b ^ (b << 14);
        s1 = (b << 36) | (b >> 28);
        return r;
    }
    inline uint32_t below(uint32_t n) { return (uint32_t)(((next() >> 32) * (uint64_t)n) >> 32); }
    inline double uniform() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
};

// Deals `k` distinct cards from `live[0..n)` into the front of the array (partial Fisher-Yates).
inline void dealFront(Card* live, int n, int k, Rng& rng) {
    for (int i = 0; i < k; i++) {
        int j = i + (int)rng.below((uint32_t)(n - i));
        Card t = live[i];
        live[i] = live[j];
        live[j] = t;
    }
}

// Binomials for combinadic hand indexing.
extern uint32_t NCK[53][6];
void initCombinatorics();

// Index of a sorted 4-card hand (a < b < c < d) among C(52,4) = 270725.
inline uint32_t handIndex4(int a, int b, int c, int d) {
    return NCK[a][1] + NCK[b][2] + NCK[c][3] + NCK[d][4];
}
inline uint32_t handIndex4Unsorted(const Card* h) {
    int v[4] = {h[0], h[1], h[2], h[3]};
    std::sort(v, v + 4);
    return handIndex4(v[0], v[1], v[2], v[3]);
}
static const uint32_t NUM_HANDS4 = 270725;

}  // namespace sg
