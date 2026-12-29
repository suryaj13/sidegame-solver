#include "json.h"
#include <cstdio>
#include <cstdlib>

namespace sg {

std::string JVal::text(const std::string& key, const std::string& def) const {
    const JVal* v = get(key);
    if (!v) return def;
    if (v->type == STR) return v->str;
    if (v->type == BOOL) return v->b ? "true" : "false";
    if (v->type == NUM) {
        char buf[40];
        snprintf(buf, sizeof buf, "%.10g", v->num);
        return buf;
    }
    return def;
}

namespace {

struct Parser {
    const std::string& s;
    size_t i = 0;
    std::string err;
    int depth = 0;
    explicit Parser(const std::string& text) : s(text) {}

    bool fail(const char* what) {
        if (err.empty()) {
            int line = 1;
            for (size_t k = 0; k < i && k < s.size(); k++) if (s[k] == '\n') line++;
            err = "line " + std::to_string(line) + ": " + what;
        }
        return false;
    }
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\t' || s[i] == '\r')) i++; }

    bool string(std::string& out) {
        if (i >= s.size() || s[i] != '"') return fail("expected a string");
        i++;
        out.clear();
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) return fail("unfinished escape");
            char e = s[i++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case '"': case '\\': case '/': out += e; break;
                case 'u': {
                    if (i + 4 > s.size()) return fail("bad \\u escape");
                    unsigned cp = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    // The manifest is ASCII; anything else is kept as UTF-8 for the basic plane.
                    if (cp < 0x80) out += (char)cp;
                    else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                    else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                    break;
                }
                default: return fail("unknown escape");
            }
        }
        if (i >= s.size()) return fail("unfinished string");
        i++;
        return true;
    }

    bool value(JVal& v) {
        if (++depth > 64) return fail("nested too deeply");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        bool ok = true;
        char c = s[i];
        if (c == '{') {
            v.type = JVal::OBJ;
            i++;
            ws();
            if (i < s.size() && s[i] == '}') i++;
            else
                for (;;) {
                    ws();
                    std::string key;
                    if (!string(key)) return false;
                    ws();
                    if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                    i++;
                    v.obj.emplace_back(key, JVal());
                    if (!value(v.obj.back().second)) return false;
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == '}') { i++; break; }
                    return fail("expected ',' or '}'");
                }
        } else if (c == '[') {
            v.type = JVal::ARR;
            i++;
            ws();
            if (i < s.size() && s[i] == ']') i++;
            else
                for (;;) {
                    v.arr.emplace_back();
                    if (!value(v.arr.back())) return false;
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == ']') { i++; break; }
                    return fail("expected ',' or ']'");
                }
        } else if (c == '"') {
            v.type = JVal::STR;
            ok = string(v.str);
        } else if (s.compare(i, 4, "true") == 0) { v.type = JVal::BOOL; v.b = true; i += 4; }
        else if (s.compare(i, 5, "false") == 0) { v.type = JVal::BOOL; v.b = false; i += 5; }
        else if (s.compare(i, 4, "null") == 0) { v.type = JVal::NUL; i += 4; }
        else {
            const char* start = s.c_str() + i;
            char* end = nullptr;
            double d = strtod(start, &end);
            if (end == start) return fail("unexpected character");
            v.type = JVal::NUM;
            v.num = d;
            i += (size_t)(end - start);
        }
        depth--;
        return ok;
    }
};

}  // namespace

bool parseJson(const std::string& text, JVal& out, std::string* err) {
    Parser p(text);
    out = JVal();
    bool ok = p.value(out);
    if (ok) {
        p.ws();
        if (p.i != text.size()) ok = p.fail("extra text after the value");
    }
    if (!ok && err) *err = p.err;
    return ok;
}

}  // namespace sg
