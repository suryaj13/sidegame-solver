#include "variants.h"
#include "abstraction.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace sg {

namespace {

// Runs fn(i) for i in [0, n) on `threads` threads.
void parallelFor(int n, int threads, const std::function<void(int)>& fn) {
    std::atomic<int> next(0);
    auto worker = [&]() {
        for (;;) {
            int i = next.fetch_add(1);
            if (i >= n) break;
            fn(i);
        }
    };
    std::vector<std::thread> th;
    for (int t = 1; t < threads; t++) th.emplace_back(worker);
    worker();
    for (auto& t : th) t.join();
}

// Percentile of each rank value given a histogram: (hands below + half the ties) / total.
void pctFromHist(const uint32_t* hist, uint32_t total, float* pct) {
    uint32_t below = 0;
    const double inv = total ? 1.0 / total : 0;
    for (int v = 0; v < 7463; v++) {
        pct[v] = (float)((below + 0.5 * hist[v]) * inv);
        below += hist[v];
    }
}

inline float powK(float x, int k) {
    float y = x;
    for (int i = 1; i < k; i++) y *= x;
    return y;
}

// Flop and turn groups as in abstraction.cpp: primary by population quantile of the strength
// score, secondary by whether more than the group's median of it is still to come.
void assignBuckets(const std::vector<float>& ehs, const std::vector<float>& cur, const std::vector<uint8_t>& valid,
                   std::vector<uint8_t>& out) {
    const int P = Abstraction::PRIMARY;
    const size_t n = ehs.size();
    std::vector<float> sorted;
    sorted.reserve(n);
    for (size_t i = 0; i < n; i++) if (valid[i]) sorted.push_back(ehs[i]);
    out.assign(n, 255);
    if (sorted.empty()) return;
    std::sort(sorted.begin(), sorted.end());
    float edge[Abstraction::PRIMARY + 1];
    for (int k = 0; k <= P; k++) edge[k] = sorted[(size_t)(std::min(1.0, Abstraction::PRIMARY_Q[k]) * (double)(sorted.size() - 1))];
    edge[0] = -1;
    edge[P] = 2;
    std::vector<uint8_t> prim(n, 255);
    std::vector<std::vector<float>> imp(P);
    for (size_t i = 0; i < n; i++) {
        if (!valid[i]) continue;
        int k = 0;
        while (k + 1 < P && ehs[i] >= edge[k + 1]) k++;
        prim[i] = (uint8_t)k;
        imp[k].push_back(ehs[i] - cur[i]);
    }
    float med[Abstraction::PRIMARY];
    for (int k = 0; k < P; k++) {
        if (imp[k].empty()) { med[k] = 0; continue; }
        std::nth_element(imp[k].begin(), imp[k].begin() + imp[k].size() / 2, imp[k].end());
        med[k] = imp[k][imp[k].size() / 2];
    }
    for (size_t i = 0; i < n; i++) {
        if (!valid[i]) continue;
        const int k = prim[i];
        out[i] = (uint8_t)(k * 2 + ((ehs[i] - cur[i]) > med[k] ? 1 : 0));
    }
}

}  // namespace

// ------------------------------------------------------------------------------------------------
// Pineapple.

bool parsePineMode(const std::string& s, int& mode) {
    if (s == "flop" || s == "crazy" || s == "after-flop") mode = PINE_FLOP;
    else if (s == "lazy" || s == "never" || s == "river" || s == "tahoe") mode = PINE_LAZY;
    else if (s == "pre" || s == "preflop" || s == "before-flop") mode = PINE_PRE;
    else return false;
    return true;
}
const char* pineModeName(int mode) { return mode == PINE_LAZY ? "lazy" : mode == PINE_PRE ? "pre" : "flop"; }
const char* pineModeText(int mode) {
    return mode == PINE_LAZY ? "no discard, at most two of the three cards play"
           : mode == PINE_PRE ? "one card thrown away before the flop"
                              : "one card thrown away after the flop betting";
}

const std::vector<float>& holdemPreflopValue(int opponents) {
    static std::mutex mu;
    static std::map<int, std::vector<float>> cache;
    std::lock_guard<std::mutex> g(mu);
    const int K = opponents < 1 ? 1 : opponents > 8 ? 8 : opponents;
    auto it = cache.find(K);
    if (it != cache.end()) return it->second;
    initEval();
    // 169 classes: hi rank, lo rank, suited.
    double cls[13][13][2];
    for (int hi = 0; hi < 13; hi++)
        for (int lo = 0; lo <= hi; lo++)
            for (int s = 0; s < 2; s++) {
                cls[hi][lo][s] = 0;
                if (s == 1 && hi == lo) continue;
                const Card a = (Card)(hi * 4), b = (Card)(lo * 4 + (s ? 0 : 1));
                Card deck[50];
                int m = 0;
                for (int c = 0; c < 52; c++) if (c != a && c != b) deck[m++] = (Card)c;
                Rng rng(0xC0FFEEULL + (uint64_t)(hi * 13 + lo) * 2 + (uint64_t)s + (uint64_t)K * 1000);
                const int samples = 4000;
                double sum = 0;
                for (int n = 0; n < samples; n++) {
                    dealFront(deck, 50, 2 * K + 5, rng);
                    const Card* board = deck + 2 * K;
                    const uint16_t mine = holdemRank(a, b, board, 5);
                    int ties = 1;
                    bool lost = false;
                    for (int o = 0; o < K && !lost; o++) {
                        const uint16_t r = holdemRank(deck[2 * o], deck[2 * o + 1], board, 5);
                        if (r > mine) lost = true;
                        else if (r == mine) ties++;
                    }
                    if (!lost) sum += 1.0 / ties;
                }
                cls[hi][lo][s] = sum / samples;
            }
    std::vector<float> v(1326, 0.f);
    for (int a = 0; a < 52; a++)
        for (int b = a + 1; b < 52; b++) {
            const int hi = std::max(rankOf(a), rankOf(b)), lo = std::min(rankOf(a), rankOf(b));
            v[(size_t)pairId(a, b)] = (float)cls[hi][lo][suitOf(a) == suitOf(b) ? 1 : 0];
        }
    return cache[K] = v;
}

