#include "library.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace sg {

const char* algoVersion(const std::string& kind) {
    if (kind == "solve") return ALGO_SOLVE;
    if (kind == "bj-ev") return ALGO_BJ_EV;
    if (kind == "hand-rank") return ALGO_HAND_RANK;
    if (kind == "bj-ev-hit") return ALGO_BJ_EV_HIT;
    if (kind == "bj-ev-showdown") return ALGO_BJ_SHOWDOWN;
    if (kind == "bj-check") return ALGO_BJ_CHECK;
    if (kind == "bj-showdown-policy") return ALGO_BJ_SHOWDOWN_POLICY;
    if (kind == "bj-ev-showdown-solved") return ALGO_BJ_SHOWDOWN_SOLVED;
    if (kind == "bj-ev-showdown-solved-hit") return ALGO_BJ_SHOWDOWN_SOLVED_HIT;
    return "";
}

bool fileHash(const std::string& path, std::string& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint64_t h = 0xcbf29ce484222325ULL;
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        for (size_t i = 0; i < n; i++) { h ^= buf[i]; h *= 0x100000001b3ULL; }
    bool ok = !ferror(f);
    fclose(f);
    char s[40];
    snprintf(s, sizeof s, "fnv1a64:%016llx", (unsigned long long)h);
    out = s;
    return ok;
}

static const int PERMS[24][4] = {
    {0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 2, 3, 1}, {0, 3, 1, 2}, {0, 3, 2, 1}, {1, 0, 2, 3}, {1, 0, 3, 2},
    {1, 2, 0, 3}, {1, 2, 3, 0}, {1, 3, 0, 2}, {1, 3, 2, 0}, {2, 0, 1, 3}, {2, 0, 3, 1}, {2, 1, 0, 3}, {2, 1, 3, 0},
    {2, 3, 0, 1}, {2, 3, 1, 0}, {3, 0, 1, 2}, {3, 0, 2, 1}, {3, 1, 0, 2}, {3, 1, 2, 0}, {3, 2, 0, 1}, {3, 2, 1, 0}};

static inline void sort3(Card* c) {
    if (c[0] > c[1]) std::swap(c[0], c[1]);
    if (c[1] > c[2]) std::swap(c[1], c[2]);
    if (c[0] > c[1]) std::swap(c[0], c[1]);
}

void canonicalFlop(const Card* flop, Card* out) {
    bool first = true;
    for (const int* perm : PERMS) {
        Card c[3] = {mapSuit(flop[0], perm), mapSuit(flop[1], perm), mapSuit(flop[2], perm)};
        sort3(c);
        if (first || std::lexicographical_compare(c, c + 3, out, out + 3)) { out[0] = c[0]; out[1] = c[1]; out[2] = c[2]; }
        first = false;
    }
}

bool suitMapBetween(const Card* from, const Card* to, int perm[4]) {
    Card want[3] = {to[0], to[1], to[2]};
    sort3(want);
    for (const int* p : PERMS) {
        Card c[3] = {mapSuit(from[0], p), mapSuit(from[1], p), mapSuit(from[2], p)};
        sort3(c);
        if (c[0] == want[0] && c[1] == want[1] && c[2] == want[2]) {
            for (int i = 0; i < 4; i++) perm[i] = p[i];
            return true;
        }
    }
    return false;
}

