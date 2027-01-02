#include "bj.h"
#include <cstdio>
#include <cmath>
#include <thread>
#include <sstream>

namespace sg {

// How good a blackjack starting hand is, used only to break ties between equal PLO pairs.
static inline int startPref(const BJState& s) {
    int t = s.total();
    if (t >= 18) return 60 + t;           // 18..21 : stand-ready
    if (s.soft()) return 70;              // soft 12..17 : free hit
    if (t == 17) return 68;
    if (t == 11) return 72;
    if (t == 10) return 71;
    if (t <= 9) return 66;
    return 60 - (t - 12);                 // hard 12..16 : stiff
}

uint16_t splitHand(const Card* h, const Triples& river, BJState& bj, int* bjCards) {
    static const int PA[6] = {0, 0, 0, 1, 1, 2}, PB[6] = {1, 2, 3, 2, 3, 3};
    static const int LA[6] = {2, 1, 1, 0, 0, 0}, LB[6] = {3, 3, 2, 3, 2, 1};
    uint16_t r[6], best = 0;
    for (int i = 0; i < 6; i++) {
        r[i] = pairRank(pairId(h[PA[i]], h[PB[i]]), river);
        if (r[i] > best) best = r[i];
    }
    int bestPref = -1;
    for (int i = 0; i < 6; i++) {
        if (r[i] != best) continue;
        BJState s;
        s.add(h[LA[i]]);
        s.add(h[LB[i]]);
        int p = startPref(s);
        if (p > bestPref) {
            bestPref = p;
            bj = s;
            if (bjCards) { bjCards[0] = h[LA[i]]; bjCards[1] = h[LB[i]]; }
        }
    }
    return best;
}

SplitInfo describeSplit(const Card* h, const Card* board5) {
    SplitInfo info;
    Triples river;
    makeTriples(board5, 5, river);
    info.rank = splitHand(h, river, info.bj, info.bjCards);
    int k = 0;
    for (int i = 0; i < 4; i++)
        if (h[i] != info.bjCards[0] && h[i] != info.bjCards[1]) info.plo[k++] = h[i];
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++) {
            if (pairRank(pairId(h[i], h[j]), river) != info.rank) continue;
            BJState other;
            for (int c = 0; c < 4; c++) if (c != i && c != j) other.add(h[c]);
            if (other.total() != info.bj.total() || other.soft() != info.bj.soft()) info.tied = true;
        }
    return info;
}

bool BJPolicy::save(const std::string& path) const {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const char magic[8] = "SGBJ002";
    fwrite(magic, 1, 8, f);
    // Store normalised hit probabilities plus a visit weight so the file stays small and stable.
    std::vector<float> hit((size_t)KEYS), weight((size_t)KEYS);
    for (int k = 0; k < KEYS; k++) {
        double a = strat[(size_t)k * 2], b = strat[(size_t)k * 2 + 1];
        hit[k] = a + b > 0 ? (float)(b / (a + b)) : -1.f;
        weight[k] = (float)(a + b);
    }
    fwrite(hit.data(), sizeof(float), hit.size(), f);
    fwrite(weight.data(), sizeof(float), weight.size(), f);
    fclose(f);
    return true;
}

