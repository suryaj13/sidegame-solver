// Tiny "--key value" argument parser.
#pragma once
#include <map>
#include <string>
#include <vector>
#include <cstdlib>
#include <thread>

namespace sg {
struct Args {
    std::map<std::string, std::string> kv;
    std::vector<std::string> pos;
    Args(int argc, char** argv, int from) {
        for (int i = from; i < argc; i++) {
            std::string a = argv[i];
            if (a.rfind("--", 0) == 0) {
                std::string k = a.substr(2), v = "1";
                size_t eq = k.find('=');
                if (eq != std::string::npos) { v = k.substr(eq + 1); k = k.substr(0, eq); }
                else if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) v = argv[++i];
                kv[k] = v;
            } else pos.push_back(a);
        }
    }
    bool has(const std::string& k) const { return kv.count(k) > 0; }
    std::string str(const std::string& k, const std::string& d = "") const { auto it = kv.find(k); return it == kv.end() ? d : it->second; }
    double num(const std::string& k, double d) const { auto it = kv.find(k); return it == kv.end() ? d : atof(it->second.c_str()); }
    long long integer(const std::string& k, long long d) const { return (long long)num(k, (double)d); }
};
// Uses every core unless told otherwise with --threads.
inline int defaultThreads() {
    unsigned n = std::thread::hardware_concurrency();
    return n ? (int)n : 2;
}
inline int threadArg(const Args& a) {
    long long t = a.integer("threads", defaultThreads());
    return t < 1 ? 1 : t > 256 ? 256 : (int)t;
}
inline std::vector<std::string> splitStr(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}
}  // namespace sg
