// Reference-library checks, run as part of `sgs selftest`: the manifest reader, staleness rules,
// suit relabelling, and the shipped library itself (every entry must be usable, and a sample of
// its numbers must match a fresh computation).
#include "library.h"
#include "handrank.h"
#include <cmath>
#include <cstdio>
#include <memory>
#include <cstdlib>
#include <fstream>
#include <set>
#include <unistd.h>

namespace sg {

static int libFailures = 0;
#define LCHECK(cond, ...) do { if (!(cond)) { libFailures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void writeFile(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
}

static std::string manifestFor(const std::string& rules, const std::string& algo, const std::string& hash, const std::string& depHash) {
    return "{\"format\": 1, \"entries\": [{\"id\": \"t1\", \"kind\": \"bj-ev\", \"file\": \"t1.tsv\", \"rules_version\": \"" + rules +
           "\", \"algo_version\": \"" + algo + "\", \"hash\": \"" + hash + "\", \"date\": \"2026-01-01\", \"code_commit\": \"abc\",\n"
           " \"generated_by\": \"a \\\"quoted\\\" command\", \"params\": {\"players\": 3, \"deals\": 1000},\n"
           " \"accuracy\": {\"x\": 0.25}, \"depends\": {\"dep.bin\": \"" + depHash + "\"}}]}";
}

static void testJsonAndManifest() {
    printf("[14] library manifest: reading, hashes, staleness\n");
    JVal v;
    std::string err;
    LCHECK(parseJson("{\"a\": [1, 2.5, -3e2], \"b\": {\"c\": \"x\\ny\\u0041\"}, \"d\": true, \"e\": null}", v, &err), "valid JSON: %s", err.c_str());
    LCHECK(v.get("a") && v.get("a")->arr.size() == 3 && v.get("a")->arr[2].num == -300, "array of numbers");
    LCHECK(v.get("b") && v.get("b")->text("c") == "x\nyA", "string escapes");
    LCHECK(v.text("d") == "true" && v.text("missing", "dflt") == "dflt" && v.number("missing", 7) == 7, "defaults");
    for (const char* bad : {"{\"a\" 1}", "{\"a\": 1,}", "[1, 2", "{\"a\": \"x}", "{} extra", "", "{\"a\": tru}"})
        LCHECK(!parseJson(bad, v, &err) && !err.empty(), "malformed JSON accepted: %s", bad);

    char tmpl[] = "/tmp/sgs-libtest-XXXXXX";
    const char* made = mkdtemp(tmpl);
    LCHECK(made != nullptr, "cannot create a temporary folder");
    if (!made) return;
    const std::string dir = made;
    writeFile(dir + "/empty", "");
    writeFile(dir + "/a", "a");
    std::string h;
    // Published FNV-1a 64 test vectors.
    LCHECK(fileHash(dir + "/empty", h) && h == "fnv1a64:cbf29ce484222325", "hash of nothing: %s", h.c_str());
    LCHECK(fileHash(dir + "/a", h) && h == "fnv1a64:af63dc4c8601ec8c", "hash of \"a\": %s", h.c_str());
    LCHECK(!fileHash(dir + "/nope", h), "a missing file has no hash");

    writeFile(dir + "/t1.tsv", "table\n");
    writeFile(dir + "/dep.bin", "policy v1");
    std::string fh, dh;
    fileHash(dir + "/t1.tsv", fh);
    fileHash(dir + "/dep.bin", dh);
    Library lib;
    LCHECK(!lib.open(dir, &err) && err.find("no manifest") != std::string::npos, "missing manifest must fail (%s)", err.c_str());
    writeFile(dir + "/manifest.json", "{\"format\": 2, \"entries\": []}");
    LCHECK(!lib.open(dir, &err) && err.find("format") != std::string::npos, "unknown format must fail (%s)", err.c_str());
    writeFile(dir + "/manifest.json", "{\"format\": 1, \"entries\": [");
    LCHECK(!lib.open(dir, &err) && err.find("line") != std::string::npos, "broken manifest must fail with a line number (%s)", err.c_str());

    auto reason = [&](const std::string& rules, const std::string& algo, const std::string& hash, const std::string& dep) {
        writeFile(dir + "/manifest.json", manifestFor(rules, algo, hash, dep));
        Library l;
        std::string e;
        if (!l.open(dir, &e) || l.entries.size() != 1) return "open failed: " + e;
        return l.problem(l.entries[0]);
    };
    LCHECK(reason(RULES_VERSION, ALGO_BJ_EV, fh, dh).empty(), "a current entry is usable: %s", reason(RULES_VERSION, ALGO_BJ_EV, fh, dh).c_str());
    LCHECK(reason("house-0", ALGO_BJ_EV, fh, dh).find("rules") != std::string::npos, "old rules version must be stale");
    LCHECK(reason(RULES_VERSION, "bj-ev-0", fh, dh).find("algorithm") != std::string::npos, "old algorithm version must be stale");
    LCHECK(reason(RULES_VERSION, ALGO_BJ_EV, "fnv1a64:0000000000000000", dh).find("hash") != std::string::npos, "a changed file must be stale");
    writeFile(dir + "/dep.bin", "policy v2");
    LCHECK(reason(RULES_VERSION, ALGO_BJ_EV, fh, dh).find("changed since") != std::string::npos, "a changed dependency must be stale");
    unlink((dir + "/dep.bin").c_str());
    LCHECK(reason(RULES_VERSION, ALGO_BJ_EV, fh, dh).find("missing") != std::string::npos, "a missing dependency must be stale");
    writeFile(dir + "/dep.bin", "policy v1");

    writeFile(dir + "/manifest.json", manifestFor(RULES_VERSION, ALGO_BJ_EV, fh, dh));
    LCHECK(lib.open(dir, &err), "open: %s", err.c_str());
    std::string skipped;
    LCHECK(lib.find("bj-ev", {{"players", "3"}}, &skipped) != nullptr, "find by parameter");
    LCHECK(lib.find("bj-ev", {{"players", "4"}}, &skipped) == nullptr && lib.find("solve", {}, &skipped) == nullptr, "no match for other parameters or kinds");
    LCHECK(lib.entries[0].generatedBy == "a \"quoted\" command" && lib.entries[0].accuracy.number("x", 0) == 0.25, "fields survive the round trip");
    writeFile(dir + "/t1.tsv", "tampered\n");
    skipped.clear();
    LCHECK(lib.find("bj-ev", {{"players", "3"}}, &skipped) == nullptr && skipped.find("t1") != std::string::npos, "a stale match is skipped and reported");
    for (const char* f : {"/empty", "/a", "/t1.tsv", "/dep.bin", "/manifest.json"}) unlink((dir + f).c_str());
    rmdir(dir.c_str());
}

