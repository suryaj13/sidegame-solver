#include "handrank.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

namespace sg {

static const int PERM24[24][4] = {
    {0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 2, 3, 1}, {0, 3, 1, 2}, {0, 3, 2, 1}, {1, 0, 2, 3}, {1, 0, 3, 2},
    {1, 2, 0, 3}, {1, 2, 3, 0}, {1, 3, 0, 2}, {1, 3, 2, 0}, {2, 0, 1, 3}, {2, 0, 3, 1}, {2, 1, 0, 3}, {2, 1, 3, 0},
    {2, 3, 0, 1}, {2, 3, 1, 0}, {3, 0, 1, 2}, {3, 0, 2, 1}, {3, 1, 0, 2}, {3, 1, 2, 0}, {3, 2, 0, 1}, {3, 2, 1, 0}};

void canonicalHand(const Card* hand, int n, Card* out) {
    if (n > 5) n = 5;
    bool first = true;
    Card c[5] = {0, 0, 0, 0, 0};
    for (const int* perm : PERM24) {
        // Insertion sort: at most five cards, and the bound is plain to the compiler.
        for (int i = 0; i < n; i++) {
            const Card x = (Card)((hand[i] & ~3) | perm[hand[i] & 3]);
            int j = i;
            for (; j > 0 && c[j - 1] > x; j--) c[j] = c[j - 1];
            c[j] = x;
        }
        bool smaller = first;
        for (int i = 0; i < n && !smaller; i++) {
            if (c[i] == out[i]) continue;
            smaller = c[i] < out[i];
            break;
        }
        if (smaller) for (int i = 0; i < n; i++) out[i] = c[i];
        first = false;
    }
}

std::vector<HandClass> handClasses(int n) {
    std::map<std::vector<Card>, uint32_t> count;
    Card h[5] = {0, 0, 0, 0, 0}, canon[5] = {0, 0, 0, 0, 0};
    int ix[5] = {0, 0, 0, 0, 0};
    if (n < 1 || n > 5) return {};
    for (int i = 0; i < n; i++) ix[i] = i;
    for (;;) {
        for (int i = 0; i < n; i++) h[i] = (Card)ix[i];
        canonicalHand(h, n, canon);
        count[std::vector<Card>(canon, canon + n)]++;
        int i = n - 1;
        while (i >= 0 && ix[i] == 52 - n + i) i--;
        if (i < 0) break;
        ix[i]++;
        for (int j = i + 1; j < n; j++) ix[j] = ix[j - 1] + 1;
    }
    std::vector<HandClass> out;
    out.reserve(count.size());
    for (auto& kv : count) {
        HandClass c;
        c.n = n;
        c.combos = kv.second;
        for (int i = 0; i < n && i < 5; i++) c.cards[i] = kv.first[(size_t)i];
        out.push_back(c);
    }
    return out;
}

static inline bool sameCards(const Card* a, const Card* b, int n) {
    for (int i = 0; i < n && i < 5; i++) if (a[i] != b[i]) return false;
    return true;
}

const HandRankRow* HandRankTable::find(const Card* hand, int n) const {
    if (n < 1 || n > 5) return nullptr;
    Card canon[5] = {0, 0, 0, 0, 0};
    canonicalHand(hand, n, canon);
    for (const HandRankRow& r : rows)
        if (r.cls.n == n && sameCards(canon, r.cls.cards, n)) return &r;
    return nullptr;
}

void buildHandRanks(Game game, int players, uint64_t samplesPerHand, uint64_t seed, int threads, const BJPolicy* bjPolicy,
                    HandRankTable& out, const std::function<void(double)>& progress) {
    const std::vector<HandClass> classes = handClasses(holeCards(game));
    out = HandRankTable();
    out.game = game;
    out.players = players;
    out.samples = samplesPerHand;
    out.rows.resize(classes.size());
    std::atomic<size_t> next(0);
    if (threads < 1) threads = 1;
    auto worker = [&](int tid) {
        for (;;) {
            const size_t i = next.fetch_add(1);
            if (i >= classes.size()) break;
            EquitySpec sp;
            sp.game = game;
            sp.hands.assign((size_t)players, {});
            sp.hands[0].assign(classes[i].cards, classes[i].cards + classes[i].n);
            sp.boards.push_back({});
            sp.iters = samplesPerHand;
            sp.threads = 1;
            sp.seed = seed * 1000003ULL + i;  // one stream per hand, so the thread count does not matter
            sp.forceSampling = true;
            sp.bjPolicy = bjPolicy;
            const EquityResult r = computeEquity(sp);
            HandRankRow& row = out.rows[i];
            row.cls = classes[i];
            row.equity = r.equity[0];
            row.se = std::sqrt(std::max(0.0, r.equity[0] * (1 - r.equity[0])) / (double)r.samples);
            if (r.part.size() == 2) { row.part[0] = r.part[0][0]; row.part[1] = r.part[1][0]; }
            if (tid == 0 && progress && i % 64 == 0) progress((double)i / (double)classes.size());
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    // Best first; ties broken by the canonical cards so the order is the same on every run.
    std::sort(out.rows.begin(), out.rows.end(), [](const HandRankRow& a, const HandRankRow& b) {
        if (a.equity != b.equity) return a.equity > b.equity;
        for (int i = 0; i < 5; i++) if (a.cls.cards[i] != b.cls.cards[i]) return a.cls.cards[i] < b.cls.cards[i];
        return false;
    });
    double total = 0, below = 0;
    for (const HandRankRow& r : out.rows) total += r.cls.combos;
    for (size_t i = out.rows.size(); i-- > 0;) {
        out.rows[i].beats = below / total;
        below += out.rows[i].cls.combos;
    }
}

std::string handRankTsv(const HandRankTable& t) {
    std::ostringstream o;
    const bool split = t.game == PLOJACK;
    o << "hand\tcombos\tequity\tse" << (split ? "\tplo_half\tbj_half" : "") << "\tbeats\n";
    char b[128];
    for (const HandRankRow& r : t.rows) {
        o << cardsStr(r.cls.cards, r.cls.n);
        snprintf(b, sizeof b, "\t%u\t%.4f\t%.4f", r.cls.combos, r.equity, r.se);
        o << b;
        if (split) { snprintf(b, sizeof b, "\t%.4f\t%.4f", r.part[0], r.part[1]); o << b; }
        snprintf(b, sizeof b, "\t%.4f\n", r.beats);
        o << b;
    }
    return o.str();
}

bool readHandRankTsv(const std::string& path, HandRankTable& t, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    std::string line;
    std::getline(f, line);
    const bool split = line == "hand\tcombos\tequity\tse\tplo_half\tbj_half\tbeats";
    if (!split && line != "hand\tcombos\tequity\tse\tbeats") { if (err) *err = path + ": not a hand ranking table"; return false; }
    t.rows.clear();
    int lineNo = 1;
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        std::istringstream in(line);
        std::string hand;
        HandRankRow r;
        std::vector<Card> c;
        in >> hand >> r.cls.combos >> r.equity >> r.se;
        if (split) in >> r.part[0] >> r.part[1];
        in >> r.beats;
        if (!in || !parseCards(hand, c) || c.size() < 2 || c.size() > 5) { if (err) *err = path + ": bad row at line " + std::to_string(lineNo); return false; }
        r.cls.n = (int)c.size();
        for (size_t i = 0; i < c.size() && i < 5; i++) r.cls.cards[i] = c[i];
        t.rows.push_back(r);
    }
    return true;
}

}  // namespace sg
