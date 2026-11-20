#include "seed/seed.h"
#include "seed/seed_internal.h"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace veloscroll::seed {

namespace {

std::vector<std::string> listEventDirs() {
    std::vector<std::string> out;
    DIR* d = ::opendir("/sys/class/input");
    if (d) {
        struct dirent* ent;
        while ((ent = ::readdir(d)) != nullptr) {
            std::string n = ent->d_name;
            if (n.rfind("event", 0) == 0) out.push_back(n);
        }
        ::closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string readFirstLine(const std::string& path) {
    std::ifstream f(path);
    if (!f) return "";
    std::string line;
    std::getline(f, line);
    return detail::trim(line);
}

}  // namespace

std::string RealDevice::idsHex() const {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%x:0x%x", vendor, product);
    return buf;
}

// Parse PRODUCT=<bus>/<vendor_hex>/<product_hex>/<version_hex>; nullopt unless it is a genuine
// USB ID set (bus 3, non-zero vendor and product).
std::optional<std::tuple<int, int, int>> usbIds(const std::string& productField) {
    if (productField.empty()) return std::nullopt;
    std::vector<std::string> parts;
    {
        std::string cur;
        for (char c : productField) {
            if (c == '/') {
                parts.push_back(cur);
                cur.clear();
            } else
                cur += c;
        }
        parts.push_back(cur);
    }
    if (parts.size() != 4) return std::nullopt;
    int vals[4];
    for (int i = 0; i < 4; ++i) {
        try {
            size_t pos;
            unsigned long v = std::stoul(parts[i], &pos, 16);
            if (pos != parts[i].size()) return std::nullopt;
            vals[i] = static_cast<int>(v);
        } catch (...) {
            return std::nullopt;
        }
    }
    if (vals[0] != 3 || vals[1] == 0 || vals[2] == 0) return std::nullopt;
    return std::make_tuple(vals[1], vals[2], vals[3]);
}

// Enumerate input devices purely from world-readable sysfs (no root, no evdev).
std::vector<Candidate> scanDevices() {
    std::vector<Candidate> out;
    for (const auto& ev : listEventDirs()) {
        std::string devPath = "/sys/class/input/" + ev + "/device";
        std::ifstream nameF(devPath + "/name");
        if (!nameF) continue;
        std::string name;
        std::getline(nameF, name);
        name = detail::trim(name);
        std::ifstream ueventF(devPath + "/uevent", std::ios::binary);
        if (!ueventF) continue;
        std::ostringstream ss;
        ss << ueventF.rdbuf();
        std::string ueventRaw = ss.str();

        // uevent lines are newline-separated (NUL tolerated): KEY=VALUE
        std::map<std::string, std::string> env;
        {
            std::string normalized;
            for (char c : ueventRaw) normalized += (c == '\0') ? '\n' : c;
            std::string cur;
            std::vector<std::string> chunks;
            for (char c : normalized) {
                if (c == '\n') {
                    chunks.push_back(cur);
                    cur.clear();
                } else
                    cur += c;
            }
            chunks.push_back(cur);
            for (auto& chunk : chunks) {
                size_t eq = chunk.find('=');
                if (eq != std::string::npos)
                    env[chunk.substr(0, eq)] = chunk.substr(eq + 1);
            }
        }
        int relMask = 0;
        auto evIt = env.find("EV");
        if (evIt != env.end()) {
            try {
                relMask = static_cast<int>(std::stoul(evIt->second, nullptr, 16));
            } catch (...) {
            }
        }
        Candidate c;
        c.name = !name.empty() ? name : detail::stripQuotes(env["NAME"]);
        c.node = "/dev/input/" + ev;
        c.usb = usbIds(env["PRODUCT"]);
        c.rel = ((relMask >> 2) & 1) != 0;  // EV_REL bit: device has relative axes (a mouse)
        out.push_back(std::move(c));
    }
    return out;
}

// sysfs node name (eventN) of the device whose name matches virtualName, or nullopt.
std::optional<std::string> findVirtualNode(const std::string& virtualName) {
    for (const auto& ev : listEventDirs()) {
        std::string name = readFirstLine("/sys/class/input/" + ev + "/device/name");
        if (name == virtualName) return ev;
    }
    return std::nullopt;
}

// Locate an executable on PATH (port of shutil.which); empty string if not found.
std::string whichCmd(const std::string& name) {
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return "";
    std::string path = pathEnv;
    size_t start = 0;
    while (true) {
        size_t colon = path.find(':', start);
        std::string dir = (colon == std::string::npos) ? path.substr(start)
                                                       : path.substr(start, colon - start);
        if (colon == std::string::npos) break;
        start = colon + 1;
        if (dir.empty()) continue;
        std::string candidate = detail::joinPath(dir, name);
        struct stat st;
        if (::stat(candidate.c_str(), &st) == 0 && (st.st_mode & S_IXUSR)) return candidate;
    }
    return "";
}

// Run a subprocess, capturing stdout/stderr (port of subprocess.run with capture_output +
// timeout=10, the timeout enforced via alarm() in the child).
BusctlResult runSubprocess(const std::vector<std::string>& argv) {
    BusctlResult r;
    int outPipe[2], errPipe[2];
    if (::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        r.rc = -1;
        return r;
    }
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        r.rc = -1;
        return r;
    }
    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        ::alarm(10);  // safety net (mirrors subprocess.run(timeout=10))
        std::vector<char*> cargv;
        for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
        cargv.push_back(nullptr);
        ::execvp(cargv[0], cargv.data());
        _exit(127);
    }
    ::close(outPipe[1]);
    ::close(errPipe[1]);
    auto readAll = [](int fd) {
        std::string out;
        char buf[4096];
        ssize_t n;
        while ((n = ::read(fd, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
        ::close(fd);
        return out;
    };
    r.stdout = readAll(outPipe[0]);
    r.stderr = readAll(errPipe[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (WIFEXITED(status))
        r.rc = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        r.rc = 128 + WTERMSIG(status);
    else
        r.rc = -1;
    return r;
}

}  // namespace veloscroll::seed