static void testSuitMaps() {
    printf("[15] suit relabelling of flops\n");
    std::set<uint32_t> classes;
    int bad = 0;
    Rng rng(5);
    for (int a = 0; a < 52; a++) for (int b = a + 1; b < 52; b++) for (int c = b + 1; c < 52; c++) {
        Card f[3] = {(Card)a, (Card)b, (Card)c}, canon[3], again[3];
        canonicalFlop(f, canon);
        classes.insert((uint32_t)canon[0] << 16 | (uint32_t)canon[1] << 8 | canon[2]);
        canonicalFlop(canon, again);
        if (again[0] != canon[0] || again[1] != canon[1] || again[2] != canon[2]) bad++;
        // The map to the canonical flop must really carry one onto the other.
        int perm[4];
        if (!suitMapBetween(f, canon, perm)) { bad++; continue; }
        std::set<int> img = {mapSuit(f[0], perm), mapSuit(f[1], perm), mapSuit(f[2], perm)};
        if (img != std::set<int>{canon[0], canon[1], canon[2]}) bad++;
        std::set<int> suits = {perm[0], perm[1], perm[2], perm[3]};
        if (suits.size() != 4) bad++;
    }
    LCHECK(bad == 0, "%d flops broke a relabelling rule", bad);
    // 1,755 is the textbook number of distinct flops once suits are interchangeable.
    LCHECK(classes.size() == 1755, "%zu distinct flops up to suits, want 1755", classes.size());
    auto flop = [](const char* s) { std::vector<Card> c; parseCards(s, c); return c; };
    int perm[4];
    LCHECK(suitMapBetween(flop("Ts9s2d").data(), flop("Th9h2c").data(), perm) && perm[3] == 2 && perm[1] == 0, "Ts9s2d -> Th9h2c maps spades to hearts and diamonds to clubs");
    LCHECK(!suitMapBetween(flop("Ts9s2s").data(), flop("Th9h2c").data(), perm), "a monotone flop is not a two-tone flop");
    LCHECK(!suitMapBetween(flop("Ts9d2d").data(), flop("Th9h2c").data(), perm), "which ranks share the suit matters");
    LCHECK(!suitMapBetween(flop("Js9s2d").data(), flop("Th9h2c").data(), perm), "ranks must match");
}

