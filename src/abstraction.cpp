#include "abstraction.h"
#include <thread>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cmath>

namespace sg {

// Population quantile edges for the EHS split (flop / turn) and percentile edges for the river.
const double Abstraction::PRIMARY_Q[PRIMARY + 1] = {0, .15, .30, .45, .58, .68, .76, .83, .89, .93, .96, .985, 1.0001};
const double Abstraction::RIVER_Q[RIVER_BINS + 1] = {0, .12, .25, .38, .50, .60, .69, .77, .83, .88, .92, .95, .97, .985, .995, 1.0001};

std::string Abstraction::riverLabel(int bin) {
    char b[48];
    double lo = RIVER_Q[bin], hi = std::min(1.0, RIVER_Q[bin + 1]);
    if (bin == RIVER_BINS - 1) snprintf(b, sizeof b, "top 0.5%% (nuts)");
    else snprintf(b, sizeof b, "top %.4g-%.4g%%", 100 * (1 - hi), 100 * (1 - lo));
    return b;
}
std::string Abstraction::primaryLabel(int p) {
    char b[48];
    double lo = PRIMARY_Q[p], hi = std::min(1.0, PRIMARY_Q[p + 1]);
    snprintf(b, sizeof b, "top %.4g-%.4g%%", 100 * (1 - hi), 100 * (1 - lo));
    return b;
}

namespace {

struct HandRec {
    uint32_t idx;
    uint16_t pid[6];
    uint64_t mask;
    Card c[4];
};

// Percentile of each rank value given a histogram: (hands below + half the ties) / total.
void pctFromHist(const uint32_t* hist, uint32_t total, float* pct) {
    uint32_t below = 0;
    double inv = total ? 1.0 / total : 0;
    for (int v = 0; v < 7463; v++) {
        pct[v] = (float)((below + 0.5 * hist[v]) * inv);
        below += hist[v];
    }
}

// Assigns FT buckets: primary by population quantile of ehs, secondary by median of (ehs - cur).
void assignBuckets(const std::vector<float>& ehs, const std::vector<float>& cur, const std::vector<uint8_t>& valid,
                   std::vector<uint8_t>& out) {
    const size_t n = ehs.size();
    std::vector<float> sorted;
    sorted.reserve(n);
    for (size_t i = 0; i < n; i++) if (valid[i]) sorted.push_back(ehs[i]);
    std::sort(sorted.begin(), sorted.end());
    float edge[Abstraction::PRIMARY + 1];
    for (int k = 0; k <= Abstraction::PRIMARY; k++) {
        size_t pos = (size_t)(std::min(1.0, Abstraction::PRIMARY_Q[k]) * (double)(sorted.size() - 1));
        edge[k] = sorted[pos];
    }
    edge[0] = -1;
    edge[Abstraction::PRIMARY] = 2;
    std::vector<uint8_t> prim(n, 255);
    std::vector<std::vector<float>> imp(Abstraction::PRIMARY);
    for (size_t i = 0; i < n; i++) {
        if (!valid[i]) continue;
        int k = 0;
        while (k + 1 < Abstraction::PRIMARY && ehs[i] >= edge[k + 1]) k++;
        prim[i] = (uint8_t)k;
        imp[k].push_back(ehs[i] - cur[i]);
    }
    float med[Abstraction::PRIMARY];
    for (int k = 0; k < Abstraction::PRIMARY; k++) {
        if (imp[k].empty()) { med[k] = 0; continue; }
        std::nth_element(imp[k].begin(), imp[k].begin() + imp[k].size() / 2, imp[k].end());
        med[k] = imp[k][imp[k].size() / 2];
    }
    out.assign(n, 255);
    for (size_t i = 0; i < n; i++) {
        if (!valid[i]) continue;
        int k = prim[i];
        out[i] = (uint8_t)(k * 2 + ((ehs[i] - cur[i]) > med[k] ? 1 : 0));
    }
}

}  // namespace

void Abstraction::build(const Card* f, int opponents, int threads) {
    initEval();
    power = opponents < 1 ? 1 : opponents;
    const int K = power;
    auto powK = [K](float* pct) {
        if (K == 1) return;
        for (int v = 0; v < 7463; v++) { float x = pct[v], y = x; for (int i = 1; i < K; i++) y *= x; pct[v] = y; }
    };
    flop[0] = f[0]; flop[1] = f[1]; flop[2] = f[2];
    flopBucket.assign(NUM_HANDS4, 255);
    turnBucket.assign((size_t)52 * NUM_HANDS4, 255);
    riverBin.assign((size_t)52 * 52 * 7463, 0);
    flopEhs.assign(NUM_HANDS4, 0);
    flopCur.assign(NUM_HANDS4, 0);

    std::vector<Card> live;
    for (int c = 0; c < 52; c++) if (c != f[0] && c != f[1] && c != f[2]) live.push_back((Card)c);
    const int L = (int)live.size();  // 49

    std::vector<HandRec> hands;
    hands.reserve(211876);
    for (int a = 0; a < L; a++) for (int b = a + 1; b < L; b++) for (int c = b + 1; c < L; c++) for (int d = c + 1; d < L; d++) {
        HandRec h;
        h.c[0] = live[a]; h.c[1] = live[b]; h.c[2] = live[c]; h.c[3] = live[d];
        h.idx = handIndex4(h.c[0], h.c[1], h.c[2], h.c[3]);
        h.mask = (1ULL << h.c[0]) | (1ULL << h.c[1]) | (1ULL << h.c[2]) | (1ULL << h.c[3]);
        int m = 0;
        for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) h.pid[m++] = (uint16_t)pairId(h.c[i], h.c[j]);
        hands.push_back(h);
    }
    const size_t N = hands.size();