// Pineapple with the discard before the flop: what a kept pair is worth against opponents who were
// dealt three cards and kept their best two.  Those opponents are stronger than random two-card hands,
// which moves the order of the weak keeps (two small suited cards against one big card with a small one).
// Starts from the hold'em table and runs two rounds: opponents throw by the last table, the new table
// is every kind of pair dealt out against them.
const std::vector<float>& pinePreflopValue(int opponents) {
    static std::mutex mu;
    static std::map<int, std::vector<float>> cache;
    const int K = opponents < 1 ? 1 : opponents > 8 ? 8 : opponents;
    const std::vector<float>& base = holdemPreflopValue(K);
    std::lock_guard<std::mutex> g(mu);
    auto it = cache.find(K);
    if (it != cache.end()) return it->second;
    std::vector<float> v = base;
    for (int pass = 0; pass < 2; pass++) {
        double cls[13][13][2];
        for (int hi = 0; hi < 13; hi++)
            for (int lo = 0; lo <= hi; lo++)
                for (int sflag = 0; sflag < 2; sflag++) {
                    cls[hi][lo][sflag] = 0;
                    if (sflag == 1 && hi == lo) continue;
                    const Card a = (Card)(hi * 4), b = (Card)(lo * 4 + (sflag ? 0 : 1));
                    Card deck[50];
                    int m = 0;
                    for (int c = 0; c < 52; c++) if (c != a && c != b) deck[m++] = (Card)c;
                    Rng rng(0xA11CEULL + (uint64_t)(hi * 13 + lo) * 2 + (uint64_t)sflag + (uint64_t)K * 1000 + (uint64_t)pass * 100000);
                    const int samples = 12000;
                    double sum = 0;
                    for (int n = 0; n < samples; n++) {
                        dealFront(deck, 50, 3 * K + 5, rng);
                        const Card* board = deck + 3 * K;
                        const uint16_t mine = holdemRank(a, b, board, 5);
                        int ties = 1;
                        bool lost = false;
                        for (int o = 0; o < K && !lost; o++) {
                            const Card x = deck[3 * o], y = deck[3 * o + 1], z = deck[3 * o + 2];
                            const float vxy = v[(size_t)pairId(std::min(x, y), std::max(x, y))], vxz = v[(size_t)pairId(std::min(x, z), std::max(x, z))],
                                        vyz = v[(size_t)pairId(std::min(y, z), std::max(y, z))];
                            const uint16_t r = vxy >= vxz && vxy >= vyz ? holdemRank(x, y, board, 5) : vxz >= vyz ? holdemRank(x, z, board, 5) : holdemRank(y, z, board, 5);
                            if (r > mine) lost = true;
                            else if (r == mine) ties++;
                        }
                        if (!lost) sum += 1.0 / ties;
                    }
                    cls[hi][lo][sflag] = sum / samples;
                }
        for (int a = 0; a < 52; a++)
            for (int b = a + 1; b < 52; b++) {
                const int hi = std::max(rankOf(a), rankOf(b)), lo = std::min(rankOf(a), rankOf(b));
                v[(size_t)pairId(a, b)] = (float)cls[hi][lo][suitOf(a) == suitOf(b) ? 1 : 0];
            }
    }
    return cache[K] = v;
}