bool Library::open(const std::string& d, std::string* err) {
    dir = d;
    entries.clear();
    std::ifstream f(d + "/manifest.json");
    if (!f) { if (err) *err = "no manifest.json in " + d; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    JVal root;
    std::string perr;
    if (!parseJson(ss.str(), root, &perr)) { if (err) *err = d + "/manifest.json: " + perr; return false; }
    format = (int)root.number("format", 0);
    if (format != 1) { if (err) *err = d + "/manifest.json: format " + root.text("format", "?") + " is not supported (this build reads format 1)"; return false; }
    const JVal* list = root.get("entries");
    if (!list || list->type != JVal::ARR) { if (err) *err = d + "/manifest.json: no \"entries\" list"; return false; }
    for (const JVal& j : list->arr) {
        LibEntry e;
        e.id = j.text("id");
        e.kind = j.text("kind");
        e.file = j.text("file");
        e.rules = j.text("rules_version");
        e.algo = j.text("algo_version");
        e.date = j.text("date");
        e.commit = j.text("code_commit");
        e.generatedBy = j.text("generated_by");
        e.hash = j.text("hash");
        if (const JVal* p = j.get("params")) e.params = *p;
        if (const JVal* a = j.get("accuracy")) e.accuracy = *a;
        if (const JVal* dep = j.get("depends"))
            for (auto& kv : dep->obj) e.depends.emplace_back(kv.first, kv.second.str);
        if (e.id.empty() || e.kind.empty() || e.file.empty()) { if (err) *err = d + "/manifest.json: an entry is missing id, kind or file"; return false; }
        // Entries never reach outside the repository the library sits in.
        if (e.file[0] == '/' || e.file.find("../..") != std::string::npos) { if (err) *err = "entry " + e.id + ": bad file path"; return false; }
        entries.push_back(e);
    }
    return true;
}

std::string Library::problem(const LibEntry& e) const {
    if (e.rules != RULES_VERSION) return "built for rules " + e.rules + ", this build plays " + RULES_VERSION;
    const std::string algo = algoVersion(e.kind);
    if (algo.empty()) return "unknown kind '" + e.kind + "'";
    if (e.algo != algo) return "built by algorithm " + e.algo + ", current is " + algo;
    std::string h;
    if (!fileHash(path(e), h)) return "file " + e.file + " is missing";
    if (h != e.hash) return "file " + e.file + " does not match its recorded hash";
    for (auto& d : e.depends) {
        if (!fileHash(dir + "/" + d.first, h)) return "depends on " + d.first + ", which is missing";
        if (h != d.second) return "depends on " + d.first + ", which has changed since the entry was built";
    }
    return "";
}

const LibEntry* Library::find(const std::string& kind, const std::vector<std::pair<std::string, std::string>>& want,
                              std::string* skipped) const {
    for (const LibEntry& e : entries) {
        if (e.kind != kind) continue;
        bool match = true;
        for (auto& kv : want) if (e.params.text(kv.first, "\x01") != kv.second) match = false;
        if (!match) continue;
        std::string why = problem(e);
        if (why.empty()) return &e;
        if (skipped) *skipped += "  skipped library entry " + e.id + ": " + why + "\n";
    }
    return nullptr;
}

static bool sameTree(const TreeConfig& a, const TreeConfig& b) {
    if (a.players != b.players || std::fabs(a.ante - b.ante) > 1e-9 || std::fabs(a.stack - b.stack) > 1e-9 ||
        std::fabs(a.raiseSize - b.raiseSize) > 1e-9)
        return false;
    for (int s = 0; s < 3; s++) {
        if (a.maxAggression[s] != b.maxAggression[s] || a.betSizes[s].size() != b.betSizes[s].size()) return false;
        for (size_t i = 0; i < a.betSizes[s].size(); i++) if (std::fabs(a.betSizes[s][i] - b.betSizes[s][i]) > 1e-9) return false;
    }
    return true;
}

const LibEntry* Library::findSolve(const SolveSpec& want, int perm[4], std::string* skipped) const {
    for (const LibEntry& e : entries) {
        if (e.kind != "solve") continue;
        SolveSpec have;
        // The file header is the authority on what was solved; the manifest params are for people.
        if (!Engine::loadSpec(path(e), have)) {
            if (skipped) *skipped += "  skipped library entry " + e.id + ": file " + e.file + " is missing or not a solve\n";
            continue;
        }
        if (have.game != want.game || have.pineMode != want.pineMode || !(have.side == want.side) || !sameTree(have.tree, want.tree)) continue;
        if (have.game == PLOJACK && have.bjButtonFirst != want.bjButtonFirst) continue;
        if (!suitMapBetween(want.flop, have.flop, perm)) continue;
        std::string why = problem(e);
        if (why.empty()) return &e;
        if (skipped) *skipped += "  skipped library entry " + e.id + ": " + why + "\n";
    }
    return nullptr;
}

FlopTexture flopTexture(const Card* flop) {
    FlopTexture t;
    int r[3] = {rankOf(flop[0]), rankOf(flop[1]), rankOf(flop[2])};
    std::sort(r, r + 3);
    t.lo = r[0]; t.mid = r[1]; t.hi = r[2];
    unsigned suitMask = 0, rankMask = 0;
    for (int i = 0; i < 3; i++) { suitMask |= 1u << suitOf(flop[i]); rankMask |= 1u << r[i]; }
    t.suits = __builtin_popcount(suitMask);
    t.ranks = __builtin_popcount(rankMask);
    // Straights as rank masks with the ace also low: A2345 is {12,0,1,2,3}.
    for (int low = -1; low <= 8; low++) {
        unsigned w = 0;
        for (int k = 0; k < 5; k++) w |= 1u << (low + k < 0 ? 12 : low + k);
        const int in = __builtin_popcount(w & rankMask);
        t.two += in >= 2;
        t.three += in >= 3;
    }
    return t;
}

std::string describeTexture(const FlopTexture& t) {
    static const char* RANK_NAME[13] = {"deuce", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "jack", "queen", "king", "ace"};
    std::string s = t.suits == 3 ? "rainbow" : t.suits == 2 ? "two-tone" : "monotone";
    s += t.ranks == 3 ? ", unpaired" : t.ranks == 2 ? ", paired" : ", trips";
    s += std::string(", ") + RANK_NAME[t.hi] + " high";
    s += t.three ? ", three to a straight" : t.two >= 3 ? ", connected" : t.two ? ", loosely connected" : ", unconnected";
    return s;
}

double textureDistance(const FlopTexture& a, const FlopTexture& b) {
    if (a.suits != b.suits || a.ranks != b.ranks) return -1;
    return 3.0 * std::abs(a.three - b.three) + 1.5 * std::abs(a.two - b.two) +
           0.5 * (std::abs(a.hi - b.hi) + std::abs(a.mid - b.mid) + std::abs(a.lo - b.lo)) + ((a.hi == 12) != (b.hi == 12) ? 2.0 : 0.0);
}

std::vector<const LibEntry*> Library::similarSolves(const SolveSpec& want, int k) const {
    const FlopTexture wt = flopTexture(want.flop);
    std::vector<std::pair<double, const LibEntry*>> found;
    for (const LibEntry& e : entries) {
        if (e.kind != "solve") continue;
        SolveSpec have;
        if (!Engine::loadSpec(path(e), have)) continue;
        if (have.game != want.game || have.pineMode != want.pineMode || !(have.side == want.side) || !sameTree(have.tree, want.tree)) continue;
        if (have.game == PLOJACK && have.bjButtonFirst != want.bjButtonFirst) continue;
        const double d = textureDistance(wt, flopTexture(have.flop));
        if (d < 0 || !problem(e).empty()) continue;
        found.push_back({d, &e});
    }
    std::stable_sort(found.begin(), found.end(), [](const std::pair<double, const LibEntry*>& x, const std::pair<double, const LibEntry*>& y) { return x.first < y.first; });
    std::vector<const LibEntry*> out;
    for (size_t i = 0; i < found.size() && (int)i < k; i++) out.push_back(found[i].second);
    return out;
}

bool readBjEvTsv(const std::string& path, std::vector<BJActionValues>& byPlayers, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    byPlayers.assign(BJ_MAX_PLAYERS + 1, BJActionValues());
    std::string line;
    std::getline(f, line);
    if (line.rfind("players\tseat\tpat\tone\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit", 0) != 0) {
        if (err) *err = path + ": not a bj-ev table";
        return false;
    }
    int lineNo = 1;
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        int n, seat, pat, one, soft, total;
        double deals, evS, evH, gap, se, chart;
        if (sscanf(line.c_str(), "%d\t%d\t%d\t%d\t%d\t%d\t%lf\t%lf\t%lf\t%lf\t%lf\t%lf", &n, &seat, &pat, &one, &soft, &total, &deals,
                   &evS, &evH, &gap, &se, &chart) != 12 ||
            n < 2 || n > BJ_MAX_PLAYERS || seat < 1 || seat > n || pat < 0 || one < 0 || pat + one > seat - 1 || soft < 0 || soft > 1 ||
            total < 4 || total > 20 || deals < 1) {
            if (err) *err = path + ": bad row at line " + std::to_string(lineNo);
            return false;
        }
        BJActionValues& v = byPlayers[(size_t)n];
        if (v.cell.empty()) { v.cell.assign((size_t)BJActionValues::CELLS, BJActionCell()); v.players = n; }
        BJActionCell& c = v.cell[(size_t)BJActionValues::index(seat - 1, pat, one, soft != 0, total)];
        c.n = deals;
        c.stand = evS * deals;
        c.hit = evH * deals;
        // Rebuild the second moment so gapSE() returns the stored standard error.
        const double m = evH - evS;
        c.diff2 = deals * (se * se * deals + m * m);
        c.polHit = chart * deals;
    }
    return true;
}