    // Ranks of every hand on a given board (dead cards excluded), plus the rank histogram.
    auto rankAll = [&](const Card* board, int nb, uint64_t deadMask, std::vector<uint16_t>& rk, uint32_t* hist, uint32_t& total) {
        Triples t;
        makeTriples(board, nb, t);
        static thread_local std::vector<uint16_t> best2;
        best2.assign(1326, 0);
        for (int a = 0; a < L; a++) {
            if (deadMask >> live[a] & 1) continue;
            for (int b = a + 1; b < L; b++) {
                if (deadMask >> live[b] & 1) continue;
                int pid = pairId(live[a], live[b]);
                best2[pid] = pairRank(pid, t);
            }
        }
        memset(hist, 0, sizeof(uint32_t) * 7463);
        total = 0;
        for (size_t i = 0; i < N; i++) {
            const HandRec& h = hands[i];
            if (h.mask & deadMask) { rk[i] = 0; continue; }
            uint16_t r = best2[h.pid[0]];
            for (int k = 1; k < 6; k++) if (best2[h.pid[k]] > r) r = best2[h.pid[k]];
            rk[i] = r;
            hist[r]++;
            total++;
        }
    };

    // Flop: current strength.
    std::vector<float> fCur(N);
    {
        std::vector<uint16_t> rk(N);
        std::vector<uint32_t> hist(7463);
        std::vector<float> pct(7463);
        uint32_t total;
        rankAll(flop, 3, 0, rk, hist.data(), total);
        pctFromHist(hist.data(), total, pct.data());
        powK(pct.data());
        for (size_t i = 0; i < N; i++) fCur[i] = pct[rk[i]];
    }

    std::vector<double> fSum(N, 0.0);
    std::vector<uint32_t> fCnt(N, 0);
    std::mutex mu;
    std::atomic<int> nextTurn(0);
    double tW[FT_BUCKETS] = {0}, tE[FT_BUCKETS] = {0}, tC[FT_BUCKETS] = {0};

