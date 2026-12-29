// Reference-library checks, run as part of `sgs selftest`: the manifest reader, staleness rules,
// suit relabelling, and the shipped library itself (every entry must be usable, and a sample of
// its numbers must match a fresh computation).
#include "library.h"
#include <cmath>
#include <cstdio>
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
}

int runLibraryTests() {
    testJsonAndManifest();
    testSuitMaps();
    testShippedLibrary();
    return libFailures;
}

}  // namespace sg