// The library that ships in the repo: nothing stale, lookups work, and its hit/stand numbers agree
// with a fresh, smaller measurement made right now with a different seed.
static void testShippedLibrary() {
    printf("[16] shipped reference library\n");
    Library lib;
    std::string err;
    if (!lib.open("library", &err)) { LCHECK(false, "%s (run from the repo root)", err.c_str()); return; }
    int stale = 0;
    for (const LibEntry& e : lib.entries) {
        std::string why = lib.problem(e);
        if (!why.empty()) { stale++; printf("    stale: %s: %s\n", e.id.c_str(), why.c_str()); }
    }
    LCHECK(stale == 0, "%d of %zu library entries are stale: rebuild with tools/build_library.py", stale, lib.entries.size());

    // Every stored solve must actually open: the file's own header has to describe the spot the
    // manifest says it is, the data has to decode (the packed format checks a length and a
    // checksum), and every row has to be a probability distribution.
    int solves = 0, packed = 0;
    for (const LibEntry& e : lib.entries) {
        if (e.kind != "solve") continue;
        SolveSpec spec;
        Engine eng;
        Strategy st;
        std::string why;
        const bool opened = Engine::loadSpec(lib.path(e), spec) && eng.initShape(spec, &why) && eng.load(st, lib.path(e));
        LCHECK(opened, "library solve %s does not load", e.id.c_str());
        if (!opened) continue;
        solves++;
        packed += Engine::fileFormat(lib.path(e)) == "packed";
        std::vector<Card> flop;
        LCHECK(e.params.text("game") == (spec.game == PLOJACK ? "plojack" : "plo4") && (int)e.params.number("players", 0) == spec.tree.players &&
               parseCards(e.params.text("flop"), flop) && flop.size() == 3 && flop[0] == spec.flop[0] && flop[1] == spec.flop[1] &&
               flop[2] == spec.flop[2] && (uint64_t)e.params.number("deals", 0) == st.iterations &&
               std::fabs(e.params.number("stack", 0) - spec.tree.stack) < 1e-9,
               "library solve %s: the manifest and the file header describe different spots", e.id.c_str());
        double worstSum = 0;
        uint64_t seen = 0;
        for (size_t i = 0; i < eng.tree.nodes.size(); i++) {
            const Node& nd = eng.tree.nodes[i];
            if (nd.type != DECISION) continue;
            for (int b = 0; b < eng.nb[nd.street]; b++) {
                double sum = 0;
                for (int a = 0; a < nd.nact; a++) sum += st.prob[nd.offset + (uint64_t)b * nd.nact + a];
                worstSum = std::max(worstSum, std::fabs(sum - 1));
                seen += st.rowWeight[eng.rowBase[i] + b] > 0;
            }
        }
        LCHECK(worstSum < 1e-5 && seen > 0 && st.rowWeight[0] > 0, "library solve %s: rows do not sum to one or nothing was seen", e.id.c_str());
    }
    LCHECK(solves >= 37, "only %d library solves opened", solves);
    printf("    %d stored solves open and match their manifest entries (%d in the packed format)\n", solves, packed);

    SolveSpec want;
    std::vector<Card> f;
    parseCards("Ts9s2d", f);
    for (int i = 0; i < 3; i++) want.flop[i] = f[i];
    int perm[4];
    const LibEntry* e = lib.findSolve(want, perm);
    LCHECK(e && e->id == "plo4-3p-Th9h2c", "Ts9s2d three-handed should find the Th9h2c solve (got %s)", e ? e->id.c_str() : "nothing");
    SolveSpec other = want;
    other.tree.stack = 33;
    LCHECK(lib.findSolve(other, perm) == nullptr, "a different stack depth must not match");
    other = want;
    other.tree.betSizes[0] = {0.33};
    LCHECK(lib.findSolve(other, perm) == nullptr, "different bet sizes must not match");
    other = want;
    other.game = PLOJACK;
    e = lib.findSolve(other, perm);
    LCHECK(e && e->id == "plojack-3p-Th9h2c", "the split game finds its own solve (got %s)", e ? e->id.c_str() : "nothing");

    const LibEntry* ev = lib.find("bj-ev", {{"players", "3"}});
    LCHECK(ev != nullptr, "no usable 3-player hit/stand table");
    BJPolicy pol;
    if (!ev || !pol.load("data/bj_policy.bin")) return;
    std::vector<BJActionValues> stored;
    LCHECK(readBjEvTsv(lib.path(*ev), stored, &err), "%s", err.c_str());
    if (stored.size() <= 3 || stored[3].cell.empty()) return;
    BJActionValues live;
    bjActionValues(pol, 3, 1500000, 12345, 2, live);
    int compared = 0, off = 0;
    double worst = 0;
    for (int i = 0; i < BJActionValues::CELLS; i++) {
        const BJActionCell& a = stored[3].cell[(size_t)i];
        const BJActionCell& b = live.cell[(size_t)i];
        if (a.n < 2000 || b.n < 2000) continue;
        compared++;
        const double z = std::fabs(a.gap() - b.gap()) / std::sqrt(a.gapSE() * a.gapSE() + b.gapSE() * b.gapSE() + 1e-12);
        worst = std::max(worst, z);
        if (z > 5) off++;
        if (std::fabs(a.polHit / a.n - b.polHit / b.n) > 1e-3) off++;  // the chart column is not sampled at all
    }
    LCHECK(compared > 100 && off == 0, "%d of %d stored hit/stand values disagree with a fresh measurement", off, compared);
    printf("    %zu entries usable; %d stored hit/stand situations re-measured, largest difference %.1f standard errors\n", lib.entries.size(),
           compared, worst);

    // The after-a-card table, the same way.
    const LibEntry* eh = lib.find("bj-ev-hit", {{"players", "3"}});
    LCHECK(eh != nullptr, "no usable 3-player after-a-card hit/stand table");
    if (!eh) return;
    std::vector<BJAfterHitValues> storedHit;
    LCHECK(readBjAfterHitTsv(lib.path(*eh), storedHit, &err), "%s", err.c_str());
    if (storedHit.size() <= 3 || storedHit[3].cell.empty()) return;
    BJAfterHitValues liveHit;
    bjAfterHitValues(pol, 3, 1500000, 12345, 2, liveHit);
    compared = off = 0;
    worst = 0;
    for (int i = 0; i < BJAfterHitValues::CELLS; i++) {
        const BJActionCell& a = storedHit[3].cell[(size_t)i];
        const BJActionCell& b = liveHit.cell[(size_t)i];
        if (a.n < 2000 || b.n < 2000) continue;
        compared++;
        const double z = std::fabs(a.gap() - b.gap()) / std::sqrt(a.gapSE() * a.gapSE() + b.gapSE() * b.gapSE() + 1e-12);
        worst = std::max(worst, z);
        if (z > 5) off++;
        if (std::fabs(a.polHit / a.n - b.polHit / b.n) > 1e-3) off++;
    }
    LCHECK(compared > 100 && off == 0, "%d of %d stored after-a-card values disagree with a fresh measurement", off, compared);
    printf("    %d stored after-a-card situations re-measured, largest difference %.1f standard errors\n", compared, worst);

    // Reader: a fresh-hand table is not an after-a-card table, and broken rows are refused.
    std::vector<BJAfterHitValues> junk;
    LCHECK(ev && !readBjAfterHitTsv(lib.path(*ev), junk, &err), "a fresh-hand table must not load as an after-a-card table");
    char tmpl[] = "/tmp/sgs-hit-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0) {
        const char* head = "players\tseat\tpat\tone\tdrawn\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit\n";
        auto tryRows = [&](const char* rows) {
            FILE* f = fopen(tmpl, "w");
            if (!f) return false;
            fputs(head, f);
            fputs(rows, f);
            fclose(f);
            return readBjAfterHitTsv(tmpl, junk, &err);
        };
        LCHECK(tryRows("3\t2\t1\t0\t1\t0\t15\t1000\t0.10000\t0.20000\t+0.10000\t0.01000\t1.000\n") &&
               std::fabs(junk[3].at(1, 1, 0, 1, false, 15).gap() - 0.1) < 1e-9 && std::fabs(junk[3].at(1, 1, 0, 1, false, 15).gapSE() - 0.01) < 1e-9,
               "a good row must load with its gap and standard error");
        LCHECK(!tryRows("3\t2\t1\t0\t0\t0\t15\t1000\t0.1\t0.2\t+0.1\t0.01\t1.000\n"), "drawn = 0 must be refused");
        LCHECK(!tryRows("3\t2\t2\t0\t1\t0\t15\t1000\t0.1\t0.2\t+0.1\t0.01\t1.000\n"), "more pat players than acted before must be refused");
        LCHECK(!tryRows("3\t2\t1\t0\t1\t0\t15\n"), "a short row must be refused");
        close(fd);
        unlink(tmpl);
    }
}

