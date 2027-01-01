#include "tree.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace sg {

std::string TreeConfig::describe() const {
    std::ostringstream o;
    if (ante == 1.0) o << players << " players, ante 1, " << stack << " antes behind, bets ";
    else o << players << " players, " << ante << " each in the pot, " << stack << " behind, bets ";
    for (int s = 0; s < 3; s++) {
        o << (s == 0 ? "flop" : s == 1 ? " turn" : " river") << " {";
        for (size_t i = 0; i < betSizes[s].size(); i++) o << (i ? "," : "") << (int)std::lround(betSizes[s][i] * 100) << "%";
        o << "} x" << maxAggression[s];
    }
    o << ", raises " << (int)std::lround(raiseSize * 100) << "% pot";
    return o.str();
}

namespace {

struct BState {
    int street;
    double pot;
    double stack[MAX_PLAYERS];
    double commit[MAX_PLAYERS];   // this street
    double contrib[MAX_PLAYERS];  // whole hand
    bool folded[MAX_PLAYERS];
    bool acted[MAX_PLAYERS];
    int aggression;
    double curBet;
};

struct Builder {
    Tree& t;
    std::vector<int32_t>& parent;
    std::vector<int8_t>& parentAct;
    const TreeConfig& cfg;
    int n;

    int add(const Node& nd, int par, int act) {
        t.nodes.push_back(nd);
        parent.push_back(par);
        parentAct.push_back((int8_t)act);
        return (int)t.nodes.size() - 1;
    }

    Node base(const BState& s) const {
        Node nd;
        memset(&nd, 0, sizeof nd);
        nd.street = (uint8_t)s.street;
        nd.pot = (float)s.pot;
        for (int i = 0; i < MAX_ACTIONS; i++) nd.child[i] = -1;
        for (int i = 0; i < n; i++) {
            nd.contrib[i] = (float)s.contrib[i];
            if (!s.folded[i]) nd.alive |= (uint8_t)(1 << i);
        }
        return nd;
    }

    // Next player who still has to act this round, starting after `from` (or -1 if the round is over).
    int nextToAct(const BState& s, int from) const {
        for (int k = 1; k <= n; k++) {
            int p = (from + k) % n;
            if (s.folded[p] || s.stack[p] <= 1e-9) continue;
            if (!s.acted[p] || s.commit[p] < s.curBet - 1e-9) return p;
        }
        return -1;
    }

    int afterRound(const BState& s, int par, int act) {
        int aliveCnt = 0, withChips = 0;
        for (int i = 0; i < n; i++)
            if (!s.folded[i]) { aliveCnt++; if (s.stack[i] > 1e-9) withChips++; }
        if (s.street == 2 || withChips <= 1) {
            Node nd = base(s);
            nd.type = SHOWDOWN;
            t.numTerminal++;
            return add(nd, par, act);
        }
        Node ch = base(s);
        ch.type = CHANCE;
        ch.nact = 1;
        int id = add(ch, par, act);
        BState nx = s;
        nx.street++;
        nx.aggression = 0;
        nx.curBet = 0;
        for (int i = 0; i < n; i++) { nx.commit[i] = 0; nx.acted[i] = false; }
        int first = nextToAct(nx, n - 1);
        int c = decision(nx, first, id, 0);
        t.nodes[id].child[0] = c;
        return id;
    }

