#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace gdpm {

struct SemVer {
    int64_t major = 0;
    int64_t minor = 0;
    int64_t patch = 0;
    std::string prerelease;
    uint8_t precision = 3;

    static bool is_valid_ident_char(unsigned char c) {
        return std::isalnum(c) != 0 || c == '-';
    }

    static bool is_digits(const std::string& s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
    }

    static bool validate_dot_idents(const std::string& s, bool reject_numeric_leading_zero) {
        if (s.empty() || s.front() == '.' || s.back() == '.') return false;
        size_t pos = 0;
        while (pos <= s.size()) {
            size_t dot = s.find('.', pos);
            std::string ident = (dot == std::string::npos) ? s.substr(pos) : s.substr(pos, dot - pos);
            if (ident.empty()) return false;
            for (unsigned char c : ident) {
                if (!is_valid_ident_char(c)) return false;
            }
            if (reject_numeric_leading_zero && is_digits(ident) && ident.size() > 1 && ident[0] == '0') {
                return false;
            }
            if (dot == std::string::npos) break;
            pos = dot + 1;
        }
        return true;
    }

    static bool parse_part_strict(const std::string& p, int64_t& out) {
        if (!is_digits(p)) return false;
        if (p.size() > 1 && p[0] == '0') return false;
        try {
            size_t pos = 0;
            long long n = std::stoll(p, &pos, 10);
            if (pos != p.size() || n < 0) return false;
            out = int64_t(n);
            return true;
        } catch (...) {
            return false;
        }
    }

    static std::vector<std::string> split_dots(const std::string& s) {
        std::vector<std::string> parts;
        size_t pos = 0;
        while (pos <= s.size()) {
            size_t dot = s.find('.', pos);
            if (dot == std::string::npos) {
                parts.push_back(s.substr(pos));
                break;
            }
            parts.push_back(s.substr(pos, dot - pos));
            pos = dot + 1;
        }
        return parts;
    }

    static std::optional<SemVer> parse_partial_internal(const std::string& raw, bool allow_single_part) {
        if (raw.empty()) return std::nullopt;
        std::string s = raw;
        if (s[0] == 'v' || s[0] == 'V') s = s.substr(1);
        auto plus = s.find('+');
        if (plus != std::string::npos) {
            std::string build = s.substr(plus + 1);
            if (!validate_dot_idents(build, false)) return std::nullopt;
            s = s.substr(0, plus);
        }
        SemVer v;
        auto dash = s.find('-');
        if (dash != std::string::npos) {
            v.prerelease = s.substr(dash + 1);
            if (!validate_dot_idents(v.prerelease, true)) {
                return std::nullopt;
            }
            s = s.substr(0, dash);
        }
        if (s.empty() || s.back() == '.') return std::nullopt;
        auto parts = split_dots(s);
        size_t min_parts = allow_single_part ? 1 : 2;
        if (parts.size() < min_parts || parts.size() > 3) return std::nullopt;
        if (!parse_part_strict(parts[0], v.major)) return std::nullopt;
        if (parts.size() >= 2) {
            if (!parse_part_strict(parts[1], v.minor)) return std::nullopt;
        }
        if (parts.size() == 3) {
            if (!parse_part_strict(parts[2], v.patch)) return std::nullopt;
        }
        v.precision = static_cast<uint8_t>(parts.size());
        return v;
    }

    static std::optional<SemVer> parse(const std::string& raw) {
        return parse_partial_internal(raw, false);
    }