// Showdown hit/stand tables (`sgs bj-ev --solve ... --tsv`): the writer and the reader agree, broken
// files are refused, and the tables that ship are keyed the way the hit/stand policy is.
static void testShowdownTables() {
    printf("[27] showdown hit/stand tables\n");
    ShowdownBJ sb;
    BJState h18, h17;  // which hands does not matter, only that some cells fill
    h18.add(8 * 4);      // ten
    h18.add(6 * 4);      // eight
    h17.add(9 * 4 + 1);  // jack
    h17.add(5 * 4 + 1);  // seven
    BJPolicy pol;
    Rng rng(4);
    Card stub[24];
    for (int i = 0; i < 24; i++) stub[i] = (Card)(i * 2 + 2);
    const BJState two[2] = {h18, h17}, three[3] = {h17, h18, h17};
    for (int i = 0; i < 500; i++) {
        dealFront(stub, 24, 24, rng);
        bjMeasureDeal(pol, 2, two, stub, 24, rng, sb.values[1][2]);
        bjMeasureDeal(pol, 3, three, stub, 24, rng, sb.values[0][3]);
    }
    const std::string text = sb.tsv();
    char tmpl[] = "/tmp/sgs-showdown-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd < 0) { LCHECK(false, "cannot create a temporary file"); return; }
    auto put = [&](const std::string& t) {
        FILE* f = fopen(tmpl, "w");
        if (!f) return;
        fputs(t.c_str(), f);
        fclose(f);
    };
    BJShowdownTable back;
    std::string err;
    put(text);
    LCHECK(readBjShowdownTsv(tmpl, back, &err), "a written showdown table must read back: %s", err.c_str());
    int cells = 0, off = 0;
    for (int line = 0; line < 2; line++)
        for (int m = 2; m <= BJ_MAX_PLAYERS; m++) {
            const BJActionValues& a = sb.values[line][m];
            const BJActionValues& b = back.v[line][m];
            if (a.cell.empty()) { if (!b.cell.empty()) off++; continue; }
            if (b.cell.empty()) { off++; continue; }
            for (int i = 0; i < BJActionValues::CELLS; i++) {
                const BJActionCell& x = a.cell[(size_t)i];
                const BJActionCell& y = b.cell[(size_t)i];
                if (x.n != y.n) { off++; continue; }
                if (x.n < 1) continue;
                cells++;
                // five decimals in the file
                if (std::fabs(x.gap() - y.gap()) > 2e-5 || std::fabs(x.gapSE() - y.gapSE()) > 2e-5 || std::fabs(x.polHit / x.n - y.polHit / y.n) > 1e-3) off++;
            }
        }
    LCHECK(cells >= 3 && off == 0, "showdown table round trip: %d of %d situations changed", off, cells);
    LCHECK(back.v[0][2].cell.empty() && back.v[1][3].cell.empty(), "lines and table sizes must not leak into each other");
    const std::string head = text.substr(0, text.find('\n') + 1);
    const char* good = "bet\t3\t2\t1\t0\t0\t15\t1000\t0.10000\t0.20000\t+0.10000\t0.01000\t1.000\n";
    put(head + good);
    LCHECK(readBjShowdownTsv(tmpl, back, &err) && std::fabs(back.v[1][3].at(1, 1, 0, false, 15).gap() - 0.1) < 1e-9 &&
           std::fabs(back.v[1][3].at(1, 1, 0, false, 15).gapSE() - 0.01) < 1e-9, "a good row must load with its gap and standard error");
    put(head + "raised\t3\t2\t1\t0\t0\t15\t1000\t0.1\t0.2\t+0.1\t0.01\t1.000\n");
    LCHECK(!readBjShowdownTsv(tmpl, back, &err) && err.find("line 2") != std::string::npos, "an unknown line name must be refused with its line number (%s)", err.c_str());
    put(head + good + "bet\t3\t4\t1\t0\t0\t15\t1000\t0.1\t0.2\t+0.1\t0.01\t1.000\n");
    LCHECK(!readBjShowdownTsv(tmpl, back, &err) && err.find("line 3") != std::string::npos, "a seat beyond the players at showdown must be refused");
    put(head + "bet\t3\t2\t1\n");
    LCHECK(!readBjShowdownTsv(tmpl, back, &err), "a short row must be refused");
    put(std::string("players\tseat\tpat\tone\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit\n"));
    LCHECK(!readBjShowdownTsv(tmpl, back, &err), "a fresh-hand table must not load as a showdown table");
    LCHECK(!readBjShowdownTsv("/nonexistent/x.tsv", back, &err), "a missing file must be refused");
    // The after-a-card showdown table: its own header (with `drawn`), the same refusals.
    {
        const std::string hhead = "line\tplayers\tseat\tpat\tone\tdrawn\tsoft\ttotal\tdeals\tev_stand\tev_hit\tgap\tgap_se\tchart_hit\n";
        const std::string hgood = "bet\t3\t2\t1\t0\t2\t0\t15\t1000\t0.10000\t0.25000\t+0.15000\t0.01000\t1.000\n";
        std::unique_ptr<BJShowdownHitTable> ht(new BJShowdownHitTable());
        put(hhead + hgood + "checked\t3\t1\t0\t0\t1\t1\t17\t500\t0.3\t0.2\t-0.1\t0.02\t0.250\n");
        LCHECK(readBjShowdownHitTsv(tmpl, *ht, &err), "an after-a-card showdown table must read back: %s", err.c_str());
        const BJActionCell hc = ht->v[1][3].cell.empty() ? BJActionCell() : ht->v[1][3].at(1, 1, 0, 2, false, 15);
        LCHECK(hc.n == 1000 && std::fabs(hc.gap() - 0.15) < 1e-9 && std::fabs(hc.gapSE() - 0.01) < 1e-9 && std::fabs(hc.polHit / hc.n - 1) < 1e-9,
               "after-a-card row read back as deals %.0f, gap %.4f, se %.4f", hc.n, hc.gap(), hc.gapSE());
        LCHECK(!ht->v[0][3].cell.empty() && ht->v[0][3].at(0, 0, 0, 1, true, 17).n == 500 && ht->v[1][2].cell.empty(), "rows must land under their own line and player count");
        put(hhead + "bet\t3\t2\t1\t0\t4\t0\t15\t1000\t0.1\t0.25\t+0.15\t0.01\t1.000\n");
        LCHECK(!readBjShowdownHitTsv(tmpl, *ht, &err) && err.find("line 2") != std::string::npos, "more cards taken than the table groups must be refused (%s)", err.c_str());
        put(hhead + "bet\t3\t2\t1\t0\t0\t0\t15\t1000\t0.1\t0.25\t+0.15\t0.01\t1.000\n");
        LCHECK(!readBjShowdownHitTsv(tmpl, *ht, &err), "a row for a hand that took no card must be refused");
        put(hhead + "folded\t3\t2\t1\t0\t1\t0\t15\t1000\t0.1\t0.25\t+0.15\t0.01\t1.000\n");
        LCHECK(!readBjShowdownHitTsv(tmpl, *ht, &err), "an unknown line name must be refused");
        put(hhead + hgood.substr(0, hgood.size() - 1) + "\textra\n");
        LCHECK(!readBjShowdownHitTsv(tmpl, *ht, &err), "a row with an extra column must be refused");
        put(head + good);
        LCHECK(!readBjShowdownHitTsv(tmpl, *ht, &err), "a fresh-hand showdown table must not load as an after-a-card table");
        put(hhead + hgood);
        LCHECK(!readBjShowdownTsv(tmpl, back, &err), "an after-a-card table must not load as a fresh-hand showdown table");
    }
    close(fd);
    unlink(tmpl);

    // Shipped tables: the chart column is not sampled, so every row must show exactly what the
    // policy does for (players at showdown, seat, pat, one-card, soft, total).  A row filed under
    // the wrong line, seat or table size would not.
    Library lib;
    if (!lib.open("library", &err) || !pol.load("data/bj_policy.bin")) return;
    int tables = 0, rows = 0, wrong = 0;
    for (const LibEntry& e : lib.entries) {
        if (e.kind != "bj-ev-showdown" || !lib.problem(e).empty()) continue;
        BJShowdownTable t;
        LCHECK(readBjShowdownTsv(lib.path(e), t, &err), "%s: %s", e.id.c_str(), err.c_str());
        const int dealt = (int)e.params.number("players", 0);
        tables++;
        for (int line = 0; line < 2; line++)
            for (int m = 2; m <= BJ_MAX_PLAYERS; m++) {
                const BJActionValues& v = t.v[line][m];
                if (v.cell.empty()) continue;
                if (m > dealt || (line == 0 && m != dealt)) wrong++;  // nobody folds in a pot nobody bet into
                for (int seat = 0; seat < m; seat++)
                    for (int pat = 0; pat <= seat; pat++)
                        for (int one = 0; pat + one <= seat; one++)
                            for (int soft = 0; soft < 2; soft++)
                                for (int total = 4; total <= 20; total++) {
                                    const BJActionCell& c = v.at(seat, pat, one, soft != 0, total);
                                    if (c.n < 1) continue;
                                    rows++;
                                    const double want = pol.hitProb(BJPolicy::key(m, seat, pat, one, 0, soft != 0, total), soft != 0, total);
                                    if (std::fabs(c.polHit / c.n - want) > 6e-4) wrong++;  // three decimals in the file
                                }
            }
    }
    // The tables measured on the re-solved showdown charts: the same rule, against the chart for the
    // row's own line (nobody bet / bets went in) from the policy file the entry was measured with.
    int solvedTables = 0, solvedRows = 0, solvedWrong = 0;
    for (const LibEntry& e : lib.entries) {
        if (e.kind != "bj-ev-showdown-solved" || !lib.problem(e).empty()) continue;
        const LibEntry* pe = lib.find("bj-showdown-policy", {{"players", e.params.text("players")}});
        std::unique_ptr<BJLinePolicy> lp(new BJLinePolicy());
        LCHECK(pe && e.params.text("policy") == "library/" + pe->file && lp->load(lib.path(*pe)), "%s: its showdown policy must be a usable library entry that loads", e.id.c_str());
        if (!pe) continue;
        bool depends = false;
        for (auto& d : e.depends) depends = depends || d.first == pe->file;
        LCHECK(depends, "%s must go stale when %s changes", e.id.c_str(), pe->file.c_str());
        BJShowdownTable t;
        LCHECK(readBjShowdownTsv(lib.path(e), t, &err), "%s: %s", e.id.c_str(), err.c_str());
        const int dealt = (int)e.params.number("players", 0);
        solvedTables++;
        for (int line = 0; line < 2; line++)
            for (int m = 2; m <= BJ_MAX_PLAYERS; m++) {
                const BJActionValues& v = t.v[line][m];
                if (v.cell.empty()) continue;
                if (m > dealt || (line == 0 && m != dealt)) solvedWrong++;
                for (int seat = 0; seat < m; seat++)
                    for (int pat = 0; pat <= seat; pat++)
                        for (int one = 0; pat + one <= seat; one++)
                            for (int soft = 0; soft < 2; soft++)
                                for (int total = 4; total <= 20; total++) {
                                    const BJActionCell& c = v.at(seat, pat, one, soft != 0, total);
                                    if (c.n < 1) continue;
                                    solvedRows++;
                                    const double want = lp->line[line].hitProb(BJPolicy::key(m, seat, pat, one, 0, soft != 0, total), soft != 0, total);
                                    if (std::fabs(c.polHit / c.n - want) > 6e-4) solvedWrong++;
                                }
            }
    }
    // And their after-a-card companions: every row must show what the line's chart does for a hand
    // that has taken that many cards.
    int hitTables = 0, hitRows = 0, hitWrong = 0;
    for (const LibEntry& e : lib.entries) {
        if (e.kind != "bj-ev-showdown-solved-hit" || !lib.problem(e).empty()) continue;
        const LibEntry* pe = lib.find("bj-showdown-policy", {{"players", e.params.text("players")}});
        std::unique_ptr<BJLinePolicy> lp(new BJLinePolicy());
        std::unique_ptr<BJShowdownHitTable> t(new BJShowdownHitTable());
        LCHECK(pe && e.params.text("policy") == "library/" + pe->file && lp->load(lib.path(*pe)), "%s: its showdown policy must be a usable library entry that loads", e.id.c_str());
        LCHECK(readBjShowdownHitTsv(lib.path(e), *t, &err), "%s: %s", e.id.c_str(), err.c_str());
        if (!pe) continue;
        const int dealt = (int)e.params.number("players", 0);
        hitTables++;
        for (int line = 0; line < 2; line++)
            for (int m = 2; m <= BJ_MAX_PLAYERS; m++) {
                const BJAfterHitValues& v = t->v[line][m];
                if (v.cell.empty()) continue;
                if (m > dealt || (line == 0 && m != dealt)) hitWrong++;
                for (int seat = 0; seat < m; seat++)
                    for (int pat = 0; pat <= seat; pat++)
                        for (int one = 0; pat + one <= seat; one++)
                            for (int drawn = 1; drawn <= BJAfterHitValues::DRAWN; drawn++)
                                for (int soft = 0; soft < 2; soft++)
                                    for (int total = 4; total <= 20; total++) {
                                        const BJActionCell& c = v.at(seat, pat, one, drawn, soft != 0, total);
                                        if (c.n < 1) continue;
                                        hitRows++;
                                        const double want = lp->line[line].hitProb(BJPolicy::key(m, seat, pat, one, drawn, soft != 0, total), soft != 0, total);
                                        if (std::fabs(c.polHit / c.n - want) > 6e-4) hitWrong++;
                                    }
            }
    }
    LCHECK(hitWrong == 0, "%d of %d rows of the after-a-card showdown tables do not match their showdown policy", hitWrong, hitRows);
    if (hitTables) printf("    %d after-a-card tables on re-solved showdown charts, %d rows match their policy file\n", hitTables, hitRows);
    LCHECK(solvedWrong == 0, "%d of %d rows of the re-solved showdown tables do not match their showdown policy", solvedWrong, solvedRows);
    if (solvedTables) printf("    %d tables on re-solved showdown charts, %d rows match their policy file\n", solvedTables, solvedRows);
    LCHECK(tables >= 3, "expected showdown tables for 3, 5 and 6 players dealt in, found %d usable", tables);
    LCHECK(wrong == 0 && rows > 3000, "%d of %d shipped showdown rows do not match the hit/stand policy", wrong, rows);
    printf("    %d shipped tables, %d rows match the policy's own chart\n", tables, rows);
}