bool readBjAfterHitTsv(const std::string& path, std::vector<BJAfterHitValues>& byPlayers, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    byPlayers.assign(BJ_MAX_PLAYERS + 1, BJAfterHitValues());
    std::string line;
    std::getline(f, line);
    if (line.rfind("players\tseat\tpat\tone\tdrawn\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit", 0) != 0) {
        if (err) *err = path + ": not an after-a-card hit/stand table";
        return false;
    }
    int lineNo = 1;
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        int n, seat, pat, one, drawn, soft, total;
        double deals, evS, evH, gap, se, chart;
        if (sscanf(line.c_str(), "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%lf\t%lf\t%lf\t%lf\t%lf\t%lf", &n, &seat, &pat, &one, &drawn, &soft, &total,
                   &deals, &evS, &evH, &gap, &se, &chart) != 13 ||
            n < 2 || n > BJ_MAX_PLAYERS || seat < 1 || seat > n || pat < 0 || one < 0 || pat + one > seat - 1 || drawn < 1 ||
            drawn > BJAfterHitValues::DRAWN || soft < 0 || soft > 1 || total < 4 || total > 20 || deals < 1) {
            if (err) *err = path + ": bad row at line " + std::to_string(lineNo);
            return false;
        }
        BJAfterHitValues& v = byPlayers[(size_t)n];
        if (v.cell.empty()) { v.cell.assign((size_t)BJAfterHitValues::CELLS, BJActionCell()); v.players = n; }
        BJActionCell& c = v.cell[(size_t)BJAfterHitValues::index(seat - 1, pat, one, drawn, soft != 0, total)];
        c.n = deals;
        c.stand = evS * deals;
        c.hit = evH * deals;
        const double m = evH - evS;
        c.diff2 = deals * (se * se * deals + m * m);  // so gapSE() returns the stored standard error
        c.polHit = chart * deals;
    }
    return true;
}