bool BJPolicy::load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    std::vector<float> hit((size_t)KEYS), weight((size_t)KEYS);
    bool ok = fread(magic, 1, 8, f) == 8 && memcmp(magic, "SGBJ002", 7) == 0 &&
              fread(hit.data(), sizeof(float), hit.size(), f) == hit.size() &&
              fread(weight.data(), sizeof(float), weight.size(), f) == weight.size();
    fclose(f);
    if (!ok) return false;
    for (int k = 0; k < KEYS; k++) {
        if (hit[k] < 0 || weight[k] <= 0) { strat[(size_t)k * 2] = strat[(size_t)k * 2 + 1] = 0; continue; }
        strat[(size_t)k * 2] = (double)weight[k] * (1.0 - hit[k]);
        strat[(size_t)k * 2 + 1] = (double)weight[k] * hit[k];
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// One deal of the stand-alone game: n random 4-card hands, a random board, the rest is the stub.
struct Deal {
    int n;
    BJState start[BJ_MAX_PLAYERS];
    Card stub[52];
    int nstub;
};

static inline void dealRandom(Deal& d, int n, Rng& rng) {
    Card deck[52];
    for (int i = 0; i < 52; i++) deck[i] = (Card)i;
    dealFront(deck, 52, 52 - 1, rng);
    d.n = n;
    Triples t;
    makeTriples(deck + 4 * n, 5, t);
    for (int p = 0; p < n; p++) splitHand(deck + 4 * p, t, d.start[p]);
    d.nstub = 52 - 4 * n - 5;
    memcpy(d.stub, deck + 4 * n + 5, (size_t)d.nstub);
}

static inline double payoff(const int* finals, int n, int who) {
    int best = -1, cnt = 0;
    for (int i = 0; i < n; i++) {
        if (finals[i] > best) { best = finals[i]; cnt = 1; }
        else if (finals[i] == best) cnt++;
    }
    if (best < 0) return 1.0 / n;  // everybody bust: table split
    return finals[who] == best ? 1.0 / cnt : 0.0;
}

void bjShares(const int* finals, int n, double* shareOut) {
    for (int p = 0; p < n; p++) shareOut[p] = payoff(finals, n, p);
}

// Traversal context for training.
struct Ctx {
    const Deal* d;
    BJPolicy* learn;         // tables being trained
    const BJPolicy* frozen;  // if set, every seat except `traverser` plays this average strategy
    int traverser;
    bool accumulate;         // add to average-strategy sums this iteration
    Rng* rng;
    int finals[BJ_MAX_PLAYERS];  // final totals, -1 = bust
};

static double playSeat(Ctx& c, int seat, int cursor, int pat, int one);

static double decide(Ctx& c, int seat, BJState st, int hits, int cursor, int pat, int one, double ownReach) {
    const int n = c.d->n;
    int total = st.total();
    if (total > 21 || total == 21 || hits >= BJ_MAX_HITS || cursor >= c.d->nstub) {
        c.finals[seat] = total > 21 ? -1 : total;
        return playSeat(c, seat + 1, cursor, pat + (hits == 0), one + (hits == 1));
    }
    const bool soft = st.soft();
    const int k = BJPolicy::key(n, seat, pat, one, hits, soft, total);

    if (seat != c.traverser && c.frozen) {
        // Frozen opponent: sample from its average strategy.
        bool hit = c.rng->uniform() < c.frozen->hitProb(k, soft, total);
        if (!hit) {
            c.finals[seat] = total;
            return playSeat(c, seat + 1, cursor, pat + (hits == 0), one + (hits == 1));
        }
        BJState nx = st;
        nx.add(c.d->stub[cursor]);
        return decide(c, seat, nx, hits + 1, cursor + 1, pat, one, ownReach);
    }

    float* R = &c.learn->regret[(size_t)k * 2];
    double r0 = R[0] > 0 ? R[0] : 0, r1 = R[1] > 0 ? R[1] : 0;
    double pHit = (r0 + r1 > 0) ? r1 / (r0 + r1) : 0.5;

    if (seat == c.traverser) {
        c.finals[seat] = total;
        double vStand = playSeat(c, seat + 1, cursor, pat + (hits == 0), one + (hits == 1));
        BJState nx = st;
        nx.add(c.d->stub[cursor]);
        double vHit = decide(c, seat, nx, hits + 1, cursor + 1, pat, one, ownReach * pHit);
        double v = (1 - pHit) * vStand + pHit * vHit;
        R[0] += (float)(vStand - v);
        R[1] += (float)(vHit - v);
        if (c.frozen && c.accumulate) {
            // Responder mode: its own average, weighted by its own reach.
            double* S = &c.learn->strat[(size_t)k * 2];
            S[0] += ownReach * (1 - pHit);
            S[1] += ownReach * pHit;
        }
        return v;
    }

    // Self-play opponent: sample from the current strategy and feed the average.
    if (c.accumulate) {
        double* S = &c.learn->strat[(size_t)k * 2];
        S[0] += 1 - pHit;
        S[1] += pHit;
    }
    if (c.rng->uniform() >= pHit) {
        c.finals[seat] = total;
        return playSeat(c, seat + 1, cursor, pat + (hits == 0), one + (hits == 1));
    }
    BJState nx = st;
    nx.add(c.d->stub[cursor]);
    return decide(c, seat, nx, hits + 1, cursor + 1, pat, one, ownReach);
}

static double playSeat(Ctx& c, int seat, int cursor, int pat, int one) {
    if (seat == c.d->n) return payoff(c.finals, c.d->n, c.traverser);
    return decide(c, seat, c.d->start[seat], 0, cursor, pat, one, 1.0);
}

static void trainLoop(BJPolicy& learn, const BJPolicy* frozen, int devSeat, const BJTrainOptions& opt) {
    auto worker = [&](int tid) {
        Rng rng(opt.seed * 7919 + (uint64_t)tid * 104729 + 17);
        Deal d;
        Ctx c;
        c.d = &d;
        c.learn = &learn;
        c.frozen = frozen;
        c.rng = &rng;
        uint64_t per = opt.iters / (uint64_t)opt.threads;
        uint64_t warm = (uint64_t)(opt.warmup * (double)per);
        for (uint64_t it = 0; it < per; it++) {
            dealRandom(d, opt.players, rng);
            c.accumulate = it >= warm;
            if (devSeat >= 0) {
                c.traverser = devSeat;
                playSeat(c, 0, 0, 0, 0);
            } else {
                for (int p = 0; p < opt.players; p++) {
                    c.traverser = p;
                    playSeat(c, 0, 0, 0, 0);
                }
            }
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < opt.threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
}

void bjTrainDeal(BJPolicy& learn, const BJPolicy* frozen, int devSeat, bool accumulate, int n, const BJState* start,
                 const Card* stub, int nstub, Rng& rng) {
    if (n < 2 || n > BJ_MAX_PLAYERS || devSeat >= n) return;
    Deal d;
    d.n = n;
    for (int i = 0; i < n; i++) d.start[i] = start[i];
    d.nstub = nstub < 0 ? 0 : nstub > 52 ? 52 : nstub;
    memcpy(d.stub, stub, (size_t)d.nstub);
    Ctx c;
    c.d = &d;
    c.learn = &learn;
    c.frozen = frozen;
    c.rng = &rng;
    c.accumulate = accumulate;
    for (int p = devSeat < 0 ? 0 : devSeat; p < (devSeat < 0 ? n : devSeat + 1); p++) {
        c.traverser = p;
        playSeat(c, 0, 0, 0, 0);
    }
}

// ---- BJLinePolicy file: "SGBJL01", then per line a count and that many (key, hit, weight) records,
// then an FNV-1a checksum of everything before it.
static uint64_t fnvBytes(const std::vector<uint8_t>& b) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (uint8_t x : b) { h ^= x; h *= 0x100000001b3ULL; }
    return h;
}
template <class T> static void putRaw(std::vector<uint8_t>& b, T v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + sizeof(T));
}

bool BJLinePolicy::save(const std::string& path) const {
    std::vector<uint8_t> b = {'S', 'G', 'B', 'J', 'L', '0', '1', 0};
    for (const BJPolicy& pol : line) {
        uint32_t count = 0;
        for (int k = 0; k < BJPolicy::KEYS; k++) count += pol.strat[(size_t)k * 2] + pol.strat[(size_t)k * 2 + 1] > 0;
        putRaw(b, count);
        for (int k = 0; k < BJPolicy::KEYS; k++) {
            const double s = pol.strat[(size_t)k * 2], h = pol.strat[(size_t)k * 2 + 1];
            if (s + h <= 0) continue;
            putRaw(b, (uint32_t)k);
            putRaw(b, (float)(h / (s + h)));
            putRaw(b, (float)(s + h));
        }
    }
    putRaw(b, fnvBytes(b));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
    return fclose(f) == 0 && ok;
}

bool BJLinePolicy::load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + got);
    fclose(f);
    if (b.size() < 8 + 2 * 4 + 8 || memcmp(b.data(), "SGBJL01", 8) != 0) return false;
    uint64_t sum;
    memcpy(&sum, b.data() + b.size() - 8, 8);
    b.resize(b.size() - 8);
    if (fnvBytes(b) != sum) return false;
    BJLinePolicy out;
    size_t pos = 8;
    for (BJPolicy& pol : out.line) {
        uint32_t count;
        if (pos + 4 > b.size()) return false;
        memcpy(&count, b.data() + pos, 4);
        pos += 4;
        if ((b.size() - pos) / 12 < count) return false;
        for (uint32_t i = 0; i < count; i++, pos += 12) {
            uint32_t k;
            float hit, weight;
            memcpy(&k, b.data() + pos, 4);
            memcpy(&hit, b.data() + pos + 4, 4);
            memcpy(&weight, b.data() + pos + 8, 4);
            if (k >= (uint32_t)BJPolicy::KEYS || !(hit >= 0 && hit <= 1) || !(weight > 0)) return false;
            pol.strat[(size_t)k * 2] = (double)weight * (1.0 - hit);
            pol.strat[(size_t)k * 2 + 1] = (double)weight * hit;
        }
    }
    if (pos != b.size()) return false;
    *this = std::move(out);
    return true;
}

void bjTrain(BJPolicy& pol, const BJTrainOptions& opt) { trainLoop(pol, nullptr, -1, opt); }

void bjTrainResponder(BJPolicy& dev, const BJPolicy& frozen, int devSeat, const BJTrainOptions& opt) {
    trainLoop(dev, &frozen, devSeat, opt);
}

// ---------------------------------------------------------------------------------------------
// Plain simulation with fixed policies.