// Flop texture: the features, the distance, and which stored solves it shortlists.
static void testTexture() {
    printf("[28] flop texture and stand-in solves\n");
    auto tex = [](const char* s) { std::vector<Card> c; parseCards(s, c); return flopTexture(c.data()); };
    FlopTexture t = tex("Ks8d3c");
    LCHECK(t.suits == 3 && t.ranks == 3 && t.hi == 11 && t.mid == 6 && t.lo == 1 && t.two == 0 && t.three == 0, "Ks8d3c: rainbow, unpaired, K 8 3, no straight windows");
    t = tex("QsJdTc");  // 8-Q, 9-K and T-A hold all three; 7-J holds two
    LCHECK(t.two == 4 && t.three == 3, "QsJdTc: %d windows with two ranks (want 4), %d with three (want 3)", t.two, t.three);
    t = tex("Ah2d3c");  // the ace plays low: A-5 holds all three, 2-6 holds two
    LCHECK(t.hi == 12 && t.two == 2 && t.three == 1, "Ah2d3c: %d windows with two ranks (want 2), %d with three (want 1)", t.two, t.three);
    t = tex("Qh7h7c");
    LCHECK(t.suits == 2 && t.ranks == 2 && t.hi == 10 && t.mid == 5 && t.lo == 5, "Qh7h7c: two-tone and paired");
    LCHECK(tex("Jh8h4h").suits == 1 && tex("7c7d7h").ranks == 1, "monotone and trips");
    LCHECK(describeTexture(tex("Ks8d3c")) == "rainbow, unpaired, king high, unconnected", "describe Ks8d3c: %s", describeTexture(tex("Ks8d3c")).c_str());
    LCHECK(describeTexture(tex("QsJdTc")) == "rainbow, unpaired, queen high, three to a straight", "describe QsJdTc: %s", describeTexture(tex("QsJdTc")).c_str());
    LCHECK(describeTexture(tex("Qh7h7c")) == "two-tone, paired, queen high, unconnected", "describe Qh7h7c: %s", describeTexture(tex("Qh7h7c")).c_str());
    LCHECK(textureDistance(tex("Ks8d3c"), tex("Kh8c3d")) == 0, "renaming suits does not change the texture");
    LCHECK(textureDistance(tex("Ks8d3c"), tex("Ks8s3c")) < 0 && textureDistance(tex("Ks8d3c"), tex("Ks8d8c")) < 0 &&
           textureDistance(tex("Jh8h4h"), tex("Jh8h4c")) < 0, "a different suit pattern or pairing is never a stand-in");
    const double near = textureDistance(tex("Kd7s2h"), tex("Ks8d3c")), far = textureDistance(tex("Kd7s2h"), tex("9s8d6c"));
    LCHECK(near > 0 && near < far && near == textureDistance(tex("Ks8d3c"), tex("Kd7s2h")), "K72 is nearer to K83 than to 986 (%.1f against %.1f), both ways round", near, far);

    Library lib;
    std::string err;
    if (!lib.open("library", &err)) { LCHECK(false, "%s", err.c_str()); return; }
    SolveSpec want;
    std::vector<Card> f;
    parseCards("Kd7s2h", f);
    for (int i = 0; i < 3; i++) want.flop[i] = f[i];
    int perm[4];
    LCHECK(lib.findSolve(want, perm) == nullptr, "Kd7s2h is not expected in the library");
    const std::vector<const LibEntry*> got = lib.similarSolves(want, 3);
    LCHECK(!got.empty() && got[0]->id == "plo4-3p-Ks8d3c", "the nearest stand-in for Kd7s2h three-handed should be the Ks8d3c solve (got %s)",
           got.empty() ? "nothing" : got[0]->id.c_str());
    double last = 0;
    for (const LibEntry* e : got) {
        SolveSpec have;
        LCHECK(Engine::loadSpec(lib.path(*e), have) && have.game == PLO4 && have.tree.players == 3, "%s is not a three-handed PLO4 solve", e->id.c_str());
        const double d = textureDistance(flopTexture(want.flop), flopTexture(have.flop));
        LCHECK(d >= last, "stand-ins must come nearest first (%s at %.1f after %.1f)", e->id.c_str(), d, last);
        last = d;
    }
    LCHECK(lib.similarSolves(want, 1).size() == 1 && lib.similarSolves(want, 0).empty(), "the shortlist respects its size limit");
    SolveSpec other = want;
    other.tree.stack = 33;
    LCHECK(lib.similarSolves(other, 3).empty(), "a different stack depth has no stand-ins");
    other = want;
    parseCards("7c7d7h", f);
    for (int i = 0; i < 3; i++) other.flop[i] = f[i];
    LCHECK(lib.similarSolves(other, 3).empty(), "no trips flop is stored, so trips have no stand-ins");
    printf("    stand-ins for Kd7s2h, nearest first:");
    for (const LibEntry* e : got) printf(" %s", e->id.c_str());
    printf("\n");
}