    auto worker = [&]() {
        std::vector<uint16_t> rk(N), rkT(N);
        std::vector<uint32_t> hist(7463);
        std::vector<float> pct(7463), tCur(N), tEhs(N);
        std::vector<double> tSum(N), lSum(N, 0.0);
        std::vector<uint32_t> tCnt(N), lCnt(N, 0);
        std::vector<uint8_t> valid(N), bucket;
        double lW[FT_BUCKETS] = {0}, lE[FT_BUCKETS] = {0}, lC[FT_BUCKETS] = {0};
        for (;;) {
            int ti = nextTurn.fetch_add(1);
            if (ti >= L) break;
            const int t = live[ti];
            Card board[5] = {flop[0], flop[1], flop[2], (Card)t, 0};
            uint32_t total;
            rankAll(board, 4, 1ULL << t, rkT, hist.data(), total);
            pctFromHist(hist.data(), total, pct.data());
            powK(pct.data());
            for (size_t i = 0; i < N; i++) {
                valid[i] = rkT[i] != 0;
                tCur[i] = valid[i] ? pct[rkT[i]] : 0;
                tSum[i] = 0;
                tCnt[i] = 0;
            }
            for (int ri = 0; ri < L; ri++) {
                const int r = live[ri];
                if (r == t) continue;
                board[4] = (Card)r;
                rankAll(board, 5, (1ULL << t) | (1ULL << r), rk, hist.data(), total);
                pctFromHist(hist.data(), total, pct.data());
                uint8_t* rb = &riverBin[((size_t)t * 52 + r) * 7463];
                int bin = 0;
                for (int v = 0; v < 7463; v++) {
                    while (bin + 1 < RIVER_BINS && pct[v] >= RIVER_Q[bin + 1]) bin++;
                    rb[v] = (uint8_t)bin;  // pct is non-decreasing in v, so bin only moves up
                }
                powK(pct.data());
                for (size_t i = 0; i < N; i++) {
                    if (!rk[i]) continue;
                    float p = pct[rk[i]];
                    tSum[i] += p;
                    tCnt[i]++;
                    lSum[i] += p;
                    lCnt[i]++;
                }
            }
            for (size_t i = 0; i < N; i++) tEhs[i] = valid[i] ? (float)(tSum[i] / tCnt[i]) : 0;
            assignBuckets(tEhs, tCur, valid, bucket);
            uint8_t* tb = &turnBucket[(size_t)t * NUM_HANDS4];
            for (size_t i = 0; i < N; i++) {
                if (!valid[i]) continue;
                tb[hands[i].idx] = bucket[i];
                lW[bucket[i]] += 1;
                lE[bucket[i]] += tEhs[i];
                lC[bucket[i]] += tCur[i];
            }
        }
        std::lock_guard<std::mutex> g(mu);
        for (size_t i = 0; i < N; i++) { fSum[i] += lSum[i]; fCnt[i] += lCnt[i]; }
        for (int b = 0; b < FT_BUCKETS; b++) { tW[b] += lW[b]; tE[b] += lE[b]; tC[b] += lC[b]; }
    };
    std::vector<std::thread> th;
    for (int i = 0; i < threads; i++) th.emplace_back(worker);
    for (auto& t : th) t.join();

    std::vector<float> fEhs(N);
    std::vector<uint8_t> valid(N, 1), bucket;
    for (size_t i = 0; i < N; i++) fEhs[i] = (float)(fSum[i] / fCnt[i]);
    assignBuckets(fEhs, fCur, valid, bucket);
    double fW[FT_BUCKETS] = {0}, fE[FT_BUCKETS] = {0}, fC[FT_BUCKETS] = {0};
    int exCount[FT_BUCKETS] = {0};
    for (int b = 0; b < FT_BUCKETS; b++) { flopStats[b] = BucketStats(); turnStats[b] = BucketStats(); }
    for (size_t i = 0; i < N; i++) {
        int b = bucket[i];
        flopBucket[hands[i].idx] = (uint8_t)b;
        flopEhs[hands[i].idx] = fEhs[i];
        flopCur[hands[i].idx] = fCur[i];
        fW[b] += 1; fE[b] += fEhs[i]; fC[b] += fCur[i];
    }
    // Example hands: three spread through each bucket.
    for (size_t i = 0; i < N; i += 97) {
        size_t j = (i * 7919) % N;
        int b = bucket[j];
        if (exCount[b] < 3) flopStats[b].example[exCount[b]++] = cardsStr(hands[j].c, 4);
    }
    double tWtot = 0;
    for (int b = 0; b < FT_BUCKETS; b++) tWtot += tW[b];
    for (int b = 0; b < FT_BUCKETS; b++) {
        flopStats[b].weight = fW[b] / (double)N;
        flopStats[b].ehs = fW[b] ? fE[b] / fW[b] : 0;
        flopStats[b].cur = fW[b] ? fC[b] / fW[b] : 0;
        turnStats[b].weight = tWtot ? tW[b] / tWtot : 0;
        turnStats[b].ehs = tW[b] ? tE[b] / tW[b] : 0;
        turnStats[b].cur = tW[b] ? tC[b] / tW[b] : 0;
    }
}

