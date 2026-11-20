#include "ini_parser.h"

#include <cctype>

namespace veloscroll {

const IniSection* IniFile::find(const std::string& name) const {
    for (const auto& s : sections)
        if (s.name == name) return &s;
    return nullptr;
}

bool IniFile::hasSection(const std::string& name) const { return find(name) != nullptr; }

std::vector<std::pair<std::string, std::string>> IniFile::items(const std::string& name) const {
    const IniSection* s = find(name);
    if (!s) return {};
    return s->items;
}

static std::string strip(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static bool isCommentLine(const std::string& line) {
    // full-line comment: first non-whitespace char is '#' or ';'
    for (char c : line) {
        if (std::isspace(static_cast<unsigned char>(c))) continue;
        return c == '#' || c == ';';
    }
    return false;
}

IniFile IniParser::parse(const std::string& content) {
    IniFile file;
    IniSection* current = nullptr;

    std::vector<std::string> lines;
    {
        std::string cur;
        for (char c : content) {
            if (c == '\n') { lines.push_back(cur); cur.clear(); }
            else cur += c;
        }
        lines.push_back(cur);
    }

    for (size_t li = 0; li < lines.size(); ++li) {
        std::string raw = lines[li];
        std::string line = strip(raw);

        if (line.empty() || isCommentLine(line)) continue;

        if (line.front() == '[' && line.back() == ']') {
            std::string name = line.substr(1, line.size() - 2);
            if (file.hasSection(name))
                throw ConfigError("Cannot create the section '" + name + "' twice");
            file.sections.push_back(IniSection{name, {}});
            current = &file.sections.back();
            continue;
        }

        // option line
        if (current == nullptr)
            throw ConfigError("Source contains parsing errors: option before any section header");

        // delimiter: first '=' or ':'
        size_t delim = line.find_first_of("=:");
        if (delim == std::string::npos)
            throw ConfigError("Missing delimiter in option line: " + line);

        std::string key = strip(line.substr(0, delim));
        std::string value = strip(line.substr(delim + 1));

        // multi-line continuation: following lines indented (start with space/tab), not comments
        while (li + 1 < lines.size()) {
            std::string nxt = lines[li + 1];
            if (nxt.empty()) break;
            char f = nxt.front();
            if (f != ' ' && f != '\t') break;
            std::string nxts = strip(nxt);
            if (isCommentLine(nxts)) break;
            value += " " + nxts;
            ++li;
        }

        for (const auto& kv : current->items)
            if (kv.first == key)
                throw ConfigError("Cannot update the option '" + key + "' twice in section '" + current->name + "'");
        current->items.emplace_back(key, value);
    }

    return file;
}

} // namespace veloscroll