// The suit-relabelled lookup rests on this: hand groups for Ts9s2d are exactly the groups for
// Th9h2c with the suits renamed, on every street.
static void testBucketSymmetry() {
    printf("[18] hand groups under suit relabelling: Ts9s2d against Th9h2c\n");
    std::vector<Card> a, b;
    parseCards("Th9h2c", a);
    parseCards("Ts9s2d", b);
    Abstraction A, B;
    A.build(a.data(), 2, 2);
    B.build(b.data(), 2, 2);
    int perm[4];
    if (!suitMapBetween(b.data(), a.data(), perm)) { LCHECK(false, "no suit map"); return; }
    Rng rng(1);
    Card d[52];
    for (int i = 0; i < 52; i++) d[i] = (Card)i;
    long bad[3] = {0, 0, 0}, n = 0;
    for (int it = 0; it < 150000; it++) {
        dealFront(d, 52, 6, rng);
        bool clash = false;
        for (int i = 0; i < 6; i++) for (int j = 0; j < 3; j++) if (d[i] == b[j]) clash = true;
        if (clash) continue;
        Card h[4], hm[4];
        for (int i = 0; i < 4; i++) { h[i] = d[i]; hm[i] = mapSuit(d[i], perm); }
        const int t = d[4], r = d[5], tm = mapSuit(d[4], perm), rm = mapSuit(d[5], perm);
        const uint32_t i1 = handIndex4Unsorted(h), i2 = handIndex4Unsorted(hm);
        Card board[5] = {b[0], b[1], b[2], (Card)t, (Card)r};
        Triples tri;
        makeTriples(board, 5, tri);
        const uint16_t rank = omahaRank(h, 4, tri);  // a hand's rank does not change when suits are renamed
        n++;
        if (B.flopB(i1) != A.flopB(i2)) bad[0]++;
        if (B.turnB(t, i1) != A.turnB(tm, i2)) bad[1]++;
        if (B.riverB(t, r, rank) != A.riverB(tm, rm, rank)) bad[2]++;
    }
    LCHECK(n > 100000 && bad[0] + bad[1] + bad[2] == 0, "of %ld hands, %ld flop, %ld turn and %ld river groups differ", n, bad[0], bad[1], bad[2]);
    printf("    %ld random hand / turn / river combinations, no differences\n", n);
}