static std::string cachePath(const Card* f, int power, const std::string& dir) {
    Card s[3] = {f[0], f[1], f[2]};
    std::sort(s, s + 3);
    return dir + "/abs_v4_" + cardsStr(s, 3) + "_k" + std::to_string(power) + ".bin";
}

void Abstraction::saveCache(const std::string& dir) const {
    FILE* fp = fopen(cachePath(flop, power, dir).c_str(), "wb");
    if (!fp) return;
    fwrite(flopBucket.data(), 1, flopBucket.size(), fp);
    fwrite(turnBucket.data(), 1, turnBucket.size(), fp);
    fwrite(riverBin.data(), 1, riverBin.size(), fp);
    fwrite(flopEhs.data(), sizeof(float), flopEhs.size(), fp);
    fwrite(flopCur.data(), sizeof(float), flopCur.size(), fp);
    for (int k = 0; k < 2; k++)
        for (int b = 0; b < FT_BUCKETS; b++) {
            const BucketStats& s = k ? turnStats[b] : flopStats[b];
            double v[3] = {s.weight, s.ehs, s.cur};
            fwrite(v, sizeof(double), 3, fp);
            for (int e = 0; e < 3; e++) {
                char ex[12] = {0};
                snprintf(ex, sizeof ex, "%s", s.example[e].c_str());
                fwrite(ex, 1, 12, fp);
            }
        }
    fclose(fp);
}

bool Abstraction::loadCache(const Card* f, int opponents, const std::string& dir) {
    power = opponents < 1 ? 1 : opponents;
    FILE* fp = fopen(cachePath(f, power, dir).c_str(), "rb");
    if (!fp) return false;
    flop[0] = f[0]; flop[1] = f[1]; flop[2] = f[2];
    flopBucket.resize(NUM_HANDS4);
    turnBucket.resize((size_t)52 * NUM_HANDS4);
    riverBin.resize((size_t)52 * 52 * 7463);
    flopEhs.resize(NUM_HANDS4);
    flopCur.resize(NUM_HANDS4);
    bool ok = fread(flopBucket.data(), 1, flopBucket.size(), fp) == flopBucket.size() &&
              fread(turnBucket.data(), 1, turnBucket.size(), fp) == turnBucket.size() &&
              fread(riverBin.data(), 1, riverBin.size(), fp) == riverBin.size() &&
              fread(flopEhs.data(), sizeof(float), flopEhs.size(), fp) == flopEhs.size() &&
              fread(flopCur.data(), sizeof(float), flopCur.size(), fp) == flopCur.size();
    for (int k = 0; ok && k < 2; k++)
        for (int b = 0; ok && b < FT_BUCKETS; b++) {
            BucketStats& s = k ? turnStats[b] : flopStats[b];
            double v[3];
            ok = fread(v, sizeof(double), 3, fp) == 3;
            s.weight = v[0]; s.ehs = v[1]; s.cur = v[2];
            for (int e = 0; ok && e < 3; e++) {
                char ex[12];
                ok = fread(ex, 1, 12, fp) == 12;
                ex[11] = 0;
                s.example[e] = ex;
            }
        }
    fclose(fp);
    return ok;
}

}  // namespace sg