void PineAbs::build(const Card* f, int m, int opponents, int threads) {
    initEval();
    mode = m;
    power = opponents < 1 ? 1 : opponents;
    const int K = power;
    flop[0] = f[0]; flop[1] = f[1]; flop[2] = f[2];
    thrown.assign(NUM_HANDS3, 3);
    keepValue.assign((size_t)NUM_HANDS3 * 3, 0.f);
    flopBucket.assign(NUM_HANDS3, 255);
    turnBucket.assign((size_t)52 * NUM_HANDS3, 255);
    riverBin.assign((size_t)1326 * 7463, 0);
    flopEhs.assign(NUM_HANDS3, 0);
    flopCur.assign(NUM_HANDS3, 0);

    std::vector<Card> live;
    for (int c = 0; c < 52; c++) if (c != f[0] && c != f[1] && c != f[2]) live.push_back((Card)c);
    const int L = (int)live.size();  // 49

    struct Rec { uint32_t idx; uint64_t mask; uint16_t pid[3]; };  // pid[k]: the pair left after throwing card k
    std::vector<Rec> hands;
    for (int a = 0; a < L; a++) for (int b = a + 1; b < L; b++) for (int c = b + 1; c < L; c++) {
        Rec h;
        h.idx = handIndex3(live[a], live[b], live[c]);
        h.mask = (1ULL << live[a]) | (1ULL << live[b]) | (1ULL << live[c]);
        h.pid[0] = (uint16_t)pairId(live[b], live[c]);
        h.pid[1] = (uint16_t)pairId(live[a], live[c]);
        h.pid[2] = (uint16_t)pairId(live[a], live[b]);
        hands.push_back(h);
    }
    const size_t N = hands.size();

    // Hold'em rank of every live pair on a board (0 for pairs that share a card with `dead`).
    auto rankPairs = [&](const Card* board, int nb, uint64_t dead, uint16_t* out) {
        for (int a = 0; a < L; a++) {
            for (int b = a + 1; b < L; b++) {
                const int pid = pairId(live[a], live[b]);
                out[pid] = ((dead >> live[a] | dead >> live[b]) & 1) ? 0 : holdemRank(live[a], live[b], board, nb);
            }
        }
    };

    // ---- the discard rule ----
    if (mode == PINE_FLOP) {
        // Each pair's chance of beating K random two-card hands by the river, averaged over every
        // turn and river.  Keep the pair with the highest.
        std::vector<double> sum(1326, 0.0);
        std::vector<uint32_t> cnt(1326, 0);
        std::mutex mu;
        parallelFor(L, threads, [&](int ti) {
            std::vector<uint16_t> r(1326);
            std::vector<uint32_t> hist(7463);
            std::vector<float> pct(7463);
            std::vector<double> ls(1326, 0.0);
            std::vector<uint32_t> lc(1326, 0);
            for (int ri = ti + 1; ri < L; ri++) {
                Card board[5] = {flop[0], flop[1], flop[2], live[ti], live[ri]};
                rankPairs(board, 5, (1ULL << live[ti]) | (1ULL << live[ri]), r.data());
                std::fill(hist.begin(), hist.end(), 0);
                uint32_t total = 0;
                for (int pid = 0; pid < 1326; pid++) if (r[pid]) { hist[r[pid]]++; total++; }
                pctFromHist(hist.data(), total, pct.data());
                for (int pid = 0; pid < 1326; pid++) if (r[pid]) { ls[pid] += powK(pct[r[pid]], K); lc[pid]++; }
            }
            std::lock_guard<std::mutex> g(mu);
            for (int pid = 0; pid < 1326; pid++) { sum[pid] += ls[pid]; cnt[pid] += lc[pid]; }
        });
        for (const Rec& h : hands)
            for (int k = 0; k < 3; k++) keepValue[(size_t)h.idx * 3 + k] = cnt[h.pid[k]] ? (float)(sum[h.pid[k]] / cnt[h.pid[k]]) : 0.f;
    } else if (mode == PINE_PRE) {
        const std::vector<float>& v = pinePreflopValue(K);
        for (const Rec& h : hands)
            for (int k = 0; k < 3; k++) keepValue[(size_t)h.idx * 3 + k] = v[h.pid[k]];
    }
    auto pickThrown = [&]() {
        for (const Rec& h : hands) {
            const float* v = &keepValue[(size_t)h.idx * 3];
            // Ties go to throwing the lowest card.
            thrown[h.idx] = (uint8_t)(v[0] >= v[1] && v[0] >= v[2] ? 0 : v[1] >= v[2] ? 1 : 2);
        }
    };
    if (mode != PINE_LAZY) pickThrown();
    if (mode == PINE_FLOP) {
        // Opponents are not random two-card hands: they were dealt three cards and kept their best two.
        // Against them a weak made hand wins less often and a draw to a big hand keeps its value, so the
        // first pass keeps too many small pairs and big unconnected cards.  Two more passes measure every
        // pair against the hands people hold after the last pass's discards.
        for (int pass = 0; pass < PINE_RULE_PASSES; pass++) {
            std::vector<double> sum(1326, 0.0);
            std::vector<uint32_t> cnt(1326, 0);
            std::mutex mu2;
            parallelFor(L, threads, [&](int ti) {
                std::vector<uint16_t> r(1326);
                std::vector<uint32_t> hist(7463);
                std::vector<float> pct(7463);
                std::vector<double> ls(1326, 0.0);
                std::vector<uint32_t> lc(1326, 0);
                for (int ri = ti + 1; ri < L; ri++) {
                    Card board[5] = {flop[0], flop[1], flop[2], live[ti], live[ri]};
                    const uint64_t dead = (1ULL << live[ti]) | (1ULL << live[ri]);
                    rankPairs(board, 5, dead, r.data());
                    std::fill(hist.begin(), hist.end(), 0);
                    uint32_t total = 0;
                    for (const Rec& h : hands) {
                        if (h.mask & dead) continue;
                        hist[r[h.pid[thrown[h.idx]]]]++;
                        total++;
                    }
                    pctFromHist(hist.data(), total, pct.data());
                    for (int pid = 0; pid < 1326; pid++) if (r[pid]) { ls[pid] += powK(pct[r[pid]], K); lc[pid]++; }
                }
                std::lock_guard<std::mutex> g(mu2);
                for (int pid = 0; pid < 1326; pid++) { sum[pid] += ls[pid]; cnt[pid] += lc[pid]; }
            });
            for (const Rec& h : hands)
                for (int k = 0; k < 3; k++) keepValue[(size_t)h.idx * 3 + k] = cnt[h.pid[k]] ? (float)(sum[h.pid[k]] / cnt[h.pid[k]]) : 0.f;
            pickThrown();
        }
    }

    auto handRank = [&](const Rec& h, const uint16_t* r) -> uint16_t {
        const int t = thrown[h.idx];
        if (t < 3) return r[h.pid[t]];
        return std::max(r[h.pid[0]], std::max(r[h.pid[1]], r[h.pid[2]]));
    };

    // ---- hand groups, over the hands people hold after the rule ----
    std::vector<float> fCur(N);
    {
        std::vector<uint16_t> r(1326);
        std::vector<uint32_t> hist(7463, 0);
        std::vector<float> pct(7463);
        rankPairs(flop, 3, 0, r.data());
        for (const Rec& h : hands) hist[handRank(h, r.data())]++;
        pctFromHist(hist.data(), (uint32_t)N, pct.data());
        for (size_t i = 0; i < N; i++) fCur[i] = powK(pct[handRank(hands[i], r.data())], K);
    }
    std::vector<double> fSum(N, 0.0);
    std::vector<uint32_t> fCnt(N, 0);
    std::mutex mu;
    parallelFor(L, threads, [&](int ti) {
        const int t = live[ti];
        std::vector<uint16_t> r(1326), rkT(N);
        std::vector<uint32_t> hist(7463);
        std::vector<float> pct(7463), tCur(N), tEhs(N);
        std::vector<double> tSum(N, 0.0);
        std::vector<uint32_t> tCnt(N, 0);
        std::vector<uint8_t> valid(N), bucket;
        Card board[5] = {flop[0], flop[1], flop[2], (Card)t, 0};
        rankPairs(board, 4, 1ULL << t, r.data());
        std::fill(hist.begin(), hist.end(), 0);
        uint32_t total = 0;
        for (size_t i = 0; i < N; i++) {
            valid[i] = !(hands[i].mask >> t & 1);
            rkT[i] = valid[i] ? handRank(hands[i], r.data()) : 0;
            if (valid[i]) { hist[rkT[i]]++; total++; }
        }
        pctFromHist(hist.data(), total, pct.data());
        for (size_t i = 0; i < N; i++) tCur[i] = valid[i] ? powK(pct[rkT[i]], K) : 0;
        for (int ri = 0; ri < L; ri++) {
            const int rv = live[ri];
            if (rv == t) continue;
            board[4] = (Card)rv;
            const uint64_t dead = (1ULL << t) | (1ULL << rv);
            rankPairs(board, 5, dead, r.data());
            std::fill(hist.begin(), hist.end(), 0);
            total = 0;
            for (size_t i = 0; i < N; i++) {
                if (hands[i].mask & dead) continue;
                hist[handRank(hands[i], r.data())]++;
                total++;
            }
            pctFromHist(hist.data(), total, pct.data());
            if (t < rv) {  // each river table is written once, by the thread of its lower card
                uint8_t* rb = &riverBin[(size_t)runoutId(t, rv) * 7463];
                int bin = 0;
                for (int v = 0; v < 7463; v++) {
                    while (bin + 1 < RIVER_BINS && pct[v] >= Abstraction::RIVER_Q[bin + 1]) bin++;
                    rb[v] = (uint8_t)bin;
                }
            }
            for (size_t i = 0; i < N; i++) {
                if (hands[i].mask & dead) continue;
                tSum[i] += powK(pct[handRank(hands[i], r.data())], K);
                tCnt[i]++;
            }
        }
        for (size_t i = 0; i < N; i++) tEhs[i] = valid[i] ? (float)(tSum[i] / tCnt[i]) : 0;
        assignBuckets(tEhs, tCur, valid, bucket);
        uint8_t* tb = &turnBucket[(size_t)t * NUM_HANDS3];
        for (size_t i = 0; i < N; i++) if (valid[i]) tb[hands[i].idx] = bucket[i];
        std::lock_guard<std::mutex> g(mu);
        for (size_t i = 0; i < N; i++) { fSum[i] += tSum[i]; fCnt[i] += tCnt[i]; }
    });
    std::vector<float> fEhs(N);
    std::vector<uint8_t> valid(N, 1), bucket;
    for (size_t i = 0; i < N; i++) fEhs[i] = (float)(fSum[i] / fCnt[i]);
    assignBuckets(fEhs, fCur, valid, bucket);
    for (size_t i = 0; i < N; i++) {
        flopBucket[hands[i].idx] = bucket[i];
        flopEhs[hands[i].idx] = fEhs[i];
        flopCur[hands[i].idx] = fCur[i];
    }
}

