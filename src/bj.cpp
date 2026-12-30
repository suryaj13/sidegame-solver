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

void bjPlayOut(const BJPolicy& pol, int n, const BJState* start, const Card* stub, int nstub, Rng& rng, double* shareOut) {
    if (n == 1) { shareOut[0] = 1.0; return; }
    Deal d;
    d.n = n;
    for (int i = 0; i < n; i++) d.start[i] = start[i];
    d.nstub = nstub > 52 ? 52 : nstub;
    memcpy(d.stub, stub, (size_t)d.nstub);
    const BJPolicy* pols[BJ_MAX_PLAYERS] = {nullptr};
    for (int i = 0; i < n; i++) pols[i] = &pol;
    int finals[BJ_MAX_PLAYERS];
    simulateSeatwise(pols, nullptr, d, rng, finals);
    bjShares(finals, n, shareOut);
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

void bjAfterHitValues(const BJPolicy& pol, int n, uint64_t iters, uint64_t seed, int threads, BJAfterHitValues& out) {
    if (threads < 1) threads = 1;
    const uint64_t per = std::max<uint64_t>(1, iters / (uint64_t)threads);
    std::vector<std::vector<BJActionCell>> part((size_t)threads);
    auto worker = [&](int tid) {
        std::vector<BJActionCell>& acc = part[(size_t)tid];
        acc.assign((size_t)BJAfterHitValues::CELLS, BJActionCell());
        Rng rng(seed * 0x2545F4914F6CDD1DULL + (uint64_t)tid * 0x9E3779B97F4A7C15ULL + 77);
        Deal d;
        int finals[BJ_MAX_PLAYERS], alt[BJ_MAX_PLAYERS];
        auto finish = [&](int hero, int cursor, int pat, int one) {
            for (int s = hero + 1; s < n; s++) alt[s] = playOneSeat(pol, false, d, s, d.start[s], 0, cursor, pat, one, rng);
            return payoff(alt, n, hero);
        };
        for (uint64_t it = 0; it < per; it++) {
            dealRandom(d, n, rng);
            int cursor = 0, pat = 0, one = 0;
            for (int hero = 0; hero < n; hero++) {
                // The hero follows the policy one decision at a time; every decision after the
                // first card is measured both ways before the real line moves on.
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

std::string bjPolicyJson(const BJPolicy& pol) {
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
                            if (p < 0 || w < wtot * 2e-6) cells << "null";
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
