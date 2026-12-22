#pragma once

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace p5r_actions {
constexpr const char* build = "708BCACA873EA32B";
constexpr std::array<int, 53> ids = {5,6,7,8,0,1,2,3,16,17,18,19,20,21,22,23,24,25,26,28,29,30,31,32,33,34,43,35,36,37,38,39,40,41,42,58,59,60,61,63,64,65,66,67,68,69,70,71,72,73,75,74,76};
inline bool editable(int id) {
    switch (id) {
    case 0: case 1: case 2: case 3: case 16: case 17: case 18: case 19:
    case 23: case 25: case 26: case 33: case 35: case 36: case 37: case 61:
    case 65: case 66: case 67: case 68: case 69: case 70: case 71: case 72:
    case 73: case 75: case 74: return true;
    default: return false;
    }
}
inline bool hex32(const std::string& s) {
    return s.size() == 32 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
inline bool mask(unsigned n) { return n && n <= 0x8000 && !(n & (n - 1)); }
struct Follow { int id; unsigned initial; };
constexpr Follow followers[] = {{39,0x2000},{20,0x1000},{43,0x1000},{40,0x1000},
    {21,0x8000},{32,0x8000},{41,0x8000},{42,0x8000},{58,0x0400},{34,0x0800},
    {22,0x0008},{24,0x0008},{59,0x0008}};
inline bool general(int id) { return id == 0 || id == 1 || id == 2 || id == 3 || id == 16 || id == 17 || id == 18 || id == 19; }
inline bool managed(int id) {
    for (auto f : followers) if (f.id == id) return true;
    return false;
}
struct Change { int id; unsigned before, after; };
struct Request { std::string id; bool reset = false; std::vector<Change> changes, derived; };
inline bool decode(const std::string& data, const std::string& uid, Request& out) {
    if (!hex32(uid) || data.size() > 16384 || data.empty() || data.back() != '\n') return false;
    std::istringstream in(data);
    std::string line;
    if (!std::getline(in, line) || (line != "P5RA1" && line != "P5RA2")) return false;
    const bool v2 = line == "P5RA2";
    if (!std::getline(in, line) || line != build ||
        !std::getline(in, line) || line != uid || !std::getline(in, out.id) || !hex32(out.id)) return false;
    if (v2) {
        if (!std::getline(in, line) || (line != "edit" && line != "reset")) return false;
        out.reset = line == "reset";
    }
    std::array<bool, 83> seen{};
    while (std::getline(in, line)) {
        std::istringstream row(line);
        char kind = 'M';
        if (v2 && (!(row >> kind) || (kind != 'M' && kind != 'D'))) return false;
        int id; unsigned before, after; char extra;
        if (!(row >> id >> before >> after) || row >> extra || id < 0 || id >= 83 || seen[id] ||
            (kind == 'M' ? !editable(id) : !managed(id)) ||
            (!(kind == 'D' && before == 0) && !mask(before)) || !mask(after) || before == after) return false;
        seen[id] = true;
        (kind == 'M' ? out.changes : out.derived).push_back({id, before, after});
    }
    return (!out.changes.empty() || (out.reset && !out.derived.empty())) &&
           out.changes.size() <= 27 && out.derived.size() <= 13;
}
inline int compare(const Request& r, const std::array<uint16_t, 83>& values) {
    bool before = true, after = true;
    for (const auto& c : r.changes) { before &= values[c.id] == c.before; after &= values[c.id] == c.after; }
    for (const auto& c : r.derived) { before &= values[c.id] == c.before; after &= values[c.id] == c.after; }
    return r.changes.empty() && r.derived.empty() ? -1 : after ? 1 : before ? 0 : -1;
}
inline bool valid_derived(const Request& r, const std::array<uint16_t, 83>& values) {
    for (auto f : followers) {
        unsigned target = values[f.id];
        if (r.reset) target = f.initial;
        else {
            bool found = false;
            for (auto c : r.changes) if (general(c.id) && c.before == values[f.id]) {
                if (found && target != c.after) return false;
                target = c.after; found = true;
            }
        }
        const Change* actual = nullptr;
        for (const auto& c : r.derived) if (c.id == f.id) actual = &c;
        if (target == values[f.id]) { if (actual) return false; }
        else if (!actual || actual->before != values[f.id] || actual->after != target) return false;
    }
    return true;
}
}  // namespace p5r_actions
