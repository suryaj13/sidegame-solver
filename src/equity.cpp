#include "equity.h"
#include <thread>
#include <sstream>
#include <cstdio>
#include <cmath>

namespace sg {

bool parseGame(const std::string& s, Game& g) {
    if (s == "holdem" || s == "nlh") g = HOLDEM;
    else if (s == "pineapple") g = PINEAPPLE;
    else if (s == "plo4" || s == "plo" || s == "omaha") g = PLO4;
    else if (s == "plo5") g = PLO5;
    else if (s == "plojack" || s == "blackjack" || s == "bj") g = PLOJACK;
    else if (s == "dramaha") g = DRAMAHA;
    else return false;
    return true;
}
const char* gameName(Game g) {
    switch (g) {
        case HOLDEM: return "hold'em";
        case PINEAPPLE: return "pineapple";
        case PLO4: return "PLO4";
        case DRAMAHA: return "dramaha";
        case PLO5: return "PLO5";
        default: return "PLO/blackjack split";
    }
}
int holeCards(Game g) {
    switch (g) {
        case HOLDEM: return 2;
        case PINEAPPLE: return 3;
        case PLO5: return 5;
        case DRAMAHA: return 5;
        default: return 4;
    }
}

static inline uint16_t showdownRank(Game g, const Card* hole, const Card* board, const Triples& tri) {
    if (g == PLO4 || g == PLOJACK) return omahaRank(hole, 4, tri);
    if (g == PLO5 || g == DRAMAHA) return omahaRank(hole, 5, tri);
    Card c[7];
    memcpy(c + 2, board, 5);
    if (g == HOLDEM) {
        c[0] = hole[0];
        c[1] = hole[1];
        return bestOfN(c, 7);
    }
    uint16_t best = 0;
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++) {
            c[0] = hole[i];
            c[1] = hole[j];
            uint16_t r = bestOfN(c, 7);
            if (r > best) best = r;
        }
    return best;
}

struct Acc {
    std::vector<double> equity, scoop;
    std::vector<std::vector<double>> part;
    uint64_t n = 0;
    void init(int np, int parts) {
        equity.assign(np, 0);
        scoop.assign(np, 0);
        part.assign(parts, std::vector<double>(np, 0));
    }
};

// Scores one fully dealt layout and adds it to the accumulator with the given weight.
static void scoreLayout(const EquitySpec& sp, const Card hole[][5], const Card boards[][5], const Card* stub,
                        int nstub, Rng& rng, Acc& a) {
    const int np = (int)sp.hands.size();
    const int nb = (int)sp.boards.size();
    const int parts = sp.game == PLOJACK || sp.game == DRAMAHA ? 2 : nb;
    double share[2][10];
    for (int b = 0; b < nb; b++) {
        Triples tri;
        makeTriples(boards[b], 5, tri);
        uint16_t r[10], best = 0;
        int cnt = 0;
        BJState bj[10];
        for (int p = 0; p < np; p++) {
            if (sp.game == PLOJACK) r[p] = splitHand(hole[p], tri, bj[p]);
            else r[p] = showdownRank(sp.game, hole[p], boards[b], tri);
            if (r[p] > best) { best = r[p]; cnt = 1; }
            else if (r[p] == best) cnt++;
        }
        for (int p = 0; p < np; p++) share[b][p] = r[p] == best ? 1.0 / cnt : 0.0;
        if (sp.game == PLOJACK) {
            // Everyone is still in; the button (last seat) starts unless configured otherwise.
            int order[10];
            BJState st[10];
            bjOrder((1u << np) - 1, np, sp.bjButtonFirst, order);
            for (int i = 0; i < np; i++) st[i] = bj[order[i]];
            double out[10];
            bjPlayOut(*sp.bjPolicy, np, st, stub, nstub, rng, out);
            for (int i = 0; i < np; i++) share[1][order[i]] = out[i];
        }
        if (sp.game == DRAMAHA) {
            // The draw half: the five cards held, as they are (no further draw).
            uint16_t d[10], dbest = 0;
            int dcnt = 0;
            for (int p = 0; p < np; p++) {
                d[p] = rank5(hole[p]);
                if (d[p] > dbest) { dbest = d[p]; dcnt = 1; }
                else if (d[p] == dbest) dcnt++;
            }
            for (int p = 0; p < np; p++) share[1][p] = d[p] == dbest ? 1.0 / dcnt : 0.0;
        }
    }
    for (int p = 0; p < np; p++) {
        double tot = 0;
        bool sc = true;
        for (int k = 0; k < parts; k++) {
            tot += share[k][p];
            a.part[k][p] += share[k][p];
            if (share[k][p] < 1.0) sc = false;
        }
        a.equity[p] += tot / parts;
        if (sc) a.scoop[p] += 1.0;
    }
    a.n++;
}