// ------------------------------------------------------------------------------------------------
// Hold'em.

std::vector<float> topRange(double percent) {
    const std::vector<float>& v = holdemPreflopValue(1);
    std::vector<int> order(1326);
    for (int i = 0; i < 1326; i++) order[(size_t)i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return v[(size_t)a] > v[(size_t)b]; });
    std::vector<float> w(1326, 0.f);
    const double want = std::max(0.0, std::min(100.0, percent)) / 100.0 * 1326.0;
    // Whole kinds of hand at a time (all combinations of a kind share a value), the last one in part.
    double have = 0;
    for (size_t i = 0; i < 1326;) {
        size_t j = i;
        while (j < 1326 && v[(size_t)order[j]] == v[(size_t)order[i]]) j++;
        const double room = want - have, size = (double)(j - i);
        const float part = room >= size ? 1.f : room > 0 ? (float)(room / size) : 0.f;
        for (size_t k = i; k < j; k++) w[(size_t)order[k]] = part;
        have += size;
        i = j;
    }
    return w;
}

void HoldemAbs::build(const Card* f, const std::vector<float>& weight, int opponents, int threads) {
    initEval();
    power = opponents < 1 ? 1 : opponents;
    const int K = power;
    flop[0] = f[0]; flop[1] = f[1]; flop[2] = f[2];
    flopBucket.assign(1326, 255);
    turnBucket.assign((size_t)52 * 1326, 255);
    riverBin.assign((size_t)1326 * 7463, 0);
    std::vector<Card> live;
    for (int c = 0; c < 52; c++) if (c != f[0] && c != f[1] && c != f[2]) live.push_back((Card)c);
    const int L = (int)live.size();
    struct Rec { uint16_t pid; Card a, b; uint64_t mask; double w; };
    std::vector<Rec> hands;
    for (int a = 0; a < L; a++) for (int b = a + 1; b < L; b++) {
        const int pid = pairId(live[a], live[b]);
        if (weight[(size_t)pid] <= 0) continue;
        hands.push_back({(uint16_t)pid, live[a], live[b], (1ULL << live[a]) | (1ULL << live[b]), weight[(size_t)pid]});
    }
    const size_t N = hands.size();
    if (!N) return;
    // Percentile of each rank by weight: (weight below + half the ties) / total.
    auto pctW = [](const std::vector<double>& hist, double total, float* pct) {
        double below = 0;
        const double inv = total > 0 ? 1.0 / total : 0;
        for (int v = 0; v < 7463; v++) { pct[v] = (float)((below + 0.5 * hist[(size_t)v]) * inv); below += hist[(size_t)v]; }
    };
    std::vector<float> fCur(N);
    {
        std::vector<double> hist(7463, 0.0);
        std::vector<float> pct(7463);
        std::vector<uint16_t> rk(N);
        double total = 0;
        for (size_t i = 0; i < N; i++) { rk[i] = holdemRank(hands[i].a, hands[i].b, flop, 3); hist[rk[i]] += hands[i].w; total += hands[i].w; }
        pctW(hist, total, pct.data());
        for (size_t i = 0; i < N; i++) fCur[i] = powK(pct[rk[i]], K);
    }
    std::vector<double> fSum(N, 0.0);
    std::vector<uint32_t> fCnt(N, 0);
    std::mutex mu;
    parallelFor(L, threads, [&](int ti) {
        const int t = live[ti];
        std::vector<uint16_t> rk(N);
        std::vector<double> hist(7463), tSum(N, 0.0);
        std::vector<float> pct(7463), tCur(N), tEhs(N);
        std::vector<uint32_t> tCnt(N, 0);
        std::vector<uint8_t> valid(N), bucket;
        Card board[5] = {flop[0], flop[1], flop[2], (Card)t, 0};
        std::fill(hist.begin(), hist.end(), 0.0);
        double total = 0;
        for (size_t i = 0; i < N; i++) {
            valid[i] = !(hands[i].mask >> t & 1);
            if (!valid[i]) continue;
            rk[i] = holdemRank(hands[i].a, hands[i].b, board, 4);
            hist[rk[i]] += hands[i].w;
            total += hands[i].w;
        }
        pctW(hist, total, pct.data());
        for (size_t i = 0; i < N; i++) tCur[i] = valid[i] ? powK(pct[rk[i]], K) : 0;
        for (int ri = 0; ri < L; ri++) {
            const int rv = live[ri];
            if (rv == t) continue;
            board[4] = (Card)rv;
            const uint64_t dead = (1ULL << t) | (1ULL << rv);
            std::fill(hist.begin(), hist.end(), 0.0);
            total = 0;
            for (size_t i = 0; i < N; i++) {
                if (hands[i].mask & dead) continue;
                rk[i] = holdemRank(hands[i].a, hands[i].b, board, 5);
                hist[rk[i]] += hands[i].w;
                total += hands[i].w;
            }
            pctW(hist, total, pct.data());
            if (t < rv) {
                uint8_t* rb = &riverBin[(size_t)runoutId(t, rv) * 7463];
                int bin = 0;
                for (int v = 0; v < 7463; v++) {
                    while (bin + 1 < RIVER_BINS && pct[v] >= Abstraction::RIVER_Q[bin + 1]) bin++;
                    rb[v] = (uint8_t)bin;
                }
            }
            for (size_t i = 0; i < N; i++) {
                if (hands[i].mask & dead) continue;
                tSum[i] += powK(pct[rk[i]], K);
                tCnt[i]++;
            }
        }
        for (size_t i = 0; i < N; i++) tEhs[i] = valid[i] ? (float)(tSum[i] / tCnt[i]) : 0;
        assignBuckets(tEhs, tCur, valid, bucket);
        uint8_t* tb = &turnBucket[(size_t)t * 1326];
        for (size_t i = 0; i < N; i++) if (valid[i]) tb[hands[i].pid] = bucket[i];
        std::lock_guard<std::mutex> g(mu);
        for (size_t i = 0; i < N; i++) { fSum[i] += tSum[i]; fCnt[i] += tCnt[i]; }
    });
    std::vector<float> fEhs(N);
    std::vector<uint8_t> valid(N, 1), bucket;
    for (size_t i = 0; i < N; i++) fEhs[i] = (float)(fSum[i] / fCnt[i]);
    assignBuckets(fEhs, fCur, valid, bucket);
    for (size_t i = 0; i < N; i++) flopBucket[hands[i].pid] = bucket[i];
}

