// A small JSON reader: enough for the library manifest.  No writer; the build script writes it.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace sg {

struct JVal {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;  // insertion order kept

    const JVal* get(const std::string& key) const {
        for (auto& kv : obj) if (kv.first == key) return &kv.second;
        return nullptr;
    }
    // Member as text: strings as they are, numbers without trailing zeros, missing -> def.
    std::string text(const std::string& key, const std::string& def = "") const;
    double number(const std::string& key, double def) const {
        const JVal* v = get(key);
        return v && v->type == NUM ? v->num : def;
    }
};

// Returns false and sets *err ("line 3: expected ':'") on malformed input.
bool parseJson(const std::string& text, JVal& out, std::string* err = nullptr);

}  // namespace sg