EquityResult computeEquity(const EquitySpec& sp) {
    EquityResult res;
    const int np = (int)sp.hands.size();
    const int nb = (int)sp.boards.size();
    const int hc = holeCards(sp.game);
    if (np < 2 || np > 9) { res.error = "need 2 to 9 players"; return res; }
    if (nb < 1 || nb > 2) { res.error = "need 1 or 2 boards"; return res; }
    if (sp.game == DRAMAHA && nb != 1) { res.error = "dramaha is single board"; return res; }
    if (sp.game == PLOJACK) {
        if (nb != 1) { res.error = "the blackjack split game is single board"; return res; }
        if (np > BJ_MAX_PLAYERS) { res.error = "blackjack split game supports up to 6 players"; return res; }
        if (!sp.bjPolicy) { res.error = "no hit/stand policy loaded (run `sgs bj-train` first)"; return res; }
    }
    uint64_t used = 0;
    int missing = 0;
    auto take = [&](const std::vector<Card>& v) {
        for (Card c : v) {
            if (used >> c & 1) return false;
            used |= 1ULL << c;
        }
        return true;
    };
    for (auto& h : sp.hands) {
        if ((int)h.size() > hc) { res.error = "too many hole cards for this game"; return res; }
        if (!take(h)) { res.error = "duplicate card"; return res; }
        missing += hc - (int)h.size();
    }
    int missingBoard = 0;
    for (auto& b : sp.boards) {
        if (b.size() > 5) { res.error = "board has more than 5 cards"; return res; }
        if (!take(b)) { res.error = "duplicate card"; return res; }
        missingBoard += 5 - (int)b.size();
    }
    if (!take(sp.dead)) { res.error = "duplicate card"; return res; }
    std::vector<Card> live;
    for (int c = 0; c < 52; c++) if (!(used >> c & 1)) live.push_back((Card)c);
    if ((int)live.size() < missing + missingBoard) { res.error = "not enough cards left in the deck"; return res; }

    const int parts = sp.game == PLOJACK || sp.game == DRAMAHA ? 2 : nb;
    res.partNames = sp.game == DRAMAHA ? std::vector<std::string>{"Omaha", "draw"}
                    : sp.game == PLOJACK ? std::vector<std::string>{"PLO", "blackjack"}
                    : nb == 2 ? std::vector<std::string>{"board 1", "board 2"} : std::vector<std::string>{"board"};

    // Exact enumeration when only one board's cards are unknown and the count is small.
    bool canExact = !sp.forceSampling && missing == 0 && nb == 1 && sp.game != PLOJACK && missingBoard <= 5;
    if (canExact) {
        double combos = 1;
        for (int i = 0; i < missingBoard; i++) combos = combos * (double)((int)live.size() - i) / (double)(i + 1);
        if (combos > 3.0e6) canExact = false;
    }

    Card hole0[10][5];
    Card boards0[2][5];
    for (int p = 0; p < np; p++)
        for (size_t i = 0; i < sp.hands[p].size(); i++) hole0[p][i] = sp.hands[p][i];
    for (int b = 0; b < nb; b++)
        for (size_t i = 0; i < sp.boards[b].size(); i++) boards0[b][i] = sp.boards[b][i];

    Acc total;
    total.init(np, parts);

    if (canExact) {
        Rng rng(sp.seed);
        int k = missingBoard, n = (int)live.size(), have = 5 - k;
        std::vector<int> ix(k);
        for (int i = 0; i < k; i++) ix[i] = i;
        for (;;) {
            for (int i = 0; i < k; i++) boards0[0][have + i] = live[ix[i]];
            scoreLayout(sp, hole0, boards0, nullptr, 0, rng, total);
            int i = k - 1;
            while (i >= 0 && ix[i] == n - k + i) i--;
            if (i < 0) break;
            ix[i]++;
            for (int j = i + 1; j < k; j++) ix[j] = ix[j - 1] + 1;
        }
        res.exact = true;
    } else {
        std::vector<Acc> accs(sp.threads);
        auto worker = [&](int tid) {
            Acc& a = accs[tid];
            a.init(np, parts);
            Rng rng(sp.seed * 1000003 + (uint64_t)tid * 7919 + 5);
            Card hole[10][5];
            Card boards[2][5];
            memcpy(hole, hole0, sizeof hole);
            memcpy(boards, boards0, sizeof boards);
            std::vector<Card> dk(live);
            const int n = (int)dk.size();
            const int need = missing + missingBoard;
            const int extra = sp.game == PLOJACK ? std::min(n - need, 30) : 0;
            uint64_t per = sp.iters / (uint64_t)sp.threads;
            for (uint64_t it = 0; it < per; it++) {
                dealFront(dk.data(), n, need + extra, rng);
                int cur = 0;
                for (int p = 0; p < np; p++)
                    for (int i = (int)sp.hands[p].size(); i < hc; i++) hole[p][i] = dk[cur++];
                for (int b = 0; b < nb; b++)
                    for (int i = (int)sp.boards[b].size(); i < 5; i++) boards[b][i] = dk[cur++];
                scoreLayout(sp, hole, boards, dk.data() + cur, extra, rng, a);
            }
        };
        std::vector<std::thread> th;
        for (int t = 0; t < sp.threads; t++) th.emplace_back(worker, t);
        for (auto& t : th) t.join();
        for (auto& a : accs) {
            total.n += a.n;
            for (int p = 0; p < np; p++) {
                total.equity[p] += a.equity[p];
                total.scoop[p] += a.scoop[p];
                for (int k = 0; k < parts; k++) total.part[k][p] += a.part[k][p];
            }
        }
    }
    res.samples = total.n;
    res.equity = total.equity;
    res.scoop = total.scoop;
    res.part = total.part;
    for (int p = 0; p < np; p++) {
        res.equity[p] /= (double)total.n;
        res.scoop[p] /= (double)total.n;
        for (int k = 0; k < parts; k++) res.part[k][p] /= (double)total.n;
    }
    return res;
}