static void testHandRanks() {
    printf("[17] starting-hand classes and rankings\n");
    // Textbook counts of distinct starting hands once suits are interchangeable.
    const int wantClasses[3] = {169, 1755, 16432}, wantCombos[3] = {1326, 22100, 270725};
    for (int n = 2; n <= 4; n++) {
        std::vector<HandClass> cls = handClasses(n);
        long combos = 0;
        for (const HandClass& c : cls) combos += c.combos;
        LCHECK((int)cls.size() == wantClasses[n - 2] && combos == wantCombos[n - 2], "%d-card hands: %zu classes covering %ld hands", n, cls.size(), combos);
    }
    Rng rng(11);
    Card d[52];
    for (int i = 0; i < 52; i++) d[i] = (Card)i;
    int bad = 0;
    for (int it = 0; it < 2000; it++) {
        dealFront(d, 52, 4, rng);
        int perm[4] = {0, 1, 2, 3};
        for (int i = 3; i > 0; i--) std::swap(perm[i], perm[rng.below((uint32_t)i + 1)]);
        Card moved[4], a[4], b[4];
        for (int i = 0; i < 4; i++) moved[i] = mapSuit(d[3 - i], perm);  // relabelled and reordered
        canonicalHand(d, 4, a);
        canonicalHand(moved, 4, b);
        if (!std::equal(a, a + 4, b)) bad++;
    }
    LCHECK(bad == 0, "%d hands changed class when their suits were renamed", bad);

    HandRankTable t1, t2;
    buildHandRanks(HOLDEM, 2, 4000, 1, 1, nullptr, t1);
    buildHandRanks(HOLDEM, 2, 4000, 1, 2, nullptr, t2);
    LCHECK(handRankTsv(t1) == handRankTsv(t2), "the table must not depend on the thread count");
    LCHECK(t1.rows.size() == 169, "169 hold'em hands");
    if (t1.rows.size() != 169) return;
    auto hand = [](const char* s) { std::vector<Card> c; parseCards(s, c); return c; };
    const HandRankRow* aa = t1.find(hand("AsAh").data(), 2);
    const HandRankRow* low = t1.find(hand("7h2c").data(), 2);
    LCHECK(aa && aa == &t1.rows[0] && std::fabs(aa->equity - 0.852) < 0.02, "aces are the best hold'em hand at about 85%% (%.3f)", aa ? aa->equity : -1);
    LCHECK(aa && aa->cls.combos == 6 && std::fabs(aa->beats - (1 - 6.0 / 1326)) < 1e-9, "aces beat every other hand");
    LCHECK(low && low->cls.combos == 12 && std::fabs(low->equity - 0.346) < 0.025, "7-2 offsuit is about 35%% (%.3f)", low ? low->equity : -1);
    bool ordered = true;
    for (size_t i = 1; i < t1.rows.size(); i++)
        if (t1.rows[i].equity > t1.rows[i - 1].equity || t1.rows[i].beats > t1.rows[i - 1].beats) ordered = false;
    LCHECK(ordered && t1.rows.back().beats == 0, "rows are sorted best first");
    const std::string path = "/tmp/sgs-ranktest-" + std::to_string((long)getpid()) + ".tsv";
    writeFile(path, handRankTsv(t1));
    HandRankTable back;
    std::string err;
    LCHECK(readHandRankTsv(path, back, &err) && back.rows.size() == 169, "ranking table round trip: %s", err.c_str());
    const HandRankRow* aa2 = back.find(hand("AdAc").data(), 2);
    LCHECK(aa2 && aa && std::fabs(aa2->equity - aa->equity) < 1e-4, "lookup after reading back");
    writeFile(path, "hand\tcombos\tequity\tse\tbeats\nAcAd\tsix\n");
    LCHECK(!readHandRankTsv(path, back, &err) && err.find("line 2") != std::string::npos, "a broken row must be reported (%s)", err.c_str());
    unlink(path.c_str());
}