bool readBjShowdownTsv(const std::string& path, BJShowdownTable& out, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    out = BJShowdownTable();
    std::string line;
    std::getline(f, line);
    if (line.rfind("line\tplayers\tseat\tpat\tone\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit", 0) != 0) {
        if (err) *err = path + ": not a showdown hit/stand table";
        return false;
    }
    int lineNo = 1;
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        char which[16];
        int n, seat, pat, one, soft, total;
        double deals, evS, evH, gap, se, chart;
        const bool parsed = sscanf(line.c_str(), "%15[a-z]\t%d\t%d\t%d\t%d\t%d\t%d\t%lf\t%lf\t%lf\t%lf\t%lf\t%lf", which, &n, &seat, &pat, &one, &soft,
                                   &total, &deals, &evS, &evH, &gap, &se, &chart) == 13;
        const int l = !parsed ? -1 : strcmp(which, "checked") == 0 ? 0 : strcmp(which, "bet") == 0 ? 1 : -1;
        if (l < 0 || n < 2 || n > BJ_MAX_PLAYERS || seat < 1 || seat > n || pat < 0 || one < 0 || pat + one > seat - 1 || soft < 0 || soft > 1 ||
            total < 4 || total > 20 || deals < 1) {
            if (err) *err = path + ": bad row at line " + std::to_string(lineNo);
            return false;
        }
        BJActionValues& v = out.v[l][n];
        if (v.cell.empty()) { v.cell.assign((size_t)BJActionValues::CELLS, BJActionCell()); v.players = n; }
        BJActionCell& c = v.cell[(size_t)BJActionValues::index(seat - 1, pat, one, soft != 0, total)];
        c.n = deals;
        c.stand = evS * deals;
        c.hit = evH * deals;
        const double m = evH - evS;
        c.diff2 = deals * (se * se * deals + m * m);  // so gapSE() returns the stored standard error
        c.polHit = chart * deals;
    }
    return true;
}

bool readBjShowdownHitTsv(const std::string& path, BJShowdownHitTable& out, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    out = BJShowdownHitTable();
    std::string line;
    std::getline(f, line);
    if (line != "line\tplayers\tseat\tpat\tone\tdrawn\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit") {
        if (err) *err = path + ": not a showdown hit/stand table for hands that took a card";
        return false;
    }
    int lineNo = 1;
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        char which[16], extra;
        int n, seat, pat, one, drawn, soft, total;
        double deals, evS, evH, gap, se, chart;
        const bool parsed = sscanf(line.c_str(), "%15[a-z]\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%lf\t%lf\t%lf\t%lf\t%lf\t%lf%c", which, &n, &seat, &pat, &one,
                                   &drawn, &soft, &total, &deals, &evS, &evH, &gap, &se, &chart, &extra) == 14;
        const int l = !parsed ? -1 : strcmp(which, "checked") == 0 ? 0 : strcmp(which, "bet") == 0 ? 1 : -1;
        if (l < 0 || n < 2 || n > BJ_MAX_PLAYERS || seat < 1 || seat > n || pat < 0 || one < 0 || pat + one > seat - 1 || drawn < 1 ||
            drawn > BJAfterHitValues::DRAWN || soft < 0 || soft > 1 || total < 4 || total > 20 || deals < 1 || chart < 0 || chart > 1) {
            if (err) *err = path + ": bad row at line " + std::to_string(lineNo);
            return false;
        }
        BJAfterHitValues& v = out.v[l][n];
        if (v.cell.empty()) { v.cell.assign((size_t)BJAfterHitValues::CELLS, BJActionCell()); v.players = n; }
        BJActionCell& c = v.cell[(size_t)BJAfterHitValues::index(seat - 1, pat, one, drawn, soft != 0, total)];
        c.n = deals;
        c.stand = evS * deals;
        c.hit = evH * deals;
        const double m = evH - evS;
        c.diff2 = deals * (se * se * deals + m * m);  // so gapSE() returns the stored standard error
        c.polHit = chart * deals;
    }
    return true;
}

