#ifndef VELOSCROLL_VALUE_H
#define VELOSCROLL_VALUE_H

// A typed config value mirroring Python's dynamic typing for the 30 daemon keys:
//   None (monostate), bool, int (int64), float (double), str, and a (vendor, product) pair.
// repr() reproduces Python's repr() exactly (shortest round-trip floats, True/False/None,
// single-quoted strings, (a, b) tuples) — used in `config reloaded:` log lines and error text.
// json() reproduces Python json.dump's rendering (null/true/false, shortest-round-trip floats,
// ensure_ascii strings, [a, b] arrays) — used in the state/distance documents.

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace veloscroll {

using Value = std::variant<
    std::monostate,                 // None
    bool,
    int64_t,                        // int
    double,                         // float
    std::string,                    // str
    std::pair<int64_t, int64_t>>;   // (vendor, product) tuple

// Explicit constructors (avoid variant converting-constructor ambiguity between bool/int/double).
Value v_none();
Value v_bool(bool b);
Value v_int(int64_t i);
Value v_double(double d);
Value v_str(std::string s);
Value v_pair(int64_t a, int64_t b);

// Type predicates mirroring Python isinstance checks (bool is NOT an int here).
bool is_none(const Value& v);
bool is_bool(const Value& v);
bool is_int(const Value& v);   // int64 only (excludes bool)
bool is_float(const Value& v); // double only
bool is_str(const Value& v);
bool is_pair(const Value& v);

// Accessors (undefined/throwing on the wrong alternative; callers check the type first).
bool as_bool(const Value& v);
int64_t as_int(const Value& v);
double as_double(const Value& v);
const std::string& as_str(const Value& v);
const std::pair<int64_t, int64_t>& as_pair(const Value& v);

// Python repr() of a value (exact).
std::string repr(const Value& v);

// Python json.dump rendering of a single value (no surrounding braces).
std::string json(const Value& v);

// Python repr of a double: shortest round-trip, trailing .0 for integral values,
// scientific (e±NN) iff exp < -4 or exp >= 16.
std::string py_repr_double(double x);

// Python str() of a value (for the preset _fmt helper: None -> "none", pair -> "0x.., 0x..").
std::string py_str(const Value& v);

} // namespace veloscroll

#endif // VELOSCROLL_VALUE_H
