#pragma once
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>

namespace gdpm {

struct SemVer {
    int64_t major = 0;
    int64_t minor = 0;
    int64_t patch = 0;
    std::string prerelease;

    static std::optional<SemVer> parse(const std::string& raw) {
        if (raw.empty()) return std::nullopt;
        std::string s = raw;
        if (s[0] == 'v' || s[0] == 'V') s = s.substr(1);
        auto plus = s.find('+');
        if (plus != std::string::npos) {
            if (plus + 1 >= s.size()) return std::nullopt;
            s = s.substr(0, plus);
        }
        SemVer v;
        auto dash = s.find('-');
        if (dash != std::string::npos) {
            v.prerelease = s.substr(dash + 1);
            if (v.prerelease.empty() || v.prerelease.front() == '.' || v.prerelease.back() == '.' ||
                v.prerelease.find("..") != std::string::npos) {
                return std::nullopt;
            }
            s = s.substr(0, dash);
        }
        std::vector<std::string> parts;
        std::stringstream ss(s);
        std::string item;
        while (std::getline(ss, item, '.')) parts.push_back(item);
        if (parts.size() < 2 || parts.size() > 3) return std::nullopt;
        if (!s.empty() && s.back() == '.') return std::nullopt;
        auto parse_part = [](const std::string& p, int64_t& out) -> bool {
            if (p.empty()) return false;
            for (unsigned char c : p) if (!std::isdigit(c)) return false;
            try {
                size_t pos = 0;
                long long n = std::stoll(p, &pos, 10);
                if (pos != p.size() || n < 0) return false;
                out = int64_t(n);
                return true;
            } catch (...) {
                return false;
            }
        };
        if (!parse_part(parts[0], v.major) || !parse_part(parts[1], v.minor)) return std::nullopt;
        if (parts.size() == 3) {
            if (!parse_part(parts[2], v.patch)) return std::nullopt;
        } else {
            v.patch = 0;
        }
        return v;
    }

    static int compare_prerelease(const std::string& a, const std::string& b) {
        if (a.empty() && b.empty()) return 0;
        if (a.empty()) return 1;
        if (b.empty()) return -1;
        auto split = [](const std::string& s) {
            std::vector<std::string> out;
            std::stringstream ss(s);
            std::string item;
            while (std::getline(ss, item, '.')) out.push_back(item);
            return out;
        };
        auto is_num = [](const std::string& s) {
            return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
        };
        auto pa = split(a), pb = split(b);
        size_t n = std::min(pa.size(), pb.size());
        for (size_t i = 0; i < n; ++i) {
            if (pa[i] == pb[i]) continue;
            bool na = is_num(pa[i]), nb = is_num(pb[i]);
            if (na && nb) {
                try {
                    int64_t ia = std::stoll(pa[i]), ib = std::stoll(pb[i]);
                    if (ia != ib) return ia < ib ? -1 : 1;
                } catch (...) {}
            } else if (na != nb) {
                return na ? -1 : 1; // SemVer 2.0.0 §11.4.3: numeric < non-numeric
            }
            return pa[i] < pb[i] ? -1 : 1;
        }
        return pa.size() < pb.size() ? -1 : (pa.size() > pb.size() ? 1 : 0);
    }

    int compare(const SemVer& o) const {
        if (major != o.major) return major < o.major ? -1 : 1;
        if (minor != o.minor) return minor < o.minor ? -1 : 1;
        if (patch != o.patch) return patch < o.patch ? -1 : 1;
        return compare_prerelease(prerelease, o.prerelease);
    }
    bool operator==(const SemVer& o) const { return compare(o) == 0; }
    bool operator<(const SemVer& o) const { return compare(o) < 0; }
    bool operator<=(const SemVer& o) const { return compare(o) <= 0; }
    bool operator>(const SemVer& o) const { return compare(o) > 0; }
    bool operator>=(const SemVer& o) const { return compare(o) >= 0; }
};

struct Comparator {
    enum Op { EQ, GT, GE, LT, LE } op = EQ;
    SemVer ver;

    bool matches(const SemVer& v) const {
        switch (op) {
            case EQ: return v == ver;
            case GT: return v > ver;
            case GE: return v >= ver;
            case LT: return v < ver;
            case LE: return v <= ver;
        }
        return false;
    }
};

struct SemVerRange {
    // Disjunction (||) of conjunctions (space-separated comparators)
    std::vector<std::vector<Comparator>> clauses;

    static std::optional<SemVerRange> parse(const std::string& expr) {
        SemVerRange r;
        size_t pos = 0;
        while (pos <= expr.size()) {
            auto bar = expr.find("||", pos);
            std::string clause_str = (bar == std::string::npos) ? expr.substr(pos) : expr.substr(pos, bar - pos);
            std::istringstream iss(clause_str);
            std::string tok;
            std::vector<Comparator> comps;
            while (iss >> tok) {
                if (tok == "*" || tok == "latest") {
                    comps.push_back({Comparator::GE, SemVer{0, 0, 0, ""}});
                } else if (tok[0] == '^') {
                    auto sv = SemVer::parse(tok.substr(1));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GE, *sv});
                    SemVer upper;
                    if (sv->major > 0) upper = {sv->major + 1, 0, 0, ""};
                    else if (sv->minor > 0) upper = {0, sv->minor + 1, 0, ""};
                    else upper = {0, 0, sv->patch + 1, ""};
                    comps.push_back({Comparator::LT, upper});
                } else if (tok[0] == '~') {
                    auto sv = SemVer::parse(tok.substr(1));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GE, *sv});
                    comps.push_back({Comparator::LT, SemVer{sv->major, sv->minor + 1, 0, ""}});
                } else if (tok.rfind(">=", 0) == 0) {
                    auto sv = SemVer::parse(tok.substr(2));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GE, *sv});
                } else if (tok.rfind("<=", 0) == 0) {
                    auto sv = SemVer::parse(tok.substr(2));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::LE, *sv});
                } else if (tok[0] == '>') {
                    auto sv = SemVer::parse(tok.substr(1));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GT, *sv});
                } else if (tok[0] == '<') {
                    auto sv = SemVer::parse(tok.substr(1));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::LT, *sv});
                } else if (tok[0] == '=') {
                    auto sv = SemVer::parse(tok.substr(1));
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::EQ, *sv});
                } else {
                    auto sv = SemVer::parse(tok);
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::EQ, *sv});
                }
            }
            if (!comps.empty()) r.clauses.push_back(std::move(comps));
            if (bar == std::string::npos) break;
            pos = bar + 2;
        }
        if (r.clauses.empty()) return std::nullopt;
        return r;
    }

    bool matches(const SemVer& v) const {
        for (const auto& clause : clauses) {
            bool ok = true;
            bool prerelease_opt_in = false;
            for (const auto& c : clause) {
                if (!c.ver.prerelease.empty() && c.ver.major == v.major && c.ver.minor == v.minor && c.ver.patch == v.patch) {
                    prerelease_opt_in = true;
                }
                if (!c.matches(v)) { ok = false; break; }
            }
            if (ok) {
                if (!v.prerelease.empty() && !prerelease_opt_in) continue;
                return true;
            }
        }
        return false;
    }
};

} // namespace gdpm