    static std::optional<SemVer> parse_godot_version(const std::string& raw) {
        if (auto exact = parse(raw)) return exact;
        std::string s = raw;
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) s.pop_back();
        if (s.empty()) return std::nullopt;
        if (s[0] == 'v' || s[0] == 'V') s = s.substr(1);
        auto plus = s.find('+');
        if (plus != std::string::npos) s = s.substr(0, plus);
        auto dash = s.find('-');
        std::string pre;
        if (dash != std::string::npos) {
            pre = s.substr(dash + 1);
            s = s.substr(0, dash);
        }
        auto parts = split_dots(s);
        if (parts.size() < 2) return std::nullopt;
        SemVer v;
        if (!parse_part_strict(parts[0], v.major) || !parse_part_strict(parts[1], v.minor)) return std::nullopt;
        size_t suffix_idx = 2;
        if (parts.size() >= 3 && is_digits(parts[2])) {
            if (!parse_part_strict(parts[2], v.patch)) return std::nullopt;
            suffix_idx = 3;
        }
        std::string status;
        for (size_t i = suffix_idx; i < parts.size(); ++i) {
            std::string p = parts[i];
            std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (p == "stable" || p == "mono" || p == "official") continue;
            if (!status.empty()) status.push_back('.');
            status += p;
        }
        if (!pre.empty()) v.prerelease = pre;
        else if (!status.empty() && validate_dot_idents(status, false)) v.prerelease = status;
        return v;
    }

    static int compare_numeric_strings(const std::string& a, const std::string& b) {
        size_t za = a.find_first_not_of('0');
        size_t zb = b.find_first_not_of('0');
        std::string sa = (za == std::string::npos) ? "0" : a.substr(za);
        std::string sb = (zb == std::string::npos) ? "0" : b.substr(zb);
        if (sa.size() != sb.size()) return sa.size() < sb.size() ? -1 : 1;
        if (sa == sb) return 0;
        return sa < sb ? -1 : 1;
    }

    static int compare_prerelease(const std::string& a, const std::string& b) {
        if (a.empty() && b.empty()) return 0;
        if (a.empty()) return 1;
        if (b.empty()) return -1;
        auto pa = split_dots(a), pb = split_dots(b);
        size_t n = std::min(pa.size(), pb.size());
        for (size_t i = 0; i < n; ++i) {
            if (pa[i] == pb[i]) continue;
            bool na = is_digits(pa[i]), nb = is_digits(pb[i]);
            if (na && nb) {
                int cmp = compare_numeric_strings(pa[i], pb[i]);
                if (cmp != 0) return cmp;
                return pa[i] < pb[i] ? -1 : 1;
            }
            if (na != nb) {
                return na ? -1 : 1;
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
    bool synthetic_upper = false;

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
    std::vector<std::vector<Comparator>> clauses;

    static bool is_wild_part(const std::string& p) {
        return p == "*" || p == "x" || p == "X";
    }

    static bool parse_x_range(const std::string& raw, bool& matched, std::vector<Comparator>& comps) {
        matched = false;
        if (raw == "*" || raw == "x" || raw == "X" || raw == "latest") {
            matched = true;
            comps.push_back({Comparator::GE, SemVer{0, 0, 0, "", 3}, false});
            return true;
        }
        std::string s = raw;
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s = s.substr(1);
        if (s.find('-') != std::string::npos || s.find('+') != std::string::npos) return false;
        auto parts = SemVer::split_dots(s);
        if (parts.empty() || parts.size() > 3) return false;
        bool has_wild = false;
        for (const auto& p : parts) {
            if (is_wild_part(p)) has_wild = true;
        }
        if (!has_wild) return false;
        matched = true;
        constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
        if (is_wild_part(parts[0])) {
            if (parts.size() >= 2 && !is_wild_part(parts[1])) return false;
            if (parts.size() == 3 && !is_wild_part(parts[2])) return false;
            comps.push_back({Comparator::GE, SemVer{0, 0, 0, "", 3}, false});
            return true;
        }
        int64_t maj = 0;
        if (!SemVer::parse_part_strict(parts[0], maj)) return false;
        if (parts.size() == 1 || is_wild_part(parts[1])) {
            if (parts.size() == 3 && !is_wild_part(parts[2])) return false;
            if (maj == kMax) return false;
            comps.push_back({Comparator::GE, SemVer{maj, 0, 0, "", 3}, false});
            comps.push_back({Comparator::LT, SemVer{maj + 1, 0, 0, "0", 3}, true});
            return true;
        }
        int64_t minv = 0;
        if (!SemVer::parse_part_strict(parts[1], minv)) return false;
        if (parts.size() == 3 && is_wild_part(parts[2])) {
            if (minv == kMax) return false;
            comps.push_back({Comparator::GE, SemVer{maj, minv, 0, "", 3}, false});
            comps.push_back({Comparator::LT, SemVer{maj, minv + 1, 0, "0", 3}, true});
            return true;
        }
        return false;
    }

    static bool parse_partial_bound(const std::string& raw, Comparator::Op op, std::vector<Comparator>& comps) {
        constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
        bool x_matched = false;
        if (op == Comparator::EQ || op == Comparator::GE || op == Comparator::GT || op == Comparator::LE || op == Comparator::LT) {
            std::vector<Comparator> xcomps;
            if (parse_x_range(raw, x_matched, xcomps)) {
                if (op == Comparator::EQ) {
                    for (auto& c : xcomps) comps.push_back(c);
                    return true;
                }
                if (op == Comparator::GE) {
                    comps.push_back(xcomps[0]);
                    return true;
                }
                if (op == Comparator::LT) {
                    comps.push_back(xcomps[0]);
                    return true;
                }
                if (op == Comparator::LE) {
                    if (xcomps.size() >= 2) comps.push_back(xcomps[1]);
                    else comps.push_back({Comparator::GE, SemVer{0, 0, 0, "", 3}, false});
                    return true;
                }
                if (op == Comparator::GT) {
                    if (xcomps.size() >= 2) comps.push_back({Comparator::GE, SemVer{xcomps[1].ver.major, xcomps[1].ver.minor, xcomps[1].ver.patch, "", 3}, false});
                    else return false;
                    return true;
                }
            } else if (x_matched) {
                return false;
            }
        }
        auto sv = SemVer::parse_partial_internal(raw, true);
        if (!sv) return false;
        if (!sv->prerelease.empty() || sv->precision == 3) {
            comps.push_back({op, *sv, false});
            return true;
        }
        if (sv->precision == 1) {
            if (op == Comparator::EQ) {
                if (sv->major == kMax) return false;
                comps.push_back({Comparator::GE, SemVer{sv->major, 0, 0, "", 3}, false});
                comps.push_back({Comparator::LT, SemVer{sv->major + 1, 0, 0, "0", 3}, true});
            } else if (op == Comparator::GE) {
                comps.push_back({Comparator::GE, SemVer{sv->major, 0, 0, "", 3}, false});
            } else if (op == Comparator::LT) {
                comps.push_back({Comparator::LT, SemVer{sv->major, 0, 0, "0", 3}, true});
            } else if (op == Comparator::LE) {
                if (sv->major == kMax) return false;
                comps.push_back({Comparator::LT, SemVer{sv->major + 1, 0, 0, "0", 3}, true});
            } else if (op == Comparator::GT) {
                if (sv->major == kMax) return false;
                comps.push_back({Comparator::GE, SemVer{sv->major + 1, 0, 0, "", 3}, false});
            }
            return true;
        }
        if (op == Comparator::EQ) {
            if (sv->minor == kMax) return false;
            comps.push_back({Comparator::GE, SemVer{sv->major, sv->minor, 0, "", 3}, false});
            comps.push_back({Comparator::LT, SemVer{sv->major, sv->minor + 1, 0, "0", 3}, true});
        } else if (op == Comparator::GE) {
            comps.push_back({Comparator::GE, SemVer{sv->major, sv->minor, 0, "", 3}, false});
        } else if (op == Comparator::LT) {
            comps.push_back({Comparator::LT, SemVer{sv->major, sv->minor, 0, "0", 3}, true});
        } else if (op == Comparator::LE) {
            if (sv->minor == kMax) return false;
            comps.push_back({Comparator::LT, SemVer{sv->major, sv->minor + 1, 0, "0", 3}, true});
        } else if (op == Comparator::GT) {
            if (sv->minor == kMax) return false;
            comps.push_back({Comparator::GE, SemVer{sv->major, sv->minor + 1, 0, "", 3}, false});
        }
        return true;
    }

    static std::optional<SemVerRange> parse(const std::string& expr) {
        SemVerRange r;
        size_t pos = 0;
        constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
        while (pos <= expr.size()) {
            auto bar = expr.find("||", pos);
            std::string clause_str = (bar == std::string::npos) ? expr.substr(pos) : expr.substr(pos, bar - pos);
            std::replace(clause_str.begin(), clause_str.end(), ',', ' ');
            std::istringstream iss(clause_str);
            std::string raw_tok;
            std::vector<std::string> tokens;
            while (iss >> raw_tok) {
                tokens.push_back(std::move(raw_tok));
            }
            if (tokens.empty()) return std::nullopt;
            std::vector<Comparator> comps;
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (i + 2 < tokens.size() && tokens[i + 1] == "-") {
                    if (!parse_partial_bound(tokens[i], Comparator::GE, comps)) return std::nullopt;
                    if (!parse_partial_bound(tokens[i + 2], Comparator::LE, comps)) return std::nullopt;
                    i += 2;
                    continue;
                }
                std::string tok = tokens[i];
                if ((tok == "^" || tok == "~" || tok == ">=" || tok == "<=" || tok == ">" || tok == "<" || tok == "=" || tok == "==") &&
                    i + 1 < tokens.size()) {
                    tok += tokens[++i];
                }
                if (tok == "*" || tok == "x" || tok == "X" || tok == "latest") {
                    comps.push_back({Comparator::GE, SemVer{0, 0, 0, "", 3}, false});
                } else if (tok[0] == '^') {
                    auto sv = SemVer::parse_partial_internal(tok.substr(1), true);
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GE, *sv, false});
                    if (sv->precision == 1 || sv->major > 0) {
                        if (sv->major == kMax) return std::nullopt;
                        comps.push_back({Comparator::LT, SemVer{sv->major + 1, 0, 0, "0", 3}, true});
                    } else if (sv->precision == 2 || sv->minor > 0) {
                        if (sv->minor == kMax) return std::nullopt;
                        comps.push_back({Comparator::LT, SemVer{0, sv->minor + 1, 0, "0", 3}, true});
                    } else {
                        if (sv->patch == kMax) return std::nullopt;
                        comps.push_back({Comparator::LT, SemVer{0, 0, sv->patch + 1, "0", 3}, true});
                    }
                } else if (tok[0] == '~') {
                    auto sv = SemVer::parse_partial_internal(tok.substr(1), true);
                    if (!sv) return std::nullopt;
                    comps.push_back({Comparator::GE, *sv, false});
                    if (sv->precision == 1) {
                        if (sv->major == kMax) return std::nullopt;
                        comps.push_back({Comparator::LT, SemVer{sv->major + 1, 0, 0, "0", 3}, true});
                    } else {
                        if (sv->minor == kMax) return std::nullopt;
                        comps.push_back({Comparator::LT, SemVer{sv->major, sv->minor + 1, 0, "0", 3}, true});
                    }
                } else if (tok.rfind(">=", 0) == 0) {
                    if (!parse_partial_bound(tok.substr(2), Comparator::GE, comps)) return std::nullopt;
                } else if (tok.rfind("<=", 0) == 0) {
                    if (!parse_partial_bound(tok.substr(2), Comparator::LE, comps)) return std::nullopt;
                } else if (tok.rfind("==", 0) == 0) {
                    if (!parse_partial_bound(tok.substr(2), Comparator::EQ, comps)) return std::nullopt;
                } else if (tok[0] == '>') {
                    if (!parse_partial_bound(tok.substr(1), Comparator::GT, comps)) return std::nullopt;
                } else if (tok[0] == '<') {
                    if (!parse_partial_bound(tok.substr(1), Comparator::LT, comps)) return std::nullopt;
                } else if (tok[0] == '=') {
                    if (!parse_partial_bound(tok.substr(1), Comparator::EQ, comps)) return std::nullopt;
                } else {
                    if (!parse_partial_bound(tok, Comparator::EQ, comps)) return std::nullopt;
                }
            }
            if (comps.empty()) return std::nullopt;
            r.clauses.push_back(std::move(comps));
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
                if (!c.synthetic_upper && !c.ver.prerelease.empty() &&
                    c.ver.major == v.major && c.ver.minor == v.minor && c.ver.patch == v.patch) {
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

}