// ------------------------------------------------------------------------------------------------
// Dramaha.

const double DramahaAbs::TURN_Q[TURN_OMAHA + 1] = {0, .25, .45, .62, .75, .85, .92, .97, 1.0001};
const double DramahaAbs::DRAW_Q[DRAW_CLASSES + 1] = {0, .50, .80, .95, 1.0001};

std::string DramahaAbs::drawClassLabel(int c) {
    char b[48];
    if (c == 0) snprintf(b, sizeof b, "draw hand bottom %.0f%%", 100 * DRAW_Q[1]);
    else snprintf(b, sizeof b, "draw hand top %.0f-%.0f%%", 100 * (1 - std::min(1.0, DRAW_Q[c + 1])), 100 * (1 - DRAW_Q[c]));
    return b;
}
std::string DramahaAbs::turnOmahaLabel(int bin) {
    char b[48];
    snprintf(b, sizeof b, "Omaha top %.0f-%.0f%%", 100 * (1 - std::min(1.0, TURN_Q[bin + 1])), 100 * (1 - TURN_Q[bin]));
    return b;
}

namespace {
struct Hand5 {
    Card c[5];
    uint64_t mask;
    uint16_t pid[10];
    uint16_t draw;  // five-card rank
    float value;    // the rule's number for the hand before the draw (rule populations only)
};
inline void finishHand5(Hand5& h) {
    sortCards(h.c, 5);
    h.mask = 0;
    int m = 0;
    for (int i = 0; i < 5; i++) {
        h.mask |= 1ULL << h.c[i];
        for (int j = i + 1; j < 5; j++) h.pid[m++] = (uint16_t)pairId(h.c[i], h.c[j]);
    }
    h.draw = rank5(h.c);
}
}  // namespace

