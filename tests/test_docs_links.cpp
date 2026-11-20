// E2E docs link validation: every relative markdown link in README.md and docs/ must resolve to an
// existing file or directory, and every same-page anchor must match a heading (GitHub-style slug).
// Code blocks are ignored so example snippets can't false-positive. Port of test_docs_links.py.
#include "testutil.h"

#include <algorithm>
#include <filesystem>

using namespace veloscroll;
namespace fs = std::filesystem;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Strip fenced code blocks (``` ... ```). `stripInline` also removes inline code spans (`...`).
std::string stripCode(const std::string& text, bool stripInline) {
    std::string out;
    bool inFence = false;
    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.rfind("```", 0) == 0) {
            inFence = !inFence;
            continue;
        }
        if (inFence) continue;
        if (!stripInline) {
            out += line + "\n";
            continue;
        }
        std::string cleaned;
        bool inInline = false;
        for (char c : line) {
            if (c == '`') {
                inInline = !inInline;
                continue;
            }
            if (!inInline) cleaned += c;
        }
        out += cleaned + "\n";
    }
    return out;
}

// GitHub anchor slug: lowercase, drop anything but letters/digits/space/hyphen/underscore, each whitespace -> '-'.
std::string slug(const std::string& heading) {
    std::string s = heading;
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    size_t start = s.find_first_not_of(" \t");
    size_t end = s.find_last_not_of(" \t");
    if (start == std::string::npos) return "";
    s = s.substr(start, end - start + 1);
    std::string out;
    for (char c : s)
        if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') out += c;
    for (auto& c : out)
        if (std::isspace((unsigned char)c)) c = '-';
    return out;
}

std::set<std::string> headings(const std::string& text) {
    std::set<std::string> slugs;
    std::istringstream ss(stripCode(text, false));  // fence-only: backticks in headings are kept for the slug
    std::string line;
    while (std::getline(ss, line)) {
        size_t i = 0;
        int level = 0;
        while (i < line.size() && line[i] == '#' && level < 6) {
            i++;
            level++;
        }
        if (level >= 1 && i < line.size() && line[i] == ' ') {
            slugs.insert(slug(line.substr(i + 1)));
        }
    }
    return slugs;
}

std::vector<std::string> findLinks(const std::string& text) {
    std::vector<std::string> links;
    std::string stripped = stripCode(text, true);  // fence + inline code
    size_t pos = 0;
    while ((pos = stripped.find("](", pos)) != std::string::npos) {
        size_t start = pos + 2;
        size_t end = stripped.find(')', start);
        if (end == std::string::npos) break;
        links.push_back(stripped.substr(start, end - start));
        pos = end + 1;
    }
    return links;
}

bool isExternalScheme(const std::string& t) {
    if (t.empty() || !std::isalpha((unsigned char)t[0])) return false;
    size_t i = 1;
    while (i < t.size() &&
           (std::isalnum((unsigned char)t[i]) || t[i] == '+' || t[i] == '.' || t[i] == '-'))
        i++;
    return i < t.size() && t[i] == ':';
}

std::string joinSorted(const std::vector<std::string>& v) {
    std::vector<std::string> s = v;
    std::sort(s.begin(), s.end());
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i) out += "\n";
        out += s[i];
    }
    return out;
}

std::vector<std::string> mdFiles() {
    std::vector<std::string> files;
    files.push_back(std::string(VELOSCROLL_ROOT) + "/README.md");
    for (const char* dir : {"docs", "docs-desktop"}) {
        fs::path d = fs::path(VELOSCROLL_ROOT) / dir;
        if (fs::is_directory(d)) {
            std::vector<fs::path> entries;
            for (auto& e : fs::directory_iterator(d))
                if (e.path().extension() == ".md") entries.push_back(e.path());
            std::sort(entries.begin(), entries.end());
            for (auto& e : entries) files.push_back(e.string());
        }
    }
    return files;
}

}  // namespace

TEST(DocsLinks, all_markdown_files_exist) {
    auto files = mdFiles();
    ASSERT_FALSE(files.empty()) << "no markdown files found — docs layout changed?";
    for (auto& f : files) EXPECT_TRUE(fs::is_regular_file(f)) << "missing doc file: " << f;
}

TEST(DocsLinks, relative_links_resolve) {
    std::vector<std::string> failures;
    for (auto& md : mdFiles()) {
        std::string raw = readFile(md);
        std::string baseDir = fs::path(md).parent_path().string();
        auto slugs = headings(raw);
        for (auto& target : findLinks(raw)) {
            // drop optional link title
            size_t titlePos = target.find(" \"");
            if (titlePos != std::string::npos) target = target.substr(0, titlePos);
            if (isExternalScheme(target)) continue;  // external scheme (http/https/mailto)
            if (target.rfind("#", 0) == 0) continue;  // bare anchor (same page, no path)
            size_t hash = target.find('#');
            std::string pathPart = hash == std::string::npos ? target : target.substr(0, hash);
            std::string anchor = hash == std::string::npos ? "" : target.substr(hash + 1);
            if (pathPart.empty()) {  // same-page anchor
                if (!anchor.empty() && slugs.count(anchor) == 0)
                    failures.push_back(md + ": unknown anchor #" + anchor);
                continue;
            }
            fs::path resolved = fs::weakly_canonical(fs::path(baseDir) / pathPart);
            bool ok;
            if (pathPart.back() == '/')
                ok = fs::is_directory(resolved);
            else
                ok = fs::exists(resolved);
            if (!ok) {
                failures.push_back(md + " -> " + target);
            } else if (!anchor.empty() && fs::is_regular_file(resolved)) {  // cross-file anchor
                if (headings(readFile(resolved.string())).count(anchor) == 0)
                    failures.push_back(md + " -> " + target + " (no matching heading)");
            }
        }
    }
    ASSERT_TRUE(failures.empty()) << "broken doc links:\n" << joinSorted(failures);
}