// Plays one seat to the end under `pol`, starting from `st` with `hits` cards already taken.
// Advances the stub cursor and the public pat / one-card counts.  Returns the final total (-1 = bust).
static inline int playOneSeat(const BJPolicy& pol, bool pure, const Deal& d, int seat, BJState st, int hits, int& cursor,
                              int& pat, int& one, Rng& rng) {
    for (;;) {
        int total = st.total();
        if (total >= 21 || hits >= BJ_MAX_HITS || cursor >= d.nstub) break;
        int k = BJPolicy::key(d.n, seat, pat, one, hits, st.soft(), total);
        double ph = pol.hitProb(k, st.soft(), total);
        bool hit = pure ? ph > 0.5 : rng.uniform() < ph;
        if (!hit) break;
        st.add(d.stub[cursor++]);
        hits++;
    }
    pat += hits == 0;
    one += hits == 1;
    int total = st.total();
    return total > 21 ? -1 : total;
}

static void simulateSeatwise(const BJPolicy* const* pols, const bool* purify, const Deal& d, Rng& rng, int* finals) {
    int cursor = 0, pat = 0, one = 0;
    for (int seat = 0; seat < d.n; seat++)
        finals[seat] = playOneSeat(*pols[seat], purify && purify[seat], d, seat, d.start[seat], 0, cursor, pat, one, rng);
}