std::string formatEquity(const EquitySpec& sp, const EquityResult& r) {
    std::ostringstream o;
    if (!r.error.empty()) { o << "error: " << r.error << "\n"; return o.str(); }
    const int np = (int)sp.hands.size();
    const int parts = (int)r.part.size();
    char b[128];
    o << gameName(sp.game) << ", " << np << " players, ";
    for (size_t i = 0; i < sp.boards.size(); i++)
        o << (i ? " | " : "board ") << (sp.boards[i].empty() ? "(none)" : cardsStr(sp.boards[i].data(), (int)sp.boards[i].size()));
    o << "  [" << (r.exact ? "exact, " : "Monte Carlo, ") << r.samples << (r.exact ? " runouts]" : " samples]") << "\n";
    snprintf(b, sizeof b, "  %-12s %8s", "hand", "equity");
    o << b;
    if (parts > 1) {
        for (int k = 0; k < parts; k++) { snprintf(b, sizeof b, " %10s", r.partNames[k].c_str()); o << b; }
        snprintf(b, sizeof b, " %8s", "scoop");
        o << b;
    }
    if (!r.exact) o << "   +/-";
    o << "\n";
    for (int p = 0; p < np; p++) {
        std::string h = sp.hands[p].empty() ? "random" : cardsStr(sp.hands[p].data(), (int)sp.hands[p].size());
        if (!sp.hands[p].empty() && (int)sp.hands[p].size() < holeCards(sp.game)) h += "+?";
        snprintf(b, sizeof b, "  %-12s %7.2f%%", h.c_str(), 100 * r.equity[p]);
        o << b;
        if (parts > 1) {
            for (int k = 0; k < parts; k++) { snprintf(b, sizeof b, " %9.2f%%", 100 * r.part[k][p]); o << b; }
            snprintf(b, sizeof b, " %7.2f%%", 100 * r.scoop[p]);
            o << b;
        }
        if (!r.exact) {
            double se = std::sqrt(std::max(1e-12, r.equity[p] * (1 - r.equity[p])) / (double)r.samples);
            snprintf(b, sizeof b, "  %.2f", 100 * 1.96 * se);
            o << b;
        }
        o << "\n";
    }
    return o.str();
}

}  // namespace sg