// The best-response check of the hit/stand chart as a library entry (`sgs bj-check --tsv`): the
// writer and the reader agree, anything that is not a complete check is refused, `advise` only
// quotes a check that is usable, and the checks that ship describe the policy that ships.
static void testChartCheck() {
    printf("[30] hit/stand chart check in the library\n");
    char tmpl[] = "/tmp/sgs-check-XXXXXX";
    const char* made = mkdtemp(tmpl);
    LCHECK(made != nullptr, "cannot create a temporary folder");
    if (!made) return;
    const std::string dir = made, file = dir + "/c.tsv";
    std::vector<BJCheckRow> rows, back;
    const double solved[3] = {0.33015, 0.33282, 0.33704}, best[3] = {0.33018, 0.33309, 0.33697};
    for (int s = 0; s < 3; s++) {
        BJCheckRow r;
        r.players = 3; r.seat = s + 1; r.deals = 3000000; r.solved = solved[s]; r.best = best[s]; r.noise = 0.00058;
        rows.push_back(r);
    }
    std::string err;
    writeFile(file, bjCheckTsv(rows));
    LCHECK(readBjCheckTsv(file, back, &err) && back.size() == 3, "a written check must read back (%s)", err.c_str());
    for (size_t i = 0; i < back.size() && i < 3; i++)
        LCHECK(back[i].players == 3 && back[i].seat == (int)i + 1 && back[i].deals == 3000000 && std::fabs(back[i].solved - solved[i]) < 1e-9 &&
               std::fabs(back[i].best - best[i]) < 1e-9 && std::fabs(back[i].noise - 0.00058) < 1e-9, "row %zu changed on the way through the file", i);
    double worst = -1, noise = -1;
    LCHECK(bjCheckWorst(back, 3, worst, noise) && std::fabs(worst - 0.00027) < 1e-9 && std::fabs(noise - 0.00058) < 1e-9,
           "largest gain is seat 2's 0.027%% (got %.5f)", worst);
    LCHECK(!bjCheckWorst(back, 4, worst, noise), "no four-player check in a three-player file");
    std::vector<BJCheckRow> losing(1);
    losing[0].players = 2; losing[0].seat = 1; losing[0].solved = 0.5; losing[0].best = 0.49;
    LCHECK(bjCheckWorst(losing, 2, worst, noise) && worst == 0, "a responder that does worse everywhere means a gain of zero, not a negative one");

    const std::string head = "players\tseat\tdeals\tsolved\tbest_responder\tgain\tnoise\n";
    const std::string r1 = "2\t1\t1000\t0.495000\t0.496000\t0.001000\t0.030000\n", r2 = "2\t2\t1000\t0.505000\t0.505000\t0.000000\t0.030000\n";
    auto reads = [&](const std::string& text) { writeFile(file, text); return readBjCheckTsv(file, back, &err); };
    LCHECK(reads(head + r1 + r2), "a complete two-player check must load (%s)", err.c_str());
    LCHECK(!reads("players\tseat\tpat\n" + r1 + r2) && err.find("not a hit/stand chart check") != std::string::npos, "another table's header must be refused");
    LCHECK(!reads(head + r1) && err.find("every seat") != std::string::npos, "a check with a seat missing must be refused (%s)", err.c_str());
    LCHECK(!reads(head + r1 + r1), "a seat listed twice must be refused");
    LCHECK(!reads(head + r1 + "2\t3\t1000\t0.5\t0.5\t0\t0.03\n"), "seat 3 of 2 must be refused");
    LCHECK(!reads(head + r1 + "2\t2\t1000\t0.505000\t0.505000\t0.010000\t0.030000\n"), "a gain that is not best - solved must be refused");
    LCHECK(!reads(head + r1 + "2\t2\t1000\t0.505000\t1.505000\t1.000000\t0.030000\n"), "a share above one must be refused");
    LCHECK(!reads(head + r1 + "2\t2\t1000\t0.505000\n"), "a short row must be refused");
    LCHECK(!reads(head + r1 + "2\t2\t1000\t0.505000\t0.505000\t0.000000\t0.030000\t7\n"), "a row with an extra column must be refused");
    LCHECK(!reads(head) && !readBjCheckTsv(dir + "/nope.tsv", back, &err), "an empty check and a missing file must be refused");

    // What `advise` prints: only from an entry that is usable and holds the table size asked for.
    writeFile(file, bjCheckTsv(rows));
    std::string h;
    fileHash(file, h);
    auto manifest = [&](const std::string& algo) {
        writeFile(dir + "/manifest.json", "{\"format\": 1, \"entries\": [{\"id\": \"bj-check-3p\", \"kind\": \"bj-check\", \"file\": \"c.tsv\", \"rules_version\": \"" +
                  std::string(RULES_VERSION) + "\", \"algo_version\": \"" + algo + "\", \"hash\": \"" + h + "\", \"date\": \"2026-01-01\", \"code_commit\": \"abc\", "
                  "\"generated_by\": \"x\", \"params\": {\"players\": 3, \"deals\": 3000000}, \"accuracy\": {}, \"depends\": {}}]}");
    };
    manifest(ALGO_BJ_CHECK);
    Library lib;
    LCHECK(lib.open(dir, &err), "open: %s", err.c_str());
    const std::string line = chartCheckLine(&lib, 3);
    LCHECK(line.find("no more than 0.03% of the half") != std::string::npos && line.find("+/- 0.06%") != std::string::npos &&
           line.find("bj-check-3p") != std::string::npos && line.find("3000000 deals") != std::string::npos, "the advise line quotes the check: %s", line.c_str());
    LCHECK(chartCheckLine(&lib, 4).empty() && chartCheckLine(nullptr, 3).empty(), "no line for a table size without a check, or without a library");
    manifest("bj-check-0");
    LCHECK(lib.open(dir, &err) && chartCheckLine(&lib, 3).empty(), "a check built by an older algorithm version is not quoted");
    manifest(ALGO_BJ_CHECK);
    writeFile(file, bjCheckTsv(rows) + "\n");
    LCHECK(lib.open(dir, &err) && chartCheckLine(&lib, 3).empty(), "a check whose file changed is not quoted");
    for (const char* f : {"/c.tsv", "/manifest.json"}) unlink((dir + f).c_str());
    rmdir(dir.c_str());

    // The shipped checks: one per table size, each complete, the manifest's headline equal to the
    // file's, and the chart's share by seat equal to a fresh simulation of the shipped policy.
    Library shipped;
    BJPolicy pol;
    if (!shipped.open("library", &err) || !pol.load("data/bj_policy.bin")) { LCHECK(false, "cannot open the library or the policy: %s", err.c_str()); return; }
    int checked = 0;
    double worstZ = 0;
    for (int n = 2; n <= BJ_MAX_PLAYERS; n++) {
        const LibEntry* e = shipped.find("bj-check", {{"players", std::to_string(n)}});
        LCHECK(e != nullptr, "the library has no usable hit/stand chart check for %d players", n);
        if (!e) continue;
        LCHECK(readBjCheckTsv(shipped.path(*e), back, &err) && bjCheckWorst(back, n, worst, noise), "%s: %s", e->id.c_str(), err.c_str());
        if (back.empty()) continue;
        LCHECK(std::fabs(e->accuracy.number("largest_gain_pct_of_half", -1) - 100 * worst) < 6e-4, "%s: the manifest says %.3f%%, the file %.3f%%", e->id.c_str(),
               e->accuracy.number("largest_gain_pct_of_half", -1), 100 * worst);
        const uint64_t deals = 1000000;
        const BJPolicy* seats[BJ_MAX_PLAYERS];
        for (int i = 0; i < n; i++) seats[i] = &pol;
        double share[BJ_MAX_PLAYERS];
        bjSimulate(seats, nullptr, n, deals, 4242, share, 2);
        for (const BJCheckRow& r : back) {
            if (r.players != n) continue;
            const double p = r.solved, z = std::fabs(share[r.seat - 1] - p) / std::sqrt(p * (1 - p) * (1.0 / (double)deals + 1.0 / r.deals));
            worstZ = std::max(worstZ, z);
            checked++;
            LCHECK(z < 4.5, "%s seat %d: stored share %.4f, a fresh simulation gives %.4f (%.1f standard errors)", e->id.c_str(), r.seat, p, share[r.seat - 1], z);
        }
    }
    printf("    %d stored shares by seat re-simulated, largest difference %.1f standard errors (binomial bound)\n", checked, worstZ);
}

int runLibraryTests() {
    testJsonAndManifest();
    testSuitMaps();
    testHandRanks();
    testShippedLibrary();
    testShowdownTables();
    testChartCheck();
    testTexture();
    testBucketSymmetry();
    return libFailures;
}

}  // namespace sg
