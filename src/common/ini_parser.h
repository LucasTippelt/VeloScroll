#ifndef VELOSCROLL_INI_PARSER_H
#define VELOSCROLL_INI_PARSER_H

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace veloscroll {

// Raised for structural INI errors (option before a section, duplicate section/option,
// missing delimiter). load_config() wraps these as "malformed INI in <path>: <msg>".
class ConfigError : public std::runtime_error {
public:
    explicit ConfigError(const std::string& msg) : std::runtime_error(msg) {}
};

// One [section] with its options in file order (optionxform=str: exact-case keys).
struct IniSection {
    std::string name;
    std::vector<std::pair<std::string, std::string>> items; // (key, raw value), ordered
};

// A parsed INI file: sections in file order.
struct IniFile {
    std::vector<IniSection> sections; // ordered

    const IniSection* find(const std::string& name) const;
    bool hasSection(const std::string& name) const;
    // (key, value) for a section, or empty if absent.
    std::vector<std::pair<std::string, std::string>> items(const std::string& name) const;
};

// configparser-compatible subset: exact-case keys, no interpolation, strict=True
// (duplicate section or duplicate option -> ConfigError), full-line #/; comments,
// multi-line continuation values, empty values allowed.
class IniParser {
public:
    static IniFile parse(const std::string& content);
};

} // namespace veloscroll

#endif // VELOSCROLL_INI_PARSER_H