static const char* const BJ_CHECK_HEADER = "players\tseat\tdeals\tsolved\tbest_responder\tgain\tnoise";

std::string bjCheckTsv(const std::vector<BJCheckRow>& rows) {
    std::string out = std::string(BJ_CHECK_HEADER) + "\n";
    char line[160];
    for (const BJCheckRow& r : rows) {
        snprintf(line, sizeof line, "%d\t%d\t%.0f\t%.6f\t%.6f\t%.6f\t%.6f\n", r.players, r.seat, r.deals, r.solved, r.best, r.gain(), r.noise);
        out += line;
    }
    return out;
}

bool readBjCheckTsv(const std::string& path, std::vector<BJCheckRow>& rows, std::string* err) {
    std::ifstream f(path);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    rows.clear();
    std::string line;
    std::getline(f, line);
    if (line != BJ_CHECK_HEADER) {
        if (err) *err = path + ": not a hit/stand chart check";
        return false;
    }
    int lineNo = 1;
    unsigned seen[BJ_MAX_PLAYERS + 1] = {0};  // bit s - 1 set once seat s of that table size was read
    while (std::getline(f, line)) {
        lineNo++;
        if (line.empty()) continue;
        BJCheckRow r;
        double gain;
        char extra;
        const bool parsed = sscanf(line.c_str(), "%d\t%d\t%lf\t%lf\t%lf\t%lf\t%lf%c", &r.players, &r.seat, &r.deals, &r.solved, &r.best, &gain, &r.noise, &extra) == 7;
        if (!parsed || r.players < 2 || r.players > BJ_MAX_PLAYERS || r.seat < 1 || r.seat > r.players || r.deals < 1 || r.solved < 0 || r.solved > 1 ||
            r.best < 0 || r.best > 1 || r.noise < 0 || std::fabs(gain - r.gain()) > 2e-6 || (seen[r.players] >> (r.seat - 1) & 1)) {
            if (err) *err = path + ": bad row at line " + std::to_string(lineNo);
            return false;
        }
        seen[r.players] |= 1u << (r.seat - 1);
        rows.push_back(r);
    }
    for (int n = 2; n <= BJ_MAX_PLAYERS; n++)
        if (seen[n] && seen[n] != (1u << n) - 1) {
            if (err) *err = path + ": the " + std::to_string(n) + "-player check does not list every seat";
            return false;
        }
    if (rows.empty()) { if (err) *err = path + ": no rows"; return false; }
    return true;
}

bool bjCheckWorst(const std::vector<BJCheckRow>& rows, int players, double& worst, double& noise) {
    bool any = false;
    worst = noise = 0;
    for (const BJCheckRow& r : rows) {
        if (r.players != players) continue;
        any = true;
        worst = std::max(worst, r.gain());
        noise = std::max(noise, r.noise);
    }
    return any;
}

// One line on how good the chart itself is at a table size, from the library's best-response check
// of it.  Empty when the library has no usable check: the line is a bonus, never a reason to fail.
std::string chartCheckLine(const Library* lib, int n) {
    const LibEntry* e = lib ? lib->find("bj-check", {{"players", std::to_string(n)}}) : nullptr;
    std::vector<BJCheckRow> rows;
    double worst, noise;
    if (!e || !readBjCheckTsv(lib->path(*e), rows, nullptr) || !bjCheckWorst(rows, n, worst, noise)) return "";
    char line[320];
    snprintf(line, sizeof line, "  The chart itself: a player re-trained against it gained no more than %.2f%% of the half in any seat (the check's own noise\n"
             "  is about +/- %.2f%%; library entry %s, %s deals).\n", 100 * worst, 100 * noise, e->id.c_str(), e->params.text("deals").c_str());
    return line;
}

}  // namespace sg