    int decision(const BState& s, int p, int par, int act) {
        Node nd = base(s);
        nd.type = DECISION;
        nd.player = (uint8_t)p;
        int id = add(nd, par, act);
        t.numDecision[s.street]++;

        struct Opt { char label[8]; int kind; double put; };  // kind: 0 fold, 1 check/call, 2 bet/raise
        std::vector<Opt> opts;
        double toCall = s.curBet - s.commit[p];
        if (toCall > 1e-9) {
            Opt f; snprintf(f.label, 8, "f"); f.kind = 0; f.put = 0; opts.push_back(f);
            Opt c; snprintf(c.label, 8, "c"); c.kind = 1; c.put = std::min(toCall, s.stack[p]); opts.push_back(c);
            if (s.aggression < cfg.maxAggression[s.street] && s.stack[p] > toCall + 1e-9) {
                double put = toCall + cfg.raiseSize * (s.pot + toCall);
                Opt r; r.kind = 2;
                if (put >= s.stack[p] - 1e-9) { put = s.stack[p]; snprintf(r.label, 8, "allin"); }
                else snprintf(r.label, 8, "r%d", (int)std::lround(cfg.raiseSize * 100));
                r.put = put;
                opts.push_back(r);
            }
        } else {
            Opt x; snprintf(x.label, 8, "x"); x.kind = 1; x.put = 0; opts.push_back(x);
            if (s.aggression < cfg.maxAggression[s.street]) {
                bool haveAllIn = false;
                for (double f : cfg.betSizes[s.street]) {
                    double put = f * s.pot;
                    Opt b; b.kind = 2;
                    if (put >= s.stack[p] - 1e-9) {
                        if (haveAllIn) continue;
                        haveAllIn = true;
                        put = s.stack[p];
                        snprintf(b.label, 8, "allin");
                    } else snprintf(b.label, 8, "b%d", (int)std::lround(f * 100));
                    b.put = put;
                    if ((int)opts.size() < MAX_ACTIONS) opts.push_back(b);
                }
            }
        }
        t.nodes[id].nact = (uint8_t)opts.size();
        for (size_t a = 0; a < opts.size(); a++) {
            memcpy(t.nodes[id].label[a], opts[a].label, 8);
            BState nx = s;
            nx.acted[p] = true;
            int c;
            if (opts[a].kind == 0) {
                nx.folded[p] = true;
                int aliveCnt = 0;
                for (int i = 0; i < n; i++) if (!nx.folded[i]) aliveCnt++;
                if (aliveCnt == 1) {
                    Node e = base(nx);
                    e.type = FOLD_END;
                    t.numTerminal++;
                    c = add(e, id, (int)a);
                    t.nodes[id].child[a] = c;
                    continue;
                }
            } else {
                nx.stack[p] -= opts[a].put;
                nx.commit[p] += opts[a].put;
                nx.contrib[p] += opts[a].put;
                nx.pot += opts[a].put;
                if (opts[a].kind == 2) {
                    nx.aggression++;
                    nx.curBet = nx.commit[p];
                }
            }
            int nxt = nextToAct(nx, p);
            c = nxt < 0 ? afterRound(nx, id, (int)a) : decision(nx, nxt, id, (int)a);
            t.nodes[id].child[a] = c;
        }
        return id;
    }
};

}  // namespace

void Tree::build(const TreeConfig& c) {
    cfg = c;
    nodes.clear();
    parent_.clear();
    parentAct_.clear();
    numDecision[0] = numDecision[1] = numDecision[2] = 0;
    numTerminal = 0;
    BState s;
    memset(&s, 0, sizeof s);
    s.street = 0;
    s.pot = c.ante * c.players;
    for (int i = 0; i < c.players; i++) { s.stack[i] = c.stack; s.contrib[i] = c.ante; }
    Builder b{*this, parent_, parentAct_, cfg, c.players};
    b.decision(s, 0, -1, -1);
}

int Tree::walk(const std::string& path, std::string* err) const {
    int cur = 0;
    std::string tok;
    auto step = [&](const std::string& tk) -> bool {
        if (tk.empty()) return true;
        while (nodes[cur].type == CHANCE) cur = nodes[cur].child[0];
        if (nodes[cur].type != DECISION) { if (err) *err = "path continues past the end of the hand at '" + tk + "'"; return false; }
        for (int a = 0; a < nodes[cur].nact; a++)
            if (tk == nodes[cur].label[a]) { cur = nodes[cur].child[a]; return true; }
        if (err) {
            *err = "no action '" + tk + "' here; options:";
            for (int a = 0; a < nodes[cur].nact; a++) *err += std::string(" ") + nodes[cur].label[a];
        }
        return false;
    };
    for (char ch : path) {
        if (ch == '/' || ch == ' ' || ch == ',') { if (!step(tok)) return -1; tok.clear(); }
        else tok += ch;
    }
    if (!step(tok)) return -1;
    while (nodes[cur].type == CHANCE) cur = nodes[cur].child[0];
    return cur;
}

std::string Tree::pathOf(int node) const {
    std::vector<std::string> parts;
    while (node > 0) {
        int par = parent_[node];
        if (nodes[par].type == DECISION) parts.push_back(nodes[par].label[parentAct_[node]]);
        node = par;
    }
    std::string s;
    for (int i = (int)parts.size() - 1; i >= 0; i--) { s += parts[i]; if (i) s += "/"; }
    return s;
}

}  // namespace sg