float DramahaAbs::turnOmaha(const Card* h, int turn) const {
    uint64_t dead = (1ULL << flop[0]) | (1ULL << flop[1]) | (1ULL << flop[2]) | (1ULL << turn);
    for (int i = 0; i < 5; i++) dead |= 1ULL << h[i];
    uint32_t sum = 0;
    int n = 0;
    for (int r = 0; r < 52; r++) {
        if (dead >> r & 1) continue;
        const int rid = runoutId(turn, r);
        sum += riverPctK[(size_t)rid * 7463 + omahaRank5(h, rid)];
        n++;
    }
    return (float)sum / (255.f * (float)n);
}

int DramahaAbs::turnBucket(const Card* h, int turn) const {
    const float v = turnOmaha(h, turn);
    const float* e = turnEdge[turn];
    int k = 0;
    while (k + 1 < TURN_OMAHA && v >= e[k + 1]) k++;
    return k * DRAW_CLASSES + drawClass[rank5(h)];
}

int DramahaAbs::options(const Card* h, DrawOption* out, int* bestOut, bool allPat) const {
    uint64_t dead = (1ULL << flop[0]) | (1ULL << flop[1]) | (1ULL << flop[2]);
    for (int i = 0; i < 5; i++) dead |= 1ULL << h[i];
    const uint16_t patRank = rank5(h);
    int n = 0, best = 0;
    for (int mask = 31; mask >= 0; mask--) {
        Card k[5];
        int kn = 0;
        for (int i = 0; i < 5; i++) if (mask >> i & 1) k[kn++] = h[i];
        DrawOption o;
        o.keepMask = (uint8_t)mask;
        o.kept = kn;
        if (kn == 5) {
            if (!allPat && patRank < RANK_FIRST_STRAIGHT) continue;
            o.draw = drawPctK[patRank];
            uint32_t sum = 0;
            int cnt = 0;
            for (uint16_t rid : patRunouts) {
                if (runoutMask[rid] & dead) continue;  // the runout uses one of these cards
                sum += riverPctK[(size_t)rid * 7463 + omahaRank5(h, rid)];
                cnt++;
            }
            o.omaha = cnt ? (float)sum / (255.f * (float)cnt) : 0.f;
        } else if (kn == 4) {
            double s = 0;
            int cnt = 0;
            for (int x = 0; x < 52; x++) {
                if (dead >> x & 1) continue;
                k[4] = (Card)x;
                s += drawPctK[rank5(k)];
                cnt++;
            }
            o.draw = (float)(s / cnt);
            o.omaha = o4[handIndex4(k[0], k[1], k[2], k[3])];
        } else if (kn == 3) {
            const uint32_t i3 = handIndex3(k[0], k[1], k[2]);
            o.draw = d3[i3];
            o.omaha = o3[i3];
        } else if (kn == 2) {
            const int pid = pairId(k[0], k[1]);
            o.draw = d2[pid];
            o.omaha = o2[pid];
        } else if (kn == 1) {
            o.draw = d1[k[0]];
            o.omaha = o1[k[0]];
        } else {
            o.draw = d0;
            o.omaha = o0;
        }
        if (n == 0 || o.value() > out[best].value()) best = n;
        out[n++] = o;
    }
    if (bestOut) *bestOut = best;
    return n;
}

int DramahaAbs::flopBucket(const Card* h) const {
    DrawOption o;
    choose(h, &o);
    return flopBucketOf(o);
}

