#include "value.h"

#include <cmath>
#include <cstdio>
#include <charconv>
#include <cstdlib>

namespace veloscroll {

Value v_none() { return std::monostate{}; }
Value v_bool(bool b) { return b; }
Value v_int(int64_t i) { return i; }
Value v_double(double d) { return d; }
Value v_str(std::string s) { return Value(std::move(s)); }
Value v_pair(int64_t a, int64_t b) { return std::pair<int64_t, int64_t>(a, b); }

bool is_none(const Value& v) { return std::holds_alternative<std::monostate>(v); }
bool is_bool(const Value& v) { return std::holds_alternative<bool>(v); }
bool is_int(const Value& v) { return std::holds_alternative<int64_t>(v); }
bool is_float(const Value& v) { return std::holds_alternative<double>(v); }
bool is_str(const Value& v) { return std::holds_alternative<std::string>(v); }
bool is_pair(const Value& v) { return std::holds_alternative<std::pair<int64_t, int64_t>>(v); }

bool as_bool(const Value& v) { return std::get<bool>(v); }
int64_t as_int(const Value& v) { return std::get<int64_t>(v); }
double as_double(const Value& v) { return std::get<double>(v); }
const std::string& as_str(const Value& v) { return std::get<std::string>(v); }
const std::pair<int64_t, int64_t>& as_pair(const Value& v) { return std::get<std::pair<int64_t, int64_t>>(v); }

// --- Python repr of a double (shortest round-trip, Python formatting rules) ---

std::string py_repr_double(double x) {
    if (std::isnan(x)) return "nan";
    if (std::isinf(x)) return x > 0 ? "inf" : "-inf";

    char buf[64];
    auto r = std::to_chars(buf, buf + 64, x, std::chars_format::scientific);
    std::string s(buf, r.ptr - buf); // e.g. "1.7312345671234567e+09", "-1e-05", "0e+00"

    bool neg = false;
    size_t i = 0;
    if (s[0] == '-') { neg = true; i = 1; }
    size_t epos = s.find('e', i);
    std::string mant = s.substr(i, epos - i);
    int exp = std::stoi(s.substr(epos + 1));

    std::string digits;
    for (char c : mant) if (c != '.') digits += c;
    if (digits.empty()) digits = "0";

    int point_pos = 1 + exp; // number of significant digits before the decimal point
    std::string fixed;
    if (point_pos <= 0) {
        fixed = "0." + std::string(-point_pos, '0') + digits;
    } else if (point_pos >= static_cast<int>(digits.size())) {
        fixed = digits + std::string(point_pos - static_cast<int>(digits.size()), '0') + ".0";
    } else {
        fixed = digits.substr(0, point_pos) + "." + digits.substr(point_pos);
    }

    if (exp < -4 || exp >= 16) {
        std::string esign = exp >= 0 ? "+" : "-";
        std::string eexp = std::to_string(std::abs(exp));
        if (eexp.size() < 2) eexp = "0" + eexp;
        return (neg ? "-" : "") + mant + "e" + esign + eexp;
    }
    return (neg ? "-" : "") + fixed;
}

// --- Python string escaping for repr() (single-quoted) ---

static std::string py_escape_str(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\'': out += "\\'"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\0': out += "\\0"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char tmp[8];
                    std::snprintf(tmp, sizeof(tmp), "\\x%02x", c);
                    out += tmp;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string repr(const Value& v) {
    if (is_none(v)) return "None";
    if (is_bool(v)) return as_bool(v) ? "True" : "False";
    if (is_int(v)) return std::to_string(as_int(v));
    if (is_float(v)) return py_repr_double(as_double(v));
    if (is_str(v)) return "'" + py_escape_str(as_str(v)) + "'";
    if (is_pair(v)) {
        auto p = as_pair(v);
        return "(" + std::to_string(p.first) + ", " + std::to_string(p.second) + ")";
    }
    return "None";
}

// --- JSON rendering of a single value (Python json.dump semantics) ---

static std::string json_escape_str(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    out += tmp;
                } else if (c < 0x7f) {
                    out += static_cast<char>(c);
                } else {
                    // ensure_ascii: non-ASCII -> \uXXXX (best-effort per UTF-8 byte;
                    // config values are ASCII in practice)
                    char tmp[8];
                    std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    out += tmp;
                }
        }
    }
    return out;
}

std::string json(const Value& v) {
    if (is_none(v)) return "null";
    if (is_bool(v)) return as_bool(v) ? "true" : "false";
    if (is_int(v)) return std::to_string(as_int(v));
    if (is_float(v)) return py_repr_double(as_double(v));
    if (is_str(v)) return "\"" + json_escape_str(as_str(v)) + "\"";
    if (is_pair(v)) {
        auto p = as_pair(v);
        return "[" + std::to_string(p.first) + ", " + std::to_string(p.second) + "]";
    }
    return "null";
}

// --- Python str() of a value (preset _fmt: None -> "none", pair -> "0x.., 0x..") ---

std::string py_str(const Value& v) {
    if (is_none(v)) return "none";
    if (is_pair(v)) {
        auto p = as_pair(v);
        char a[16], b[16];
        std::snprintf(a, sizeof(a), "0x%llx", static_cast<unsigned long long>(p.first));
        std::snprintf(b, sizeof(b), "0x%llx", static_cast<unsigned long long>(p.second));
        return std::string(a) + ", " + b;
    }
    if (is_float(v)) return py_repr_double(as_double(v));
    if (is_int(v)) return std::to_string(as_int(v));
    if (is_bool(v)) return as_bool(v) ? "True" : "False";
    if (is_str(v)) return as_str(v);
    return "none";
}

} // namespace veloscroll