void bjSimulate(const BJPolicy* const* pols, const bool* purify, int n, uint64_t iters, uint64_t seed, double* out,
                int threads) {
    if (threads < 1) threads = 1;
    std::vector<std::vector<double>> sums((size_t)threads, std::vector<double>(BJ_MAX_PLAYERS, 0.0));
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    auto worker = [&](int tid) {
        Rng rng(seed + (uint64_t)tid * 0x9E3779B97F4A7C15ULL);
        Deal d;
        int finals[BJ_MAX_PLAYERS];
        std::vector<double>& sum = sums[(size_t)tid];
        for (uint64_t it = 0; it < per; it++) {
            dealRandom(d, n, rng);
            simulateSeatwise(pols, purify, d, rng, finals);
            double share[BJ_MAX_PLAYERS];
            bjShares(finals, n, share);
            for (int p = 0; p < n; p++) sum[p] += share[p];
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    for (int p = 0; p < n; p++) {
        double s = 0;
        for (int t = 0; t < threads; t++) s += sums[(size_t)t][p];
        out[p] = s / (double)(per * (uint64_t)threads);
    }
}

void bjPlayOutSeats(const BJPolicy* const* pols, const bool* purify, int n, const BJState* start, const Card* stub, int nstub,
                    Rng& rng, double* shareOut) {
    if (n == 1) { shareOut[0] = 1.0; return; }
    Deal d;
    d.n = n;
    for (int i = 0; i < n; i++) d.start[i] = start[i];
    d.nstub = nstub > 52 ? 52 : nstub;
    memcpy(d.stub, stub, (size_t)d.nstub);
    int finals[BJ_MAX_PLAYERS];
    simulateSeatwise(pols, purify, d, rng, finals);
    bjShares(finals, n, shareOut);
}

void bjPlayOut(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, double* shareOut) {
    const BJPolicy* pols[BJ_MAX_PLAYERS] = {nullptr};
    for (int i = 0; i < n; i++) pols[i] = &pol;
    bjPlayOutSeats(pols, nullptr, n, start, stub, nstub, rng, shareOut);
}

// ---------------------------------------------------------------------------------------------
// Measured action values.
double BJActionCell::gapSE() const {
    if (n < 2) return 0;
    double m = (hit - stand) / n, var = diff2 / n - m * m;
    return var > 0 ? std::sqrt(var / n) : 0;
}

// Measures every seat's fresh-hand decision on one deal and adds it to `acc` (raw sums: seatShare
// is not yet divided by the number of deals).
static inline void measureDeal(const BJPolicy& pol, const Deal& d, Rng& rng, BJActionValues& acc) {
    const int n = d.n;
    int finals[BJ_MAX_PLAYERS], alt[BJ_MAX_PLAYERS];
    // Share of `hero` once every seat after it has played the policy out.
    auto finish = [&](int hero, int cursor, int pat, int one) {
        for (int s = hero + 1; s < n; s++) alt[s] = playOneSeat(pol, false, d, s, d.start[s], 0, cursor, pat, one, rng);
        return payoff(alt, n, hero);
    };
    int cursor = 0, pat = 0, one = 0;
    for (int hero = 0; hero < n; hero++) {
        const BJState st = d.start[hero];
        const int total = st.total();
        memcpy(alt, finals, sizeof(int) * (size_t)hero);
        if (total >= 21 || cursor >= d.nstub) {
            alt[hero] = total;
            acc.seatShare[hero] += finish(hero, cursor, pat + 1, one);
        } else {
            alt[hero] = total;
            const double vStand = finish(hero, cursor, pat + 1, one);
            BJState nx = st;
            nx.add(d.stub[cursor]);
            int c2 = cursor + 1, p2 = pat, o2 = one;
            alt[hero] = playOneSeat(pol, false, d, hero, nx, 1, c2, p2, o2, rng);
            const double vHit = finish(hero, c2, p2, o2);
            const double ph = pol.hitProb(BJPolicy::key(n, hero, pat, one, 0, st.soft(), total), st.soft(), total);
            BJActionCell& c = acc.cell[(size_t)BJActionValues::index(hero, pat, one, st.soft(), total)];
            c.n += 1;
            c.stand += vStand;
            c.hit += vHit;
            c.diff2 += (vHit - vStand) * (vHit - vStand);
            c.polHit += ph;
            acc.seatShare[hero] += (1 - ph) * vStand + ph * vHit;
        }
        // The real line of play moves on with this seat following the policy.
        finals[hero] = playOneSeat(pol, false, d, hero, st, 0, cursor, pat, one, rng);
    }
}

void bjMeasureDeal(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, BJActionValues& acc) {
    if (n < 2 || n > BJ_MAX_PLAYERS) return;
    if (acc.cell.empty()) { acc.cell.assign((size_t)BJActionValues::CELLS, BJActionCell()); acc.players = n; }
    Deal d;
    d.n = n;
    for (int i = 0; i < n; i++) d.start[i] = start[i];
    d.nstub = nstub < 0 ? 0 : nstub > 52 ? 52 : nstub;
    memcpy(d.stub, stub, (size_t)d.nstub);
    measureDeal(pol, d, rng, acc);
    acc.deals++;
}

bool bjValuesForCards(const BJPolicy& pol, int n, int seat, int pat, int one, const Card* hand4, const Card* board5,
                      uint64_t wanted, uint64_t maxTries, uint64_t seed, int threads, BJCardsValues& out,
                      const Card* took, int ntook, const Card* shown) {
    out = BJCardsValues();
    if (n < 2 || n > BJ_MAX_PLAYERS || seat < 0 || seat >= n || pat < 0 || pat > seat || one > seat - pat) return false;
    if (ntook < 0 || ntook >= BJ_MAX_HITS || (ntook > 0 && !took)) return false;
    uint64_t seen = 0;
    const int nshown = shown ? 2 * (n - 1) : 0;
    for (int i = 0; i < 9 + ntook + nshown; i++) {
        const int c = i < 4 ? hand4[i] : i < 9 ? board5[i - 4] : i < 9 + ntook ? took[i - 9] : shown[i - 9 - ntook];
        if (c > 51 || (seen >> c & 1)) return false;
        seen |= 1ULL << c;
    }
    Card unseen[52];
    int nu = 0;
    for (int c = 0; c < 52; c++)
        if (!(seen >> c & 1)) unseen[nu++] = (Card)c;
    Triples river;
    makeTriples(board5, 5, river);
    BJState hero;
    splitHand(hand4, river, hero);
    for (int i = 0; i < ntook; i++) {
        if (hero.total() >= 21) return false;  // nobody takes a card on 21 or after busting
        hero.add(took[i]);
    }
    if (hero.total() > 21) return false;  // bust: there is nothing left to decide
    out.start = hero;
    out.unseen = nu;
    for (int i = 0; i < nu; i++) {
        BJState nx = hero;
        nx.add(unseen[i]);
        out.bustCards += nx.total() > 21;
    }
    if (hero.total() >= 21) return true;  // nothing to decide
    if (threads < 1) threads = 1;
    const uint64_t perWanted = (wanted + (uint64_t)threads - 1) / (uint64_t)threads, perTries = std::max<uint64_t>(1, maxTries / (uint64_t)threads);
    std::vector<BJCardsValues> part((size_t)threads);
    auto worker = [&](int tid) {
        BJCardsValues& acc = part[(size_t)tid];
        Rng rng(seed * 0x2545F4914F6CDD1DULL + (uint64_t)tid * 0x9E3779B97F4A7C15ULL + 77);
        Card deck[52];
        memcpy(deck, unseen, (size_t)nu);
        Deal d;
        d.n = n;
        d.start[seat] = hero;
        // Only the cards that can come into play are shuffled: the other hands and five hits each.
        const int per = shown ? 2 : 4;  // unseen cards in each other player's hand
        const int need = std::min(nu, per * (n - 1) + BJ_MAX_HITS * n);
        d.nstub = need - per * (n - 1);
        int finals[BJ_MAX_PLAYERS], alt[BJ_MAX_PLAYERS];
        while (acc.tried < perTries && acc.cell.n < (double)perWanted) {
            acc.tried++;
            dealFront(deck, nu, std::min(need, nu - 1), rng);
            bool fits = true;
            for (int p = 0, k = 0; p < n; p++) {
                if (p == seat) continue;
                if (!shown) { splitHand(deck + 4 * k++, river, d.start[p]); continue; }
                // The shown pair must be the pair this hand really plays in Omaha.
                const Card h4[4] = {shown[2 * k], shown[2 * k + 1], deck[2 * k], deck[2 * k + 1]};
                int left[2];
                splitHand(h4, river, d.start[p], left);
                if (!((left[0] == h4[2] && left[1] == h4[3]) || (left[0] == h4[3] && left[1] == h4[2]))) fits = false;
                k++;
            }
            if (!fits) continue;
            memcpy(d.stub, deck + per * (n - 1), (size_t)d.nstub);
            int cursor = 0, seenPat = 0, seenOne = 0;
            for (int s = 0; s < seat; s++) finals[s] = playOneSeat(pol, false, d, s, d.start[s], 0, cursor, seenPat, seenOne, rng);
            if (seenPat != pat || (one >= 0 && seenOne != one)) continue;
            auto finish = [&](int c, int p, int o) {
                for (int s = seat + 1; s < n; s++) alt[s] = playOneSeat(pol, false, d, s, d.start[s], 0, c, p, o, rng);
                return payoff(alt, n, seat);
            };
            memcpy(alt, finals, sizeof(int) * (size_t)seat);
            alt[seat] = hero.total();
            const double vStand = finish(cursor, seenPat + (ntook == 0), seenOne + (ntook == 1));
            BJState nx = hero;
            nx.add(d.stub[cursor]);
            acc.bustFirst += nx.total() > 21;
            int c2 = cursor + 1, p2 = seenPat, o2 = seenOne;
            alt[seat] = playOneSeat(pol, false, d, seat, nx, ntook + 1, c2, p2, o2, rng);
            const double vHit = finish(c2, p2, o2);
            acc.cell.n += 1;
            acc.cell.stand += vStand;
            acc.cell.hit += vHit;
            acc.cell.diff2 += (vHit - vStand) * (vHit - vStand);
            acc.cell.polHit += pol.hitProb(BJPolicy::key(n, seat, seenPat, seenOne, ntook, hero.soft(), hero.total()), hero.soft(), hero.total());
        }
    };
    if (threads == 1) {
        worker(0);  // callers that measure many hands one after another should not pay for a thread each time
    } else {
        std::vector<std::thread> th;
        for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
        for (auto& t : th) t.join();
    }
    for (const BJCardsValues& p : part) {
        out.cell.n += p.cell.n; out.cell.stand += p.cell.stand; out.cell.hit += p.cell.hit;
        out.cell.diff2 += p.cell.diff2; out.cell.polHit += p.cell.polHit;
        out.tried += p.tried;
        out.bustFirst += p.bustFirst;
    }
    return true;
}

std::string bjBottomLine(const BJVerdict& cards, const BJVerdict& showdown, double tableGap) {
    if (!cards.measured) return "";
    char buf[400];
    auto play = [](const BJVerdict& v) { return v.hit() ? "HIT" : "STAND"; };
    if (!showdown.measured) {
        if (cards.decided()) snprintf(buf, sizeof buf, "=> %s  (the answer for your cards)\n", play(cards));
        else snprintf(buf, sizeof buf, "=> TOO CLOSE TO CALL with your cards: either play costs nothing measurable\n");
    } else if (cards.decided() && showdown.decided() && cards.hit() == showdown.hit()) {
        snprintf(buf, sizeof buf, "=> %s  (your cards and the showdown hands both say so)\n", play(cards));
    } else if (cards.decided() && showdown.decided()) {
        snprintf(buf, sizeof buf, "=> NO CLEAR PLAY: your cards say %s (%+.1f%% for hitting), the hands that reach this showdown say %s (%+.1f%%).\n"
                 "   The two have not been measured together.  Applying both corrections to the table answer gives %+.1f%% for hitting:\n"
                 "   a rough guide only.\n", play(cards), 100 * cards.gap, play(showdown), 100 * showdown.gap,
                 100 * (cards.gap + showdown.gap - tableGap));
    } else if (cards.decided()) {
        snprintf(buf, sizeof buf, "=> %s  (your cards; the showdown answer is too close to call)\n", play(cards));
    } else if (showdown.decided()) {
        snprintf(buf, sizeof buf, "=> %s  (the showdown answer; with your cards alone it is too close to call)\n", play(showdown));
    } else {
        snprintf(buf, sizeof buf, "=> TOO CLOSE TO CALL: neither your cards nor the showdown hands decide it\n");
    }
    return buf;
}

double BJCardsStudy::gainPerHandSE() const {
    if (deals < 2 || players < 1) return 0;
    const double m = gain / (double)deals, var = gain2 / (double)deals - m * m;
    return var > 0 ? std::sqrt(var / (double)deals) / players : 0;
}

void bjCardsStudy(const BJPolicy& pol, int n, uint64_t deals, uint64_t perHand, double sigmas, uint64_t seed, int threads, BJCardsStudy& out) {
    out = BJCardsStudy();
    out.players = n;
    if (n < 2 || n > BJ_MAX_PLAYERS || deals == 0) return;
    if (threads < 1) threads = 1;
    std::vector<BJCardsStudy> part((size_t)threads);
    auto worker = [&](int tid) {
        BJCardsStudy& acc = part[(size_t)tid];
        for (uint64_t it = (uint64_t)tid; it < deals; it += (uint64_t)threads) {
            // Everything about deal `it` comes from its own seed, so the thread count does not matter.
            const uint64_t dealSeed = seed * 1000003ULL + it * 7919ULL;
            Rng rng(dealSeed);
            Card deck[52];
            for (int i = 0; i < 52; i++) deck[i] = (Card)i;
            dealFront(deck, 52, 51, rng);
            const Card* board = deck + 4 * n;
            Deal d;
            d.n = n;
            Triples t;
            makeTriples(board, 5, t);
            for (int p = 0; p < n; p++) splitHand(deck + 4 * p, t, d.start[p]);
            d.nstub = 52 - 4 * n - 5;
            memcpy(d.stub, deck + 4 * n + 5, (size_t)d.nstub);
            int cursor = 0, pat = 0, one = 0;
            double dealGain = 0;
            for (int seat = 0; seat < n; seat++) {
                const BJState st = d.start[seat];
                acc.hands += 1;
                if (st.total() < 21) {
                    BJCardsValues a, b;
                    bjValuesForCards(pol, n, seat, pat, one, deck + 4 * seat, board, perHand, 20 * perHand, dealSeed + 11 + (uint64_t)seat, 1, a);
                    bjValuesForCards(pol, n, seat, pat, one, deck + 4 * seat, board, perHand, 20 * perHand, dealSeed + 511 + (uint64_t)seat, 1, b);
                    if (a.cell.n < (double)perHand / 4 || b.cell.n < (double)perHand / 4) {
                        acc.unmeasured += 1;
                    } else {
                        const double ph = a.cell.polHit / a.cell.n;
                        const bool decided = std::fabs(a.cell.gap()) >= sigmas * a.cell.gapSE();
                        const bool hit = decided ? a.cell.gap() > 0 : ph > 0.5;
                        // Against the chart's own mix: hitting always gains (1 - ph) gaps, standing always loses ph gaps.
                        const double g = !decided ? 0 : hit ? (1 - ph) * b.cell.gap() : -ph * b.cell.gap();
                        const bool differ = decided && hit != (ph > 0.5);
                        BJCardsStudy::ByTotal& bt = (st.soft() ? acc.soft : acc.hard)[st.total()];
                        acc.decisions += 1; bt.decisions += 1;
                        acc.differ += differ; bt.differ += differ;
                        bt.gain += g;
                        dealGain += g;
                        if (seat == 0 && !st.soft()) {
                            BJCardsStudy::ByBust& bb = acc.firstSeat[st.total()][a.bustCards];
                            const double gap = 0.5 * (a.cell.gap() + b.cell.gap());
                            bb.n += 1; bb.gap += gap; bb.gap2 += gap * gap; bb.hit += gap > 0;
                        }
                    }
                }
                (void)playOneSeat(pol, false, d, seat, st, 0, cursor, pat, one, rng);
            }
            acc.gain += dealGain;
            acc.gain2 += dealGain * dealGain;
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    out.deals = deals;
    for (const BJCardsStudy& p : part) {
        out.hands += p.hands; out.decisions += p.decisions; out.unmeasured += p.unmeasured; out.differ += p.differ;
        out.gain += p.gain; out.gain2 += p.gain2;
        for (int t = 0; t < 21; t++) {
            out.hard[t].decisions += p.hard[t].decisions; out.hard[t].differ += p.hard[t].differ; out.hard[t].gain += p.hard[t].gain;
            out.soft[t].decisions += p.soft[t].decisions; out.soft[t].differ += p.soft[t].differ; out.soft[t].gain += p.soft[t].gain;
            for (int k = 0; k < 44; k++) {
                BJCardsStudy::ByBust& q = out.firstSeat[t][k];
                const BJCardsStudy::ByBust& r = p.firstSeat[t][k];
                q.n += r.n; q.gap += r.gap; q.gap2 += r.gap2; q.hit += r.hit;
            }
        }
    }
}

std::string bjCardsStudyReport(const BJCardsStudy& s) {
    char buf[400];
    std::string out;
    snprintf(buf, sizeof buf, "%d players, %llu deals played on the chart: %.0f hands, %.0f with a decision (%.0f more could not be measured).\n", s.players,
             (unsigned long long)s.deals, s.hands, s.decisions, s.unmeasured);
    out += buf;
    snprintf(buf, sizeof buf, "  Knowing the nine cards you can see changes the play in %.1f%% of decisions.\n"
             "  Following the card-aware play gains %.2f%% of the blackjack half per hand over the chart (+/- %.2f).\n",
             s.decisions > 0 ? 100 * s.differ / s.decisions : 0, 100 * s.gainPerHand(), 100 * 2 * s.gainPerHandSE());
    out += buf;
    out += "  starting total   decisions   play changes   gain per such hand (% of the half)\n";
    for (int soft = 0; soft < 2; soft++)
        for (int t = 4; t <= 20; t++) {
            const BJCardsStudy::ByTotal& b = (soft ? s.soft : s.hard)[t];
            if (b.decisions < 30) continue;
            snprintf(buf, sizeof buf, "  %s %-2d        %8.0f      %5.1f%%        %+.2f\n", soft ? "soft" : "hard", t, b.decisions, 100 * b.differ / b.decisions,
                     100 * b.gain / b.decisions);
            out += buf;
        }
    out += "  First to act, hard totals: what hitting gains (% of the half) by how many of the 43 unseen cards bust you\n";
    out += "  total   bust cards   hands   hitting gains   hitting is better in\n";
    for (int t = 12; t <= 19; t++)
        for (int k = 0; k < 44; k++) {
            const BJCardsStudy::ByBust& q = s.firstSeat[t][k];
            if (q.n < 20) continue;
            const double m = q.gap / q.n, var = q.gap2 / q.n - m * m;
            snprintf(buf, sizeof buf, "  %-2d      %-2d          %6.0f   %+6.2f (+/- %.2f)   %3.0f%%\n", t, k, q.n, 100 * m, 100 * 2 * std::sqrt(std::max(var, 0.0) / q.n),
                     100 * q.hit / q.n);
            out += buf;
        }
    return out;
}

void BJActionValues::add(const BJActionValues& o) {
    if (o.cell.empty()) return;
    if (cell.empty()) { cell.assign((size_t)CELLS, BJActionCell()); players = o.players; }
    for (int i = 0; i < CELLS; i++) {
        BJActionCell& c = cell[(size_t)i];
        const BJActionCell& q = o.cell[(size_t)i];
        c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
    }
    for (int s = 0; s < BJ_MAX_PLAYERS; s++) seatShare[s] += o.seatShare[s];
    deals += o.deals;
}

void bjActionValues(const BJPolicy& pol, int n, uint64_t iters, uint64_t seed, int threads, BJActionValues& out) {
    if (threads < 1) threads = 1;
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    std::vector<BJActionValues> part((size_t)threads);
    auto worker = [&](int tid) {
        BJActionValues& acc = part[(size_t)tid];
        acc.cell.assign((size_t)BJActionValues::CELLS, BJActionCell());
        Rng rng(seed * 0x2545F4914F6CDD1DULL + (uint64_t)tid * 0x9E3779B97F4A7C15ULL + 31);
        Deal d;
        for (uint64_t it = 0; it < per; it++) {
            dealRandom(d, n, rng);
            measureDeal(pol, d, rng, acc);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    out = BJActionValues();
    out.players = n;
    out.deals = per * (uint64_t)threads;
    out.cell.assign((size_t)BJActionValues::CELLS, BJActionCell());
    for (const BJActionValues& p : part) {
        for (int i = 0; i < BJActionValues::CELLS; i++) {
            BJActionCell& c = out.cell[(size_t)i];
            const BJActionCell& q = p.cell[(size_t)i];
            c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
        }
        for (int s = 0; s < n; s++) out.seatShare[s] += p.seatShare[s] / (double)out.deals;
    }
}

// Measures, on one deal, every decision made after a first card: the players follow the policy one
// decision at a time, and each such decision is played both ways before the real line moves on.
static inline void measureDealAfterHit(const BJPolicy& pol, const Deal& d, Rng& rng, std::vector<BJActionCell>& acc) {
    const int n = d.n;
    int finals[BJ_MAX_PLAYERS], alt[BJ_MAX_PLAYERS];
    auto finish = [&](int hero, int cursor, int pat, int one) {
        for (int s = hero + 1; s < n; s++) alt[s] = playOneSeat(pol, false, d, s, d.start[s], 0, cursor, pat, one, rng);
        return payoff(alt, n, hero);
    };
    int cursor = 0, pat = 0, one = 0;
    for (int hero = 0; hero < n; hero++) {
        BJState cur = d.start[hero];
        int hits = 0;
        for (;;) {
            const int total = cur.total();
            if (total >= 21 || hits >= BJ_MAX_HITS || cursor >= d.nstub) break;
            const double ph = pol.hitProb(BJPolicy::key(n, hero, pat, one, hits, cur.soft(), total), cur.soft(), total);
            if (hits >= 1) {
                memcpy(alt, finals, sizeof(int) * (size_t)hero);
                alt[hero] = total;
                const double vStand = finish(hero, cursor, pat, one + (hits == 1));
                BJState nx = cur;
                nx.add(d.stub[cursor]);
                int c2 = cursor + 1, p2 = pat, o2 = one;
                alt[hero] = playOneSeat(pol, false, d, hero, nx, hits + 1, c2, p2, o2, rng);
                const double vHit = finish(hero, c2, p2, o2);
                BJActionCell& c = acc[(size_t)BJAfterHitValues::index(hero, pat, one, hits, cur.soft(), total)];
                c.n += 1;
                c.stand += vStand;
                c.hit += vHit;
                c.diff2 += (vHit - vStand) * (vHit - vStand);
                c.polHit += ph;
            }
            if (!(rng.uniform() < ph)) break;
            cur.add(d.stub[cursor++]);
            hits++;
        }
        pat += hits == 0;
        one += hits == 1;
        finals[hero] = cur.total() > 21 ? -1 : cur.total();
    }
}

void bjMeasureDealAfterHit(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, BJAfterHitValues& acc) {
    if (n < 2 || n > BJ_MAX_PLAYERS) return;
    if (acc.cell.empty()) { acc.cell.assign((size_t)BJAfterHitValues::CELLS, BJActionCell()); acc.players = n; }
    Deal d;
    d.n = n;
    for (int i = 0; i < n; i++) d.start[i] = start[i];
    d.nstub = nstub < 0 ? 0 : nstub > 52 ? 52 : nstub;
    memcpy(d.stub, stub, (size_t)d.nstub);
    measureDealAfterHit(pol, d, rng, acc.cell);
    acc.deals++;
}

void BJAfterHitValues::add(const BJAfterHitValues& o) {
    if (o.cell.empty()) return;
    if (cell.empty()) { *this = o; return; }
    deals += o.deals;
    for (int i = 0; i < CELLS; i++) {
        BJActionCell& c = cell[(size_t)i];
        const BJActionCell& q = o.cell[(size_t)i];
        c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
    }
}

void bjAfterHitValues(const BJPolicy& pol, int n, uint64_t iters, uint64_t seed, int threads, BJAfterHitValues& out) {
    if (threads < 1) threads = 1;
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    std::vector<std::vector<BJActionCell>> part((size_t)threads);
    auto worker = [&](int tid) {
        std::vector<BJActionCell>& acc = part[(size_t)tid];
        acc.assign((size_t)BJAfterHitValues::CELLS, BJActionCell());
        Rng rng(seed * 0x2545F4914F6CDD1DULL + (uint64_t)tid * 0x9E3779B97F4A7C15ULL + 77);
        Deal d;
        for (uint64_t it = 0; it < per; it++) {
            dealRandom(d, n, rng);
            measureDealAfterHit(pol, d, rng, acc);
        }
    };
    std::vector<std::thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back(worker, t);
    for (auto& t : th) t.join();
    out = BJAfterHitValues();
    out.players = n;
    out.deals = per * (uint64_t)threads;
    out.cell.assign((size_t)BJAfterHitValues::CELLS, BJActionCell());
    for (const std::vector<BJActionCell>& p : part)
        for (int i = 0; i < BJAfterHitValues::CELLS; i++) {
            BJActionCell& c = out.cell[(size_t)i];
            const BJActionCell& q = p[(size_t)i];
            c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
        }
}

BJActionCell BJAfterHitValues::byPat(int seat, int pat, int drawn, bool soft, int total) const {
    BJActionCell c;
    for (int one = 0; pat + one <= seat; one++) {
        const BJActionCell& q = at(seat, pat, one, drawn, soft, total);
        c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
    }
    return c;
}

std::string bjAfterHitTsv(const BJAfterHitValues& v) {
    std::ostringstream o;
    char b[200];
    o << "players\tseat\tpat\tone\tdrawn\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit\n";
    for (int seat = 0; seat < v.players; seat++)
        for (int pat = 0; pat <= seat; pat++)
            for (int one = 0; pat + one <= seat; one++)
                for (int drawn = 1; drawn <= BJAfterHitValues::DRAWN; drawn++)
                    for (int soft = 0; soft < 2; soft++)
                        for (int total = 20; total >= (soft ? 12 : 4); total--) {
                            const BJActionCell& c = v.at(seat, pat, one, drawn, soft != 0, total);
                            if (c.n < 1) continue;
                            snprintf(b, sizeof b, "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%.0f\t%.5f\t%.5f\t%+.5f\t%.5f\t%.3f\n", v.players, seat + 1,
                                     pat, one, drawn, soft, total, c.n, c.evStand(), c.evHit(), c.gap(), c.gapSE(), c.polHit / c.n);
                            o << b;
                        }
    return o.str();
}

BJActionAudit bjAfterHitAudit(const BJAfterHitValues& v, double sigmas) {
    BJActionAudit a;
    char buf[200];
    for (int seat = 0; seat < v.players; seat++)
        for (int pat = 0; pat <= seat; pat++)
            for (int one = 0; pat + one <= seat; one++)
                for (int drawn = 1; drawn <= BJAfterHitValues::DRAWN; drawn++)
                    for (int soft = 0; soft < 2; soft++)
                        for (int total = 4; total <= 20; total++) {
                            const BJActionCell& c = v.at(seat, pat, one, drawn, soft != 0, total);
                            if (c.n < 200) continue;
                            const double gap = c.gap(), se = c.gapSE();
                            if (std::fabs(gap) <= sigmas * se) { a.tooClose++; continue; }
                            a.decided++;
                            const bool chartHits = c.polHit / c.n > 0.5;
                            if (chartHits == (gap > 0)) { a.agree++; continue; }
                            a.disagree++;
                            a.worstLoss = std::max(a.worstLoss, std::fabs(gap));
                            snprintf(buf, sizeof buf, "  seat %d, %d pat, %d one-card, after %d card%s, %s %d: chart hits %.0f%%, hitting is worth %+.2f%% (se %.2f)\n",
                                     seat + 1, pat, one, drawn, drawn == 1 ? "" : "s", soft ? "soft" : "hard", total, 100 * c.polHit / c.n,
                                     100 * gap, 100 * se);
                            a.detail += buf;
                        }
    return a;
}

BJActionCell BJActionValues::byPat(int seat, int pat, bool soft, int total) const {
    BJActionCell c;
    for (int one = 0; pat + one <= seat; one++) {
        const BJActionCell& q = at(seat, pat, one, soft, total);
        c.n += q.n; c.stand += q.stand; c.hit += q.hit; c.diff2 += q.diff2; c.polHit += q.polHit;
    }
    return c;
}

BJActionAudit bjAudit(const BJActionValues& v, double sigmas, double minDeals) {
    BJActionAudit a;
    char buf[200];
    for (int seat = 0; seat < v.players; seat++)
        for (int pat = 0; pat <= seat; pat++)
          for (int one = 0; pat + one <= seat; one++)
            for (int soft = 0; soft < 2; soft++)
                for (int total = 4; total <= 20; total++) {
                    const BJActionCell& c = v.at(seat, pat, one, soft != 0, total);
                    if (c.n < 2 || c.n < minDeals) continue;
                    const double gap = c.gap(), se = c.gapSE();
                    if (std::fabs(gap) <= sigmas * se) { a.tooClose++; continue; }
                    a.decided++;
                    const double ph = c.polHit / c.n;
                    // What the chart gives up here: it plays the worse action with this probability.
                    const double wrong = gap > 0 ? 1 - ph : ph, loss = wrong * std::fabs(gap);
                    a.lossPerDeal[seat] += loss * c.n / (double)v.deals;
                    if (loss > a.worstLoss) a.worstLoss = loss;
                    if (wrong <= 0.5) { a.agree++; continue; }
                    a.disagree++;
                    snprintf(buf, sizeof buf, "  seat %d, %d pat / %d one-card, %s %d: chart hits %.0f%%, but hitting is %+.2f%% (+/-%.2f) of the half\n",
                             seat + 1, pat, one, soft ? "soft" : "hard", total, 100 * ph, 100 * gap, 100 * se);
                    a.detail += buf;
                }
    return a;
}

std::string bjActionReport(const BJActionValues& v) {
    std::ostringstream o;
    char b[64];
    const int n = v.players;
    o << "Hit or stand, measured: " << n << " players at showdown, " << v.deals << " simulated deals.\n"
      << "  Cell = what hitting a fresh two-card hand gains over standing, in % of the blackjack half.\n"
      << "  Positive: hit.  Negative: stand.  '~' marks a gap inside 2 standard errors (too close to call),\n"
      << "  '.' a situation seen fewer than 200 times.\n\n";
    for (int seat = 0; seat < n; seat++) {
        o << "Seat " << seat + 1 << " of " << n << (seat == 0 ? "  (first to act)" : seat == n - 1 ? "  (last to act)" : "") << "\n  hand     ";
        for (int pat = 0; pat <= seat; pat++) { snprintf(b, sizeof b, "   %dpat ", pat); o << b; }
        o << "\n";
        for (int soft = 0; soft < 2; soft++)
            for (int total = 20; total >= (soft ? 12 : 4); total--) {
                snprintf(b, sizeof b, "  %s %2d  ", soft ? "soft" : "hard", total);
                o << b;
                for (int pat = 0; pat <= seat; pat++) {
                    const BJActionCell c = v.byPat(seat, pat, soft != 0, total);
                    if (c.n < 200) { o << "      . "; continue; }
                    snprintf(b, sizeof b, " %+6.1f%c", 100 * c.gap(), std::fabs(c.gap()) < 2 * c.gapSE() ? '~' : ' ');
                    o << b;
                }
                o << "\n";
            }
        o << "\n";
    }
    return o.str();
}

std::string bjActionTsv(const BJActionValues& v) {
    std::ostringstream o;
    char b[200];
    o << "players\tseat\tpat\tone\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit\n";
    for (int seat = 0; seat < v.players; seat++)
        for (int pat = 0; pat <= seat; pat++)
          for (int one = 0; pat + one <= seat; one++)
            for (int soft = 0; soft < 2; soft++)
                for (int total = 20; total >= (soft ? 12 : 4); total--) {
                    const BJActionCell& c = v.at(seat, pat, one, soft != 0, total);
                    if (c.n < 1) continue;
                    snprintf(b, sizeof b, "%d\t%d\t%d\t%d\t%d\t%d\t%.0f\t%.5f\t%.5f\t%+.5f\t%.5f\t%.3f\n", v.players, seat + 1, pat,
                             one, soft, total, c.n, c.evStand(), c.evHit(), c.gap(), c.gapSE(), c.polHit / c.n);
                    o << b;
                }
    return o.str();
}

// ---------------------------------------------------------------------------------------------
// Charts.  For each seat we show the chance of hitting a fresh two-card hand, split by how many of
// the players who already acted stood pat.  Cells are reach-weighted averages over the hidden detail.
static void aggregate(const BJPolicy& pol, int n, int seat, int patWanted, int hitsWanted, bool soft, int total,
                      double& hitP, double& weight) {
    double s = 0, h = 0;
    for (int pat = 0; pat <= seat; pat++) {
        if (patWanted >= 0 && pat != patWanted) continue;
        for (int one = 0; pat + one <= seat; one++) {
            int k = BJPolicy::key(n, seat, pat, one, hitsWanted, soft, total);
            s += pol.strat[(size_t)k * 2];
            h += pol.strat[(size_t)k * 2 + 1];
        }
    }
    weight = s + h;
    hitP = weight > 0 ? h / weight : -1;
}

static const char* cell(double p, double w, double wmin) {
    if (p < 0 || w < wmin) return "  . ";
    if (p >= 0.95) return " HIT";
    if (p <= 0.05) return "  - ";
    static thread_local char buf[8][8];
    static thread_local int bi = 0;
    char* b = buf[bi++ & 7];
    snprintf(b, 8, " %2d%%", (int)std::lround(p * 100));
    return b;
}

std::string bjChart(const BJPolicy& pol, int n) {
    std::ostringstream o;
    o << "Hit/stand chart, " << n << " players at showdown.  Cell = how often to HIT a fresh two-card hand.\n";
    o << "  HIT = always, - = never (stand), NN% = mix, . = almost never happens.\n";
    o << "  Columns: how many of the players who acted before you took zero cards (stood pat).\n\n";
    for (int seat = 0; seat < n; seat++) {
        o << "Seat " << seat + 1 << " of " << n << (seat == 0 ? "  (first to act)" : seat == n - 1 ? "  (last to act)" : "") << "\n";
        o << "  hand      ";
        for (int pat = 0; pat <= seat; pat++) {
            char b[32];
            snprintf(b, sizeof b, "%dpat ", pat);
            o << b;
        }
        o << "\n";
        double wtot = 0;
        for (int soft = 0; soft < 2; soft++)
            for (int t = 4; t <= 20; t++) { double p, w; aggregate(pol, n, seat, -1, 0, soft, t, p, w); wtot += w; }
        for (int soft = 0; soft < 2; soft++) {
            for (int total = soft ? 20 : 20; total >= (soft ? 12 : 4); total--) {
                char b[32];
                snprintf(b, sizeof b, "  %s %2d   ", soft ? "soft" : "hard", total);
                o << b;
                for (int pat = 0; pat <= seat; pat++) {
                    double p, w;
                    aggregate(pol, n, seat, pat, 0, soft, total, p, w);
                    o << cell(p, w, wtot * 2e-6) << " ";
                }
                o << "\n";
            }
        }
        // A mixed cell is often not a mix at all: the play turns on whether the players who drew
        // took exactly one card or more, which everyone at the table can see.  Spell those out.
        std::string notes;
        for (int soft = 0; soft < 2; soft++)
            for (int total = 20; total >= (soft ? 12 : 4); total--)
                for (int pat = 0; pat < seat; pat++) {
                    double p, w;
                    aggregate(pol, n, seat, pat, 0, soft, total, p, w);
                    if (p < 0 || w < wtot * 2e-6 || p >= 0.95 || p <= 0.05) continue;
                    std::string line;
                    bool allPure = true, anyHit = false, anyStand = false;
                    for (int one = 0; pat + one <= seat; one++) {
                        const int k = BJPolicy::key(n, seat, pat, one, 0, soft != 0, total);
                        const double sw = pol.strat[(size_t)k * 2] + pol.strat[(size_t)k * 2 + 1];
                        if (sw < w * 0.01) continue;  // this sub-case hardly ever happens
                        const double ph = pol.strat[(size_t)k * 2 + 1] / sw;
                        if (ph > 0.1 && ph < 0.9) allPure = false;
                        (ph >= 0.5 ? anyHit : anyStand) = true;
                        char b[64];
                        snprintf(b, sizeof b, "%s%d took one card: %s", line.empty() ? "" : ";  ", one, ph >= 0.9 ? "HIT" : ph <= 0.1 ? "stand" : "mix");
                        line += b;
                    }
                    if (!allPure || !anyHit || !anyStand) continue;
                    char head[64];
                    snprintf(head, sizeof head, "    %s %d, %dpat (%d drew):  ", soft ? "soft" : "hard", total, pat, seat - pat);
                    notes += head + line + "\n";
                }
        if (!notes.empty()) o << "  Mixed cells that are really a rule about the players who drew:\n" << notes;
        o << "\n";
    }
    return o.str();
}

std::string bjPolicyJson(const BJPolicy& pol, double minWeight) {
    std::ostringstream o;
    o << "{\"rules\":\"PLO/blackjack split pot: hit cards face down, busts hidden, all-bust = table split\",\n\"tables\":{";
    bool firstN = true;
    for (int n = 2; n <= BJ_MAX_PLAYERS; n++) {
        double any = 0;
        for (int total = 4; total <= 20; total++) { double p, w; aggregate(pol, n, 0, -1, 0, false, total, p, w); any += w; }
        if (any <= 0) continue;
        if (!firstN) o << ",";
        firstN = false;
        o << "\n\"" << n << "\":[";
        for (int seat = 0; seat < n; seat++) {
            if (seat) o << ",";
            o << "\n {\"seat\":" << seat + 1 << ",\"rows\":[";
            bool firstRow = true;
            double wtot = 0;
            for (int soft = 0; soft < 2; soft++)
                for (int t = 4; t <= 20; t++) { double p, w; aggregate(pol, n, seat, -1, 0, soft, t, p, w); wtot += w; }
            for (int hits = 0; hits <= 2; hits++)
                for (int soft = 0; soft < 2; soft++)
                    for (int total = 20; total >= (soft ? 12 : 4); total--) {
                        std::ostringstream cells;
                        bool anyCell = false;
                        for (int pat = 0; pat <= seat; pat++) {
                            double p, w;
                            aggregate(pol, n, seat, pat, hits, soft, total, p, w);
                            if (pat) cells << ",";
                            if (p < 0 || w < wtot * 2e-6 || w < minWeight) cells << "null";
                            else { cells << (std::lround(p * 1000) / 1000.0); anyCell = true; }
                        }
                        if (!anyCell) continue;
                        if (!firstRow) o << ",";
                        firstRow = false;
                        o << "\n  {\"hits\":" << hits << ",\"soft\":" << (soft ? "true" : "false") << ",\"total\":" << total
                          << ",\"hit\":[" << cells.str() << "]}";
                    }
            o << "]}";
        }
        o << "]";
    }
    o << "}}\n";
    return o.str();
}

}  // namespace sg