void DramahaAbs::build(const Card* f, int opponents, int threads, bool verbose) {
    initEval();
    power = opponents < 1 ? 1 : opponents;
    const int K = power;
    flop[0] = f[0]; flop[1] = f[1]; flop[2] = f[2];
    std::vector<Card> live;
    for (int c = 0; c < 52; c++) if (c != f[0] && c != f[1] && c != f[2]) live.push_back((Card)c);
    const int L = (int)live.size();
    const uint64_t flopMask = (1ULL << f[0]) | (1ULL << f[1]) | (1ULL << f[2]);

    // Omaha rank of every pair on every runout.
    best2.assign((size_t)1326 * 1326, 0);
    std::vector<uint16_t> runouts;  // ids of the 1,176 runouts on this flop
    for (int a = 0; a < L; a++) for (int b = a + 1; b < L; b++) runouts.push_back((uint16_t)runoutId(live[a], live[b]));
    std::vector<std::pair<Card, Card>> runoutCards(1326);
    for (int a = 0; a < L; a++) for (int b = a + 1; b < L; b++) runoutCards[(size_t)runoutId(live[a], live[b])] = {live[a], live[b]};
    const int NR = (int)runouts.size();
    runoutMask.assign(1326, 0);
    for (int rid : runouts) runoutMask[(size_t)rid] = (1ULL << runoutCards[(size_t)rid].first) | (1ULL << runoutCards[(size_t)rid].second);
    parallelFor(NR, threads, [&](int i) {
        const int rid = runouts[i];
        const Card t = runoutCards[rid].first, r = runoutCards[rid].second;
        Card board[5] = {flop[0], flop[1], flop[2], t, r};
        Triples tri;
        makeTriples(board, 5, tri);
        uint16_t* out = &best2[(size_t)rid * 1326];
        for (int a = 0; a < L; a++) {
            if (live[a] == t || live[a] == r) continue;
            for (int b = a + 1; b < L; b++) {
                if (live[b] == t || live[b] == r) continue;
                const int pid = pairId(live[a], live[b]);
                out[pid] = pairRank(pid, tri);
            }
        }
    });
    // Pat hands and four-card keeps are averaged over every third runout.
    patRunouts.clear();
    for (int i = 0; i < NR; i += 3) patRunouts.push_back(runouts[i]);

    riverBin.assign((size_t)1326 * 7463, 0);
    riverPctK.assign((size_t)1326 * 7463, 0);
    drawPctK.assign(7463, 0.f);
    drawClass.assign(7463, 0);

    // Percentile tables from a population of finished hands.
    auto percentileTables = [&](const std::vector<Hand5>& pop) {
        parallelFor(NR, threads, [&](int i) {
            const int rid = runouts[i];
            const uint64_t dead = (1ULL << runoutCards[rid].first) | (1ULL << runoutCards[rid].second);
            std::vector<uint32_t> hist(7463, 0);
            std::vector<float> pct(7463);
            const uint16_t* b = &best2[(size_t)rid * 1326];
            uint32_t total = 0;
            for (const Hand5& h : pop) {
                if (h.mask & dead) continue;
                uint16_t r = 0;
                for (int k = 0; k < 10; k++) if (b[h.pid[k]] > r) r = b[h.pid[k]];
                hist[r]++;
                total++;
            }
            pctFromHist(hist.data(), total, pct.data());
            uint8_t* rb = &riverBin[(size_t)rid * 7463];
            uint8_t* rp = &riverPctK[(size_t)rid * 7463];
            int bin = 0;
            for (int v = 0; v < 7463; v++) {
                while (bin + 1 < RIVER_BINS && pct[v] >= Abstraction::RIVER_Q[bin + 1]) bin++;
                rb[v] = (uint8_t)bin;
                rp[v] = (uint8_t)std::lround(255.0 * powK(pct[v], K));
            }
        });
        std::vector<uint32_t> hist(7463, 0);
        std::vector<float> pct(7463);
        for (const Hand5& h : pop) hist[h.draw]++;
        pctFromHist(hist.data(), (uint32_t)pop.size(), pct.data());
        int cls = 0;
        for (int v = 0; v < 7463; v++) {
            while (cls + 1 < DRAW_CLASSES && pct[v] >= DRAW_Q[cls + 1]) cls++;
            drawClass[v] = (uint8_t)cls;
            drawPctK[v] = powK(pct[v], K);
        }
    };

    // The rule's tables, from the percentile tables as they stand.  `stride`: four-card keeps use
    // every stride-th runout.
    auto ruleTables = [&](int stride) {
        d3.assign(NUM_HANDS3, 0.f); d2.assign(1326, 0.f); d1.assign(52, 0.f);
        o4.assign(NUM_HANDS4, 0.f); o3.assign(NUM_HANDS3, 0.f); o2.assign(1326, 0.f); o1.assign(52, 0.f);
        // Draw half: exact averages over every way to fill the hand from the 49 cards off the flop.
        parallelFor(L, threads, [&](int a) {
            Card k[5];
            k[0] = live[a];
            // one card kept
            double s = 0;
            uint32_t n = 0;
            for (int w = 0; w < L; w++) { if (w == a) continue; k[1] = live[w];
                for (int x = w + 1; x < L; x++) { if (x == a) continue; k[2] = live[x];
                    for (int y = x + 1; y < L; y++) { if (y == a) continue; k[3] = live[y];
                        for (int z = y + 1; z < L; z++) { if (z == a) continue; k[4] = live[z];
                            s += drawPctK[rank5(k)]; n++; } } } }
            d1[live[a]] = (float)(s / n);
            for (int b = a + 1; b < L; b++) {
                k[1] = live[b];
                s = 0; n = 0;
                for (int x = 0; x < L; x++) { if (x == a || x == b) continue; k[2] = live[x];
                    for (int y = x + 1; y < L; y++) { if (y == a || y == b) continue; k[3] = live[y];
                        for (int z = y + 1; z < L; z++) { if (z == a || z == b) continue; k[4] = live[z];
                            s += drawPctK[rank5(k)]; n++; } } }
                d2[(size_t)pairId(live[a], live[b])] = (float)(s / n);
                for (int c = b + 1; c < L; c++) {
                    k[2] = live[c];
                    s = 0; n = 0;
                    for (int y = 0; y < L; y++) { if (y == a || y == b || y == c) continue; k[3] = live[y];
                        for (int z = y + 1; z < L; z++) { if (z == a || z == b || z == c) continue; k[4] = live[z];
                            s += drawPctK[rank5(k)]; n++; } }
                    d3[handIndex3(live[a], live[b], live[c])] = (float)(s / n);
                }
            }
        });
        {
            double s = 0;
            uint32_t n = 0;
            Card k[5];
            for (int a = 0; a < L; a++) { k[0] = live[a];
                for (int b = a + 1; b < L; b++) { k[1] = live[b];
                    for (int c = b + 1; c < L; c++) { k[2] = live[c];
                        for (int d = c + 1; d < L; d++) { k[3] = live[d];
                            for (int e = d + 1; e < L; e++) { k[4] = live[e]; s += drawPctK[rank5(k)]; n++; } } } } }
            d0 = (float)(s / n);
        }
        // Omaha half: the kept cards plus random new ones, over the runouts.  Every keep has its
        // own random stream, so the tables do not depend on the thread count.
        auto sampleKeep = [&](const Card* keep, int kn, int runoutStride, int perRunout, uint64_t seed) -> float {
            Rng rng(seed * 0x9E3779B97F4A7C15ULL + 0x1234567);
            uint64_t km = 0;
            for (int i = 0; i < kn; i++) km |= 1ULL << keep[i];
            uint64_t sum = 0;
            uint32_t n = 0;
            Card h[5];
            for (int i = 0; i < kn; i++) h[i] = keep[i];
            for (int i = (int)(seed % (uint64_t)runoutStride); i < NR; i += runoutStride) {
                const int rid = runouts[i];
                const uint64_t rm = (1ULL << runoutCards[rid].first) | (1ULL << runoutCards[rid].second);
                if (km & rm) continue;
                for (int s = 0; s < perRunout; s++) {
                    uint64_t used = km | rm | flopMask;
                    for (int j = kn; j < 5; j++) {
                        int x;
                        do x = (int)rng.below(52); while (used >> x & 1);
                        used |= 1ULL << x;
                        h[j] = (Card)x;
                    }
                    sum += riverPctK[(size_t)rid * 7463 + omahaRank5(h, rid)];
                    n++;
                }
            }
            return n ? (float)sum / (255.f * (float)n) : 0.f;
        };
        parallelFor(L, threads, [&](int a) {
            Card k[4];
            k[0] = live[a];
            o1[live[a]] = sampleKeep(k, 1, 1, 24, 5000000 + live[a]);
            for (int b = a + 1; b < L; b++) {
                k[1] = live[b];
                o2[(size_t)pairId(k[0], k[1])] = sampleKeep(k, 2, 1, 4, 4000000 + (uint64_t)pairId(k[0], k[1]));
                for (int c = b + 1; c < L; c++) {
                    k[2] = live[c];
                    const uint32_t i3 = handIndex3(k[0], k[1], k[2]);
                    o3[i3] = sampleKeep(k, 3, 1, 1, 3000000 + i3);
                    for (int d = c + 1; d < L; d++) {
                        k[3] = live[d];
                        const uint32_t i4 = handIndex4(k[0], k[1], k[2], k[3]);
                        o4[i4] = sampleKeep(k, 4, stride, 1, i4);
                    }
                }
            }
        });
        o0 = sampleKeep(nullptr, 0, 1, 400, 6000000);
    };

    // A population of hands: random five cards off the flop, and with `rule` the hand each becomes
    // after drawing by the rule.
    auto population = [&](int M, uint64_t seed, bool rule, double* counts) {
        std::vector<Hand5> pop((size_t)M);
        std::vector<std::vector<double>> cnt((size_t)threads, std::vector<double>(6, 0.0));
        parallelFor(threads, threads, [&](int tid) {
            for (int i = tid; i < M; i += threads) {
                Rng rng(seed * 1000003ULL + (uint64_t)i * 7919ULL + 11);
                Card deck[49];
                memcpy(deck, live.data(), 49);
                dealFront(deck, 49, 10, rng);
                Hand5& h = pop[(size_t)i];
                memcpy(h.c, deck, 5);
                sortCards(h.c, 5);
                h.value = 0;
                if (rule) {
                    DrawOption o;
                    const int keep = choose(h.c, &o);
                    h.value = o.value();
                    int next = 5;
                    for (int j = 0; j < 5; j++) if (!(keep >> j & 1)) h.c[j] = deck[next++];
                    cnt[(size_t)tid][(size_t)(next - 5)] += 1;
                }
                finishHand5(h);
            }
        });
        if (counts) {
            for (int k = 0; k < 6; k++) counts[k] = 0;
            for (auto& c : cnt) for (int k = 0; k < 6; k++) counts[k] += c[(size_t)k] / M;
        }
        return pop;
    };

    const int M = 30000;
    if (verbose) { printf("  draw rule, pass 1 of 3 ...\n"); fflush(stdout); }
    percentileTables(population(M, 1, false, nullptr));  // nobody draws: the starting point
    ruleTables(9);
    if (verbose) { printf("  draw rule, pass 2 of 3 ...\n"); fflush(stdout); }
    percentileTables(population(M, 2, true, nullptr));   // everybody draws by the first rule
    ruleTables(3);
    if (verbose) { printf("  draw rule, pass 3 of 3 ...\n"); fflush(stdout); }
    // The hands the second rule leaves people with: what the river and turn groups are cut from,
    // and what the final rule (the one the solver uses) is reckoned against.
    const std::vector<Hand5> pop = population(M, 3, true, nullptr);
    percentileTables(pop);
    ruleTables(3);

    // Flop groups: quantiles of the final rule's number over hands as dealt.
    {
        const std::vector<Hand5> dealt = population(M, 4, true, drawCounts);
        std::vector<float> v;
        v.reserve(dealt.size());
        for (const Hand5& h : dealt) v.push_back(h.value);
        std::sort(v.begin(), v.end());
        for (int k = 0; k <= PRIMARY; k++) flopEdge[k] = v[(size_t)(std::min(1.0, Abstraction::PRIMARY_Q[k]) * (double)(v.size() - 1))];
        flopEdge[0] = -1;
        flopEdge[PRIMARY] = 2;
    }
    // Turn groups: quantiles of the Omaha half's strength, per turn card.
    for (int t = 0; t < 52; t++) for (int k = 0; k <= TURN_OMAHA; k++) turnEdge[t][k] = k == 0 ? -1.f : 2.f;
    parallelFor(L, threads, [&](int ti) {
        const int t = live[ti];
        std::vector<float> v;
        for (size_t i = 0; i < pop.size() && v.size() < 6000; i++)
            if (!(pop[i].mask >> t & 1)) v.push_back(turnOmaha(pop[i].c, t));
        std::sort(v.begin(), v.end());
        for (int k = 1; k < TURN_OMAHA; k++) turnEdge[t][k] = v[(size_t)(TURN_Q[k] * (double)(v.size() - 1))];
    });
}

}  // namespace sg
